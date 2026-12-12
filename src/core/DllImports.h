#pragma once

// Finds missing DLLs before Windows does: reads the import tables of .exe, .dll and .pyd files and looks
// for every DLL, and for every function imported from it. No file that is checked is loaded or run; only
// Windows' own DLLs are loaded, from System32, to look up their functions.

#include <filesystem>
#include <string>
#include <vector>

namespace eda {

struct MissingImport {
    std::string file;      // the file that needs it (relative to the scanned folder)
    std::string dll;       // the DLL that is missing, or that lacks `function`
    std::string function;  // empty: the whole DLL is missing
    bool optional = false; // delay-loaded: needed only if that code is used
    std::string text() const;
};

struct ImportScan {
    int files = 0;
    int imports = 0;  // imported DLLs that were looked up
    std::vector<MissingImport> missing;
    std::vector<std::string> unreadable;
    bool ok() const;  // nothing unreadable, nothing missing except optional DLLs
};

// Checks every 64-bit program file in `root` and its subfolders, except the subfolders in `skip`.
// A DLL is looked for next to the file, in `extraDirs` and in Windows' System32, in that order.
ImportScan scanImports(const std::filesystem::path& root, const std::vector<std::filesystem::path>& extraDirs,
                       const std::vector<std::filesystem::path>& skip = {});

// Every folder under `root` that contains a .dll (Python packages add their own folders when they load).
std::vector<std::filesystem::path> foldersWithDlls(const std::filesystem::path& root);

}  // namespace eda
