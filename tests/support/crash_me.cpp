// Crashes on purpose, for tests/unit/test_crash_handler.cpp.
//   eda_crash_me <av|abort|throw|thread|stack|invalid> <app log folder> [project log folder]
// Writes 600 log lines first and keeps a "data value" on the stack and on the heap.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

#include <windows.h>

#include "core/CrashHandler.h"
#include "core/Logger.h"

namespace {

volatile int* volatile g_nowhere = nullptr;
volatile bool g_deeper = true;

int recurse(int depth) {
    volatile char frame[4096];
    frame[0] = static_cast<char>(depth);
    if (g_deeper) return recurse(depth + 1) + frame[0];
    return frame[0];
}

void fail(const std::string& mode) {
    if (mode == "av") *g_nowhere = 1;
    if (mode == "abort") std::abort();
    if (mode == "throw") throw std::runtime_error("SECRETVALUE in an error message");
    if (mode == "thread") std::thread([] { throw std::runtime_error("on another thread"); }).join();
    if (mode == "stack") std::printf("%d\n", recurse(0));
    if (mode == "invalid") std::printf(nullptr);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    eda::installCrashHandler(argv[2], "9.9-test");
    if (argc > 3) eda::setCrashProjectLogDir(argv[3]);
    char profile[MAX_PATH]{};
    GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    for (int i = 0; i < 600; ++i) eda::logInfo("test", "line number " + std::to_string(i));
    eda::logInfo("test", "a file", {eda::field("path", std::string(profile) + "\\data.csv")});

    // The marker is put together at run time, so it is not in the program file.
    volatile char onStack[64];
    const std::string secret = std::string("SECRET") + "VALUE";
    for (std::size_t i = 0; i <= secret.size(); ++i) onStack[i] = secret.c_str()[i];
    std::string* onHeap = new std::string(secret + " and more text, long enough to be on the heap");
    fail(argv[1]);
    std::printf("%c%s\n", onStack[0], onHeap->c_str());
    return 0;  // not reached
}
