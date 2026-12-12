// v1.2c: labelling rules and reviews (src/data/transform/LabelRules): golden votes, the report against
// plain SQL counts on the labelled dataset, the order of the review queue, and decisions that are never
// put on another row.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/LabelRules.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

std::int64_t I(test::DbFixture& f, const std::string& sql) {
    auto r = queryInt64(f.conn, sql);
    if (!r.isOk()) ADD_FAILURE() << r.status().toString() << " in " << sql;
    return r.isOk() ? *r : -1;
}
std::string S(test::DbFixture& f, const std::string& sql) {
    auto r = queryString(f.conn, sql);
    if (!r.isOk()) ADD_FAILURE() << r.status().toString() << " in " << sql;
    return r.isOk() ? *r : std::string();
}

// A table from a SELECT, with its real columns.
DatasetInfo table(test::DbFixture& f, const std::string& name, const std::string& select) {
    const Status st = executeStatement(f.conn, "CREATE OR REPLACE TABLE " + name + " AS " + select);
    EXPECT_TRUE(st.isOk()) << st.toString() << " / " << select;
    DatasetInfo d;
    d.name = name;
    d.relation = name;
    const std::int64_t n = I(f, "SELECT count(*) FROM (DESCRIBE " + name + ")");
    for (std::int64_t i = 0; i < n; ++i) {
        const std::string at = " FROM (DESCRIBE " + name + ") LIMIT 1 OFFSET " + std::to_string(i);
        d.columns.push_back({S(f, "SELECT column_name" + at), S(f, "SELECT column_type" + at)});
    }
    return d;
}

LabelRule values(const std::string& name, const std::string& column, std::vector<std::string> v, const std::string& label) {
    return {name, "values", column, std::move(v), {}, {}, label};
}
LabelRule pattern(const std::string& name, const std::string& column, const std::string& p, const std::string& label) {
    return {name, "pattern", column, {}, p, {}, label};
}
LabelRule sql(const std::string& name, const std::string& condition, const std::string& label) {
    return {name, "sql", {}, {}, {}, condition, label};
}

DatasetInfo label(test::DbFixture& f, const std::string& name, const std::vector<LabelRule>& rules, const DatasetInfo& base) {
    const Status st = checkLabelRules(f.conn, rules, base);
    EXPECT_TRUE(st.isOk()) << st.toString();
    auto select = labelRulesSelectSql(rules, base);
    EXPECT_TRUE(select.isOk()) << select.status().toString();
    return table(f, name, select ? *select : "SELECT 1 AS x");
}
DatasetInfo review(test::DbFixture& f, const std::string& name, const std::vector<ReviewDecision>& d, const DatasetInfo& base) {
    auto select = reviewSelectSql(d, base);
    EXPECT_TRUE(select.isOk()) << select.status().toString();
    return table(f, name, select ? *select : "SELECT 1 AS x");
}

DatasetInfo tickets(test::DbFixture& f) {
    return table(f, "tickets",
                 "SELECT * FROM (VALUES (1, 'Parcel is late', 7, 1.5), (2, 'Wrong invoice for a parcel', 8, 2.5), (3, 'Invoice missing', 8, 3.5), "
                 "(4, 'Hello', 9, 4.5), (5, NULL, NULL, 'nan'::DOUBLE), (6, 'PARCEL lost, it''s gone', 7, 6.5)) t(id, note, code, score)");
}
std::vector<LabelRule> ticketRules() {
    return {pattern("parcel", "note", "\\bparcel\\b", "delivery"), pattern("invoice", "note", "invoice", "billing"),
            values("code 8", "code", {"8", "80"}, "billing"), sql("id six", "id = 6 AND note LIKE '%it''s%'", "delivery")};
}

}  // namespace

