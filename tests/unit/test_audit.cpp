// AI week part 2 (W2a): the data audit, categories structure, completeness and validity. Each check
// has a fixture with a planted issue (the finding appears, with its numbers) and a clean fixture
// (it does not).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>

#include "analytics/Audit.h"
#include "core/CancellationToken.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
namespace audit = eda::analytics::audit;

namespace {

DatasetInfo describe(test::DbFixture& db, const std::string& table) {
    DatasetInfo d;
    d.name = table;
    d.relation = quoteIdentifier(table);
    auto qr = execute(db.conn, "SELECT column_name, column_type FROM (DESCRIBE " + d.relation + ")");
    EXPECT_TRUE(qr.isOk());
    for (;;) {
        auto c = qr->fetchChunk();
        if (!c.isOk() || !c->valid()) break;
        for (std::uint64_t r = 0; r < c->size(); ++r) {
            auto* n = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c->vector(0)));
            auto* t = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c->vector(1)));
            d.columns.push_back({std::string(duckdb_string_t_data(&n[r]), duckdb_string_t_length(n[r])),
                                 std::string(duckdb_string_t_data(&t[r]), duckdb_string_t_length(t[r]))});
        }
    }
    d.rowCount = std::uint64_t(*queryInt64(db.conn, "SELECT count(*) FROM " + d.relation));
    return d;
}

void sql(test::DbFixture& db, const std::string& s) { ASSERT_TRUE(executeStatement(db.conn, s).isOk()) << s; }

audit::Result runOn(test::DbFixture& db, const std::string& table, audit::Options o = {}) {
    o.nowEpochSeconds = 1767225600;  // 2026-01-01
    auto r = audit::run(db.conn, describe(db, table), o);
    EXPECT_TRUE(r.isOk()) << (r.isOk() ? "" : r.status().message());
    return r.isOk() ? *r : audit::Result{};
}

const audit::Finding* find(const audit::Result& r, const std::string& check, const std::string& column = {}) {
    for (const auto& f : r.findings)
        if (f.check == check && (column.empty() || std::find(f.columns.begin(), f.columns.end(), column) != f.columns.end())) return &f;
    return nullptr;
}

double number(const audit::Finding& f, const std::string& name) {
    for (const auto& n : f.evidence.numbers)
        if (n.name == name) return n.value;
    ADD_FAILURE() << "no number " << name << " in " << f.id;
    return -1;
}

}  // namespace

TEST(Audit, EveryCheckHasACategoryAndFindingsAreRankedWithAHealthScore) {
    std::set<std::string> cats(audit::categories().begin(), audit::categories().end());
    EXPECT_EQ(cats.size(), 11u);
    for (const auto& [cat, check] : audit::checks()) EXPECT_TRUE(cats.count(cat)) << check;
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS id, CASE WHEN range % 4 = 0 THEN NULL ELSE range END AS v, 'n/a' AS note FROM range(400)");
    const auto r = runOn(db, "t");
    ASSERT_FALSE(r.findings.empty());
    for (std::size_t i = 1; i < r.findings.size(); ++i) EXPECT_GE(r.findings[i - 1].score, r.findings[i].score);
    // severity first: a critical finding on one row ranks above information about a whole column
    audit::Finding small, broad;
    small.severity = "critical";
    small.affectedShare = 0.0001;
    small.confidence = 0.6;
    broad.severity = "info";
    broad.affectedShare = 1;
    broad.relevance = 2;
    audit::Finding warn = broad;
    warn.severity = "warning";
    EXPECT_GT(audit::rankScore(small), audit::rankScore(warn));
    EXPECT_GT(audit::rankScore(warn), audit::rankScore(broad));
    for (const auto& f : r.findings) {
        EXPECT_FALSE(f.id.empty());
        EXPECT_TRUE(f.severity == "critical" || f.severity == "warning" || f.severity == "info") << f.id;
        EXPECT_FALSE(f.evidence.method.empty()) << f.id;
        EXPECT_EQ(f.evidence.rowsTotal, 400u) << f.id;
    }
    EXPECT_LT(r.healthScore, 100);
    EXPECT_GE(r.healthScore, 0);
    EXPECT_TRUE(r.complete);
    // the formula: nothing found = 100, one critical finding on every row = 85
    EXPECT_EQ(audit::healthScore({}), 100);
    audit::Finding crit;
    crit.category = "structure";
    crit.severity = "critical";
    crit.affectedShare = 1;
    EXPECT_EQ(audit::healthScore({crit}), 85);
    std::vector<audit::Finding> many(10, crit);  // capped per category
    EXPECT_EQ(audit::healthScore(many), 60);
}

