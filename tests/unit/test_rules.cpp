// Phase S: Tier 0 suggestion rules (src/data/rules). A synthetic 3-turbine farm (6 weeks, 10 min)
// with one injected fault per rule; every rule must find its fault, and a clean dataset must give
// no warnings.
#include <gtest/gtest.h>

#include <algorithm>
#include <iostream>
#include <limits>
#include <map>
#include <set>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/CsvImport.h"
#include "data/rules/Rules.h"
#include "data/rules/RulesInternal.h"

#include <filesystem>
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::rules;

namespace {

void makeFarm(test::DbFixture& f) {
    // 3 turbines x 6,048 intervals (6 weeks). Power follows wind through a cubic curve capped at
    // 2,000 kW; turbine 2 produces noise in weeks 3-4 (correlation drift).
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE s AS
        SELECT TIMESTAMP '2021-03-01' + INTERVAL (k * 10) MINUTE AS ts, turbine, k,
               wind AS wind_speed,
               CASE WHEN turbine = 2 AND k BETWEEN 1008 * 3 AND 1008 * 5 - 1 THEN CAST(hash(k) % 2000 AS DOUBLE)
                    ELSE least(2000.0, greatest(0.0, pow(wind - 3.0, 3) * 12.0)) END AS power_kw,
               20.0 + 5.0 * sin(k / 144.0) AS temp_c,
               CAST((k * 7) % 360 AS DOUBLE) AS wind_direction,
               0 AS status
        FROM (SELECT i // 3 AS k, i % 3 AS turbine,
                     7.0 + 4.0 * sin((i // 3) / 50.0) + 0.3 * sin((i // 3) * 0.7 + i % 3) AS wind
              FROM range(3 * 6048) t(i)))")
                    .isOk());
}

DatasetInfo info() {
    DatasetInfo d;
    d.relation = "s";
    d.mode = StorageMode::Imported;
    d.columns = {{"ts", "TIMESTAMP"},     {"turbine", "BIGINT"},       {"k", "BIGINT"},         {"wind_speed", "DOUBLE"},
                 {"power_kw", "DOUBLE"}, {"temp_c", "DOUBLE"},         {"wind_direction", "DOUBLE"}, {"status", "INTEGER"}};
    return d;
}

std::map<std::string, std::vector<Suggestion>> byKind(const RuleRun& r) {
    std::map<std::string, std::vector<Suggestion>> m;
    for (const auto& s : r.suggestions) m[s.kind].push_back(s);
    return m;
}

const Suggestion* find(const RuleRun& r, const std::string& kind, const std::string& column = {}) {
    for (const auto& s : r.suggestions) {
        if (s.kind == kind && (column.empty() || s.column == column)) return &s;
    }
    return nullptr;
}

}  // namespace

TEST(Rules, RolesAreFoundByNameAndType) {
    const Roles r = detectRoles(info());
    EXPECT_EQ(r.time, "ts");
    EXPECT_EQ(r.entity, "turbine");
    EXPECT_EQ(r.of("status"), ColumnRole::Category);
    EXPECT_EQ(r.of("power_kw"), ColumnRole::Measure);
    EXPECT_EQ(ruleKinds().size(), 22u);

    DatasetInfo t;
    t.columns = {{"customerId", "BIGINT"}, {"signup", "DATE"},    {"plan", "VARCHAR"},  {"site", "VARCHAR"}, {"machine_id", "VARCHAR"},
                 {"review", "VARCHAR"},    {"active", "BOOLEAN"}, {"spend", "DOUBLE"},  {"label", "VARCHAR"}, {"tags", "VARCHAR[]"},
                 {"paid", "INTEGER"},      {"units", "BIGINT"}};
    const Roles g = detectRoles(t);
    EXPECT_EQ(g.time, "signup");
    EXPECT_EQ(g.entity, "site");
    EXPECT_EQ(g.target, "label");
    EXPECT_EQ(g.of("customerId"), ColumnRole::Id);
    EXPECT_EQ(g.of("machine_id"), ColumnRole::Category) << "a second group column is a category";
    EXPECT_EQ(g.of("plan"), ColumnRole::Category);
    EXPECT_EQ(g.of("review"), ColumnRole::Text);
    EXPECT_EQ(g.of("active"), ColumnRole::Category);
    EXPECT_EQ(g.of("tags"), ColumnRole::None);
    EXPECT_EQ(g.values, (std::vector<std::string>{"spend", "paid", "units"}));
    for (const char* name : {"none", "timestamp", "group", "target", "measure", "category", "text", "id"})
        EXPECT_STREQ(toString(*roleFromString(name)), name);
    EXPECT_FALSE(roleFromString("power").has_value());
}

