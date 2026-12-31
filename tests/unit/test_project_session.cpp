// Phase 1: autosave through ProjectSession and the recent-projects list.
#include <gtest/gtest.h>

#include <windows.h>

#include <chrono>
#include <thread>

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

#include "project/ProjectLock.h"
#include "project/ProjectSession.h"
#include "support/DiskFull.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;

namespace {
// MSVC sets FILE_ATTRIBUTE_READONLY only when every write bit is cleared.
constexpr fs::perms kAllWrite = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
const QJsonObject kCsv{{"delimiter", ","}, {"header", true}};
const QJsonObject kFlag{{"time_column", "ts"}, {"start", "2020-03-01T00:00:00Z"}, {"end", "2020-03-02T00:00:00Z"},
                        {"label", "icing"}, {"flag_column", "flag_icing"}};
}  // namespace

TEST(ProjectSession, EveryChangeIsOnDiskAtOnce) {
    test::TempDir tmp("session");
    const fs::path dir = tmp / "p.edaproj";
    {
        auto s = ProjectSession::create(dir, "Wind 2020", "0.1.0");
        ASSERT_TRUE(s.isOk()) << s.status().toString();
        auto step = (*s)->appendStep("import.csv", kCsv, {"src_a"}, "tester");
        ASSERT_TRUE(step.isOk()) << step.status().toString();
        ASSERT_TRUE((*s)->setSetting("timezone", "Europe/London").isOk());
        ASSERT_TRUE((*s)->rename("Wind 2020-2021").isOk());
        // no explicit save, no close: the session object is simply dropped (as in a crash)
    }
    auto again = ProjectSession::open(dir, "0.1.1");
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    const auto& s = **again;
    EXPECT_EQ(s.info().name, "Wind 2020-2021");
    EXPECT_EQ(s.info().settings.at("timezone"), "Europe/London");
    ASSERT_EQ(s.recipe().steps.size(), 1u);
    EXPECT_EQ(s.recipe().steps[0].op, "import.csv");
    EXPECT_EQ(s.recipe().steps[0].author, "tester");
}

TEST(ProjectSession, StatisticsResultsAreKeptInTheProject) {
    test::TempDir tmp("session-stats");
    const fs::path dir = tmp / "p.edaproj";
    {
        auto s = ProjectSession::create(dir, "Stats", "0.1.0");
        ASSERT_TRUE(s.isOk()) << s.status().toString();
        EXPECT_TRUE((*s)->statisticsResults().isEmpty()) << "no file before the first test";
        QJsonArray results{QJsonObject{{"test", "welch_t"}, {"p", 0.03}}, QJsonObject{{"test", "pearson"}, {"p", QJsonValue()}}};
        ASSERT_TRUE((*s)->saveStatisticsResults(results).isOk());
    }
    auto again = ProjectSession::open(dir, "0.1.1");
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    const QJsonArray r = (*again)->statisticsResults();
    ASSERT_EQ(r.size(), 2);
    EXPECT_EQ(r[0].toObject().value("test").toString(), "welch_t");
    EXPECT_DOUBLE_EQ(r[0].toObject().value("p").toDouble(), 0.03);
    EXPECT_TRUE(r[1].toObject().value("p").isNull());
    EXPECT_TRUE(fs::exists(dir / kStatisticsFile));
}