TEST(Audit, ShapeOfAnEmptyAndATinyTable) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE e (a INTEGER)");
    EXPECT_EQ(find(runOn(db, "e"), "shape")->severity, "critical");
    sql(db, "CREATE TABLE s AS SELECT range AS a FROM range(10)");
    EXPECT_EQ(find(runOn(db, "s"), "shape")->severity, "warning");
    sql(db, "CREATE TABLE ok AS SELECT range AS a FROM range(100)");
    EXPECT_EQ(find(runOn(db, "ok"), "shape"), nullptr);
}

TEST(Audit, NumbersAndDatesStoredAsText) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CAST(range * 1.5 AS VARCHAR) AS amount, CAST(DATE '2024-01-01' + range::INTEGER AS VARCHAR) AS day, 'x' || range AS label FROM range(100)");
    const auto r = runOn(db, "t");
    ASSERT_NE(find(r, "inferred_types", "amount"), nullptr);
    EXPECT_NE(find(r, "inferred_types", "amount")->title.find("numbers"), std::string::npos);
    ASSERT_NE(find(r, "inferred_types", "day"), nullptr);
    EXPECT_NE(find(r, "inferred_types", "day")->title.find("dates"), std::string::npos);
    EXPECT_EQ(find(r, "inferred_types", "label"), nullptr) << "clean: real text";
}

TEST(Audit, CandidateKeysAndRepeatedKeys) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS row_no, 'C' || (range % 90) AS customer_id, range % 3 AS grp FROM range(100)");
    audit::Options o;
    o.rules.roles["customer_id"] = rules::ColumnRole::Id;
    const auto r = runOn(db, "t", o);
    ASSERT_NE(find(r, "candidate_keys", "row_no"), nullptr);
    EXPECT_EQ(find(r, "candidate_keys", "grp"), nullptr) << "clean: repeats";
    const auto* dup = find(r, "duplicate_keys", "customer_id");
    std::string ids;
    for (const auto& x : r.findings) ids += x.id + "; ";
    ASSERT_NE(dup, nullptr) << ids;
    EXPECT_EQ(number(*dup, "repeated_keys"), 10);  // C0..C9 occur twice
    EXPECT_EQ(number(*dup, "rows"), 20);
    EXPECT_EQ(dup->action.params.at("action"), "flag_rows");
    // the predicate selects exactly those rows
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM t WHERE " + rules::bindPredicate(dup->predicateTemplate, "\"t\"")), 20);
}

TEST(Audit, CopiedAndDerivableColumns) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS a, range AS a_copy, 'city' || (range % 20) AS city, 'country' || (range % 20 % 4) AS country, "
            "range % 7 AS other FROM range(300)");
    const auto r = runOn(db, "t");
    const auto* copy = find(r, "derivable_columns", "a_copy");
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->severity, "warning");
    EXPECT_EQ(copy->action.params.at("action"), "drop_column");
    const auto* follows = find(r, "derivable_columns", "country");
    ASSERT_NE(follows, nullptr);
    EXPECT_NE(follows->title.find("follows from city"), std::string::npos) << follows->title;
    EXPECT_EQ(find(r, "derivable_columns", "other"), nullptr) << "clean: independent of the rest";
}

TEST(Audit, MostlyEmptyRows) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS a, CASE WHEN range < 30 THEN NULL ELSE range END AS b, CASE WHEN range < 30 THEN NULL ELSE 'x' END AS c, "
            "CASE WHEN range < 30 THEN NULL ELSE 1.5 END AS d FROM range(200)");
    const auto r = runOn(db, "t");
    const auto* f = find(r, "missing_rows");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "rows"), 30);
    sql(db, "CREATE TABLE clean AS SELECT range AS a, range AS b, 'x' AS c FROM range(200)");
    EXPECT_EQ(find(runOn(db, "clean"), "missing_rows"), nullptr);
}

TEST(Audit, MissingConcentratedInAGroupAndInAPeriod) {
    auto db = test::openMemoryDb();
    // group g3 misses 'reading' in 80 % of its rows, the others in 2 %; March misses everything
    sql(db, "CREATE TABLE t AS SELECT 'g' || (range % 5) AS machine, TIMESTAMP '2024-01-01' + INTERVAL (range) HOUR AS ts, "
            "CASE WHEN (range % 5 = 3 AND range % 10 <> 3) OR range % 50 = 1 THEN NULL ELSE range * 0.1 END AS reading, "
            "CASE WHEN range BETWEEN 1440 AND 2183 THEN NULL ELSE range END AS level, range * 2.0 AS other FROM range(3000)");
    audit::Options o;
    o.rules.roles["machine"] = rules::ColumnRole::Group;
    o.rules.roles["ts"] = rules::ColumnRole::Timestamp;
    const auto r = runOn(db, "t", o);
    const auto* g = find(r, "missing_by_group", "reading");
    ASSERT_NE(g, nullptr);
    EXPECT_NE(g->evidence.text.find("g3"), std::string::npos) << g->evidence.text;
    const auto* p = find(r, "missing_by_period", "level");
    ASSERT_NE(p, nullptr);
    EXPECT_NE(p->evidence.text.find("2024-03"), std::string::npos) << p->evidence.text;
    EXPECT_EQ(find(r, "missing_by_group", "other"), nullptr);
    sql(db, "CREATE TABLE nogroup AS SELECT range AS a FROM range(100)");
    const auto r2 = runOn(db, "nogroup");
    EXPECT_TRUE(std::any_of(r2.notApplicable.begin(), r2.notApplicable.end(), [](const std::string& s) { return s.find("missing_by_group") != std::string::npos; }));
}

