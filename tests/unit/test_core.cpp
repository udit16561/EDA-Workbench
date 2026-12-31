// Unit tests: Status/Result, CancellationToken, Logger, ProcessMetrics.
#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

#include "core/CpuFeatures.h"
#include "core/CancellationToken.h"
#include "core/HostInfo.h"
#include "core/HostSizing.h"
#include "core/WorkPlanner.h"
#include "core/Logger.h"
#include "core/Paths.h"
#include "core/SafeText.h"
#include "core/ProcessMetrics.h"
#include "core/Status.h"
#include "support/TestUtil.h"

using namespace eda;

TEST(Status, OkAndErrorsCarryCodeAndMessage) {
    EXPECT_TRUE(Status::ok().isOk());
    Status s(ErrorCode::IoError, "disk gone");
    EXPECT_FALSE(s.isOk());
    EXPECT_EQ(s.code(), ErrorCode::IoError);
    EXPECT_EQ(s.toString(), "IoError: disk gone");
    EXPECT_EQ(s.withContext("loading x").message(), "loading x: disk gone");
    EXPECT_TRUE(Status::cancelled().isCancelled());
}

TEST(Result, HoldsValueOrStatus) {
    Result<int> v = 7;
    ASSERT_TRUE(v.isOk());
    EXPECT_EQ(*v, 7);
    Result<int> e = Status(ErrorCode::NotFound, "nope");
    ASSERT_FALSE(e.isOk());
    EXPECT_EQ(e.status().code(), ErrorCode::NotFound);

    auto chain = [](bool fail) -> Result<std::string> {
        auto inner = [&]() -> Result<int> { return fail ? Result<int>(Status(ErrorCode::Internal, "x")) : Result<int>(3); };
        EDA_ASSIGN_OR_RETURN(int x, inner());
        return std::to_string(x * 2);
    };
    EXPECT_EQ(*chain(false), "6");
    EXPECT_EQ(chain(true).status().code(), ErrorCode::Internal);
}

TEST(CancellationToken, CallbacksRunOnceAndAfterCancelImmediately) {
    CancellationToken t;
    int calls = 0;
    t.onCancel([&] { ++calls; });
    EXPECT_FALSE(t.isCancelled());
    t.requestCancel();
    t.requestCancel();  // idempotent
    EXPECT_TRUE(t.isCancelled());
    EXPECT_EQ(calls, 1);
    int late = 0;
    EXPECT_EQ(t.onCancel([&] { ++late; }), 0u);  // already cancelled: runs inline
    EXPECT_EQ(late, 1);
}

TEST(CancellationToken, RemovedCallbackNeverRuns) {
    CancellationToken t;
    int calls = 0;
    {
        ScopedCancelCallback guard(&t, [&] { ++calls; });
    }
    t.requestCancel();
    EXPECT_EQ(calls, 0);
}

TEST(CancellationToken, CopiesShareState) {
    CancellationToken a;
    CancellationToken b = a;
    b.requestCancel();
    EXPECT_TRUE(a.isCancelled());
}

// Stress: a callback must never run after its scope ended, even when cancel
// races with scope exit (it would otherwise touch a dead object).
TEST(CancellationToken, NoCallbackAfterScopeExitUnderRace) {
    for (int iter = 0; iter < 300; ++iter) {
        CancellationToken t;
        std::atomic<bool> scopeAlive{true};
        std::atomic<int> violations{0};
        std::thread canceller([&] { t.requestCancel(); });
        {
            ScopedCancelCallback guard(&t, [&] {
                if (!scopeAlive.load()) violations.fetch_add(1);
            });
            std::this_thread::yield();
        }
        scopeAlive = false;
        canceller.join();
        ASSERT_EQ(violations.load(), 0);
    }
}