// ADR-015: the Energy pack is off by default; then it finds no columns, adds no rules and no limits.
TEST(Rules, TheEnergyPackDoesNothingUntilItIsOn) {
    auto f = test::openMemoryDb();
    makeFarm(f);
    ASSERT_TRUE(executeStatement(f.conn, "UPDATE s SET power_kw = 5000, wind_speed = 75 WHERE turbine = 1 AND k = 900").isOk());
    auto off = runRules(f.conn, info(), {});
    ASSERT_TRUE(off.isOk()) << off.status().toString();
    for (const auto& k : energy::ruleKinds()) {
        EXPECT_EQ(find(*off, k), nullptr);
        for (const auto& n : off->notApplicable) EXPECT_EQ(n.find(k), std::string::npos);
    }
    EXPECT_EQ(find(*off, "out_of_range", "wind_speed"), nullptr);
    EXPECT_TRUE(energy::columns(info(), {}).power.empty());

    RuleOptions on;
    on.energy.enabled = true;
    on.energy.ratedKw = 2000;
    const auto c = energy::columns(info(), on.energy);
    EXPECT_EQ(c.power, "power_kw");
    EXPECT_EQ(c.wind, "wind_speed");
    EXPECT_EQ(c.direction, "wind_direction");
    EXPECT_EQ(c.status, "status");
    on.energy.power = "temp_c";
    on.energy.wind = "no_such_column";  // unknown: detection stays
    EXPECT_EQ(energy::columns(info(), on.energy).power, "temp_c");
    EXPECT_EQ(energy::columns(info(), on.energy).wind, "wind_speed");
    on.energy.power.clear();
    auto run = runRules(f.conn, info(), on);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    EXPECT_NE(find(*run, "power_above_rated"), nullptr);
    EXPECT_NE(find(*run, "out_of_range", "wind_speed"), nullptr);
}

// v0.1.1: column roles from Project settings replace the detected ones when the column exists.
TEST(Rules, ProjectRoleOverridesReplaceDetection) {
    const Roles r = resolveRoles(info(), {{"k", ColumnRole::Group},
                                          {"temp_c", ColumnRole::Target},
                                          {"status", ColumnRole::None},
                                          {"power_kw", ColumnRole::Timestamp},       // not a time type: ignored
                                          {"no_such_column", ColumnRole::Target}});  // unknown: ignored
    EXPECT_EQ(r.time, "ts");
    EXPECT_EQ(r.entity, "k");
    EXPECT_EQ(r.target, "temp_c");
    EXPECT_EQ(r.of("turbine"), ColumnRole::Category) << "only one column is the group";
    EXPECT_EQ(r.of("power_kw"), ColumnRole::Measure);
    EXPECT_EQ(r.of("status"), ColumnRole::None);
    EXPECT_EQ(std::count(r.values.begin(), r.values.end(), std::string("k")), 0);       // the group is not a value column
    EXPECT_EQ(std::count(r.values.begin(), r.values.end(), std::string("temp_c")), 1);  // a numeric target is
    const Roles noTime = resolveRoles(info(), {{"ts", ColumnRole::None}});
    EXPECT_EQ(noTime.time, "");
}