TEST(Audit, ColumnsMissingTogetherAndNotAtRandom) {
    auto db = test::openMemoryDb();
    // lat/lon missing together; income missing mostly for segment 'B'
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range % 10 = 0 THEN NULL ELSE range * 0.01 END AS lat, CASE WHEN range % 10 = 0 THEN NULL ELSE range * 0.02 END AS lon, "
            "CASE WHEN range % 3 = 1 THEN 'B' ELSE 'A' END AS segment, CASE WHEN range % 3 = 1 AND range % 2 = 0 THEN NULL ELSE range END AS income, "
            "CASE WHEN range % 17 = 0 THEN NULL ELSE range END AS noise FROM range(1200)");
    audit::Options o;
    o.rules.roles["segment"] = rules::ColumnRole::Category;
    const auto r = runOn(db, "t", o);
    const auto* tog = find(r, "missing_together", "lat");
    ASSERT_NE(tog, nullptr);
    EXPECT_NEAR(number(*tog, "jaccard"), 1.0, 1e-12);
    EXPECT_EQ(find(r, "missing_together", "noise"), nullptr);
    const auto* mnar = find(r, "missing_not_at_random", "income");
    ASSERT_NE(mnar, nullptr);
    EXPECT_NE(mnar->evidence.text.find("segment = B"), std::string::npos) << mnar->evidence.text;
    EXPECT_EQ(find(r, "missing_not_at_random", "noise"), nullptr) << "clean: every 17th row, unrelated to segment";
}

TEST(Audit, PlaceholderTextsForMissingValues) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE range % 10 WHEN 0 THEN 'N/A' WHEN 1 THEN ' ' WHEN 2 THEN '?' ELSE 'city' || range END AS city, 'x' || range AS clean FROM range(100)");
    const auto r = runOn(db, "t");
    const auto* f = find(r, "placeholders", "city");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "rows"), 30);
    EXPECT_EQ(f->action.op, "clean.column");
    EXPECT_EQ(f->action.params.at("action"), "sentinel");
    EXPECT_NE(f->action.params.at("values").find("N/A"), std::string::npos);
    EXPECT_EQ(find(r, "placeholders", "clean"), nullptr);
}

TEST(Audit, RareCategories) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range = 5 THEN 'Rdee' WHEN range % 2 = 0 THEN 'Red' ELSE 'Blue' END AS colour, "
            "CASE WHEN range % 2 = 0 THEN 'yes' ELSE 'no' END AS flag, 'k' || (range % 4) AS kind FROM range(4000)");
    audit::Options o;
    for (const char* c : {"colour", "flag", "kind"}) o.rules.roles[c] = rules::ColumnRole::Category;
    const auto r = runOn(db, "t", o);
    const auto* f = find(r, "rare_categories", "colour");
    ASSERT_NE(f, nullptr);
    EXPECT_NE(f->evidence.text.find("\"Rdee\""), std::string::npos);
    EXPECT_EQ(find(r, "rare_categories", "kind"), nullptr);
}

TEST(Audit, InvalidAndFutureDates) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range % 25 = 0 THEN '31/02/2024 or so' ELSE CAST(DATE '2024-01-01' + range::INTEGER AS VARCHAR) END AS signup, "
            "TIMESTAMP '2025-06-01' + INTERVAL (range) DAY AS shipped, DATE '2020-01-01' + range::INTEGER AS created FROM range(400)");
    const auto r = runOn(db, "t");  // now = 2026-01-01
    const auto* bad = find(r, "invalid_dates", "signup");
    ASSERT_NE(bad, nullptr);
    EXPECT_EQ(number(*bad, "rows"), 16);
    const auto* fut = find(r, "future_dates", "shipped");
    ASSERT_NE(fut, nullptr);
    EXPECT_EQ(number(*fut, "rows"), 400 - 215);  // day 214 is 2026-01-01 00:00 itself, not after it
    EXPECT_EQ(find(r, "future_dates", "created"), nullptr);
}

