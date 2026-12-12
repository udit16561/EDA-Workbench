// Unit tests: Status/Result, CancellationToken, Logger, ProcessMetrics.
#include <gtest/gtest.h>

#include <atomic>
#include <thread>
#include <vector>

#include "core/CpuFeatures.h"
#include "core/CancellationToken.h"
#include "core/HostSizing.h"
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
