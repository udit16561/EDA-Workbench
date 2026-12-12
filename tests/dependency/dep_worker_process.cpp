// Native <-> Python worker process boundary (Windows CreateProcess), as the
// desktop app will use it:
//   1. a valid job on the Arrow IPC file written by dep_arrow_duckdb -> exit 0 + JSON metrics
//   2. a malformed manifest -> structured error JSON + exit code 2
//   3. a worker that dies abruptly without a result -> detected, native side keeps running
//   4. a hung worker -> killed after a timeout, native side keeps running
// Requires EDA_WORKER_PYTHON (venv python.exe) and EDA_WORKER_SRC; otherwise exits 77 (= NOT RUN).
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "DepCheck.h"

namespace fs = std::filesystem;
using depcheck::check;

namespace {

struct Outcome {
    bool started = false, timedOut = false;
    DWORD exitCode = 0;
    double ms = 0;
};

Outcome runProcess(const std::wstring& cmdline, DWORD timeoutMs) {
    Outcome o;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdline;
    const auto t0 = std::chrono::steady_clock::now();
    o.started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!o.started) return o;
    if (WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_TIMEOUT) {
        o.timedOut = true;
        TerminateProcess(pi.hProcess, 124);  // only the child we created
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &o.exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    o.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return o;
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::wstring w(const std::string& s) { return fs::path(s).wstring(); }

}  // namespace

int main() {
    const char* py = std::getenv("EDA_WORKER_PYTHON");
    const char* src = std::getenv("EDA_WORKER_SRC");
    if (!py || !*py || !src || !*src || !fs::exists(py)) {
        std::printf("NOT RUN: EDA_WORKER_PYTHON / EDA_WORKER_SRC not set (run scripts/verify_dependencies.ps1)\n");
        return 77;
    }
    SetEnvironmentVariableW(L"PYTHONPATH", w(src).c_str());  // inherited by the child processes
    const fs::path out = fs::absolute(depcheck::artifactDir());
    const fs::path data = out / "depcheck_native.arrow";
    check(fs::exists(data), "input Arrow IPC file from dep_arrow_duckdb exists");
    const std::wstring worker = L"\"" + w(py) + L"\" -m eda_worker --job ";

    // 1. valid job: regression of v on k (v = 0.25 k exactly), chronological by ts.
    const fs::path good = out / "worker_good.json";
    std::string dataPath = data.generic_string();
    std::ofstream(good) << "{\"job_id\": \"native-1\", \"data_path\": \"" << dataPath
                        << "\", \"task\": \"regression\", \"target\": \"v\", \"features\": [\"k\"], "
                           "\"time_column\": \"ts\", \"model\": \"ridge\"}";
    Outcome a = runProcess(worker + L"\"" + good.wstring() + L"\"", 120000);
    const std::string ra = slurp(out / "worker_good.json.result.json");
    std::printf("  valid job: exit %lu in %.0f ms\n", a.exitCode, a.ms);
    check(a.started && !a.timedOut && a.exitCode == 0, "valid job exits 0");
    check(ra.find("\"status\": \"ok\"") != std::string::npos && ra.find("\"r2\"") != std::string::npos &&
              ra.find("\"job_id\": \"native-1\"") != std::string::npos,
          "valid job returns structured JSON with metrics");

    // 2. malformed manifest -> structured error, exit code 2.
    const fs::path bad = out / "worker_bad.json";
    std::ofstream(bad) << "{ this is not json";
    Outcome b = runProcess(worker + L"\"" + bad.wstring() + L"\"", 120000);
    const std::string rb = slurp(out / "worker_bad.json.result.json");
    check(b.exitCode == 2 && rb.find("\"invalid_json\"") != std::string::npos, "malformed manifest -> exit 2 + invalid_json error");

    // 3. abrupt death without a result file.
    Outcome c = runProcess(L"\"" + w(py) + L"\" -c \"import os; os._exit(3)\"", 60000);
    check(c.started && c.exitCode == 3, "abrupt worker exit is observed (exit 3, no result) and the native process continues");

    // 4. hung worker is terminated by the caller's timeout.
    Outcome d = runProcess(L"\"" + w(py) + L"\" -c \"import time; time.sleep(600)\"", 2000);
    check(d.timedOut && d.exitCode == 124, "hung worker terminated after 2 s timeout");

    return depcheck::finish("dep_worker_process");
}