// A time zone lists decades of transitions; only those inside the data's time range are queried,
// and transitions outside it never produce a finding.
TEST(Rules, DstTransitionsOutsideTheDataAreIgnored) {
    auto f = test::openMemoryDb();
    makeFarm(f);
    RuleOptions o;
    o.energy.enabled = true;
    o.energy.ratedKw = 2000;
    for (int y = 0; y < 40; ++y) o.dstSpring.push_back({946684800.0 + y * 3600.0 * 24 * 7, 946684800.0 + y * 3600.0 * 24 * 7 + 3600});  // year 2000
    auto run = runRules(f.conn, info(), o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    EXPECT_EQ(find(*run, "dst_anomaly"), nullptr);
    for (const auto& n : run->notApplicable) EXPECT_EQ(n.find("dst_anomaly"), std::string::npos) << n;  // checked, nothing found
}

TEST(Rules, EveryRuleFindsItsInjectedFault) {
    auto f = test::openMemoryDb();
    makeFarm(f);
    for (const char* sql : {
             "UPDATE s SET wind_speed = NULL WHERE turbine = 0 AND k BETWEEN 100 AND 119",                 // missing run of 20
             "UPDATE s SET temp_c = -9999 WHERE turbine = 1 AND k IN (200, 201, 202)",                     // sentinel
             "UPDATE s SET power_kw = 1234.5 WHERE turbine = 1 AND k BETWEEN 500 AND 515",                 // flatline (16)
             "UPDATE s SET wind_speed = 7.0 WHERE turbine = 0 AND k BETWEEN 800 AND 830",                  // stuck wind
             "UPDATE s SET wind_speed = 75 WHERE turbine = 2 AND k IN (300, 301, 302)",                    // out of range
             "UPDATE s SET wind_direction = 400 WHERE turbine = 0 AND k = 310",
             "UPDATE s SET power_kw = 2300 WHERE turbine = 1 AND k IN (900, 901, 902, 903)",               // above rated
             "UPDATE s SET wind_speed = 1.0, power_kw = 800 WHERE turbine = 0 AND k IN (950, 951, 952)",   // power without wind
             "DELETE FROM s WHERE turbine = 1 AND k BETWEEN 1500 AND 1510",                                // gap
             "DELETE FROM s WHERE k BETWEEN 1002 AND 1007",                                                // the DST spring hour
             "INSERT INTO s SELECT * FROM s WHERE turbine = 2 AND k IN (1600, 1601)",                      // identical duplicates
             "INSERT INTO s SELECT ts, turbine, k, wind_speed + 1, power_kw, temp_c, wind_direction, status FROM s WHERE turbine = 2 AND k = 1602",
         }) {
        ASSERT_TRUE(executeStatement(f.conn, sql).isOk()) << sql;
    }
    RuleOptions o;
    o.energy.enabled = true;
    o.energy.ratedKw = 2000;
    const double hourStart = 1614556800.0 + 1002 * 600.0;  // 2021-03-01 00:00 UTC + 1002 intervals
    o.dstSpring = {{hourStart, hourStart + 3600}};
    auto run = runRules(f.conn, info(), o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    std::cout << "[rules] " << run->suggestions.size() << " suggestions in " << run->ms << " ms\n";
    for (const auto& s : run->suggestions) std::cout << "  " << s.severity << " " << s.kind << " " << s.column << " " << s.entity << " rows=" << s.rowsAffected << " | " << s.evidence << "\n";
    for (const auto& n : run->notApplicable) std::cout << "  n/a " << n << "\n";
    for (const auto& n : run->notApplicable) {
        const bool text = n.rfind("text_outliers:", 0) == 0 || n.rfind("near_duplicate_texts:", 0) == 0 || n.rfind("label_inconsistency:", 0) == 0 || n.rfind("doubtful_labels:", 0) == 0;
        if (!text) EXPECT_EQ(n, "class_imbalance: no target column");  // the three text rules have nothing to look at here
    }
    const auto kinds = byKind(*run);
    // the rules for measurements over time, and the Energy pack; FindsTheProblemsOfATableWithoutTime has the others
    for (const char* k : {"missing_values", "sentinel_values", "flatline", "stuck_sensor", "out_of_range", "timestamp_gap", "timestamp_duplicate",
                          "dst_anomaly", "power_above_rated", "power_without_wind", "correlation_drift"})
        EXPECT_TRUE(kinds.count(k)) << "rule did not fire: " << k;

    ASSERT_NE(find(*run, "missing_values", "wind_speed"), nullptr);
    EXPECT_EQ(find(*run, "missing_values", "wind_speed")->rowsAffected, 20u);
    ASSERT_NE(find(*run, "sentinel_values", "temp_c"), nullptr);
    EXPECT_EQ(find(*run, "sentinel_values", "temp_c")->rowsAffected, 3u);
    EXPECT_EQ(find(*run, "sentinel_values", "temp_c")->action, "set_null_where");
    ASSERT_NE(find(*run, "flatline", "power_kw"), nullptr);
    EXPECT_GE(find(*run, "flatline", "power_kw")->rowsAffected, 16u);
    ASSERT_NE(find(*run, "stuck_sensor"), nullptr);
    EXPECT_EQ(find(*run, "stuck_sensor")->severity, "error");
    ASSERT_NE(find(*run, "out_of_range", "wind_speed"), nullptr);
    EXPECT_EQ(find(*run, "out_of_range", "wind_speed")->rowsAffected, 3u);
    ASSERT_NE(find(*run, "out_of_range", "wind_direction"), nullptr);
    EXPECT_EQ(find(*run, "out_of_range", "wind_direction")->rowsAffected, 1u);
    ASSERT_NE(find(*run, "power_above_rated"), nullptr);
    EXPECT_EQ(find(*run, "power_above_rated")->rowsAffected, 4u);
    ASSERT_NE(find(*run, "power_without_wind"), nullptr);
    // the 3 injected rows are found; turbine 2's noise weeks (the drift fault) also produce power at
    // low wind, which is correct, so the total is larger
    const auto* pww = find(*run, "power_without_wind");
    EXPECT_GE(pww->rowsAffected, 3u);
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM s WHERE turbine = 0 AND k IN (950, 951, 952) AND " + pww->predicate), 3);
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM s WHERE " + pww->predicate + " AND NOT (turbine = 2 AND k BETWEEN 3024 AND 5039) AND NOT (turbine = 0 AND k IN (950, 951, 952))"), 0);
    ASSERT_NE(find(*run, "timestamp_duplicate"), nullptr);
    EXPECT_NE(find(*run, "timestamp_duplicate")->evidence.find("3 (group, time) keys"), std::string::npos) << find(*run, "timestamp_duplicate")->evidence;
    EXPECT_NE(find(*run, "timestamp_duplicate")->evidence.find("1 of them have conflicting"), std::string::npos);
    ASSERT_NE(find(*run, "timestamp_gap"), nullptr);
    ASSERT_NE(find(*run, "dst_anomaly"), nullptr);
    ASSERT_NE(find(*run, "correlation_drift"), nullptr);
    EXPECT_EQ(find(*run, "correlation_drift")->entity, "2");

    // every card carries evidence: rows used, a period and a timeline
    for (const auto& s : run->suggestions) {
        EXPECT_EQ(s.rowsUsed, 3u * 6048u - 6u * 3u - 11u + 3u) << s.kind;
        EXPECT_GT(s.rowsAffected, 0u) << s.kind;
        if (s.predicate == kWholeColumn) {  // about a column: no period
            EXPECT_EQ(s.rowsAffected, s.rowsUsed) << s.kind;
            EXPECT_TRUE(s.timeline.empty()) << s.kind;
        } else {
            EXPECT_FALSE(s.timeFrom.empty()) << s.kind;
            EXPECT_EQ(s.timeline.size(), 48u) << s.kind;
        }
        EXPECT_FALSE(s.id.empty());
        EXPECT_FALSE(s.predicate.empty());
        // final polish F3: flatline evidence comes from the rows the rule kept; it must equal the predicate's own rows
        if (s.predicate != kWholeColumn) {
            auto direct = queryInt64(f.conn, "SELECT count(*) FROM s WHERE " + s.predicate);
            ASSERT_TRUE(direct.isOk()) << s.kind;
            EXPECT_EQ(s.rowsAffected, std::uint64_t(*direct)) << s.kind << " " << s.column;
            auto first = queryString(f.conn, "SELECT CAST(min(ts) AS VARCHAR) FROM s WHERE " + s.predicate);
            auto last = queryString(f.conn, "SELECT CAST(max(ts) AS VARCHAR) FROM s WHERE " + s.predicate);
            ASSERT_TRUE(first.isOk() && last.isOk());
            EXPECT_EQ(s.timeFrom, *first) << s.kind << " " << s.column;
            EXPECT_EQ(s.timeTo, *last) << s.kind << " " << s.column;
            std::uint64_t inTimeline = 0;
            for (auto n : s.timeline) inTimeline += n;
            EXPECT_EQ(inTimeline, s.rowsAffected) << s.kind << " " << s.column;
        }
    }
}

// next track N3: flatline finds its runs with one sort (equal neighbours before and after a row) instead
// of three windows; it must flag exactly the rows the three-window query flags, and the same longest run.
TEST(Rules, FlatlineFlagsExactlyTheRowsOfTheRunLengthQuery) {
    auto f = test::openMemoryDb();
    // two machines, 200 intervals each, distinct values except the runs set below
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE s AS
        SELECT TIMESTAMP '2024-01-01' + INTERVAL (k * 10) MINUTE AS ts, m, k,
               CASE WHEN m = 0 AND k BETWEEN 10 AND 14 THEN 5.5      -- run of 5: not flagged
                    WHEN m = 0 AND k BETWEEN 20 AND 25 THEN 6.5      -- run of 6: flagged
                    WHEN m = 0 AND k BETWEEN 30 AND 35 THEN 7.5      -- two adjacent runs of 6 with different values
                    WHEN m = 0 AND k BETWEEN 36 AND 41 THEN 8.5
                    WHEN m = 0 AND k BETWEEN 50 AND 59 THEN 0.0      -- zeros: not a stuck sensor
                    WHEN m = 0 AND k BETWEEN 60 AND 67 THEN 'NaN'::DOUBLE
                    WHEN m = 0 AND k BETWEEN 70 AND 77 THEN (CASE WHEN k = 73 THEN NULL ELSE 9.5 END)  -- broken by a missing value
                    WHEN m = 1 AND k BETWEEN 193 AND 199 THEN 10.5   -- run of 7 at the end of a series
                    WHEN m = 1 AND k BETWEEN 0 AND 5 THEN 6.5        -- the same value as machine 0's run, other machine
                    ELSE 100.0 + k * 1.37 + m * 0.11 END AS level
        FROM range(2) a(m), range(200) b(k))")
                    .isOk());
    DatasetInfo d;
    d.relation = "s";
    d.mode = StorageMode::Imported;
    d.columns = {{"ts", "TIMESTAMP"}, {"m", "BIGINT"}, {"k", "BIGINT"}, {"level", "DOUBLE"}};
    RuleOptions o;
    o.roles = {{"m", ColumnRole::Group}, {"ts", ColumnRole::Timestamp}};
    auto run = runRules(f.conn, d, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    const Suggestion* s = find(*run, "flatline", "level");
    ASSERT_NE(s, nullptr);
    // the three-window run-length query the rule used before
    const std::string old =
        "SELECT rid FROM (SELECT rid, count(*) OVER (PARTITION BY e, g) AS n, v FROM (SELECT rid, v, e, sum(chg) OVER (PARTITION BY e ORDER BY t) AS g "
        "FROM (SELECT rowid AS rid, level AS v, m AS e, ts AS t, CASE WHEN level IS NOT DISTINCT FROM lag(level) OVER (PARTITION BY m ORDER BY ts) "
        "THEN 0 ELSE 1 END AS chg FROM s))) WHERE n >= 6 AND v IS NOT NULL AND v <> 0 AND isfinite(v)";
    auto both = queryInt64(f.conn, "SELECT count(*) FROM s WHERE " + s->predicate + " AND rowid IN (" + old + ")");
    auto onlyNew = queryInt64(f.conn, "SELECT count(*) FROM s WHERE " + s->predicate + " AND rowid NOT IN (" + old + ")");
    auto oldCount = queryInt64(f.conn, "SELECT count(*) FROM (" + old + ")");
    ASSERT_TRUE(both.isOk() && onlyNew.isOk() && oldCount.isOk());
    EXPECT_EQ(*oldCount, 6 + 12 + 6 + 7);
    EXPECT_EQ(*both, *oldCount);
    EXPECT_EQ(*onlyNew, 0);
    EXPECT_EQ(s->rowsAffected, std::uint64_t(*oldCount));
    EXPECT_NE(s->evidence.find("(longest 7)"), std::string::npos) << s->evidence;
}

TEST(Rules, ACleanDatasetGivesNoWarnings) {
    auto f = test::openMemoryDb();
    makeFarm(f);
    // remove the built-in drift so the farm is clean
    ASSERT_TRUE(executeStatement(f.conn, "UPDATE s SET power_kw = least(2000.0, greatest(0.0, pow(wind_speed - 3.0, 3) * 12.0)) WHERE turbine = 2").isOk());
    RuleOptions o;
    o.energy.enabled = true;
    o.energy.ratedKw = 2000;
    auto run = runRules(f.conn, info(), o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    for (const auto& s : run->suggestions) {
        EXPECT_EQ(s.severity, "info") << s.kind << ": " << s.evidence;
        EXPECT_NE(s.kind, "correlation_drift") << s.evidence;
    }
    // without a time zone the DST rule says why it did not run
    EXPECT_NE(std::find_if(run->notApplicable.begin(), run->notApplicable.end(), [](const std::string& n) { return n.rfind("dst_anomaly", 0) == 0; }),
              run->notApplicable.end());
}

// G2: a table without a time column, with one problem per general rule.
TEST(Rules, FindsTheProblemsOfATableWithoutTime) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE c AS
        SELECT i + 1000 AS customer_id,
               CASE WHEN i % 50 = 0 THEN 'north ' WHEN i % 51 = 0 THEN 'NORTH' ELSE ['North', 'South', 'East'][1 + i % 3] END AS region,
               'shop-' || (hash(i) % 120) AS shop,
               'EUR' AS currency,
               CASE WHEN i = 7 THEN 'x' ELSE 'y' END AS channel,
               CASE WHEN i % 40 = 3 THEN 'about ten' ELSE CAST(hash(i + 1) % 100 AS VARCHAR) END AS quantity,
               CASE WHEN i % 100 = 9 THEN 'N/A' ELSE ['red', 'blue'][1 + i % 2] END AS colour,
               exp((hash(i + 2) % 1000) / 50.0) AS income,
               CAST(hash(i + 3) % 1000 AS DOUBLE) AS height_cm,
               CAST(hash(i + 3) % 1000 AS DOUBLE) / 2.54 AS height_in,
               20.0 + hash(i + 4) % 50 AS age,
               CASE WHEN i % 25 = 0 THEN 'left' ELSE 'stayed' END AS outcome,
               CASE WHEN i % 25 = 0 THEN 1 ELSE 0 END AS cancel_code
        FROM range(1000) t(i))")
                    .isOk());
    ASSERT_TRUE(executeStatement(f.conn, "INSERT INTO c SELECT * FROM c WHERE customer_id < 1005").isOk());
    DatasetInfo d;
    d.relation = "c";
    d.mode = StorageMode::Imported;
    d.columns = {{"customer_id", "BIGINT"}, {"region", "VARCHAR"}, {"shop", "VARCHAR"},     {"currency", "VARCHAR"}, {"channel", "VARCHAR"},
                 {"quantity", "VARCHAR"},   {"colour", "VARCHAR"}, {"income", "DOUBLE"},    {"height_cm", "DOUBLE"}, {"height_in", "DOUBLE"},
                 {"age", "DOUBLE"},         {"outcome", "VARCHAR"}, {"cancel_code", "INTEGER"}};
    RuleOptions o;
    o.limits["age"] = {25.0, std::numeric_limits<double>::infinity()};
    auto run = runRules(f.conn, d, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    for (const auto& s : run->suggestions)
        std::cout << "  " << s.severity << " " << s.kind << " " << s.column << " rows=" << s.rowsAffected << " | " << s.evidence << "\n";
    const auto count = [&](const std::string& where) { return std::uint64_t(*queryInt64(f.conn, "SELECT count(*) FROM c WHERE " + where)); };

    const auto* dup = find(*run, "duplicate_rows");
    ASSERT_NE(dup, nullptr);
    EXPECT_EQ(dup->rowsAffected, 10u);
    EXPECT_NE(dup->evidence.find("5 rows"), std::string::npos) << dup->evidence;
    auto sql = applySelectSql(dup->action, dup->predicateTemplate, "", "", d);
    ASSERT_TRUE(sql.isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM (" + *sql + ")"), 1000);

    ASSERT_NE(find(*run, "constant_column", "currency"), nullptr);
    EXPECT_EQ(find(*run, "constant_column", "currency")->action, "drop_column");
    sql = applySelectSql("drop_column", kWholeColumn, "currency", "", d);
    ASSERT_TRUE(sql.isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM (DESCRIBE " + *sql + ")"), 12);
    ASSERT_NE(find(*run, "constant_column", "channel"), nullptr);
    EXPECT_EQ(find(*run, "constant_column", "channel")->action, "none") << "almost constant: the rare value may matter";
    EXPECT_FALSE(applySelectSql("none", kWholeColumn, "channel", "", d).isOk());

    ASSERT_NE(find(*run, "high_cardinality", "shop"), nullptr);
    ASSERT_NE(find(*run, "mixed_types", "quantity"), nullptr);
    EXPECT_EQ(find(*run, "mixed_types", "quantity")->rowsAffected, count("quantity = 'about ten'"));
    ASSERT_NE(find(*run, "inconsistent_categories", "region"), nullptr);
    EXPECT_EQ(find(*run, "inconsistent_categories", "region")->rowsAffected, count("region IN ('north ', 'NORTH')"));
    EXPECT_EQ(find(*run, "inconsistent_categories", "shop"), nullptr);
    ASSERT_NE(find(*run, "sentinel_values", "colour"), nullptr);
    EXPECT_EQ(find(*run, "sentinel_values", "colour")->rowsAffected, 10u);
    ASSERT_NE(find(*run, "extreme_skew", "income"), nullptr) << "exp of a uniform value from 0 to 20";
    EXPECT_EQ(find(*run, "extreme_skew", "age"), nullptr);
    ASSERT_NE(find(*run, "high_correlation", "height_cm"), nullptr);
    EXPECT_NE(find(*run, "high_correlation", "height_cm")->title.find("height_in"), std::string::npos);
    ASSERT_NE(find(*run, "class_imbalance", "outcome"), nullptr);
    EXPECT_EQ(find(*run, "class_imbalance", "outcome")->rowsAffected, count("outcome = 'left'"));
    ASSERT_NE(find(*run, "id_or_leakage", "cancel_code"), nullptr) << "a copy of the target";
    EXPECT_EQ(find(*run, "id_or_leakage", "customer_id"), nullptr) << "the duplicated rows repeat the ids";
    ASSERT_NE(find(*run, "out_of_range", "age"), nullptr) << "below the user's limit";
    EXPECT_EQ(find(*run, "out_of_range", "age")->rowsAffected, count("age < 25"));

    // time rules say why they did not run, and nothing pretends to have a period
    for (const char* k : {"flatline", "stuck_sensor", "timestamp_gap", "timestamp_duplicate", "dst_anomaly", "correlation_drift"}) {
        EXPECT_EQ(find(*run, k), nullptr);
        EXPECT_TRUE(std::any_of(run->notApplicable.begin(), run->notApplicable.end(), [&](const std::string& n) { return n.rfind(k, 0) == 0; })) << k;
    }
    for (const auto& s : run->suggestions) {
        EXPECT_TRUE(s.timeFrom.empty() && s.timeline.empty()) << s.kind;
        EXPECT_GT(s.rowsAffected, 0u) << s.kind;
    }
    std::set<std::string> ids;
    for (const auto& s : run->suggestions) EXPECT_TRUE(ids.insert(s.id).second) << s.title;

    // without the duplicates the id is unique
    ASSERT_TRUE(executeStatement(f.conn, "CREATE OR REPLACE TABLE c AS SELECT DISTINCT * FROM c").isOk());
    auto clean = runRules(f.conn, d, {});
    ASSERT_TRUE(clean.isOk());
    EXPECT_NE(find(*clean, "id_or_leakage", "customer_id"), nullptr);
    EXPECT_EQ(find(*clean, "duplicate_rows"), nullptr);
}

// A date column alone does not make a time series: many rows per day are normal in a table.
TEST(Rules, ATableWithADateColumnGetsNoTimeSeriesFindings) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE o AS SELECT DATE '2024-01-01' + CAST(hash(i) % 90 AS INTEGER) AS ordered, "
                                         "CAST(hash(i + 1) % 500 AS DOUBLE) AS amount FROM range(2000) t(i)")
                    .isOk());
    DatasetInfo d;
    d.relation = "o";
    d.mode = StorageMode::Imported;
    d.columns = {{"ordered", "DATE"}, {"amount", "DOUBLE"}};
    auto run = runRules(f.conn, d, {});
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    EXPECT_EQ(find(*run, "timestamp_duplicate"), nullptr);
    EXPECT_TRUE(std::any_of(run->notApplicable.begin(), run->notApplicable.end(),
                            [](const std::string& n) { return n.rfind("timestamp_duplicate: most rows share", 0) == 0; }));
}