TEST(Logger, ProducesValidEscapedJsonLines) {
    LogRecord r{"2026-01-01T00:00:00.000Z", LogLevel::Warn, "comp", "line1\n\"quoted\"\\", {field("n", 42), field("s", "a\tb"), field("x", 1.5)}, 7};
    const std::string j = r.toJson();
    EXPECT_NE(j.find(R"("level":"warn")"), std::string::npos);
    const std::string expectedMsg = R"("msg":"line1\n\"quoted\"\\")";
    EXPECT_NE(j.find(expectedMsg), std::string::npos);
    EXPECT_NE(j.find(R"("n":42)"), std::string::npos);
    const std::string expectedTab = R"("s":"a\tb")";
    EXPECT_NE(j.find(expectedTab), std::string::npos);
    EXPECT_NE(j.find(R"("x":1.5)"), std::string::npos);
    EXPECT_EQ(j.find('\n'), std::string::npos);
    EXPECT_EQ(jsonEscape(std::string("\x01", 1)), "\\u0001");
}

TEST(Logger, WritesToFileAndSinks) {
    test::TempDir dir("log");
    auto& lg = Logger::instance();
    ASSERT_TRUE(lg.openFile(dir / "x.jsonl"));
    int seen = 0;
    const int id = lg.addSink([&](const LogRecord& rec) {
        if (rec.component == "unit") ++seen;
    });
    logInfo("unit", "hello", {field("k", "v")});
    logDebug("unit", "suppressed at default level");
    lg.removeSink(id);
    lg.closeFile();
    EXPECT_EQ(seen, 1);
    const std::string content = test::readBinary(dir / "x.jsonl");
    EXPECT_NE(content.find(R"("msg":"hello")"), std::string::npos);
    EXPECT_EQ(content.find("suppressed"), std::string::npos);
}

TEST(ProcessMetrics, ReportsPlausibleMemoryAndSystemInfo) {
    const MemorySnapshot m = currentMemory();
    EXPECT_GT(m.workingSetBytes, 1u << 20);
    EXPECT_GE(m.peakWorkingSetBytes, m.workingSetBytes);
    const SystemInfo si = querySystemInfo();
    EXPECT_GE(si.logicalCores, 1u);
    EXPECT_GE(si.logicalCores, si.physicalCores);
    EXPECT_GT(si.totalRamBytes, 0u);
    EXPECT_FALSE(si.cpuName.empty());
}

TEST(ProcessMetrics, PeakSamplerSeesTransientAllocation) {
    PeakSampler sampler(std::chrono::milliseconds(5));
    const auto before = currentMemory().workingSetBytes;
    {
        std::vector<char> big(256u << 20, 1);  // touch 256 MiB
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        volatile char sink = big[12345];
        (void)sink;
    }
    sampler.stop();
    EXPECT_GT(sampler.peakWorkingSet(), before + (200u << 20));
}

TEST(ProcessMetrics, FormatBytes) {
    EXPECT_EQ(formatBytes(512), "512 B");
    EXPECT_EQ(formatBytes(1536), "1.5 KB");
    EXPECT_EQ(formatBytes(5ull << 30), "5.0 GB");
}

// ---------------------------------------------------------------- host sizing
namespace {
constexpr std::uint64_t GiB = 1024ull * 1024ull * 1024ull;
}

// v1.5 Z1: the spill drive and its cap are pure functions of the probed drives
TEST(HostInfo, SpillDriveIsTheFastestLocalDriveWithRoom) {
    constexpr std::uint64_t G = 1024ull * 1024ull * 1024ull;
    const DriveInfo hdd{"D:/s", DiskKind::Hdd, 900 * G, 2000 * G}, ssd{"C:/s", DiskKind::Ssd, 40 * G, 256 * G},
        net{"//srv/s", DiskKind::Network, 5000 * G, 9000 * G}, usb{"E:/s", DiskKind::Removable, 500 * G, 1000 * G},
        fullSsd{"C:/s", DiskKind::Ssd, 20 * G, 256 * G};
    EXPECT_EQ(chooseSpillDrive({hdd, ssd}, 6 * G)->folder, ssd.folder);                       // SSD first when it has room
    EXPECT_EQ(chooseSpillDrive({fullSsd, hdd}, 6 * G)->folder, hdd.folder);                   // 6 + max(5, 25.6) > 20: the hard disk
    EXPECT_FALSE(chooseSpillDrive({net, usb}, 1 * G).has_value());                            // never a network or removable drive
    EXPECT_FALSE(chooseSpillDrive({fullSsd}, 6 * G).has_value());
    EXPECT_EQ(chooseSpillDrive({DriveInfo{"X:/s", DiskKind::Unknown, 100 * G, 200 * G}, hdd}, 1 * G)->folder, "X:/s");  // unknown before a hard disk
    // the cap: half the free space, keeping max(5 GiB, 10 %) free; at least 1 GiB
    EXPECT_EQ(spillCapBytes(ssd), 40 * G - 256 * G / 10);  // min(20, 40 - 25.6) = 14.4 GiB
    EXPECT_EQ(spillCapBytes(hdd), 450 * G);
    EXPECT_EQ(spillCapBytes(DriveInfo{"C:/s", DiskKind::Ssd, 3 * G, 30 * G}), 1 * G);  // little room: min(1 GiB, half)
    EXPECT_EQ(duckdbBytes(3 * G), "3072MiB");
    // the probe answers for a real folder (the kind depends on the PC)
    const DriveInfo here = probeDrive(std::filesystem::current_path());
    EXPECT_GT(here.totalBytes, 0u);
    EXPECT_NE(std::string(diskKindName(here.kind)), "");
}