TEST(Audit, NegativeValuesWhereTheNameSaysTheyCannotBe) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range = 7 THEN -3 ELSE range END AS order_count, range - 50 AS temperature, range AS age FROM range(100)");
    const auto r = runOn(db, "t");
    const auto* f = find(r, "negative_values", "order_count");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "rows"), 1);
    EXPECT_EQ(find(r, "negative_values", "temperature"), nullptr) << "clean: a temperature can be negative";
    EXPECT_EQ(find(r, "negative_values", "age"), nullptr) << "clean: no negatives";
    audit::Options o;
    o.rules.limits["order_count"] = {-10, 1e9};  // the user's limits decide
    EXPECT_EQ(find(runOn(db, "t", o), "negative_values", "order_count"), nullptr);
}

TEST(Audit, ExistingRulesBecomeFindingsOfTheirCategory) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range % 50 AS k, 'same' AS const_col, CASE WHEN range % 9 = 0 THEN -999 ELSE range END AS value FROM range(200)");
    sql(db, "INSERT INTO t SELECT * FROM t LIMIT 5");
    const auto r = runOn(db, "t");
    const auto* dup = find(r, "duplicate_rows");
    ASSERT_NE(dup, nullptr);
    EXPECT_EQ(dup->category, "structure");
    EXPECT_EQ(dup->action.op, "suggestion.apply");
    ASSERT_NE(find(r, "constant_columns", "const_col"), nullptr);
    const auto* sent = find(r, "sentinels", "value");
    ASSERT_NE(sent, nullptr);
    EXPECT_EQ(sent->category, "validity");
}

TEST(Audit, LargeTablesUseASeededSampleAndSayIt) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS a, range AS a_copy, CAST(range AS VARCHAR) AS num_text FROM range(5000)");
    audit::Options o;
    o.sampleRows = 1000;
    const auto r1 = runOn(db, "t", o);
    const auto* f = find(r1, "inferred_types", "num_text");
    ASSERT_NE(f, nullptr);
    EXPECT_TRUE(f->evidence.sampled);
    EXPECT_EQ(f->evidence.seed, o.seed);
    EXPECT_EQ(f->evidence.rowsUsed, 1000u);
    EXPECT_NE(f->evidence.method.find("seed"), std::string::npos);
    EXPECT_LE(f->confidence, 0.9);
    // the sample table is gone afterwards
    EXPECT_FALSE(queryInt64(db.conn, "SELECT count(*) FROM \"__eda_audit_sample\"").isOk());
}

TEST(Audit, CancelGivesAPartialResult) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS a FROM range(100)");
    CancellationToken token;
    ExecuteOptions ex;
    ex.token = &token;
    int calls = 0;
    auto r = audit::run(db.conn, describe(db, "t"), {}, ex, [&](const std::string&, double, const std::vector<audit::Finding>&) {
        if (++calls == 2) token.requestCancel();
    });
    ASSERT_TRUE(r.isOk());
    EXPECT_FALSE(r->complete);
    EXPECT_EQ(calls, 2);
}

// ---- W2b: consistency, distributions, relationships

TEST(Audit, EndBeforeStartAndPartAboveTotal) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT DATE '2024-01-01' + range::INTEGER AS start_date, DATE '2024-01-01' + range::INTEGER + CASE WHEN range % 50 = 0 THEN -3 ELSE 5 END AS end_date, "
            "range + 100 AS total_amount, CASE WHEN range = 7 THEN range + 500 ELSE range END AS part_amount, range * 3 AS other FROM range(500)");
    const auto r = runOn(db, "t");
    const auto* se = find(r, "cross_field", "end_date");
    ASSERT_NE(se, nullptr);
    EXPECT_EQ(number(*se, "rows"), 10);
    const auto* pt = find(r, "cross_field", "part_amount");
    ASSERT_NE(pt, nullptr);
    EXPECT_EQ(number(*pt, "rows"), 1);
    EXPECT_EQ(find(r, "cross_field", "other"), nullptr) << "clean: often above the total, so not a part";
    sql(db, "CREATE TABLE ok AS SELECT DATE '2024-01-01' + range::INTEGER AS start_date, DATE '2024-01-02' + range::INTEGER AS end_date FROM range(100)");
    EXPECT_EQ(find(runOn(db, "ok"), "cross_field"), nullptr);
}