TEST(RulesRealData, KelmarshTurbine1) {
    const std::filesystem::path dir = std::filesystem::path(test::setting("EDA_DATA_DIR", EDA_DATA_DIR_DEFAULT)) / "kelmarsh" / "extracted-2020";
    std::filesystem::path data;
    std::error_code ec;
    if (std::filesystem::is_directory(dir, ec)) {
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            if (e.path().filename().string().rfind("Turbine_Data_Kelmarsh_1_", 0) == 0) data = e.path();
        }
    }
    if (data.empty()) GTEST_SKIP() << "Kelmarsh 2020 turbine 1 not extracted";
    auto f = test::openMemoryDb();
    auto s = sniffCsv(data);
    ASSERT_TRUE(s.isOk());
    DatasetCatalog cat;
    ImportOptions o;
    o.csv = specFromSniff(*s);
    auto ds = cat.importFile(f.conn, data, o);
    ASSERT_TRUE(ds.isOk()) << ds.status().toString();
    RuleOptions options;
    options.energy.enabled = true;
    auto run = runRules(f.conn, *ds, options);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    const Roles r = detectRoles(*ds);
    const auto e = energy::columns(*ds, options.energy);
    std::cout << "[rules kelmarsh] roles time=" << r.time << " power=" << e.power << " wind=" << e.wind << " status=" << e.status
              << "; " << run->suggestions.size() << " suggestions in " << run->ms << " ms\n";
    for (const auto& sg : run->suggestions) std::cout << "  " << sg.severity << " " << sg.kind << " [" << sg.column << "] rows=" << sg.rowsAffected << "\n";
    for (const auto& n : run->notApplicable) std::cout << "  n/a " << n << "\n";
    EXPECT_EQ(r.time, "Date and time");
    EXPECT_FALSE(e.power.empty());
    EXPECT_FALSE(e.wind.empty());
    for (const auto& sg : run->suggestions) EXPECT_LE(sg.rowsAffected, sg.rowsUsed);
}