// v1.1 C2: saved dataset comparisons, in their own file, read back after reopening; a damaged
// file reads as no comparisons.
TEST(ProjectSession, ComparisonsAreKeptInTheProject) {
    test::TempDir tmp("session-compare");
    const fs::path dir = tmp / "p.edaproj";
    {
        auto s = ProjectSession::create(dir, "Compare", "1.1.0");
        ASSERT_TRUE(s.isOk()) << s.status().toString();
        EXPECT_TRUE((*s)->comparisonResults().isEmpty());
        EXPECT_FALSE(fs::exists(dir / kComparisonsFile)) << "no file before the first comparison";
        ASSERT_TRUE((*s)->saveComparisonResults(QJsonArray{QJsonObject{{"dataset_a", "a"}, {"dataset_b", "b"}}}).isOk());
    }
    auto again = ProjectSession::open(dir, "1.1.0");
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    const QJsonArray r = (*again)->comparisonResults();
    ASSERT_EQ(r.size(), 1);
    EXPECT_EQ(r[0].toObject().value("dataset_b").toString(), "b");
    EXPECT_TRUE((*again)->statisticsResults().isEmpty()) << "separate from the statistics results";
    test::writeText(dir / kComparisonsFile, "{ not json");
    EXPECT_TRUE((*again)->comparisonResults().isEmpty());
}

TEST(ProjectSession, AFailedWriteLeavesMemoryAndDiskUnchanged) {
    test::TempDir tmp("session-ro");
    const fs::path dir = tmp / "p.edaproj";
    auto s = ProjectSession::create(dir, "p", "0.1.0");
    ASSERT_TRUE(s.isOk());
    ASSERT_TRUE((*s)->appendStep("import.parquet", {}, {"src_a"}, "t").isOk());
    const std::string before = test::readBinary(dir / "recipe.json");

    fs::permissions(dir / "recipe.json", kAllWrite, fs::perm_options::remove);  // read-only file (Windows attribute)
    auto failed = (*s)->appendStep("import.parquet", {}, {"src_b"}, "t");
    fs::permissions(dir / "recipe.json", kAllWrite, fs::perm_options::add);
    ASSERT_FALSE(failed.isOk());
    EXPECT_EQ(failed.status().code(), ErrorCode::IoError) << failed.status().toString();
    EXPECT_EQ((*s)->recipe().steps.size(), 1u);  // rolled back in memory
    EXPECT_EQ(test::readBinary(dir / "recipe.json"), before);

    fs::permissions(dir / "project.json", kAllWrite, fs::perm_options::remove);
    const Status st = (*s)->setSetting("k", "v");
    fs::permissions(dir / "project.json", kAllWrite, fs::perm_options::add);
    EXPECT_FALSE(st.isOk());
    EXPECT_EQ((*s)->info().settings.count("k"), 0u);
}

// ---- folders that other programs or permissions interfere with (docs/TEST_PLAN.md L5, L6)

namespace {

// Opens the file like a sync client that reads it: nobody else can replace it meanwhile.
HANDLE holdFile(const fs::path& p) {
    return CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
}

std::string icacls(const fs::path& dir, const std::string& args) {
    const std::wstring cmd = L"icacls \"" + dir.wstring() + L"\" " + std::wstring(args.begin(), args.end()) + L" >NUL 2>&1";
    return _wsystem(cmd.c_str()) == 0 ? std::string() : "icacls failed";
}

}  // namespace

TEST(ProjectSession, AFileHeldForAMomentIsSavedAnyway) {
    test::TempDir tmp("session-sync");
    const fs::path dir = tmp / "Sync.edaproj";
    auto s = ProjectSession::create(dir, "Sync", "1");
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    HANDLE h = holdFile(dir / "project.json");
    ASSERT_NE(h, INVALID_HANDLE_VALUE);
    std::thread release([h] {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        CloseHandle(h);
    });
    const Status st = (*s)->setSetting("key", "value");
    release.join();
    EXPECT_TRUE(st.isOk()) << st.toString();
    auto again = ProjectSession::open(dir, "1");
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    EXPECT_EQ((*again)->info().settings.at("key"), "value");
}

