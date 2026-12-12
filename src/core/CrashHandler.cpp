#include "core/CrashHandler.h"

#include <algorithm>
#include <atomic>
#include <string>

#include "core/Logger.h"

#ifdef _WIN32
#include <windows.h>
// dbghelp.h needs windows.h first.
#include <dbghelp.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#endif

namespace eda {

#ifdef _WIN32
namespace {

// Everything the report needs is set up before a crash: while crashing, the heap and the logger's lock may
// be unusable, so the code that writes the report allocates nothing and takes no lock.
constexpr std::size_t kLineBytes = 1024;  // longer log lines are cut off
constexpr std::size_t kDirChars = 2048;
constexpr DWORD kStoppedItself = 0x40000015;  // STATUS_FATAL_APP_EXIT

char g_lines[kCrashLogLines][kLineBytes];
std::atomic<std::size_t> g_lineCount{0};
wchar_t g_appDir[kDirChars];
wchar_t g_projectDir[kDirChars];
char g_version[64];
std::string g_profile;  // the user's profile folder, UTF-8
std::atomic<bool> g_messageBox{false};

std::atomic<bool> g_crashing{false};
HANDLE g_crashed = nullptr;   // set by the failing thread
HANDLE g_written = nullptr;   // set by the writer thread
DWORD g_writerThread = 0;
DWORD g_failedThread = 0;
EXCEPTION_POINTERS* g_exception = nullptr;
const char* g_kind = nullptr;  // for failures that are not Windows exceptions

void copyDir(wchar_t (&to)[kDirChars], const std::filesystem::path& from) {
    const std::wstring& s = from.native();
    const std::size_t n = s.size() < kDirChars ? s.size() : 0;  // too long: not used
    std::wmemcpy(to, s.data(), n);
    to[n] = L'\0';
}

bool sameAscii(char a, char b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return lower(a) == lower(b);
}

void replaceAll(std::string& text, const std::string& what, std::string_view with) {
    if (what.empty()) return;
    for (auto it = text.begin();;) {
        it = std::search(it, text.end(), what.begin(), what.end(), sameAscii);
        if (it == text.end()) return;
        const auto at = it - text.begin();
        text.replace(static_cast<std::size_t>(at), what.size(), with);
        it = text.begin() + at + static_cast<std::ptrdiff_t>(with.size());
    }
}

void keepLine(const LogRecord& record) {  // a Logger sink: called under the logger's lock, one at a time
    std::string line = record.toJson();
    if (!g_profile.empty()) {
        std::string forward = g_profile;
        std::replace(forward.begin(), forward.end(), '\\', '/');
        replaceAll(line, jsonEscape(g_profile), "%USERPROFILE%");
        replaceAll(line, forward, "%USERPROFILE%");
    }
    const std::size_t i = g_lineCount.load();
    char* slot = g_lines[i % kCrashLogLines];
    const std::size_t n = std::min(line.size(), kLineBytes - 1);
    std::memcpy(slot, line.data(), n);
    slot[n] = '\0';
    g_lineCount.store(i + 1);
}

const char* describeCode(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return "access violation";
        case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division by zero";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
        case EXCEPTION_IN_PAGE_ERROR: return "a file or memory page could not be read";
        case 0xE06D7363: return "C++ error that nothing handled";
        default: return "Windows exception";
    }
}

bool writeBytes(HANDLE file, const char* data, std::size_t size) {
    DWORD done = 0;
    return WriteFile(file, data, static_cast<DWORD>(size), &done, nullptr) && done == size;
}

bool writeText(HANDLE file, const SYSTEMTIME& t) {
    const EXCEPTION_RECORD* record = g_exception->ExceptionRecord;
    // The module and the offset in it identify the place; no full path.
    char module[MAX_PATH] = "?";
    unsigned long long offset = 0;
    HMODULE handle = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(record->ExceptionAddress), &handle)) {
        char path[MAX_PATH]{};
        if (GetModuleFileNameA(handle, path, MAX_PATH)) {
            const char* slash = std::strrchr(path, '\\');
            std::snprintf(module, sizeof(module), "%s", slash ? slash + 1 : path);
        }
        offset = reinterpret_cast<unsigned long long>(record->ExceptionAddress) - reinterpret_cast<unsigned long long>(handle);
    }
    static char head[1024];
    const int n = std::snprintf(head, sizeof(head),
                                "EDA Workbench crash report\r\nversion: %s\r\ntime (UTC): %04u-%02u-%02u %02u:%02u:%02u\r\n"
                                "error: %s (0x%08lX)\r\nat: %s+0x%llX\r\nthread: %lu\r\n\r\nLast log lines (at most %zu):\r\n",
                                g_version, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                                g_kind ? g_kind : describeCode(record->ExceptionCode), record->ExceptionCode, module, offset,
                                g_failedThread, kCrashLogLines);
    if (n <= 0 || !writeBytes(file, head, std::min(static_cast<std::size_t>(n), sizeof(head) - 1))) return false;
    const std::size_t count = g_lineCount.load();
    for (std::size_t i = count > kCrashLogLines ? count - kCrashLogLines : 0; i < count; ++i) {
        const char* line = g_lines[i % kCrashLogLines];
        if (!writeBytes(file, line, strnlen(line, kLineBytes)) || !writeBytes(file, "\r\n", 2)) return false;
    }
    return true;
}

