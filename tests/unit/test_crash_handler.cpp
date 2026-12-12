// A crash leaves a minidump and the last log lines, and no data values (core/CrashHandler.h).
#include <gtest/gtest.h>

#include <windows.h>
#include <dbghelp.h>

#include <cstring>

#include "core/CrashHandler.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;

namespace {

DWORD run(const std::string& mode, const fs::path& appDir, const fs::path& projectDir = {}) {
    std::wstring cmd = L"\"" + fs::path(EDA_CRASH_ME).wstring() + L"\" " + fs::path(mode).wstring() + L" \"" + appDir.wstring() + L"\"";
    if (!projectDir.empty()) cmd += L" \"" + projectDir.wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    SetEnvironmentVariableW(L"EDA_CRASH_TEST_ENV", L"SECRETENVIRONMENT");
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 0;
    DWORD code = STILL_ACTIVE;
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, STILL_ACTIVE);
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

fs::path only(const fs::path& dir, const char* extension) {
    fs::path found;
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == extension) found = e.path(), ++n;
    EXPECT_EQ(n, 1) << extension << " files in " << dir.string();
    return found;
}

// Which part of a minidump holds the byte at `at`, for a failure message.
std::string where(const std::string& d, std::size_t at) {
    if (at == std::string::npos) return {};
    const auto u32 = [&](std::size_t o) { std::uint32_t v = 0; std::memcpy(&v, d.data() + o, 4); return v; };
    std::string out = "at " + std::to_string(at) + " of " + std::to_string(d.size()) + ", in:";
    for (std::uint32_t i = 0; i < u32(8); ++i) {
        const std::size_t entry = u32(12) + 12 * i;
        const std::uint32_t type = u32(entry), size = u32(entry + 4), rva = u32(entry + 8);
        if (at >= rva && at < std::size_t(rva) + size) out += " stream " + std::to_string(type);
        if (type == ThreadListStream)
            for (std::uint32_t k = 0; k < u32(rva); ++k) {
                MINIDUMP_THREAD th{};
                std::memcpy(&th, d.data() + rva + 4 + sizeof(th) * k, sizeof(th));
                const auto in = [&](const MINIDUMP_LOCATION_DESCRIPTOR& l) { return at >= l.Rva && at < std::size_t(l.Rva) + l.DataSize; };
                if (in(th.Stack.Memory)) out += " stack of thread " + std::to_string(k) + " +" + std::to_string(at - th.Stack.Memory.Rva) + "/" + std::to_string(th.Stack.Memory.DataSize);
                if (in(th.ThreadContext)) out += " registers of thread " + std::to_string(k) + " +" + std::to_string(at - th.ThreadContext.Rva);
            }
        if (type == ExceptionStream) {
            MINIDUMP_EXCEPTION_STREAM e{};
            std::memcpy(&e, d.data() + rva, sizeof(e));
            if (at >= e.ThreadContext.Rva && at < std::size_t(e.ThreadContext.Rva) + e.ThreadContext.DataSize)
                out += " registers at the crash +" + std::to_string(at - e.ThreadContext.Rva);
        }
    }
    return out;
}

// Saved stack words that point into the crashed program: without them nobody could read a call stack.
int returnAddresses(const std::string& d) {
    void* stream = nullptr;
    ULONG size = 0;
    PMINIDUMP_DIRECTORY directory = nullptr;
    void* base = const_cast<char*>(d.data());
    if (!MiniDumpReadDumpStream(base, ModuleListStream, &directory, &stream, &size)) return -1;
    const auto* modules = static_cast<const MINIDUMP_MODULE_LIST*>(stream);
    if (!MiniDumpReadDumpStream(base, ThreadListStream, &directory, &stream, &size)) return -1;
    const auto* threads = static_cast<const MINIDUMP_THREAD_LIST*>(stream);
    const MINIDUMP_MODULE& program = modules->Modules[0];  // the exe comes first
    int found = 0;
    for (ULONG32 i = 0; i < threads->NumberOfThreads; ++i) {
        const MINIDUMP_LOCATION_DESCRIPTOR& stack = threads->Threads[i].Stack.Memory;
        for (std::size_t o = 0; o + 8 <= stack.DataSize; o += 8) {
            std::uint64_t v = 0;
            std::memcpy(&v, d.data() + stack.Rva + o, 8);
            if (v - program.BaseOfImage < program.SizeOfImage) ++found;
        }
    }
    return found;
}