TEST(LabelRules, MajorityMarginAndNames) {
    auto f = test::openMemoryDb();
    const DatasetInfo base = tickets(f);
    const DatasetInfo out = label(f, "out", ticketRules(), base);
    EXPECT_EQ(S(f, "SELECT string_agg(concat_ws('|', id, coalesce(weak_label, '-'), coalesce(weak_margin::DECIMAL(4,2)::VARCHAR, '-'), "
                   "coalesce(weak_rules, '-'), coalesce(final_label, '-')), chr(10) ORDER BY rowid) FROM out"),
              "1|delivery|1.00|parcel: delivery|delivery\n"
              "2|billing|0.33|parcel: delivery; invoice: billing; code 8: billing|billing\n"
              "3|billing|1.00|invoice: billing; code 8: billing|billing\n"
              "4|-|-|-|-\n"
              "5|-|-|-|-\n"
              "6|delivery|1.00|parcel: delivery; id six: delivery|delivery");
    ASSERT_EQ(out.columns.size(), base.columns.size() + 4);
    EXPECT_TRUE(hasRuleLabels(out));
    EXPECT_FALSE(hasRuleLabels(base));

    // a tie has no winner, and the columns of the first run are replaced
    const DatasetInfo again = label(f, "again", {pattern("a", "note", "parcel", "x"), pattern("b", "note", "invoice", "y")}, out);
    EXPECT_EQ(again.columns.size(), out.columns.size());
    EXPECT_EQ(S(f, "SELECT coalesce(weak_label, 'none') || weak_margin::INTEGER FROM again WHERE id = 2"), "none0");

    // one rule, a column that looks like an internal one, and a view (a linked file) as the base
    ASSERT_TRUE(executeStatement(f.conn, "CREATE VIEW linked AS SELECT id, note, 5 AS _lr_v0 FROM tickets").isOk());
    DatasetInfo view = base;
    view.relation = "linked";
    view.columns = {{"id", "INTEGER"}, {"note", "VARCHAR"}, {"_lr_v0", "INTEGER"}};
    label(f, "one", {values("five", "_lr_v0", {"5.0"}, "it's")}, view);
    EXPECT_EQ(I(f, "SELECT count(*) FROM one WHERE weak_label = 'it''s' AND _lr_v0 = 5 AND weak_margin = 1"), 6);
}

TEST(LabelRules, ReportMatchesPlainSql) {
    auto f = test::openMemoryDb();
    const DatasetInfo base = table(f, "big",
                                   "SELECT range AS id, range % 7 AS a, (range * 31) % 11 AS b, CASE WHEN range % 5 = 0 THEN 'x' WHEN range % 5 = 1 "
                                   "THEN 'other' END AS reviewed_label FROM range(20000)");
    const std::vector<LabelRule> rules = {values("r0", "a", {"0", "1", "2"}, "x"), sql("r1", "b < 4", "y"), sql("r2", "a = 2 OR b = 9", "x"),
                                          sql("r3", "id % 3 = 0", "z"), sql("r4", "id < 0", "y")};
    const std::vector<std::string> votes = {"a IN (0, 1, 2)", "b < 4", "(a = 2 OR b = 9)", "id % 3 = 0", "id < 0"};
    auto rep = labelRuleReport(f.conn, rules, base);
    ASSERT_TRUE(rep.isOk()) << rep.status().toString();
    label(f, "out", rules, base);

    const auto count = [&](const std::string& where) { return std::uint64_t(I(f, "SELECT count(*) FROM out WHERE " + where)); };
    EXPECT_EQ(rep->rows, 20000u);
    EXPECT_EQ(rep->covered, count("weak_rules IS NOT NULL"));
    EXPECT_EQ(rep->tied, count("weak_margin = 0"));
    EXPECT_EQ(rep->conflicted, count("weak_margin < 1"));
    EXPECT_GT(rep->tied, 0u);
    EXPECT_GT(rep->conflicted, rep->tied);
    EXPECT_EQ(rep->judged, count("weak_label IS NOT NULL AND reviewed_label IS NOT NULL"));
    EXPECT_EQ(rep->correct, count("weak_label = reviewed_label"));
    EXPECT_EQ(count("final_label IS DISTINCT FROM coalesce(reviewed_label, weak_label)"), 0u);
    ASSERT_EQ(rep->labels.size(), 3u);
    for (const auto& [l, n] : rep->labels) EXPECT_EQ(n, count("weak_label = '" + l + "'")) << l;
    for (std::size_t i = 0; i < rules.size(); ++i) {
        std::string any = "false", against = "false";
        for (std::size_t j = 0; j < rules.size(); ++j) {
            if (i == j) continue;
            const std::string both = votes[i] + " AND " + votes[j];
            const bool differ = rules[i].label != rules[j].label;
            EXPECT_EQ(rep->overlap[i][j], count(both)) << i << j;
            EXPECT_EQ(rep->conflict[i][j], differ ? count(both) : 0u) << i << j;
            any += " OR " + votes[j];
            if (differ) against += " OR " + votes[j];
        }
        EXPECT_EQ(rep->rules[i].votes, count(votes[i])) << i;
        EXPECT_EQ(rep->rules[i].overlaps, count(votes[i] + " AND (" + any + ")")) << i;
        EXPECT_EQ(rep->rules[i].conflicts, count(votes[i] + " AND (" + against + ")")) << i;
        EXPECT_EQ(rep->rules[i].judged, count(votes[i] + " AND reviewed_label IS NOT NULL")) << i;
        EXPECT_EQ(rep->rules[i].correct, count(votes[i] + " AND reviewed_label = '" + rules[i].label + "'")) << i;
    }
}