TEST(Audit, RowsOutOfTimeOrderPerGroup) {
    auto db = test::openMemoryDb();
    // group a in order; group b has 3 rows stepping back
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range % 2 = 0 THEN 'a' ELSE 'b' END AS machine, "
            "TIMESTAMP '2024-01-01' + INTERVAL (CASE WHEN range IN (41, 81, 121) THEN range - 30 ELSE range END) MINUTE AS ts, range * 1.0 AS v FROM range(200)");
    audit::Options o;
    o.rules.roles["machine"] = rules::ColumnRole::Group;
    o.rules.roles["ts"] = rules::ColumnRole::Timestamp;
    const auto res_f = runOn(db, "t", o);
    const auto* f = find(res_f, "time_order");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "rows"), 3);
    sql(db, "CREATE TABLE ok AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (range) MINUTE AS ts, range AS v FROM range(100)");
    audit::Options o2;
    o2.rules.roles["ts"] = rules::ColumnRole::Timestamp;
    EXPECT_EQ(find(runOn(db, "ok", o2), "time_order"), nullptr);
}

TEST(Audit, TwoUnitsInOneColumn) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range % 10 = 0 THEN (1.5 + (range % 7) * 0.1) * 1000 ELSE 1.5 + (range % 7) * 0.1 END AS length_m, "
            "1 + range * 0.37 AS spread FROM range(1000)");
    const auto r = runOn(db, "t");
    const auto* f = find(r, "unit_mix", "length_m");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "factor"), 1000);
    EXPECT_EQ(f->action.params.at("action"), "unit");
    EXPECT_EQ(find(r, "unit_mix", "spread"), nullptr) << "clean: 1 to 371 is one continuous scale";
}

TEST(Audit, TailsPeaksZerosAndOutliers) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT "
            "CASE WHEN range % 2 = 0 THEN 10 + (range % 13) * 0.1 ELSE 50 + (range % 11) * 0.1 END AS two_peaks, "
            "CASE WHEN range % 3 = 0 THEN 0 ELSE 1 + range % 17 END AS zeroes, "
            "CASE WHEN range % 200 = 0 THEN 1000.0 ELSE (range % 37) * 1.0 END AS spiky, "
            "(range % 101) * 1.0 AS uniform FROM range(4000)");
    const auto r = runOn(db, "t");
    EXPECT_NE(find(r, "multimodal", "two_peaks"), nullptr);
    const auto* z = find(r, "zero_inflation", "zeroes");
    ASSERT_NE(z, nullptr);
    EXPECT_NEAR(number(*z, "zero_share"), 1334.0 / 4000, 1e-9);
    EXPECT_NE(find(r, "heavy_tails", "spiky"), nullptr);
    const auto* o = find(r, "outliers", "spiky");
    ASSERT_NE(o, nullptr);
    EXPECT_EQ(number(*o, "iqr_rows"), 20);
    EXPECT_EQ(o->action.params.at("action"), "outlier_flag");
    for (const char* check : {"multimodal", "zero_inflation", "heavy_tails", "outliers"}) EXPECT_EQ(find(r, check, "uniform"), nullptr) << check;
}

TEST(Audit, OutliersArePerGroup) {
    auto db = test::openMemoryDb();
    // 5 is normal for group a and an outlier in group b (whose values are near 100)
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range < 1000 THEN 'a' ELSE 'b' END AS machine, "
            "CASE WHEN range < 1000 THEN (range % 10) * 1.0 WHEN range IN (1500, 1600, 1700, 1800, 1900, 1950, 1960, 1970, 1980, 1990) THEN 5.0 ELSE 100 + (range % 10) * 1.0 END AS v FROM range(2000)");
    audit::Options o;
    o.rules.roles["machine"] = rules::ColumnRole::Group;
    const auto res_f = runOn(db, "t", o);
    const auto* f = find(res_f, "outliers", "v");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "iqr_rows"), 10);
    EXPECT_NE(f->title.find("per machine"), std::string::npos);
}

TEST(Audit, ManySmallCategoryLevels) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range % 10 < 8 THEN 'main' || (range % 2) ELSE 'rare' || (range % 97) END AS product, "
            "CASE WHEN range % 2 = 0 THEN 'x' ELSE 'y' END AS clean FROM range(5000)");
    audit::Options o;
    o.rules.roles["product"] = rules::ColumnRole::Category;
    o.rules.roles["clean"] = rules::ColumnRole::Category;
    const auto r = runOn(db, "t", o);
    const auto* f = find(r, "rare_category_share", "product");
    ASSERT_NE(f, nullptr);
    EXPECT_NEAR(number(*f, "share"), 0.2, 0.01);
    EXPECT_EQ(find(r, "rare_category_share", "clean"), nullptr);
}