TEST(ProjectSession, AFileThatStaysInUseKeepsTheOldStateAndSaysSo) {
    test::TempDir tmp("session-held");
    const fs::path dir = tmp / "Held.edaproj";
    auto s = ProjectSession::create(dir, "Held", "1");
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    const std::string before = test::readBinary(dir / "project.json");
    HANDLE h = holdFile(dir / "project.json");
    ASSERT_NE(h, INVALID_HANDLE_VALUE);
    const auto start = std::chrono::steady_clock::now();
    const Status st = (*s)->setSetting("key", "value");
    const auto took = std::chrono::steady_clock::now() - start;
    CloseHandle(h);
    EXPECT_FALSE(st.isOk());
    EXPECT_NE(st.message().find("cannot write"), std::string::npos) << st.message();
    EXPECT_LT(took, std::chrono::seconds(3)) << "the window must not hang";
    EXPECT_FALSE((*s)->info().settings.count("key"));
    EXPECT_EQ(test::readBinary(dir / "project.json"), before);
    int files = 0;
    for (const auto& e : fs::directory_iterator(dir)) files += e.is_regular_file();
    EXPECT_EQ(files, 2) << "project.json and recipe.json only: no temporary file is left";
}

TEST(ProjectSession, AFolderWithoutWritePermissionOpensAndSavingSaysSo) {
    test::TempDir tmp("session-denied");
    const fs::path dir = tmp / "Denied.edaproj";
    ASSERT_TRUE(ProjectSession::create(dir, "Denied", "1").isOk());
    const std::string before = test::readBinary(dir / "project.json");
    // Everyone (S-1-1-0) may read, but not create, change or delete files here.
    ASSERT_EQ(icacls(dir, "/deny *S-1-1-0:(OI)(CI)(WD,AD,WEA,WA,DE,DC)"), "");
    auto s = ProjectSession::open(dir, "1");
    Status st = Status::ok();
    if (s) st = (*s)->setSetting("key", "value");
    EXPECT_EQ(icacls(dir, "/remove:d *S-1-1-0"), "");
    ASSERT_TRUE(s.isOk()) << "it can still be opened and read: " << s.status().toString();
    EXPECT_FALSE(st.isOk());
    EXPECT_NE(st.message().find("project.json"), std::string::npos) << st.message();
    EXPECT_FALSE((*s)->info().settings.count("key"));
    EXPECT_EQ(test::readBinary(dir / "project.json"), before);
}

TEST(ProjectSession, AFullDiskKeepsTheOldState) {
    test::TempDir tmp("session-full");
    const fs::path dir = tmp / "Full.edaproj";
    auto s = ProjectSession::create(dir, "Full", "1");
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    ASSERT_TRUE((*s)->appendStep("import.parquet", {}, {"src_a"}, "t").isOk());
    const std::string info = test::readBinary(dir / "project.json"), recipe = test::readBinary(dir / "recipe.json");
    {
        test::DiskFull full(L"session-full", 0);
        const Status st = (*s)->setSetting("key", std::string(50000, 'x'));
        EXPECT_FALSE(st.isOk());
        EXPECT_GT(test::DiskFull::refused(), 0);
        EXPECT_FALSE((*s)->appendStep("import.parquet", {}, {"src_b"}, "t").isOk());
        EXPECT_FALSE((*s)->saveStatisticsResults(QJsonArray{"x"}).isOk());
    }
    EXPECT_EQ(test::readBinary(dir / "project.json"), info);
    EXPECT_EQ(test::readBinary(dir / "recipe.json"), recipe);
    EXPECT_EQ((*s)->recipe().steps.size(), 1u);
    EXPECT_FALSE(fs::exists(dir / kStatisticsFile));
    EXPECT_TRUE((*s)->setSetting("key", "value").isOk()) << "with space again it works";
}

