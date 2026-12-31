#include "workers/WorkerProcess.h"

#include <fstream>
#include <map>
#include <mutex>
#include <utility>

#include "core/Logger.h"
#include "core/SignedManifest.h"
#include "core/Stopwatch.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace eda::workers {

const char* toString(ProcessEnd e) noexcept {
    switch (e) {
        case ProcessEnd::Exited: return "exited";
        case ProcessEnd::TimedOut: return "timed_out";
        case ProcessEnd::Cancelled: return "cancelled";
    }
    return "unknown";
}

std::wstring quoteArgument(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (auto it = arg.begin();; ++it) {
        std::size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');  // escape trailing backslashes before the closing quote
            break;
        }
        if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}

std::wstring buildCommandLine(const std::filesystem::path& exe, const std::vector<std::wstring>& args) {
    std::wstring cmd = quoteArgument(exe.wstring());
    for (const auto& a : args) cmd += L" " + quoteArgument(a);
    return cmd;
}

#ifdef _WIN32
namespace {

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x) {}
    ~Handle() {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

std::string lastError(const char* what) {
    return std::string(what) + " failed (Win32 error " + std::to_string(GetLastError()) + ")";
}

HANDLE openForChild(const std::filesystem::path& p) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};  // inheritable
    if (p.empty()) return CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    std::error_code ec;
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    return CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

// Current environment + overrides, as a sorted, double-NUL-terminated UTF-16 block.
std::wstring environmentBlock(const std::vector<std::pair<std::wstring, std::wstring>>& overrides) {
    std::map<std::wstring, std::wstring, bool (*)(const std::wstring&, const std::wstring&)> vars(
        [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    if (wchar_t* env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) {
            std::wstring kv(p);
            const auto eq = kv.find(L'=', 1);  // entries like "=C:=C:\..." start with '='
            if (eq != std::wstring::npos) vars[kv.substr(0, eq)] = kv.substr(eq + 1);
        }
        FreeEnvironmentStringsW(env);
    }
    for (const auto& [k, v] : overrides) vars[k] = v;
    std::wstring block;
    for (const auto& [k, v] : vars) block += k + L"=" + v + L'\0';
    block += L'\0';
    return block;
}

// Starts `spec` suspended, assigns it to a new Job Object (KILL_ON_JOB_CLOSE, optional memory cap),
// then resumes it. Only the three standard handles are inherited. On success `job` and `proc` own
// the handles.
Status launchInJob(const ProcessSpec& spec, DWORD extraFlags, Handle& job, Handle& proc) {
    job.h = CreateJobObjectW(nullptr, nullptr);
    if (!job.h) return Status(ErrorCode::Internal, lastError("CreateJobObject"));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    if (spec.memoryLimitBytes) {
        limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY;
        limits.JobMemoryLimit = static_cast<SIZE_T>(spec.memoryLimitBytes);
    }
    if (!SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return Status(ErrorCode::Internal, lastError("SetInformationJobObject"));

    Handle out(openForChild(spec.stdoutPath));
    Handle err(openForChild(spec.stderrPath));
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle in(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, nullptr));
    if (out.h == INVALID_HANDLE_VALUE || err.h == INVALID_HANDLE_VALUE || in.h == INVALID_HANDLE_VALUE)
        return Status(ErrorCode::IoError, lastError("opening worker stdout/stderr log files"));

    // Inherit ONLY the three standard handles.
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<char> attrBuf(attrSize);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize))
        return Status(ErrorCode::Internal, lastError("InitializeProcThreadAttributeList"));
    HANDLE inherit[3] = {in.h, out.h, err.h};
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in.h;
    si.StartupInfo.hStdOutput = out.h;
    si.StartupInfo.hStdError = err.h;
    si.lpAttributeList = attrs;

    std::wstring cmd = buildCommandLine(spec.executable, spec.args);
    std::wstring env = environmentBlock(spec.environment);
    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(spec.executable.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                        CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW |
                                            EXTENDED_STARTUPINFO_PRESENT | extraFlags,
                                        env.data(), spec.workingDirectory.empty() ? nullptr : spec.workingDirectory.c_str(),
                                        &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    if (!created) return Status(ErrorCode::NotFound, lastError("CreateProcess") + " for " + spec.executable.string());
    proc.h = pi.hProcess;
    Handle thread(pi.hThread);
    if (!AssignProcessToJobObject(job.h, proc.h)) {
        TerminateProcess(proc.h, 1);
        return Status(ErrorCode::Internal, lastError("AssignProcessToJobObject"));
    }
    ResumeThread(thread.h);  // only now can the child run (and spawn children, which join the job)
    return {};
}

}  // namespace