TEST(Audit, AssociationMatrixRedundantPairsVifAndTargetInformation) {
    auto db = test::openMemoryDb();
    // x2 = monotone transform of x1 (Spearman 1, Pearson < 0.98); x3 = x1 + x4 exactly-ish (VIF); region -> zone (V = 1);
    // y depends on x1 (target)
    sql(db, "CREATE TABLE t AS SELECT range * 1.0 AS x1, exp(range / 400.0) AS x2, range * 1.0 + ((range * 7919) % 101) * 1.0 + ((range * 31) % 7) * 1.0 AS x3, "
            "((range * 7919) % 101) * 1.0 AS x4, 'r' || (range % 6) AS region, CASE WHEN range % 6 < 3 THEN 'north' ELSE 'south' END AS zone, "
            "range * 2.0 + (range % 5) AS y FROM range(2000)");
    audit::Options o;
    for (const char* c : {"x1", "x2", "x3", "x4"}) o.rules.roles[c] = rules::ColumnRole::Measure;
    o.rules.roles["region"] = rules::ColumnRole::Category;
    o.rules.roles["zone"] = rules::ColumnRole::Category;
    o.rules.roles["y"] = rules::ColumnRole::Target;
    const auto r = runOn(db, "t", o);
    const auto assoc = [&](const std::string& a, const std::string& b, const std::string& m) {
        for (const auto& x : r.associations)
            if (x.method == m && ((x.a == a && x.b == b) || (x.a == b && x.b == a))) return x.value;
        return std::nan("");
    };
    EXPECT_NEAR(assoc("x1", "x2", "spearman"), 1.0, 1e-9);
    EXPECT_LT(assoc("x1", "x2", "pearson"), 0.98);
    EXPECT_NEAR(assoc("region", "zone", "cramers_v"), 1.0, 1e-9);
    EXPECT_GT(assoc("x1", "region", "correlation_ratio"), 0);
    EXPECT_GT(assoc("x1", "y", "mutual_information"), assoc("x4", "y", "mutual_information"));
    const auto* red = find(r, "redundant_pairs", "zone");
    ASSERT_NE(red, nullptr);
    EXPECT_NE(red->evidence.text.find("Keep"), std::string::npos);
    const auto* vif = find(r, "multicollinearity");
    ASSERT_NE(vif, nullptr);
    EXPECT_GT(number(*vif, "max_vif"), 10);
    const auto* ti = find(r, "target_information");
    ASSERT_NE(ti, nullptr);
    EXPECT_NE(ti->columns.front(), "x4") << ti->evidence.text;  // x1, x2 (same deciles) and x3 tell the most
    // clean: two independent numbers, no target
    sql(db, "CREATE TABLE ok AS SELECT range * 1.0 AS a, ((range * 7919) % 101) * 1.0 AS b, ((range * 104729) % 97) * 1.0 AS c FROM range(2000)");
    const auto r2 = runOn(db, "ok");
    EXPECT_EQ(find(r2, "redundant_pairs"), nullptr);
    EXPECT_EQ(find(r2, "multicollinearity"), nullptr);
    EXPECT_EQ(find(r2, "target_information"), nullptr);
}

// ---- W2c: target and leakage, time series, text, privacy, drift

TEST(Audit, TargetTaskDriftAndLeakage) {
    auto db = test::openMemoryDb();
    // churn: classes; refund_flag copies the target; ticket ids start with the class letter; closed_at after ts;
    // the churn share jumps in the last months
    sql(db, "CREATE TABLE t AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (range) HOUR AS ts, "
            "CASE WHEN range > 2400 THEN (CASE WHEN range % 3 = 0 THEN 'no' ELSE 'yes' END) ELSE (CASE WHEN range % 5 = 0 THEN 'yes' ELSE 'no' END) END AS churn, "
            "TIMESTAMP '2024-01-01' + INTERVAL (range + 48) HOUR AS closed_at, "
            "((range * 7919) % 97) * 1.0 AS visits, range % 13 AS plan FROM range(3000)");
    sql(db, "ALTER TABLE t ADD COLUMN refund_flag VARCHAR");
    sql(db, "UPDATE t SET refund_flag = CASE WHEN churn = 'yes' THEN 'R' ELSE 'K' END");
    sql(db, "ALTER TABLE t ADD COLUMN ticket_id VARCHAR");
    sql(db, "UPDATE t SET ticket_id = upper(left(churn, 1)) || '-' || CAST(epoch(ts) AS BIGINT)");
    audit::Options o;
    o.rules.roles["ts"] = rules::ColumnRole::Timestamp;
    o.rules.roles["churn"] = rules::ColumnRole::Target;
    o.rules.roles["refund_flag"] = rules::ColumnRole::Category;
    o.rules.roles["ticket_id"] = rules::ColumnRole::Id;
    o.rules.roles["plan"] = rules::ColumnRole::Category;
    const auto r = runOn(db, "t", o);
    const auto* task = find(r, "task_type", "churn");
    ASSERT_NE(task, nullptr);
    EXPECT_NE(task->title.find("Classification"), std::string::npos);
    EXPECT_NE(find(r, "target_drift", "ts"), nullptr) << "the class share changes over time";
    EXPECT_NE(find(r, "leakage_suspects", "refund_flag"), nullptr) << "Cramér's V 1 with the target";
    EXPECT_NE(find(r, "leakage_suspects", "ticket_id"), nullptr) << "the first character encodes the target";
    EXPECT_NE(find(r, "leakage_suspects", "closed_at"), nullptr) << "recorded after the row's time";
    EXPECT_EQ(find(r, "leakage_suspects", "visits"), nullptr);
    EXPECT_EQ(find(r, "leakage_suspects", "plan"), nullptr);
    const auto* lk = find(r, "leakage_suspects", "refund_flag");
    EXPECT_EQ(lk->severity, "critical");
    EXPECT_EQ(lk->action.params.at("action"), "drop_column");
    // no target: the category is not applicable
    sql(db, "CREATE TABLE nt AS SELECT range AS a FROM range(100)");
    const auto r2 = runOn(db, "nt");
    EXPECT_TRUE(std::any_of(r2.notApplicable.begin(), r2.notApplicable.end(), [](const std::string& s) { return s.rfind("target_leakage", 0) == 0; }));
}