// ---- Taking the values out of a minidump -------------------------------------------------------------------
// The MiniDumpFilterMemory option of Windows leaves text on the stacks, so the dump is filtered here: in saved
// memory and in the processor registers only pointers into a program file or into a stack stay (what reading a
// call stack needs); vector registers are cleared.
struct Dump {
    unsigned char* data;
    std::size_t size;
    const MINIDUMP_MODULE_LIST* modules = nullptr;
    const MINIDUMP_THREAD_LIST* threads = nullptr;

    unsigned char* at(RVA rva, std::size_t bytes) const { return rva <= size && bytes <= size - rva ? data + rva : nullptr; }
    bool inModule(ULONG64 v) const {
        for (ULONG32 i = 0; i < modules->NumberOfModules; ++i)
            if (v - modules->Modules[i].BaseOfImage < modules->Modules[i].SizeOfImage) return true;
        return false;
    }
    bool keep(ULONG64 v) const {
        if (inModule(v)) return true;
        for (ULONG32 i = 0; i < threads->NumberOfThreads; ++i) {
            const MINIDUMP_MEMORY_DESCRIPTOR& stack = threads->Threads[i].Stack;
            if (v - stack.StartOfMemoryRange <= stack.Memory.DataSize) return true;
        }
        return false;
    }
    bool filterMemory(const MINIDUMP_MEMORY_DESCRIPTOR& m) const {
        if (inModule(m.StartOfMemoryRange)) return true;  // program code, as in the file
        unsigned char* bytes = at(m.Memory.Rva, m.Memory.DataSize);
        if (!bytes) return false;
        const std::size_t length = m.Memory.DataSize;
        std::size_t i = std::min<std::size_t>(static_cast<std::size_t>((8 - m.StartOfMemoryRange % 8) % 8), length);
        std::memset(bytes, 0, i);
        for (; i + 8 <= length; i += 8) {
            ULONG64 v;
            std::memcpy(&v, bytes + i, 8);
            if (!keep(v)) std::memset(bytes + i, 0, 8);
        }
        std::memset(bytes + i, 0, length - i);
        return true;
    }
    bool filterRegisters(const MINIDUMP_LOCATION_DESCRIPTOR& where) const {
        unsigned char* bytes = at(where.Rva, where.DataSize);
        if (!bytes || where.DataSize < sizeof(CONTEXT)) return false;
        static CONTEXT c;
        std::memcpy(&c, bytes, sizeof(CONTEXT));
        for (DWORD64* r : {&c.Rax, &c.Rcx, &c.Rdx, &c.Rbx, &c.Rbp, &c.Rsi, &c.Rdi, &c.R8, &c.R9, &c.R10, &c.R11, &c.R12, &c.R13,
                           &c.R14, &c.R15})
            if (!keep(*r)) *r = 0;
        std::memset(c.FltSave.FloatRegisters, 0, sizeof(c.FltSave.FloatRegisters));
        std::memset(c.FltSave.XmmRegisters, 0, sizeof(c.FltSave.XmmRegisters));
        std::memset(c.VectorRegister, 0, sizeof(c.VectorRegister));
        c.ContextFlags &= ~(CONTEXT_XSTATE & ~CONTEXT_AMD64);  // the extended (AVX) registers are cleared below
        std::memcpy(bytes, &c, sizeof(CONTEXT));
        std::memset(bytes + sizeof(CONTEXT), 0, where.DataSize - sizeof(CONTEXT));
        return true;
    }
    bool filter() {
        const auto* header = reinterpret_cast<const MINIDUMP_HEADER*>(at(0, sizeof(MINIDUMP_HEADER)));
        if (!header || header->Signature != MINIDUMP_SIGNATURE) return false;
        const auto* streams = reinterpret_cast<const MINIDUMP_DIRECTORY*>(
            at(header->StreamDirectoryRva, std::size_t(header->NumberOfStreams) * sizeof(MINIDUMP_DIRECTORY)));
        if (!streams) return false;
        const MINIDUMP_MEMORY_LIST* memory = nullptr;
        const MINIDUMP_EXCEPTION_STREAM* exception = nullptr;
        for (ULONG32 i = 0; i < header->NumberOfStreams; ++i) {
            const unsigned char* stream = at(streams[i].Location.Rva, streams[i].Location.DataSize);
            if (!stream) return false;
            if (streams[i].StreamType == ModuleListStream) modules = reinterpret_cast<const MINIDUMP_MODULE_LIST*>(stream);
            if (streams[i].StreamType == ThreadListStream) threads = reinterpret_cast<const MINIDUMP_THREAD_LIST*>(stream);
            if (streams[i].StreamType == MemoryListStream) memory = reinterpret_cast<const MINIDUMP_MEMORY_LIST*>(stream);
            if (streams[i].StreamType == ExceptionStream) exception = reinterpret_cast<const MINIDUMP_EXCEPTION_STREAM*>(stream);
        }
        if (!modules || !threads) return false;
        bool ok = true;
        for (ULONG32 i = 0; i < threads->NumberOfThreads; ++i)
            ok = filterMemory(threads->Threads[i].Stack) && filterRegisters(threads->Threads[i].ThreadContext) && ok;
        for (ULONG32 i = 0; memory && i < memory->NumberOfMemoryRanges; ++i) ok = filterMemory(memory->MemoryRanges[i]) && ok;
        if (exception) ok = filterRegisters(exception->ThreadContext) && ok;
        return ok;
    }
};