// v1.5 Z8b: a program of the AI pack next to this app runs only when the pack's file list (MANIFEST.eda) matches,
// and, in a build with the release key, only when that list carries the owner's signature. Checked once per
// session (about 3 s for the whole pack); development workers outside <app>/aipack are not checked.
Status checkAiPackFor(const std::filesystem::path& executable) {
    wchar_t self[32768]{};
    if (!GetModuleFileNameW(nullptr, self, 32768)) return Status::ok();
    std::error_code ec;
    const auto pack = std::filesystem::weakly_canonical(std::filesystem::path(self).parent_path() / "aipack", ec);
    const auto exe = std::filesystem::weakly_canonical(executable, ec);
    const auto rel = exe.lexically_relative(pack);
    if (ec || rel.empty() || rel.native().rfind(L"..", 0) == 0) return Status::ok();
    static std::mutex mutex;
    static std::map<std::filesystem::path, Status> checked;
    std::lock_guard lock(mutex);
    if (const auto it = checked.find(pack); it != checked.end()) return it->second;
    const auto r = manifest::checkFolder(pack, manifest::builtInPublicKey());
    Status st;
    if (!r.ok()) {
        st = Status(ErrorCode::InvalidArgument, "The AI pack was changed after its release or is not an official one (" + r.failures.front() +
                                                    (r.failures.size() > 1 ? ", and " + std::to_string(r.failures.size() - 1) + " more" : "") +
                                                    "). Install it again from the release.");
        logWarn("workers", "AI pack refused", {field("failures", static_cast<std::int64_t>(r.failures.size()))});
    } else {
        logInfo("workers", "AI pack checked", {field("signed", r.signatureChecked ? "true" : "false"), field("listed", r.hasManifest ? "true" : "false")});
    }
    checked[pack] = st;
    return st;
}