TEST(LabelRules, RefusedRulesSayWhy) {
    auto f = test::openMemoryDb();
    const DatasetInfo base = tickets(f);
    const auto refused = [&](std::vector<LabelRule> rules, const std::string& part, const DatasetInfo& on) {
        const Status st = checkLabelRules(f.conn, rules, on);
        EXPECT_FALSE(st.isOk()) << part;
        EXPECT_NE(st.message().find(part), std::string::npos) << st.message();
    };
    refused({}, "at least one rule", base);
    refused({values("a", "code", {"1"}, "x"), values("A", "code", {"2"}, "x")}, "two rules", base);
    refused({values("a", "code", {"1"}, " ")}, "enter the label", base);
    refused({values("a", "code", {"1) OR (true"}, "x")}, "not a number", base);
    refused({values("a", "code", {}, "x")}, "at least one value", base);
    refused({values("a", "nope", {"1"}, "x")}, "no column", base);
    refused({pattern("a", "code", "1", "x")}, "not a text", base);
    refused({pattern("a", "note", "(", "x")}, "'a'", base);
    refused({sql("a", "true) FROM secret --", "x")}, "parenthesis", base);
    refused({sql("a", "random() < 0.5", "x")}, "random()", base);
    refused({sql("a", "nope = 1", "x")}, "'a'", base);
    refused({LabelRule{"a", "magic", "note", {}, {}, {}, "x"}}, "unknown kind", base);
    refused(std::vector<LabelRule>(kMaxLabelRules + 1, sql("a", "true", "x")), "at most", base);
    refused({sql("a", "true", "x")}, "'final_label'", table(f, "own", "SELECT 1 AS id, 'mine' AS Final_Label"));
    refused({sql("a", "true", "x")}, "not a text", table(f, "own2", "SELECT 1 AS id, 2 AS reviewed_label"));
    EXPECT_FALSE(labelRuleReport(f.conn, {sql("a", "max(id) = 1", "x")}, base).isOk());
}

