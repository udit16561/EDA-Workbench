// G5: the built-in samples (src/data/samples): repeatable, general words only, and every known
// problem is found by the data checks, from the CSV as users get it.
#include <gtest/gtest.h>

#include <iostream>
#include <map>
#include <set>

#include "data/import/CsvImport.h"
#include "data/rules/Rules.h"
#include "data/samples/Samples.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::samples;

namespace {

struct Loaded {
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir{"samples"};
    DatasetCatalog catalog;
    DatasetInfo info;
    rules::Roles roles;
    std::set<std::string> found;  // "kind column"
    std::map<std::string, std::uint64_t> rows;  // "kind column" -> rows affected
    std::size_t total = 0;

    void load(Sample s) {
        const auto csv = dir / (std::string(fileStem(s)) + ".csv");
        const Status st = writeFile(sampleSql(s), csv, f.db->config());
        ASSERT_TRUE(st.isOk()) << st.toString();
        auto sniff = sniffCsv(csv);
        ASSERT_TRUE(sniff.isOk());
        ImportOptions o;
        o.csv = specFromSniff(*sniff);
        auto d = catalog.importFile(f.conn, csv, o);
        ASSERT_TRUE(d.isOk()) << d.status().toString();
        info = *d;
        EXPECT_EQ(info.rowCount, rowCount(s));
        EXPECT_EQ(info.name, fileStem(s));
        EXPECT_TRUE(info.conversionIssues.empty());
        auto profile = profileColumns(f.conn, info);
        ASSERT_TRUE(profile.isOk());
        roles = rules::detectRoles(info, &*profile);
        auto run = rules::runRules(f.conn, info, {});
        ASSERT_TRUE(run.isOk()) << run.status().toString();
        total = run->suggestions.size();
        for (const auto& x : run->suggestions) {
            found.insert(x.kind + " " + x.column);
            rows[x.kind + " " + x.column] = x.rowsAffected;
            std::cout << "  " << x.severity << " " << x.kind << " " << x.column << " " << x.entity << " rows=" << x.rowsAffected << "\n";
        }
    }
    void expectFound(std::initializer_list<const char*> list) {
        for (const char* k : list) EXPECT_TRUE(found.count(k)) << "not found: " << k;
    }
};

}  // namespace

TEST(Samples, CustomersHaveRolesAndTheirKnownProblemsAreFound) {
    Loaded s;
    ASSERT_NO_FATAL_FAILURE(s.load(Sample::Customers));
    EXPECT_EQ(s.roles.target, "outcome");
    EXPECT_EQ(s.roles.entity, "");
    EXPECT_EQ(s.roles.of("customer_id"), rules::ColumnRole::Id);
    EXPECT_EQ(s.roles.of("plan"), rules::ColumnRole::Category);
    EXPECT_EQ(s.roles.of("income"), rules::ColumnRole::Measure);
    s.expectFound({"duplicate_rows ", "inconsistent_categories region", "constant_column country", "sentinel_values plan", "sentinel_values age",
                   "missing_values age", "extreme_skew income", "high_correlation monthly_spend_eur", "mixed_types discount",
                   "class_imbalance outcome", "id_or_leakage cancel_form"});
    EXPECT_EQ(s.found.count("timestamp_duplicate signup_date"), 0u) << "a date of sign-up is not a time series";
    // v1.0-rc8: customers who only share a sign-up date are not a flatline (rc7 reported 5 such cards, 18 in all)
    for (const auto& k : s.found) EXPECT_NE(k.rfind("flatline ", 0), 0u) << k;
    EXPECT_EQ(s.total, 13u);
}

TEST(Samples, SensorsHaveRolesAndTheirKnownProblemsAreFound) {
    Loaded s;
    ASSERT_NO_FATAL_FAILURE(s.load(Sample::Sensors));
    EXPECT_EQ(s.roles.time, "ts");
    EXPECT_EQ(s.roles.entity, "machine");
    EXPECT_EQ(s.roles.values, (std::vector<std::string>{"pressure_bar", "flow_l_min", "temperature_c", "vibration_mm_s", "table_angle_deg"}));
    s.expectFound({"sentinel_values temperature_c", "flatline pressure_bar", "stuck_sensor pressure_bar", "timestamp_gap ts", "timestamp_duplicate ts",
                   "duplicate_rows ", "missing_values vibration_mm_s", "correlation_drift flow_l_min"});
    // v1.0-rc8: the flatline fix leaves the time series as they were in rc7
    EXPECT_EQ(s.rows["flatline pressure_bar"], 31u);
    EXPECT_EQ(s.rows["flatline temperature_c"], 6u);
    std::size_t flat = 0;
    for (const auto& k : s.found) flat += k.rfind("flatline ", 0) == 0;
    EXPECT_EQ(flat, 2u);
}

TEST(Samples, TicketsHaveATextColumnAndTheirKnownProblemsAreFound) {
    Loaded s;
    ASSERT_NO_FATAL_FAILURE(s.load(Sample::Tickets));
    EXPECT_EQ(s.roles.texts, (std::vector<std::string>{"message"})) << "ready for text grouping";
    s.expectFound({"duplicate_rows ", "inconsistent_categories channel", "missing_values message", "sentinel_values message"});
    EXPECT_GE(*queryInt64(s.f.conn, "SELECT count(DISTINCT message) FROM " + s.info.relation), 150);
}

TEST(Samples, AreRepeatableAndTheSensorGeneratorScales) {
    auto f = test::openMemoryDb();
    for (Sample s : allSamples()) {
        const std::string hash = "SELECT CAST(sum(hash(t)) % 1000000007 AS BIGINT) FROM (" + sampleSql(s) + ") t";
        EXPECT_EQ(*queryInt64(f.conn, hash), *queryInt64(f.conn, hash)) << fileStem(s);
    }
    SensorSpec big;
    big.rows = 200000;
    big.machines = 120;
    big.seed = 7;
    auto machines = queryInt64(f.conn, "SELECT count(DISTINCT machine) FROM (" + sensorSql(big) + ")");
    ASSERT_TRUE(machines.isOk()) << machines.status().toString();
    EXPECT_EQ(*machines, 120);
    test::TempDir dir("sample-file");
    ASSERT_TRUE(writeFile(sensorSql(big), dir / "big.parquet", f.db->config()).isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM read_parquet(" + sqlPath(dir / "big.parquet") + ")"), 200000)
        << "fewer than 2000 time steps: the gap and the repeated rows come later";
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(dir.path()), {}), 1) << "no temporary files are left";
}