// The child process of the next test: saves without end until it is killed.
TEST(ProjectSession, DISABLED_SaveWithoutEnd) {
    auto lock = ProjectLock::acquire(fs::path(test::setting("EDA_TEST_SAVE_DIR", "")));
    ASSERT_TRUE(lock.isOk()) << lock.status().toString();
    auto s = ProjectSession::open(fs::path(test::setting("EDA_TEST_SAVE_DIR", "")), "1");
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    for (int i = 0;; ++i) {
        const std::string n = std::to_string(i);
        const Status counter = (*s)->setSetting("counter", n), copy = (*s)->setSetting("copy", n + std::string(20000, 'x'));
        ASSERT_TRUE(counter.isOk()) << i << ": " << counter.toString();
        ASSERT_TRUE(copy.isOk()) << i << ": " << copy.toString();
        if (i % 5 == 0 && (*s)->recipe().steps.size() < 200) {
            // Named after the number of steps saved so far, which never repeats. It was the process id, but Windows
            // gives a later child the id of a killed one, and the recipe refuses a second step with the same content
            // (v1.5 L9: 8 of 96 runs under load).
            const auto step = (*s)->appendStep("import.parquet", {}, {"src_" + std::to_string((*s)->recipe().steps.size())}, "t");
            ASSERT_TRUE(step.isOk()) << i << ": " << step.status().toString();
        }
    }
}

// The time of a file from its directory entry. FindFirstFileW never opens the file; fs::last_write_time does
// (GetFileAttributesExW), and NTFS refuses to replace a file that is open, so a save that ran while the test
// polled the time failed now and then and the child's save loop stopped (final night O1: in a loop that
// replaces a file, 173 of 3000 replacements were refused while another thread read its attributes, 0 while
// it used FindFirstFileW). 0 when the file cannot be found (for example while a save renames it).
static unsigned long long entryTime(const fs::path& file) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(file.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FindClose(h);
    return (static_cast<unsigned long long>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
}

// docs/TEST_PLAN.md T3: the app is killed while it saves; the project must open with a complete state.
TEST(ProjectSession, KilledWhileSavingOpensWithTheLastCompleteState) {
    test::TempDir tmp("session-kill");
    const fs::path dir = tmp / "Kill.edaproj";
    ASSERT_TRUE(ProjectSession::create(dir, "Kill", "1").isOk());
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, 32768);
    SetEnvironmentVariableW(L"EDA_TEST_SAVE_DIR", dir.c_str());
    std::size_t steps = 0;
    int progress = 0;
    for (int round = 0; round < 25; ++round) {
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --gtest_also_run_disabled_tests --gtest_filter=ProjectSession.DISABLED_SaveWithoutEnd";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        // The child's output goes to a file, so a save loop that ends by itself says why (next track N3).
        const fs::path childLog = tmp / ("child-" + std::to_string(round) + ".txt");
        SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
        HANDLE out = CreateFileW(childLog.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        ASSERT_NE(out, INVALID_HANDLE_VALUE);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = out;
        si.hStdError = out;
        const auto childSaid = [&] {
            const std::string text = test::readBinary(childLog);
            return text.size() > 1500 ? text.substr(text.size() - 1500) : text;
        };
        // Wait for the child's first save by the file's time, never by opening it: a reader that holds
        // project.json makes the child's save fail and the child stop (final polish F5: "never saved").
        const auto before = entryTime(dir / "project.json");
        const BOOL started = CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(out);
        ASSERT_TRUE(started);
        bool childEnded = false;
        EXPECT_TRUE(test::waitUntil([&] {
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) childEnded = true;
            const auto t = entryTime(dir / "project.json");
            return childEnded || (t != 0 && t != before);
        }, std::chrono::seconds(20))) << "the child never saved";
        DWORD code = 0;
        if (childEnded && GetExitCodeProcess(pi.hProcess, &code)) ADD_FAILURE() << "round " << round << ": the save loop ended by itself, exit code " << code << "; it said:\n" << childSaid();
        // Even rounds: 300 ms more first, so later states are killed too also when the machine is slow (test
        // week T4: on a busy lane every kill came right after the first save). Not by reading the file more
        // often: a reader that holds it makes the child's save fail, as a virus scanner would.
        // Next track N2 (-Mode quick, parallel tests): 300 ms were not always enough on a busy lane, so even
        // rounds now wait until the file time has changed twice more (the child's first two saves both
        // write counter 0), counting only times that could be read: while a save renames its file the
        // time cannot be read, and that is not a save.
        if (round % 2 == 0 && !childEnded) {
            auto last = entryTime(dir / "project.json");
            int changes = 0;
            EXPECT_TRUE(test::waitUntil([&] {
                if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) childEnded = true;
                const auto t = entryTime(dir / "project.json");
                if (t != 0 && t != last) {
                    last = t;
                    ++changes;
                }
                return childEnded || changes >= 2;
            }, std::chrono::seconds(20))) << "the child stopped saving";
            EXPECT_FALSE(childEnded) << "round " << round << ": the save loop ended by itself; it said:\n" << childSaid();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20 + 7 * round % 43));  // another moment of the save every time
        TerminateProcess(pi.hProcess, 9);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        auto lock = ProjectLock::acquire(dir);  // as the app does; it also takes over the lock of the killed child
        ASSERT_TRUE(lock.isOk()) << "round " << round << ": " << lock.status().toString();
        auto s = ProjectSession::open(dir, "1");
        ASSERT_TRUE(s.isOk()) << "round " << round << ": " << s.status().toString();
        const auto& set = (*s)->info().settings;
        ASSERT_TRUE(set.count("counter")) << round;
        if (!set.count("copy")) {  // killed between the first two saves of all
            EXPECT_EQ(set.at("counter"), "0") << round;
            continue;
        }
        const int counter = std::stoi(set.at("counter")), copy = std::stoi(set.at("copy"));  // "123xxx": the number in front
        EXPECT_TRUE(copy == counter || copy == counter - 1 || (counter == 0 && copy >= 0)) << copy << " " << counter;
        EXPECT_EQ(set.at("copy").size(), std::to_string(copy).size() + 20000) << "cut off";
        EXPECT_GE((*s)->recipe().steps.size(), steps);
        steps = (*s)->recipe().steps.size();
        progress += counter > 0;
        int files = 0;
        for (const auto& e : fs::directory_iterator(dir)) files += e.is_regular_file();
        // project.json, recipe.json, project.lock; about 1 in 20 leftovers does not look random and stays
        EXPECT_LE(files, 3 + 6) << "round " << round << ": temporary files of killed saves are left";
    }
    EXPECT_GT(progress, 3) << "the kills came before anything was saved";
    EXPECT_GT(steps, 1u) << "no steps were saved between the kills";
    SetEnvironmentVariableW(L"EDA_TEST_SAVE_DIR", nullptr);
}