Result<ProcessOutcome> runProcess(const ProcessSpec& spec) {
    if (Status st = checkAiPackFor(spec.executable); !st.isOk()) return st;
    if (spec.token && spec.token->isCancelled()) {
        ProcessOutcome o;
        o.end = ProcessEnd::Cancelled;
        return o;
    }
    Handle job, proc;
    Stopwatch sw;
    if (auto st = launchInJob(spec, 0, job, proc); !st.isOk()) return st;

    ProcessOutcome o;
    const auto deadline = std::chrono::steady_clock::now() + spec.timeout;
    for (;;) {
        if (WaitForSingleObject(proc.h, 50) == WAIT_OBJECT_0) break;
        if (spec.token && spec.token->isCancelled()) {
            o.end = ProcessEnd::Cancelled;
            Stopwatch cancelSw;
            bool exited = false;
            if (!spec.cancelRequestFile.empty()) {  // step 1: graceful request
                std::ofstream(spec.cancelRequestFile) << "cancel";
                exited = WaitForSingleObject(proc.h, static_cast<DWORD>(spec.gracePeriod.count())) == WAIT_OBJECT_0;
            }
            if (!exited) {  // step 2: forced termination of the whole job
                TerminateJobObject(job.h, 130);
                WaitForSingleObject(proc.h, 5000);
                o.cancelForced = true;
            } else {
                o.cancelGraceful = true;
            }
            o.cancelLatencyMs = cancelSw.elapsedMs();
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            o.end = ProcessEnd::TimedOut;
            TerminateJobObject(job.h, 124);
            WaitForSingleObject(proc.h, 5000);
            break;
        }
    }
    DWORD code = 0;
    GetExitCodeProcess(proc.h, &code);
    o.exitCode = code;
    o.elapsedMs = sw.elapsedMs();
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION after{};
    if (QueryInformationJobObject(job.h, JobObjectExtendedLimitInformation, &after, sizeof(after), nullptr)) {
        o.peakJobMemoryBytes = after.PeakJobMemoryUsed;
        o.peakProcessMemoryBytes = after.PeakProcessMemoryUsed;
    }
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION acct{};
    if (QueryInformationJobObject(job.h, JobObjectBasicAccountingInformation, &acct, sizeof(acct), nullptr))
        o.processesInJob = acct.TotalProcesses;
    // Any process the worker left running dies with the job here (KILL_ON_JOB_CLOSE).
    TerminateJobObject(job.h, 0);
    logInfo("worker", "Worker process finished",
            {field("end", toString(o.end)), field("exit_code", static_cast<std::int64_t>(o.exitCode)),
             field("ms", o.elapsedMs), field("peak_job_memory", o.peakJobMemoryBytes),
             field("peak_process_memory", o.peakProcessMemoryBytes), field("cancel_forced", o.cancelForced ? "true" : "false"),
             field("cancel_latency_ms", o.cancelLatencyMs),
             field("processes", static_cast<std::int64_t>(o.processesInJob))});
    return o;
}

BackgroundProcess::~BackgroundProcess() { stop(); }

Status BackgroundProcess::start(const ProcessSpec& spec) {
    stop();
    Handle job, proc;
    if (auto st = launchInJob(spec, BELOW_NORMAL_PRIORITY_CLASS, job, proc); !st.isOk()) return st;
    job_ = std::exchange(job.h, nullptr);
    proc_ = std::exchange(proc.h, nullptr);
    pid_ = GetProcessId(static_cast<HANDLE>(proc_));
    logInfo("worker", "Background process started",
            {field("exe", spec.executable.filename().string()), field("pid", static_cast<std::int64_t>(pid_))});
    return {};
}

bool BackgroundProcess::running() const {
    return proc_ && WaitForSingleObject(static_cast<HANDLE>(proc_), 0) == WAIT_TIMEOUT;
}

std::uint64_t BackgroundProcess::peakJobMemoryBytes() const {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    if (job_ && QueryInformationJobObject(static_cast<HANDLE>(job_), JobObjectExtendedLimitInformation, &info, sizeof(info), nullptr))
        return info.PeakJobMemoryUsed;
    return 0;
}

void BackgroundProcess::stop() {
    if (job_) {
        TerminateJobObject(static_cast<HANDLE>(job_), 0);
        if (proc_) WaitForSingleObject(static_cast<HANDLE>(proc_), 5000);
    }
    if (proc_) CloseHandle(static_cast<HANDLE>(proc_));
    if (job_) CloseHandle(static_cast<HANDLE>(job_));
    if (pid_) logInfo("worker", "Background process stopped", {field("pid", static_cast<std::int64_t>(pid_))});
    proc_ = job_ = nullptr;
    pid_ = 0;
}
#else
Result<ProcessOutcome> runProcess(const ProcessSpec&) {
    return Status(ErrorCode::Internal, "worker process runner is implemented for Windows only in Phase 0");
}
BackgroundProcess::~BackgroundProcess() = default;
Status BackgroundProcess::start(const ProcessSpec&) { return Status(ErrorCode::Internal, "Windows only"); }
bool BackgroundProcess::running() const { return false; }
std::uint64_t BackgroundProcess::peakJobMemoryBytes() const { return 0; }
void BackgroundProcess::stop() {}
#endif

}  // namespace eda::workers