// v1.5 Z1: the planner's plans and estimates on the 8 GB laptop profile and the workstation
TEST(WorkPlanner, AdvicePreselectsTheBestChoiceAndWarns) {
    using namespace eda::plan;
    constexpr std::uint64_t G = 1024ull * 1024ull * 1024ull;
    Machine laptop;
    laptop.threads = 2, laptop.memoryLimitBytes = 3 * G, laptop.spillFreeBytes = 100 * G;
    // the checks at 100M rows (about 20 min): exact in the background, a quick answer of about 10 s on offer
    const Shape s100{100000000, 8, 2000000, false};
    const Estimate q = estimate(Op::QualityChecks, s100, laptop);
    Advice a = advise(q, s100, laptop);
    EXPECT_EQ(a.preselected, Choice::Background);
    EXPECT_TRUE(a.quick);
    EXPECT_FALSE(a.convert);
    EXPECT_GT(a.quickRows, 0u);
    EXPECT_LE(a.quickRows, 1000000u);
    EXPECT_LE(a.quickSeconds, 10.5);
    EXPECT_TRUE(a.warnings.empty());
    // on battery the long exact run is not preselected, and the dialog says why
    Machine battery = laptop;
    battery.power.onBattery = true, battery.power.batteryPercent = 40;
    a = advise(estimate(Op::QualityChecks, s100, battery), s100, battery);
    EXPECT_EQ(a.preselected, Choice::Quick);
    ASSERT_EQ(a.warnings.size(), 1u);
    EXPECT_NE(a.warnings[0].find("40 %"), std::string::npos);
    // a full disk: quick preselected with a disk warning; a CSV read in place offers Convert first
    Machine full = laptop;
    full.spillFreeBytes = 1 * G, full.spillDisk = eda::DiskKind::Hdd;
    const Shape csv{1000000000, 8, 0, true};
    const Estimate big = estimate(Op::Chart, csv, full);
    a = advise(big, csv, full);
    EXPECT_EQ(a.preselected, Choice::Quick);
    EXPECT_TRUE(a.convert);
    ASSERT_FALSE(a.warnings.empty());
    EXPECT_NE(a.warnings.back().find("hard disk"), std::string::npos);
    // imports have no quick answer
    EXPECT_FALSE(advise(estimate(Op::Import, s100, laptop), s100, laptop).quick);
    // "don't ask for jobs under N minutes"; too little disk always asks
    EXPECT_TRUE(shouldAsk(q, 0));
    EXPECT_FALSE(shouldAsk(q, q.seconds / 60.0 + 1));
    EXPECT_TRUE(shouldAsk(q, q.seconds / 60.0 - 1));
    EXPECT_TRUE(shouldAsk(big, 1e9));
    EXPECT_FALSE(shouldAsk(estimate(Op::Chart, {100000, 8, 0, false}, laptop), 0));
}