void expectReport(const fs::path& dir, const std::string& error) {
    const fs::path text = only(dir, ".txt"), dump = only(dir, ".dmp");
    if (text.empty() || dump.empty()) return;
    EXPECT_EQ(text.stem(), dump.stem());
    const std::string t = eda::test::readBinary(text), d = eda::test::readBinary(dump);
    EXPECT_NE(t.find("version: 9.9-test"), std::string::npos) << t.substr(0, 400);
    EXPECT_NE(t.find("error: " + error), std::string::npos) << t.substr(0, 400);
    // the last 500 of 601 lines
    EXPECT_NE(t.find("line number 599\""), std::string::npos);
    EXPECT_NE(t.find("line number 101\""), std::string::npos);
    EXPECT_EQ(t.find("line number 100\""), std::string::npos);
    EXPECT_NE(t.find("%USERPROFILE%"), std::string::npos);
    EXPECT_EQ(d.substr(0, 4), "MDMP");
    EXPECT_GT(returnAddresses(d), 0);
    EXPECT_TRUE(std::distance(fs::directory_iterator(dir), fs::directory_iterator()) == 2) << "an unfinished file was left";
    for (const char* marker : {"SECRETVALUE", "SECRETENVIRONMENT"}) {
        EXPECT_EQ(t.find(marker), std::string::npos) << marker << " in the text file";
        EXPECT_EQ(d.find(marker), std::string::npos) << marker << " in the dump, " << where(d, d.find(marker));
    }
}

class CrashHandler : public ::testing::TestWithParam<std::pair<const char*, const char*>> {
protected:
    void SetUp() override {
#ifdef __SANITIZE_ADDRESS__
        GTEST_SKIP() << "AddressSanitizer handles crashes itself";
#endif
    }
};

TEST_P(CrashHandler, LeavesADumpAndTheLastLogLines) {
    eda::test::TempDir dir("crash");
    const auto [mode, error] = GetParam();
    const DWORD code = run(mode, dir / "app");
    EXPECT_NE(code, 0u);
    EXPECT_NE(code, static_cast<DWORD>(STILL_ACTIVE)) << "the process did not end";
    expectReport(dir / "app", error);
}

INSTANTIATE_TEST_SUITE_P(Kinds, CrashHandler,
                         ::testing::Values(std::pair{"av", "access violation"}, std::pair{"abort", "the program stopped itself"},
                                           std::pair{"throw", "C++ error that nothing handled"},
                                           std::pair{"thread", "the program stopped itself"}, std::pair{"stack", "stack overflow"},
                                           std::pair{"invalid", "invalid argument"}),
                         [](const auto& info) { return std::string(info.param.first); });

using CrashFolder = CrashHandler;

TEST_F(CrashFolder, TheProjectsLogsComeFirst) {
    eda::test::TempDir dir("crash-project");
    fs::create_directories(dir / "Study.edaproj");
    run("av", dir / "app", dir / "Study.edaproj" / "logs");  // logs does not exist yet
    expectReport(dir / "Study.edaproj" / "logs", "access violation");
    EXPECT_FALSE(fs::exists(dir / "app"));
}

TEST_F(CrashFolder, TheAppFolderWhenTheProjectCannotBeWritten) {
    eda::test::TempDir dir("crash-fallback");
    eda::test::writeText(dir / "file", "not a folder");
    run("av", dir / "app", dir / "file" / "logs");
    expectReport(dir / "app", "access violation");
}

}  // namespace