// docs/TEST_PLAN.md T4
TEST(ProjectLock, TheSecondOpenerLearnsWhoHasItAndLocksAreReleased) {
    test::TempDir tmp("project-lock");
    const fs::path dir = tmp / "Lock.edaproj";
    ASSERT_TRUE(ProjectSession::create(dir, "Lock", "1").isOk());
    test::writeText(dir / "recipe.json.AbCdEf", "cut off");
    const std::vector<std::string> own = {"recipe.json.backup", "recipe.json.Backup", "project.json.BACKUP", "recipe.json.oldone", "recipe.json.AbCdE",
                                          "recipe.json.AbCdEfG", "recipe.json.AbCd12", "notes.json.AbCdEf", "my recipe.json.AbCdEf", "recipe.json.AbCdEf.txt"};
    for (const auto& n : own) test::writeText(dir / n, "a file of the user");
    auto first = ProjectLock::acquire(dir);
    ASSERT_TRUE(first.isOk()) << first.status().toString();
    EXPECT_TRUE((*first)->isFor(tmp / "." / "Lock.edaproj"));
    EXPECT_FALSE(fs::exists(dir / "recipe.json.AbCdEf"));
    for (const auto& n : own) EXPECT_TRUE(fs::exists(dir / n)) << n;
    test::writeText(dir / "recipe.json.AbCdEf", "being saved by the first");
    auto second = ProjectLock::acquire(dir);
    ASSERT_FALSE(second.isOk());
    EXPECT_NE(second.status().message().find("Lock.edaproj is already open in another EDA Workbench window (process " +
                                             std::to_string(GetCurrentProcessId()) + ")"), std::string::npos) << second.status().message();
    EXPECT_TRUE(fs::exists(dir / "recipe.json.AbCdEf")) << "only the owner of the lock may remove it";
    first->reset();
    EXPECT_FALSE(fs::exists(dir / "project.lock"));
    EXPECT_TRUE(ProjectLock::acquire(dir).isOk());

    // left behind on another computer (a shared or synced folder): it may still be in use there
    test::writeText(dir / "project.lock", "4711\nEDAWorkbench\nOTHER-PC\n\n\n");
    auto other = ProjectLock::acquire(dir);
    ASSERT_FALSE(other.isOk());
    EXPECT_NE(other.status().message().find("is open on the computer OTHER-PC"), std::string::npos) << other.status().message();
    EXPECT_NE(other.status().message().find("delete the file project.lock"), std::string::npos);
    fs::remove(dir / "project.lock");

    // no file is written into a folder that is not a project
    EXPECT_TRUE(ProjectLock::acquire(tmp.path()).isOk());
    EXPECT_FALSE(fs::exists(tmp / "project.lock"));

    // a project that cannot be written opens without a lock
    ASSERT_EQ(icacls(dir, "/deny *S-1-1-0:(OI)(CI)(WD,AD,WEA,WA,DE,DC)"), "");
    const bool readOnlyOk = ProjectLock::acquire(dir).isOk();
    EXPECT_EQ(icacls(dir, "/remove:d *S-1-1-0"), "");
    EXPECT_TRUE(readOnlyOk);
}