TEST(WorkPlanner, PlansFollowMemoryAndDisk) {
    using namespace eda::plan;
    constexpr std::uint64_t G = 1024ull * 1024ull * 1024ull;
    Machine laptop;
    laptop.threads = 2, laptop.memoryLimitBytes = 3 * G, laptop.spillFreeBytes = 100 * G;
    Machine work = laptop;
    work.threads = 32, work.memoryLimitBytes = 64 * G;
    // a small chart: in memory, no question asked
    const Estimate chart = estimate(Op::Chart, {100000, 8, 0, false}, laptop);
    EXPECT_EQ(chart.plan, Plan::InMemory);
    EXPECT_FALSE(chart.askFirst);
    // quality checks at 10M (measured 62 s): in memory, but long enough to ask first
    const Estimate q10 = estimate(Op::QualityChecks, {10000000, 8, 200000, false}, laptop);
    EXPECT_EQ(q10.plan, Plan::InMemory);
    EXPECT_NEAR(q10.seconds, 62, 1);
    EXPECT_TRUE(q10.askFirst);
    // at 100M with 50 machines the windows of one machine fit: exact, spilling to disk
    const Estimate q100 = estimate(Op::QualityChecks, {100000000, 8, 2000000, false}, laptop);
    EXPECT_EQ(q100.plan, Plan::Spill);
    EXPECT_GT(q100.spillBytes, 0u);
    EXPECT_NE(q100.summary.find("on disk"), std::string::npos) << q100.summary;
    // one series of 100M rows: its windows cannot fit, so they run in batches
    const Estimate one = estimate(Op::QualityChecks, {100000000, 8, 0, false}, laptop);
    EXPECT_EQ(one.plan, Plan::Batches);
    EXPECT_GT(one.batchRows, 0u);
    // k-means at 1B rows held ~3 GB (out of memory within 3 GiB): batches on the laptop, exact on the workstation
    EXPECT_EQ(estimate(Op::KMeans, {1000000000, 8, 0, false}, laptop).plan, Plan::Batches);
    EXPECT_EQ(estimate(Op::KMeans, {1000000000, 8, 0, false}, work).plan, Plan::Spill);
    // a full disk: the exact plan does not fit, a chart falls back to a sample
    Machine tiny = laptop;
    tiny.spillFreeBytes = 1 * G;
    const Estimate big = estimate(Op::Chart, {1000000000, 8, 0, false}, tiny);
    EXPECT_TRUE(big.diskTooSmall);
    EXPECT_EQ(big.plan, Plan::Sample);
    EXPECT_TRUE(big.askFirst);
    // AI pack models always fit a sample of at most 50,000 rows
    EXPECT_EQ(estimate(Op::PackFit, {10000000, 8, 0, false}, laptop).sampleRows, 50000u);
    // text grouping reproduces the measured times within 20 % (workstation, 32 threads)
    EXPECT_NEAR(estimate(Op::TextGroups, {100000, 1, 0, false}, work).seconds, 302, 0.2 * 302);
    EXPECT_NEAR(estimate(Op::TextGroups, {1000000, 1, 0, false}, work).seconds, 10393, 0.2 * 10393);
    // the words
    EXPECT_EQ(formatDuration(0.4), "under 1 s");
    EXPECT_EQ(formatDuration(40), "40 s");
    EXPECT_EQ(formatDuration(720), "12 min");
    EXPECT_EQ(formatDuration(5400), "1.5 h");
    EXPECT_EQ(formatSize(5100000000ull), "5.1 GB");
    EXPECT_EQ(formatSize(800000000ull), "800 MB");
}

TEST(HostSizing, EightGbPcGetsTheLowSpecProfileValues) {
    // A typical "8 GB" laptop reports ~7.7 GiB to Windows.
    const auto s = sizeForHost(4, 7700ull * 1024 * 1024);
    const auto low = lowSpecProfile();
    EXPECT_TRUE(s.lowMemoryHost);
    EXPECT_EQ(s.duckdbThreads, low.duckdbThreads);
    EXPECT_EQ(s.duckdbMemoryBytes, low.duckdbMemoryBytes);
    EXPECT_EQ(s.workerHeavyMaxBytes, low.workerHeavyMaxBytes);
    EXPECT_EQ(low.duckdbThreads, 2);
    EXPECT_EQ(low.duckdbMemoryLimit(), "3072MiB");
    EXPECT_EQ(low.workerHeavyMaxBytes, 3 * GiB / 2);
}