TEST(LabelRules, QueueShowsTheMostUncertainRowsFirst) {
    auto f = test::openMemoryDb();
    const DatasetInfo base = table(f, "grouped",
                                   "SELECT * FROM (VALUES (1, 'a', 0, 0.1), (2, 'a', 0, 0.9), (3, 'a', 0, 0.2), (4, 'b', 0, 0.3), (5, 'a b', 0, 0.4), "
                                   "(6, 'a a2 b', -1, 0.5), (7, 'zzz', -1, 0.6)) t(id, note, text_group, text_outlier)");
    const std::vector<LabelRule> rules = {pattern("a", "note", "\\ba\\b", "A"), pattern("a2", "note", "a2", "A"), pattern("b", "note", "\\bb\\b", "B")};
    const DatasetInfo out = label(f, "out", rules, base);
    auto queue = reviewQueue(f.conn, out, 10);
    ASSERT_TRUE(queue.isOk()) << queue.status().toString();
    std::string order;
    for (const auto& i : queue->items) order += std::to_string(i.row + 1) + i.reason + " ";
    EXPECT_EQ(order, "5conflict 6conflict 4group 7none 2agree 3agree 1agree ");
    EXPECT_EQ(queue->open, 7u);
    EXPECT_EQ(queue->reviewed, 0u);
    EXPECT_EQ(queue->labels, (std::vector<std::string>{"A", "B"}));
    ASSERT_EQ(queue->items.size(), 7u);
    const ReviewItem& odd = queue->items[2];
    EXPECT_EQ(odd.weakLabel + odd.groupLabel, "BA");
    EXPECT_EQ(odd.rules, "b: B");
    EXPECT_EQ(odd.values, (std::vector<std::pair<std::string, std::string>>{{"id", "4"}, {"note", "b"}}));
    EXPECT_EQ(queue->items[3].margin, -1);
    auto two = reviewQueue(f.conn, out, 2);
    ASSERT_TRUE(two.isOk());
    EXPECT_EQ(two->items.size(), 2u);
    EXPECT_FALSE(reviewQueue(f.conn, base, 10).isOk());

    // a reviewed row leaves the queue, wins over the rules and counts for their accuracy
    const std::vector<ReviewDecision> decisions = {{4, odd.check, "wrong row"}, {3, odd.check, "A"}, {99, odd.check, "A"}};
    const DatasetInfo done = review(f, "done", decisions, out);
    EXPECT_EQ(S(f, "SELECT string_agg(coalesce(reviewed_label, '-') || coalesce(final_label, '-'), ' ' ORDER BY rowid) FROM done"),
              "-A -A -A AA -- -A --");
    auto stale = staleDecisions(f.conn, decisions, out);
    ASSERT_TRUE(stale.isOk()) << stale.status().toString();
    EXPECT_EQ(*stale, 2u);
    auto next = reviewQueue(f.conn, done, 10);
    ASSERT_TRUE(next.isOk()) << next.status().toString();
    EXPECT_EQ(next->open, 6u);
    EXPECT_EQ(next->reviewed, 1u);
    auto rep = labelRuleReport(f.conn, rules, done);
    ASSERT_TRUE(rep.isOk());
    EXPECT_EQ(rep->rules[2].judged, 1u);
    EXPECT_EQ(rep->rules[2].correct, 0u);

    // the checksum does not depend on the label columns, so new rules keep the review and it can be removed
    const DatasetInfo rerun = label(f, "rerun", {pattern("b", "note", "b", "C")}, done);
    EXPECT_EQ(S(f, "SELECT weak_label || final_label FROM rerun WHERE id = 4"), "CA");
    review(f, "undone", {{3, odd.check, ""}}, rerun);
    EXPECT_EQ(S(f, "SELECT coalesce(reviewed_label, '-') || final_label FROM undone WHERE id = 4"), "-C");
}