TEST(ProjectSession, DisablingAStepThatOthersUseIsRefused) {
    test::TempDir tmp("session-dis");
    auto s = ProjectSession::create(tmp / "p.edaproj", "p", "0.1.0");
    ASSERT_TRUE(s.isOk());
    auto imp = (*s)->appendStep("import.parquet", {}, {"src_a"}, "t");
    ASSERT_TRUE(imp.isOk());
    auto flag = (*s)->appendStep("flag.time_range", kFlag, {imp->output}, "t");
    ASSERT_TRUE(flag.isOk()) << flag.status().toString();
    EXPECT_FALSE((*s)->setStepEnabled(imp->id, false).isOk());
    EXPECT_TRUE((*s)->recipe().steps[0].enabled);
    ASSERT_TRUE((*s)->setStepEnabled(flag->id, false).isOk());
    ASSERT_TRUE((*s)->setStepEnabled(imp->id, false).isOk());
    EXPECT_EQ((*s)->setStepEnabled("step_99", true).code(), ErrorCode::NotFound);
    auto again = ProjectSession::open(tmp / "p.edaproj", "0.1.0");
    ASSERT_TRUE(again.isOk());
    EXPECT_FALSE((*again)->recipe().steps[0].enabled);
    EXPECT_FALSE((*again)->recipe().steps[1].enabled);
}