TEST(HostSizing, SixteenGbPcScalesWithTheHardware) {
    const auto s = sizeForHost(8, 16 * GiB);
    EXPECT_FALSE(s.lowMemoryHost);
    EXPECT_EQ(s.duckdbThreads, 7);                       // physical cores - 1
    EXPECT_EQ(s.duckdbMemoryBytes, 16 * GiB / 10 * 4);   // 40%
    EXPECT_EQ(s.workerHeavyMaxBytes, 16 * GiB / 5);      // 20%
}

TEST(HostSizing, LargeWorkstationIsCappedForTheWorker) {
    const auto s = sizeForHost(128, 384 * GiB);  // this development PC
    EXPECT_EQ(s.duckdbThreads, 127);
    EXPECT_EQ(s.duckdbMemoryBytes, 384 * GiB / 10 * 4);
    EXPECT_EQ(s.workerHeavyMaxBytes, 32 * GiB);
}

TEST(HostSizing, TinyOrUnknownMachinesStayUsable) {
    const auto s = sizeForHost(2, 4 * GiB);
    EXPECT_EQ(s.duckdbThreads, 1);
    EXPECT_EQ(s.duckdbMemoryBytes, 4 * GiB / 10 * 4);
    EXPECT_EQ(s.workerHeavyMaxBytes, 3 * GiB / 2);
    const auto u = sizeForHost(0, 0);  // detection failed
    EXPECT_EQ(u.duckdbThreads, 1);
    EXPECT_EQ(u.duckdbMemoryBytes, 1 * GiB);
    EXPECT_FALSE(u.lowMemoryHost);
}

// ---- CPU features (docs/CPU_PORTABILITY.md)

namespace {
constexpr unsigned kV2 = (1u << 20) | (1u << 23);                                 // SSE4.2, POPCNT
constexpr unsigned kAvxBits = (1u << 27) | (1u << 28) | (1u << 29) | (1u << 12);  // OSXSAVE, AVX, F16C, FMA
}  // namespace

TEST(CpuFeatures, OldProcessorWithoutAvxIsSupported) {
    const auto f = decodeCpuFeatures({kV2, 0, 0});
    EXPECT_EQ(describe(f), "SSE4.2, POPCNT");
    EXPECT_EQ(unsupportedCpuReason(f), "");
}

TEST(CpuFeatures, AvxWithoutAvx2) {
    EXPECT_EQ(describe(decodeCpuFeatures({kV2 | kAvxBits, 0, 0x7})), "SSE4.2, POPCNT, AVX, F16C, FMA");
}

TEST(CpuFeatures, AvxThatWindowsDoesNotEnableIsNotReported) {
    const unsigned leaf7 = (1u << 5) | (1u << 16);  // AVX2, AVX-512F
    EXPECT_EQ(describe(decodeCpuFeatures({kV2 | kAvxBits, leaf7, 0x3})), "SSE4.2, POPCNT");
    EXPECT_FALSE(decodeCpuFeatures({kV2 | (kAvxBits & ~(1u << 27)), leaf7, 0xE7}).avx2) << "OSXSAVE is off";
    const auto noZmm = decodeCpuFeatures({kV2 | kAvxBits, leaf7, 0x7});
    EXPECT_TRUE(noZmm.avx2);
    EXPECT_FALSE(noZmm.avx512f);
    EXPECT_TRUE(decodeCpuFeatures({kV2 | kAvxBits, leaf7, 0xE7}).avx512f);
}

TEST(CpuFeatures, TooOldProcessorGivesAReason) {
    const auto f = decodeCpuFeatures({1u << 20, 0, 0});
    EXPECT_EQ(unsupportedCpuReason(f),
              "EDA Workbench needs a processor with SSE4.2 and POPCNT (about 2009 or newer). This processor has: SSE4.2.");
    EXPECT_EQ(describe(CpuFeatures{}), "none");
}

TEST(CpuFeatures, ThisPcIsSupported) { EXPECT_EQ(unsupportedCpuReason(queryCpuFeatures()), ""); }

// ---- paths

