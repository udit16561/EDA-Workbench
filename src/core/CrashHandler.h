#pragma once

// When the app crashes it leaves two files: a small Windows minidump (call stacks and loaded modules) and a
// text file with the error and the last log lines. They go into the open project's logs folder, else (or if
// that cannot be written) into the app's own. Nothing is sent anywhere.
//
// No data values: the dump has no heap, no global memory and no environment; in the stacks and the processor
// registers only pointers into program files and stacks are kept (what a call stack needs), everything else is
// zeroed. The log never holds values (core/Logger.h). The user's profile folder is written as %USERPROFILE%.
//
// Not caught: failures Windows ends the process for at once (/GS stack check, some heap corruption).

#include <cstddef>
#include <filesystem>
#include <string_view>

namespace eda {

inline constexpr std::size_t kCrashLogLines = 500;

// Call once, early in main(). Collects the log lines from now on.
void installCrashHandler(const std::filesystem::path& appLogDir, std::string_view appVersion);

// The open project's logs folder; empty when no project is open.
void setCrashProjectLogDir(const std::filesystem::path& dir);

// Where the next report goes first.
std::filesystem::path crashReportDirectory();

// Tell the user in a message box where the report is. Only with a real window: nobody can close it otherwise.
void setCrashMessageBox(bool show);

}  // namespace eda