bool filterDump(HANDLE file) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) return false;
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    if (!mapping) return false;
    void* view = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0);
    bool ok = false;
    if (view) {
        Dump dump{static_cast<unsigned char*>(view), static_cast<std::size_t>(size.QuadPart)};
        ok = dump.filter() && FlushViewOfFile(view, 0);
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return ok;
}

// Writes both files into `dir`; false (and nothing left behind) when that does not work.
bool writeReport(const wchar_t* dir, const SYSTEMTIME& t, wchar_t* textPath, std::size_t textPathChars) {
    if (!dir[0]) return false;
    CreateDirectoryW(dir, nullptr);  // a project's logs folder may have been deleted
    static wchar_t dumpPath[kDirChars + 64], unfiltered[kDirChars + 64];
    wchar_t name[64];
    std::swprintf(name, 64, L"crash-%04u%02u%02u-%02u%02u%02u-%lu", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                  GetCurrentProcessId());
    std::swprintf(dumpPath, kDirChars + 64, L"%ls\\%ls.dmp", dir, name);
    std::swprintf(textPath, textPathChars, L"%ls\\%ls.txt", dir, name);

    std::swprintf(unfiltered, kDirChars + 64, L"%ls\\%ls.unfiltered", dir, name);
    // Under another name until the values are out.
    const HANDLE dump = CreateFileW(unfiltered, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump == INVALID_HANDLE_VALUE) return false;
    MINIDUMP_EXCEPTION_INFORMATION info{g_failedThread, g_exception, FALSE};
    // Stacks and loaded modules (their names without folders); no heap.
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpFilterModulePaths);
    bool ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump, type, &info, nullptr, nullptr) != FALSE;
    ok = ok && filterDump(dump);
    CloseHandle(dump);
    ok = ok && MoveFileW(unfiltered, dumpPath);
    if (ok) {
        const HANDLE text = CreateFileW(textPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok = text != INVALID_HANDLE_VALUE && writeText(text, t);
        if (text != INVALID_HANDLE_VALUE) CloseHandle(text);
        if (!ok) DeleteFileW(textPath);
    }
    if (!ok) {
        DeleteFileW(unfiltered);
        DeleteFileW(dumpPath);
    }
    return ok;
}

