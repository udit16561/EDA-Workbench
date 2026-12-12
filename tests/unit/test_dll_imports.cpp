// Import checker of the system check (core/DllImports.h).
#include <gtest/gtest.h>

#include <windows.h>

#include "core/DllImports.h"
#include "support/TestUtil.h"

using namespace eda;
namespace fs = std::filesystem;

namespace {

fs::path thisExe() {
    wchar_t buf[32768]{};
    GetModuleFileNameW(nullptr, buf, 32768);
    return buf;
}

// A copy of `from` in which every `find` is replaced by the same number of bytes of `with`.
void copyPatched(const fs::path& from, const fs::path& to, const std::string& find, const std::string& with) {
    ASSERT_EQ(find.size(), with.size());
    std::string bytes = test::readBinary(from);
    std::size_t n = 0;
    for (auto at = bytes.find(find); at != std::string::npos; at = bytes.find(find, at + 1), ++n) bytes.replace(at, find.size(), with);
    ASSERT_GT(n, 0u) << find;
    test::writeText(to, bytes);
}

}  // namespace

TEST(DllImports, ThisProgramHasEverything) {
    test::TempDir dir("imports-ok");
    fs::copy_file(thisExe(), dir / "app.exe");
    const auto s = scanImports(dir.path(), {thisExe().parent_path()});
    EXPECT_EQ(s.files, 1);
    EXPECT_GT(s.imports, 3);
    EXPECT_TRUE(s.ok()) << (s.missing.empty() ? std::string("unreadable") : s.missing.front().text());
}

TEST(DllImports, MissingDllIsNamed) {
    test::TempDir dir("imports-dll");
    copyPatched(thisExe(), dir / "app.exe", "KERNEL32.dll", "KERNELXX.dll");
    const auto s = scanImports(dir.path(), {thisExe().parent_path()});
    EXPECT_FALSE(s.ok());
    ASSERT_FALSE(s.missing.empty());
    EXPECT_EQ(s.missing.front().text(), "app.exe needs KERNELXX.dll, which was not found");
}

// For example a Visual C++ runtime that is older than the one the app was built with.
TEST(DllImports, MissingFunctionIsNamed) {
    test::TempDir dir("imports-function");
    copyPatched(thisExe(), dir / "app.exe", "GetCurrentProcessId", "GetCurrentProcessXX");
    const auto s = scanImports(dir.path(), {thisExe().parent_path()});
    EXPECT_FALSE(s.ok());
    ASSERT_EQ(s.missing.size(), 1u);
    EXPECT_EQ(s.missing.front().function, "GetCurrentProcessXX");
}

TEST(DllImports, DamagedAndEmptyFilesAreReportedAndSkippedFoldersAreNot) {
    test::TempDir dir("imports-damaged");
    const std::string good = test::readBinary(thisExe());
    test::writeText(dir / "empty.dll", "");
    test::writeText(dir / "text.dll", "not a program");
    fs::create_directories(dir / "skip");
    test::writeText(dir / "skip" / "other.dll", "not a program");
    const auto s = scanImports(dir.path(), {}, {dir / "skip"});
    EXPECT_EQ(s.unreadable, (std::vector<std::string>{"empty.dll", "text.dll"}));
    EXPECT_FALSE(s.ok());

    // cut off anywhere, it must end without reading outside the file
    for (std::size_t n : {std::size_t(2), std::size_t(64), std::size_t(300), std::size_t(700), good.size() / 4, good.size() / 2, good.size() - 1}) {
        test::TempDir cut("imports-cut");
        test::writeText(cut / "cut.dll", good.substr(0, n));
        (void)scanImports(cut.path(), {thisExe().parent_path()});
    }
}

TEST(DllImports, EmptyFolderIsNotOk) {
    test::TempDir dir("imports-none");
    EXPECT_FALSE(scanImports(dir.path(), {}).ok());
    EXPECT_FALSE(scanImports(dir / "missing", {}).ok());
}