TEST(RecentProjects, NewestFirstNoDuplicatesBoundedAndPrunable) {
    test::TempDir tmp("recent");
    RecentProjects r(tmp / "cfg" / "recent_projects.json");
    EXPECT_TRUE(r.list().empty());  // no file yet

    for (int i = 0; i < 12; ++i) {
        const fs::path p = tmp / ("p" + std::to_string(i) + ".edaproj");
        ASSERT_TRUE(createProject(p, "p", "0.1.0").isOk());
        ASSERT_TRUE(r.touch(p).isOk());
    }
    auto l = r.list();
    ASSERT_EQ(int(l.size()), RecentProjects::kMaxRecent);
    EXPECT_EQ(l.front().filename(), "p11.edaproj");
    EXPECT_EQ(l.back().filename(), "p2.edaproj");

    // touching an existing entry moves it to the top, also with other case / trailing slash
    std::string upper = (tmp / "P5.EDAPROJ").string();
#ifdef _WIN32
    ASSERT_TRUE(r.touch(upper + "\\").isOk());
    l = r.list();
    EXPECT_EQ(int(l.size()), RecentProjects::kMaxRecent);
    std::string first = l.front().filename().string();
    std::transform(first.begin(), first.end(), first.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    EXPECT_EQ(first, "p5.edaproj");
#endif

    // a deleted project stays listed until prune()
    fs::remove_all(tmp / "p11.edaproj");
    EXPECT_EQ(int(r.list().size()), RecentProjects::kMaxRecent);
    ASSERT_TRUE(r.prune().isOk());
    l = r.list();
    EXPECT_EQ(int(l.size()), RecentProjects::kMaxRecent - 1);
    for (const auto& p : l) EXPECT_NE(p.filename(), "p11.edaproj");
    ASSERT_TRUE(r.remove(tmp / "p10.edaproj").isOk());
    EXPECT_EQ(int(r.list().size()), RecentProjects::kMaxRecent - 2);
}

// v0.1.1 Start page cards: last opened time per entry, and a summary read from the project files.
TEST(RecentProjects, RecordsWhenEachProjectWasOpenedAndSummarizesIt) {
    test::TempDir tmp("recent_times");
    RecentProjects r(tmp / "cfg" / "recent_projects.json");
    const fs::path a = tmp / "a.edaproj", b = tmp / "b.edaproj";
    auto session = ProjectSession::create(a, "Farm A", "0.1.1");
    ASSERT_TRUE(session.isOk());
    ASSERT_TRUE(createProject(b, "Farm B", "0.1.1").isOk());
    ASSERT_TRUE(r.touch(a).isOk());
    const std::string openedA = r.openedAt(a);
    EXPECT_EQ(openedA.size(), 20u) << openedA;  // 2026-11-26T10:00:00Z
    ASSERT_TRUE(r.touch(b).isOk());
    EXPECT_EQ(r.openedAt(a), openedA);  // kept when another project is opened
    EXPECT_FALSE(r.openedAt(b).empty());
    EXPECT_TRUE(r.openedAt(tmp / "c.edaproj").empty());
    ASSERT_TRUE(r.remove(a).isOk());
    EXPECT_TRUE(r.openedAt(a).empty());

    const SourceRecord src{"src_1", tmp / "x.csv", 10, "2026-11-26T00:00:00Z", "abc"};
    ASSERT_TRUE((*session)->registerSource(src).isOk());
    ASSERT_TRUE((*session)->appendStep("import.csv", kCsv, {"src_1"}, "user").isOk());
    const ProjectSummary sa = summarizeProject(a);
    EXPECT_TRUE(sa.exists);
    EXPECT_EQ(sa.name, "Farm A");
    EXPECT_EQ(sa.datasets, 1);
    EXPECT_FALSE(sa.modified.empty());
    EXPECT_EQ(summarizeProject(b).datasets, 0);
    EXPECT_FALSE(summarizeProject(tmp / "missing.edaproj").exists);
}

TEST(RecentProjects, ACorruptListIsTreatedAsEmptyAndRewritten) {
    test::TempDir tmp("recent-bad");
    const fs::path file = tmp / "recent_projects.json";
    test::writeText(file, "{ broken");
    RecentProjects r(file);
    EXPECT_TRUE(r.list().empty());
    ASSERT_TRUE(createProject(tmp / "a.edaproj", "a", "0.1.0").isOk());
    ASSERT_TRUE(r.touch(tmp / "a.edaproj").isOk());
    ASSERT_EQ(r.list().size(), 1u);
}
