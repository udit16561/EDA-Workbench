// DLLs are never loaded from the current folder (core/DllSearch.h).
#include <gtest/gtest.h>

#include <windows.h>

#include "core/DllSearch.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;

TEST(DllSearch, CurrentFolderAndPathAreNotSearched) {
    eda::test::TempDir dir("dll-search");
    wchar_t sys[MAX_PATH]{};
    ASSERT_GT(GetSystemDirectoryW(sys, MAX_PATH), 0u);
    for (const char* name : {"eda_planted_a.dll", "eda_planted_b.dll"}) fs::copy_file(fs::path(sys) / "version.dll", dir / name);
    const fs::path before = fs::current_path();
    fs::current_path(dir.path());
    HMODULE planted = LoadLibraryW(L"eda_planted_a.dll");
    EXPECT_NE(planted, nullptr) << "by default Windows does search the current folder";
    if (planted) FreeLibrary(planted);

    EXPECT_TRUE(eda::restrictDllSearch());
    planted = LoadLibraryW(L"eda_planted_b.dll");
    EXPECT_EQ(planted, nullptr) << "loaded from the current folder";
    if (planted) FreeLibrary(planted);

    wchar_t old[32767]{};
    GetEnvironmentVariableW(L"PATH", old, 32767);
    SetEnvironmentVariableW(L"PATH", (dir.path().wstring() + L";" + old).c_str());
    fs::current_path(before);
    planted = LoadLibraryW(L"eda_planted_b.dll");
    EXPECT_EQ(planted, nullptr) << "loaded from PATH";
    if (planted) FreeLibrary(planted);
    SetEnvironmentVariableW(L"PATH", old);

    // Windows' own DLLs and full paths still work.
    HMODULE system = LoadLibraryW(L"version.dll");
    EXPECT_NE(system, nullptr);
    if (system) FreeLibrary(system);
    HMODULE full = LoadLibraryW((dir / "eda_planted_a.dll").c_str());
    EXPECT_NE(full, nullptr);
    if (full) FreeLibrary(full);
}