TEST(Paths, LongPathsGiveAReasonOnlyWhenWindowsDoesNotAllowThem) {
    const std::filesystem::path shortPath = "C:/data/a.csv";
    const std::filesystem::path longPath = std::filesystem::path("C:/") / std::string(150, 'x') / std::string(150, 'y') / "a.csv";
    EXPECT_TRUE(checkPathLength(shortPath, 0, false).isOk());
    EXPECT_TRUE(checkPathLength(longPath, 0, true).isOk());
    const Status st = checkPathLength(longPath, 0, false);
    EXPECT_EQ(st.code(), ErrorCode::InvalidArgument);
    EXPECT_NE(st.message().find("the path of 'a.csv' is too long for this PC (310 characters; Windows allows 259)"), std::string::npos) << st.message();
    const std::filesystem::path edge = "C:/" + std::string(256, 'x');  // 259 characters
    EXPECT_TRUE(checkPathLength(edge, 0, false).isOk());
    EXPECT_FALSE(checkPathLength(edge, 1, false).isOk());
}

// The manifest (cmake/windows-utf8.manifest) makes these conversions safe for every name.
TEST(Paths, NamesInAnyLanguageSurviveNarrowStrings) {
    const std::u8string name = u8"\u0909\u0926\u092F J\u00F6rg \u6570\u636E.csv";
    const std::filesystem::path path(name);
    std::string narrow;
    ASSERT_NO_THROW(narrow = path.string());
    EXPECT_EQ(narrow, std::string(name.begin(), name.end()));
    EXPECT_EQ(std::filesystem::path(narrow), path);
}

// ---- text from outside (core/SafeText.h)

TEST(SafeText, CsvTextCannotStartAFormula) {
    for (const char* s : {"=1+1", "+1", "-1", "@x", "\tx"}) EXPECT_EQ(csvText(s), "'" + std::string(s)) << s;
    EXPECT_EQ(csvText("\rx"), "\"'\rx\"");
    EXPECT_EQ(csvText("\nx"), "\"'\nx\"");
    EXPECT_EQ(csvText("=a,\"b\""), "\"'=a,\"\"b\"\"\"");
    for (const char* s : {"", "a=b", "x-y", "1", "a+b", "'=x", " =x"}) EXPECT_EQ(csvText(s), s) << s;
    EXPECT_EQ(csvText("a,b"), "\"a,b\"");
    EXPECT_EQ(csvText("a\rb"), "\"a\rb\"");
    EXPECT_EQ(csvText("a", true), "\"a\"");
}

TEST(SafeText, FileNames) {
    for (const char* s : {"a", "a.txt", ".hidden", "con1", "common.dll", "COM10", "lpt", "nullable.csv", "\xE0\xA4\x89.csv", "a b"}) EXPECT_TRUE(isSafeFileName(s)) << s;
    for (const char* s : {"", ".", "..", "a.", "a ", "a/b", "a\\b", "a:b", "C:", "nul", "NUL.txt", "nul .txt", "Con.tar.gz", "com1", "LPT9.x", "COM\xC2\xB9", "CONOUT$",
                          "a?", "a*", "a<b", "a|b", "a\"b", "a\x01"})
        EXPECT_FALSE(isSafeFileName(s)) << s;
}

TEST(SafeText, ErrorsInLogsKeepOnlyTheirKind) {
    EXPECT_EQ(logSafeError("QueryError: Conversion Error: Could not convert string 'SECRET' to INT64"), "QueryError: Conversion Error");
    EXPECT_EQ(logSafeError("QueryError: Conversion Error: Type INT64 with value 4711 can't be cast"), "QueryError: Conversion Error");
    EXPECT_EQ(logSafeError("Invalid Input Error: CSV Error on Line: 3\nOriginal Line: SECRET"), "Invalid Input Error");
    EXPECT_EQ(logSafeError("IoError: cannot write SECRET: denied"), "IoError");
    EXPECT_EQ(logSafeError("QueryError: SECRET name: x"), "QueryError");
    for (const char* s : {"SECRET", "", ": SECRET", "4711: x", "'SECRET': x"}) EXPECT_EQ(logSafeError(s), "error (details are not logged)") << s;
}
