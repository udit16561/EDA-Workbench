// Unit tests: performance budget file parsing (G9). Before the fix, keys containing '@' never
// matched, so no budget could be read and the perf regression gate could never fail.
#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "BudgetFile.h"
#include "Scenarios.h"
#include "support/TestUtil.h"

using namespace eda;

TEST(BenchBudgets, KeysWithRowSuffixParse) {
    const auto b = bench::parseBudgets(R"({ "scan_csv_checksum@100000": 812, "fetch3.arrow-batches@5000000": 3.5 })");
    ASSERT_EQ(b.size(), 2u);
    EXPECT_DOUBLE_EQ(b.at("scan_csv_checksum@100000"), 812.0);
    EXPECT_DOUBLE_EQ(b.at("fetch3.arrow-batches@5000000"), 3.5);
}

// Same shape as scripts/make_budgets.py output: `_source` metadata (numbers stored as strings)
// followed by sorted budgets. Only the budgets may come out.
TEST(BenchBudgets, MakeBudgetsDocumentYieldsOnlyBudgets) {
    const std::string doc = R"json({
  "_source": {
    "results": "benchmarks/results/quick-20261124-120000/results.json",
    "generated_utc": "2026-11-24T12:00:00Z",
    "cpu": "11th Gen Intel(R) Core(TM) i3-1115G4 @ 3.00GHz",
    "logical_cores": "4",
    "ram_bytes": "8264945664",
    "rule": "max(warm_max_ms*1.5, warm_median_ms+20)"
  },
  "agg_daily_turbine@100000": 41,
  "load_csv_to_table@100000": 1290
}
)json";
    const auto b = bench::parseBudgets(doc);
    ASSERT_EQ(b.size(), 2u);
    EXPECT_DOUBLE_EQ(b.at(bench::budgetKey("agg_daily_turbine", 100000)), 41.0);
    EXPECT_DOUBLE_EQ(b.at(bench::budgetKey("load_csv_to_table", 100000)), 1290.0);
}

// Every real scenario id, at every default row count, must survive the round trip through the
// key builder and the parser; an id with a character outside the key class would silently lose
// its budget.
TEST(BenchBudgets, EveryScenarioKeyRoundTrips) {
    const auto& scenarios = bench::allScenarios();
    ASSERT_FALSE(scenarios.empty());
    std::string doc = "{";
    std::size_t n = 0;
    for (const auto& sc : scenarios)
        for (const std::uint64_t rows : {100000ull, 1000000ull, 5000000ull}) {
            if (n > 0) doc += ", ";
            ++n;  // budget value = 1-based position, so a key mix-up is detected too
            doc += "\"" + bench::budgetKey(sc.id, rows) + "\": " + std::to_string(n);
        }
    doc += "}";
    const auto b = bench::parseBudgets(doc);
    EXPECT_EQ(b.size(), n);
    std::size_t i = 0;
    for (const auto& sc : scenarios)
        for (const std::uint64_t rows : {100000ull, 1000000ull, 5000000ull}) {
            ++i;
            const auto it = b.find(bench::budgetKey(sc.id, rows));
            ASSERT_NE(it, b.end()) << bench::budgetKey(sc.id, rows);
            EXPECT_DOUBLE_EQ(it->second, double(i));
        }
}

TEST(BenchBudgets, MissingOrEmptyFileLeavesGateInactive) {
    test::TempDir dir("budgets");
    EXPECT_TRUE(bench::readBudgets(dir / "does_not_exist.json").empty());
    test::writeText(dir / "empty.json", "{}\n");
    EXPECT_TRUE(bench::readBudgets(dir / "empty.json").empty());
    test::writeText(dir / "one.json", "{\"filter_table@100000\": 17}\n");
    const auto b = bench::readBudgets(dir / "one.json");
    ASSERT_EQ(b.size(), 1u);
    EXPECT_DOUBLE_EQ(b.at("filter_table@100000"), 17.0);
}