TEST(Audit, RepeatedInputsAcrossRows) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range % 50 AS a, (range % 50) * 2 AS b, CASE WHEN range % 2 = 0 THEN 'x' ELSE 'y' END AS y FROM range(1000)");
    audit::Options o;
    o.rules.roles["y"] = rules::ColumnRole::Target;
    const auto r = runOn(db, "t", o);
    const auto* f = find(r, "repeated_inputs");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(number(*f, "rows"), 1000);
    sql(db, "CREATE TABLE ok AS SELECT range AS a, range * 3 AS b, CASE WHEN range % 2 = 0 THEN 'x' ELSE 'y' END AS y FROM range(1000)");
    EXPECT_EQ(find(runOn(db, "ok", o), "repeated_inputs"), nullptr);
}

TEST(Audit, TimeSeriesFrequencyStationaritySeasonalityChangeAndLag) {
    auto db = test::openMemoryDb();
    // hourly; temp has a daily cycle; level jumps by 50 at hour 1500; driver leads load by 3 hours
    sql(db, "CREATE TABLE t AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (range) HOUR AS ts, "
            "20 + 5 * sin(2 * pi() * range / 24) + ((range * 7919) % 11) * 0.05 AS temp, "
            "CASE WHEN range < 1500 THEN 10 ELSE 60 END + ((range * 104729) % 13) * 0.1 AS level, "
            "sin(range / 7.0) + cos(range / 3.1) AS driver, "
            "sin((range - 3) / 7.0) + cos((range - 3) / 3.1) + ((range * 31) % 7) * 0.01 AS load, "
            "(hash(range) % 101) * 1.0 AS noise FROM range(3000)");
    audit::Options o;
    o.rules.roles["ts"] = rules::ColumnRole::Timestamp;
    o.rules.roles["load"] = rules::ColumnRole::Target;
    const auto r = runOn(db, "t", o);
    const auto* fr = find(r, "frequency", "ts");
    ASSERT_NE(fr, nullptr);
    EXPECT_EQ(number(*fr, "median_interval_s"), 3600);
    EXPECT_EQ(fr->severity, "info");
    const auto* se = find(r, "seasonality", "temp");
    ASSERT_NE(se, nullptr);
    EXPECT_EQ(number(*se, "period_s"), 24 * 3600);
    ASSERT_NE(find(r, "stationarity", "level"), nullptr);
    const auto* cp = find(r, "change_points", "level");
    ASSERT_NE(cp, nullptr);
    EXPECT_NE(cp->evidence.text.find("2024-03-03"), std::string::npos) << cp->evidence.text;  // hour 1500 = 2 March 12:00 → bucket in early March
    const auto* lag = find(r, "lagged_target", "driver");
    ASSERT_NE(lag, nullptr);
    EXPECT_EQ(number(*lag, "lag_s"), 3 * 3600);
    for (const char* check : {"seasonality", "change_points", "trend"}) EXPECT_EQ(find(r, check, "noise"), nullptr) << check;
}

TEST(Audit, TextLengthRepeatsScriptsAndEmptyTexts) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT CASE WHEN range % 4 = 0 THEN 'Package arrived damaged, please refund' "
            "WHEN range % 4 = 1 THEN 'Посылка пришла повреждённой, верните деньги ' || range WHEN range % 4 = 2 THEN '' ELSE 'ok' END AS message, "
            "'Customer ' || range || ' asked about invoice number ' || (range * 7) AS note FROM range(400)");
    audit::Options o;
    o.rules.roles["message"] = rules::ColumnRole::Text;
    o.rules.roles["note"] = rules::ColumnRole::Text;
    const auto r = runOn(db, "t", o);
    ASSERT_NE(find(r, "length", "message"), nullptr);
    ASSERT_NE(find(r, "duplicate_texts", "message"), nullptr);
    ASSERT_NE(find(r, "empty_texts", "message"), nullptr);
    const auto* lang = find(r, "language_hint", "message");
    ASSERT_NE(lang, nullptr);
    EXPECT_NE(lang->title.find("Cyrillic"), std::string::npos) << lang->title;
    EXPECT_EQ(find(r, "duplicate_texts", "note"), nullptr);
    EXPECT_EQ(find(r, "empty_texts", "note"), nullptr);
    const auto* l2 = find(r, "language_hint", "note");
    ASSERT_NE(l2, nullptr);
    EXPECT_EQ(l2->severity, "info");
}