// v1.2d: the improvement cards for grouped and labelled texts; each is checked against plain SQL counts.
TEST(Rules, ImprovementCardsForGroupedAndLabelledTexts) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE t AS
        SELECT CASE WHEN i < 5 THEN 'Printer broken, please help' WHEN i BETWEEN 5 AND 9 THEN 'printer broken please  help'
                    ELSE 'ticket about topic ' || (i % 3) || ' number ' || i END AS message,
               CAST(i % 3 AS INTEGER) AS text_group,
               CASE WHEN i IN (7, 8, 9) THEN 0.9 - 0.1 * (i - 7) ELSE 0.0 END AS text_outlier,
               CASE WHEN i % 3 = 0 AND i IN (30, 60, 90, 120) THEN 'b' ELSE ['a', 'b', 'c'][1 + i % 3] END AS final_label
        FROM range(300) x(i))")
                    .isOk());
    DatasetInfo d;
    d.relation = "t";
    d.mode = StorageMode::Imported;
    d.columns = {{"message", "VARCHAR"}, {"text_group", "INTEGER"}, {"text_outlier", "DOUBLE"}, {"final_label", "VARCHAR"}};
    RuleOptions o;
    o.roles["message"] = ColumnRole::Text;
    auto run = runRules(f.conn, d, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    const auto count = [&](const std::string& where) { return std::uint64_t(*queryInt64(f.conn, "SELECT count(*) FROM t WHERE " + where)); };

    const auto* out = find(*run, "text_outliers");
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(out->rowsAffected, 3u) << "1% of 300 rows";
    EXPECT_EQ(out->rowsAffected, count("text_outlier > 0"));
    const auto* dup = find(*run, "near_duplicate_texts", "message");
    ASSERT_NE(dup, nullptr);
    EXPECT_EQ(dup->rowsAffected, 10u);
    EXPECT_NE(dup->evidence.find("written a little differently"), std::string::npos) << dup->evidence;
    const auto* lab = find(*run, "label_inconsistency", "final_label");
    ASSERT_NE(lab, nullptr);
    EXPECT_EQ(lab->rowsAffected, 4u);
    EXPECT_EQ(lab->rowsAffected, count("text_group = 0 AND final_label = 'b'"));
    auto sql = applySelectSql(lab->action, lab->predicateTemplate, "", "flag_x", d);
    ASSERT_TRUE(sql.isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM (" + *sql + ") WHERE flag_x"), 4);

    // v1.2e: rows the label check marked
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE v AS SELECT *, i % 50 = 0 AS label_issue FROM (SELECT *, row_number() OVER () AS i FROM t)").isOk());
    DatasetInfo vd = d;
    vd.relation = "v";
    vd.columns.push_back({"i", "BIGINT"});
    vd.columns.push_back({"label_issue", "BOOLEAN"});
    auto checked = runRules(f.conn, vd, o);
    ASSERT_TRUE(checked.isOk()) << checked.status().toString();
    const auto* doubt = find(*checked, "doubtful_labels", "label_issue");
    ASSERT_NE(doubt, nullptr);
    EXPECT_EQ(doubt->rowsAffected, 6u);
    EXPECT_EQ(find(*run, "doubtful_labels"), nullptr);

    // without the columns of the worker and the labels, the three cards say why they are not shown
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE u AS SELECT message FROM t").isOk());
    DatasetInfo e;
    e.relation = "u";
    e.mode = StorageMode::Imported;
    e.columns = {{"message", "VARCHAR"}};
    auto plain = runRules(f.conn, e, o);
    ASSERT_TRUE(plain.isOk()) << plain.status().toString();
    EXPECT_EQ(find(*plain, "text_outliers"), nullptr);
    EXPECT_EQ(find(*plain, "label_inconsistency"), nullptr);
    EXPECT_TRUE(std::any_of(plain->notApplicable.begin(), plain->notApplicable.end(),
                            [](const std::string& n) { return n.rfind("label_inconsistency:", 0) == 0; }));
}

// The values of a rule query are read as DOUBLE. A plain 0.0 is a DECIMAL of 2 bytes, so reading it as a
// double read past its end (found with AddressSanitizer in the card for doubtful labels).
TEST(Rules, AQueryWithAnotherTypeIsAnErrorAndNotGarbage) {
    auto f = test::openMemoryDb();
    const auto good = rules::detail::row(f.conn, "SELECT CAST(1.5 AS DOUBLE), CAST(NULL AS DOUBLE)", {});
    ASSERT_TRUE(good.isOk()) << good.status().toString();
    EXPECT_EQ((*good)[0], 1.5);
    EXPECT_TRUE(std::isnan((*good)[1]));
    for (const char* bad : {"0.0", "1", "CAST(1 AS HUGEINT)", "'x'", "true"}) {
        const auto r = rules::detail::row(f.conn, std::string("SELECT CAST(1 AS DOUBLE), ") + bad, {});
        EXPECT_FALSE(r.isOk()) << bad;
    }
}

// Found while packaging v1.1.0-beta1: the run-length query numbered runs with sum() OVER (ORDER BY t), whose
// default frame takes in every row with the same time, so rows that only share a date (customers who signed
// up on the same day) formed one "run" and distinct values were reported as flatlined. Equal times are not
// equal values.
TEST(Rules, RowsThatOnlyShareATimeAreNotAFlatline) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE s AS
        SELECT DATE '2024-01-01' + CAST(k // 10 AS INTEGER) AS day, 1000 + k * 7 AS customer, 20.0 + (k * 37) % 61 AS spend
        FROM range(300) t(k))")
                    .isOk());
    DatasetInfo d;
    d.relation = "s";
    d.mode = StorageMode::Imported;
    d.columns = {{"day", "DATE"}, {"customer", "BIGINT"}, {"spend", "DOUBLE"}};
    RuleOptions o;
    o.roles = {{"day", ColumnRole::Timestamp}, {"customer", ColumnRole::Measure}, {"spend", ColumnRole::Measure}};
    auto run = runRules(f.conn, d, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    EXPECT_EQ(find(*run, "flatline"), nullptr) << find(*run, "flatline")->evidence;
}