TEST(LabelRules, RowChecksumIgnoresOnlyLastDigitsAndTheTimeZone) {
    auto f = test::openMemoryDb();
    const std::vector<LabelRule> rules = {sql("all", "true", "x")};
    const auto checkOf = [&](const std::string& select) {
        const DatasetInfo out = label(f, "out", rules, table(f, "t", select));
        auto queue = reviewQueue(f.conn, out, 1);
        EXPECT_TRUE(queue.isOk()) << queue.status().toString();
        return queue && !queue->items.empty() ? queue->items[0].check : std::string();
    };
    const std::string at = ", TIMESTAMPTZ '2024-01-01 00:00:00+00' AS t";
    const std::string row = checkOf("SELECT 'ab' AS a, 'c' AS b, 1234.565::DOUBLE AS v" + at);
    ASSERT_EQ(row.size(), 32u);
    EXPECT_EQ(row, checkOf("SELECT 'ab' AS a, 'c' AS b, 1234.5649999999998::DOUBLE AS v, TIMESTAMPTZ '2024-01-01 01:00:00+01' AS t"));
    EXPECT_NE(row, checkOf("SELECT 'a' AS a, 'bc' AS b, 1234.565::DOUBLE AS v" + at));
    EXPECT_NE(row, checkOf("SELECT 'ab' AS a, 'c' AS b, 1234.6::DOUBLE AS v" + at));
    EXPECT_NE(row, checkOf("SELECT 'ab' AS a, NULL::VARCHAR AS b, 1234.565::DOUBLE AS v" + at));
    ASSERT_TRUE(executeStatement(f.conn, "SET TimeZone = 'Asia/Kolkata'").isOk());
    EXPECT_EQ(row, checkOf("SELECT 'ab' AS a, 'c' AS b, 1234.565::DOUBLE AS v" + at));
}

TEST(LabelRules, RefusedReviewsSayWhy) {
    auto f = test::openMemoryDb();
    const DatasetInfo base = tickets(f);
    const DatasetInfo out = label(f, "out", ticketRules(), base);
    EXPECT_FALSE(validateReview({{0, "c", "x"}}, base).isOk());
    EXPECT_FALSE(validateReview({}, out).isOk());
    EXPECT_FALSE(validateReview({{0, "c", "x"}, {0, "c", "y"}}, out).isOk());
    EXPECT_FALSE(validateReview({{-1, "c", "x"}}, out).isOk());
    EXPECT_FALSE(validateReview({{0, "", "x"}}, out).isOk());
    EXPECT_FALSE(validateReview({{0, "c", " "}}, out).isOk());
    EXPECT_TRUE(validateReview({{0, "c", "x"}}, out).isOk());
}

// v1.2e: a row the label check doubts (label_issue) comes right after the conflicts, and the columns
// of the check are not part of a row's content, so decisions made before the check still fit.
TEST(LabelRules, DoubtedLabelsComeAfterConflictsAndDoNotChangeRowChecksums) {
    auto f = test::openMemoryDb();
    const DatasetInfo base = table(f, "g", "SELECT * FROM (VALUES (1, 'a'), (2, 'a'), (3, 'b'), (4, 'a b')) t(id, note)");
    const std::vector<LabelRule> rules = {pattern("a", "note", "\\ba\\b", "A"), pattern("b", "note", "\\bb\\b", "B")};
    const DatasetInfo out = label(f, "out", rules, base);
    auto before = reviewQueue(f.conn, out, 10);
    ASSERT_TRUE(before.isOk());
    DatasetInfo checked = table(f, "checked", "SELECT *, id = 2 AS label_issue, 0.2::FLOAT AS label_quality, 'B' AS label_suggested FROM out");
    auto queue = reviewQueue(f.conn, checked, 10);
    ASSERT_TRUE(queue.isOk()) << queue.status().toString();
    std::string order;
    for (const auto& i : queue->items) order += std::to_string(i.row + 1) + i.reason + " ";
    EXPECT_EQ(order.substr(0, 20), "4conflict 2doubtful ") << order;
    // a decision recorded before the check is still valid after it
    std::string check2;
    for (const auto& i : before->items)
        if (i.row == 1) check2 = i.check;
    auto stale = staleDecisions(f.conn, {{1, check2, "B"}}, checked);
    ASSERT_TRUE(stale.isOk());
    EXPECT_EQ(*stale, 0u);
}