// Its own thread: the failing one may have no stack left.
DWORD WINAPI writer(LPVOID) {
    WaitForSingleObject(g_crashed, INFINITE);
    SYSTEMTIME t{};
    GetSystemTime(&t);
    static wchar_t textPath[kDirChars + 64];
    const bool saved = writeReport(g_projectDir, t, textPath, kDirChars + 64) || writeReport(g_appDir, t, textPath, kDirChars + 64);
    if (g_messageBox.load()) {
        static wchar_t message[kDirChars + 512];
        if (saved)
            std::swprintf(message, kDirChars + 512,
                          L"EDA Workbench has to close because of an internal error.\n\nA crash report was saved:\n%ls\n\n"
                          L"It holds the error, the program state (.dmp file) and the last log lines, not your data tables. "
                          L"Nothing is sent anywhere.",
                          textPath);
        else
            std::swprintf(message, kDirChars + 512,
                          L"EDA Workbench has to close because of an internal error.\n\nNo crash report could be saved.");
        MessageBoxW(nullptr, message, L"EDA Workbench", MB_ICONERROR | MB_TASKMODAL | MB_SETFOREGROUND);
    }
    SetEvent(g_written);
    return 0;
}

void report(EXCEPTION_POINTERS* exception, const char* kind) {
    if (GetCurrentThreadId() == g_writerThread) return;  // writing the report failed: just end
    if (g_crashing.exchange(true)) Sleep(INFINITE);      // another thread is already being reported
    g_exception = exception;
    g_kind = kind;
    g_failedThread = GetCurrentThreadId();
    SetEvent(g_crashed);
    WaitForSingleObject(g_written, g_messageBox.load() ? INFINITE : 60000);
}

LONG WINAPI onException(EXCEPTION_POINTERS* exception) {
    report(exception, nullptr);
    return EXCEPTION_EXECUTE_HANDLER;  // the process ends with the exception code
}

// abort(), std::terminate() and the C runtime's own checks do not raise an exception.
[[noreturn]] void stoppedItself(const char* kind) {
    static CONTEXT context;
    static EXCEPTION_RECORD record;
    static EXCEPTION_POINTERS pointers{&record, &context};
    RtlCaptureContext(&context);
    record.ExceptionCode = kStoppedItself;
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
    report(&pointers, kind);
    TerminateProcess(GetCurrentProcess(), kStoppedItself);
    std::abort();  // not reached
}

void onAbort(int) { stoppedItself("the program stopped itself (abort)"); }
void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    stoppedItself("invalid argument to a runtime function");
}
void onPureCall() { stoppedItself("pure virtual function call"); }

}  // namespace

void installCrashHandler(const std::filesystem::path& appLogDir, std::string_view appVersion) {
    copyDir(g_appDir, appLogDir);
    std::snprintf(g_version, sizeof(g_version), "%.*s", static_cast<int>(appVersion.size()), appVersion.data());
    if (g_crashed) return;

    wchar_t profile[MAX_PATH]{};
    if (const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH); n > 3 && n < MAX_PATH) {
        const auto utf8 = std::filesystem::path(profile).u8string();
        g_profile.assign(utf8.begin(), utf8.end());
    }
    Logger::instance().addSink(keepLine);

    g_crashed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_written = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE thread = CreateThread(nullptr, 0, writer, nullptr, 0, &g_writerThread);
    if (!g_crashed || !g_written || !thread) {
        logWarn("app", "The crash handler could not be installed");
        return;
    }
    CloseHandle(thread);
    ULONG reserve = 64 * 1024;  // room to report a stack overflow of this thread
    SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(onException);
    std::signal(SIGABRT, onAbort);
    _set_invalid_parameter_handler(onInvalidParameter);
    _set_purecall_handler(onPureCall);
}

void setCrashProjectLogDir(const std::filesystem::path& dir) { copyDir(g_projectDir, dir); }

std::filesystem::path crashReportDirectory() { return g_projectDir[0] ? g_projectDir : g_appDir; }

void setCrashMessageBox(bool show) { g_messageBox.store(show); }

#else

void installCrashHandler(const std::filesystem::path&, std::string_view) {}
void setCrashProjectLogDir(const std::filesystem::path&) {}
std::filesystem::path crashReportDirectory() { return {}; }
void setCrashMessageBox(bool) {}

#endif

}  // namespace eda