TEST(Audit, PersonalDataIsFoundAndNeverQuoted) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT 'user' || range || '@example.org' AS contact, "
            "'Card 4111 1111 1111 1111 used for order ' || range AS memo, "
            "'Ref 1234 5678 9012 3456' AS fake_card, "
            "'order ' || range AS clean, 'Person ' || range AS customer_name FROM range(200)");
    const auto r = runOn(db, "t");
    const auto* mail = find(r, "personal_data", "contact");
    ASSERT_NE(mail, nullptr);
    EXPECT_NE(mail->evidence.text.find("e-mail"), std::string::npos);
    EXPECT_EQ(mail->evidence.text.find("@example.org"), std::string::npos) << "no value in the evidence";
    EXPECT_EQ(mail->action.op, "clean.column");
    EXPECT_EQ(mail->action.params.at("action"), "mask");
    const auto* card = find(r, "personal_data", "memo");
    ASSERT_NE(card, nullptr);
    EXPECT_NE(card->evidence.text.find("payment card"), std::string::npos);
    EXPECT_EQ(card->evidence.text.find("4111"), std::string::npos);
    EXPECT_EQ(find(r, "personal_data", "fake_card"), nullptr) << "fails the Luhn check";
    EXPECT_EQ(find(r, "personal_data", "clean"), nullptr);
    ASSERT_NE(find(r, "personal_data", "customer_name"), nullptr) << "a name column";
}

TEST(Audit, DriftAgainstAReferenceVersion) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE ref AS SELECT ((range % 100) * 1.0)::DOUBLE AS amount, CASE WHEN range % 2 = 0 THEN 'a' ELSE 'b' END AS kind, range % 7 AS stable FROM range(4000)");
    sql(db, "CREATE TABLE cur AS SELECT ((range % 100) * 1.0 + 40)::DOUBLE AS amount, CASE WHEN range % 2 = 0 THEN 'a' ELSE 'b' END AS kind, range % 7 AS stable, 1 AS extra FROM range(4000)");
    audit::Options o;
    const auto refInfo = describe(db, "ref");
    o.compareRelation = refInfo.relation;
    o.compareColumns = refInfo.columns;
    o.compareName = "last month";
    const auto r = runOn(db, "cur", o);
    const auto* sh = find(r, "distribution_shift", "amount");
    std::string ids;
    for (const auto& x : r.findings) ids += x.id + "; ";
    for (const auto& x : r.notApplicable) ids += x + "; ";
    ASSERT_NE(sh, nullptr) << ids;
    EXPECT_GE(number(*sh, "psi"), 0.25);
    EXPECT_NE(sh->title.find("last month"), std::string::npos);
    ASSERT_NE(find(r, "schema_change", "extra"), nullptr);
    EXPECT_EQ(find(r, "distribution_shift", "stable"), nullptr);
    EXPECT_EQ(find(r, "distribution_shift", "kind"), nullptr);
    // without a reference
    const auto r2 = runOn(db, "cur");
    EXPECT_TRUE(std::any_of(r2.notApplicable.begin(), r2.notApplicable.end(), [](const std::string& s) { return s.rfind("drift", 0) == 0; }));
}

TEST(Audit, UsesTheDataChecksTheAppAlreadyRan) {
    auto db = test::openMemoryDb();
    sql(db, "CREATE TABLE t AS SELECT range AS a FROM range(100)");
    rules::RuleRun run;
    rules::Suggestion s;
    s.id = "sg_0000000000000001";
    s.kind = "missing_values";
    s.severity = "warning";
    s.column = "a";
    s.title = "Missing values in a";
    s.evidence = "planted";
    s.action = "flag_rows";
    s.predicateTemplate = "a IS NULL";
    s.rowsAffected = 10;
    s.rowsUsed = 100;
    run.suggestions.push_back(s);
    audit::Options o;
    o.precomputedRules = &run;
    const auto r = runOn(db, "t", o);
    const auto* f = find(r, "missing_per_column", "a");
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->evidence.text, "planted");
    EXPECT_DOUBLE_EQ(f->affectedShare, 0.1);
}
