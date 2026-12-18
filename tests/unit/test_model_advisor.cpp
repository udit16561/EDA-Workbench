// v1.3b: the model advisor without its window (src/analytics/ModelAdvisor): nothing runs without the
// five confirmations, the validation follows from time and groups, inputs that leak are refused or
// left out, the export, the suggestions, the recommendation and both parts of the audit.
#include <gtest/gtest.h>

#include <algorithm>

#include "analytics/ModelAdvisor.h"
#include "data/samples/Samples.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::analytics;
using data::DatasetInfo;

namespace {

struct ModelAdvisorTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    data::DatasetCatalog catalog;

    DatasetInfo table(const std::string& select) {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, "t", select);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? *t : DatasetInfo{};
    }
    AdvisorFacts facts(const DatasetInfo& t, const AdvisorPlan& p) {
        auto f = inspectInputs(db.conn, t, data::rules::detectRoles(t), p);
        EXPECT_TRUE(f.isOk()) << f.status().toString();
        return f.isOk() ? *f : AdvisorFacts{};
    }
    std::string error(const DatasetInfo& t, const AdvisorPlan& p) {
        auto f = inspectInputs(db.conn, t, data::rules::detectRoles(t), p);
        return f.isOk() ? std::string() : f.status().message();
    }
};

AdvisorPlan plan(std::string target, ModelTask task, std::string time = {}, std::string group = {}) {
    AdvisorPlan p{std::move(target), task, std::move(time), std::move(group), 5, {}};
    for (Confirmation c : kConfirmations) p.confirmed.insert(c);
    return p;
}

const ModelInput& input(const AdvisorFacts& f, const std::string& name) {
    static const ModelInput none;
    for (const auto& i : f.inputs)
        if (i.column == name) return i;
    ADD_FAILURE() << "no input " << name;
    return none;
}

std::vector<std::string> proposed(const AdvisorFacts& f) {
    std::vector<std::string> out;
    for (const auto& i : f.inputs)
        if (i.proposed) out.push_back(i.column);
    return out;
}

const AuditItem* item(const std::vector<AuditItem>& items, const std::string& title) {
    for (const auto& i : items)
        if (i.title.find(title) != std::string::npos) return &i;
    return nullptr;
}

ModelComparison comparison(std::vector<ComparedModel> models, bool higher = true) {
    ModelComparison c;
    c.task = higher ? ModelTask::Classification : ModelTask::Regression;
    c.metric = higher ? "balanced_accuracy" : "mae";
    c.higherIsBetter = higher;
    c.models = std::move(models);
    c.folds.resize(c.models.front().test.size());
    for (auto& f : c.folds) f.testRows = 100;
    return c;
}

}  // namespace

TEST_F(ModelAdvisorTest, NothingRunsWithoutTheFiveConfirmations) {
    const DatasetInfo t = table("SELECT i AS a, i % 2 AS b FROM range(100) r(i)");
    for (Confirmation c : kConfirmations) {
        AdvisorPlan p = plan("a", ModelTask::Regression);
        p.confirmed.erase(c);
        EXPECT_NE(checkPlan(p, t).message().find(std::string("not confirmed yet: ") + toString(c)), std::string::npos);
        EXPECT_NE(error(t, p).find("not confirmed"), std::string::npos);
        EXPECT_FALSE(compareInputs(p, t, AdvisorFacts{}, {"b"}).isOk());
    }
    AdvisorPlan none = plan("a", ModelTask::Regression);
    none.confirmed.clear();
    EXPECT_NE(checkPlan(none, t).message().find("target, task, time, groups, validation"), std::string::npos);
    EXPECT_TRUE(checkPlan(plan("a", ModelTask::Regression), t).isOk());
}

TEST_F(ModelAdvisorTest, TheValidationFollowsFromTimeAndGroups) {
    EXPECT_EQ(validationFor(plan("y", ModelTask::Regression)), ModelValidation::Random);
    EXPECT_EQ(validationFor(plan("y", ModelTask::Regression, "t")), ModelValidation::Chronological);
    EXPECT_EQ(validationFor(plan("y", ModelTask::Regression, "", "g")), ModelValidation::Group);
    EXPECT_EQ(validationFor(plan("y", ModelTask::Regression, "t", "g")), ModelValidation::ChronologicalGroup);
}

TEST_F(ModelAdvisorTest, RefusesPlansThatCannotBeUsed) {
    const DatasetInfo t = table("SELECT i AS a, 'x' || i % 3 AS c, 'one' AS single, TIMESTAMP '2024-01-01' + INTERVAL (i) HOUR AS ts, "
                                "'v' || i AS many, [i] AS list, DATE '2024-01-01' AS day FROM range(100) r(i)");
    const auto says = [&](const AdvisorPlan& p, const std::string& text) {
        EXPECT_NE(error(t, p).find(text), std::string::npos) << text << " / " << error(t, p);
    };
    says(plan("zz", ModelTask::Regression), "no column 'zz'");
    says(plan("list", ModelTask::Classification), "cannot be a target");
    says(plan("ts", ModelTask::Regression), "cannot be a target");
    says(plan("c", ModelTask::Regression), "is not a number");
    says(plan("a", ModelTask::Regression, "c"), "not a date or time");
    says(plan("a", ModelTask::Regression, "", "a"), "different columns");
    says(plan("many", ModelTask::Classification), "at most 50 classes");
    says(plan("single", ModelTask::Classification), "only one value");
    says(plan("a", ModelTask::Regression, "", "single"), "only one group");
    says(plan("a", ModelTask::Regression, "day"), "fewer than three different times");
    AdvisorPlan folds = plan("a", ModelTask::Regression);
    folds.folds = 11;
    says(folds, "2 to 10 folds");
    const DatasetInfo small = table("SELECT i AS a, i % 2 AS b FROM range(29) r(i)");
    EXPECT_NE(error(small, plan("a", ModelTask::Regression)).find("only 29 rows"), std::string::npos);
}

TEST_F(ModelAdvisorTest, ProposesTheTask) {
    const DatasetInfo t = table("SELECT i % 2 AS flag, i % 5 AS grade, i * 1.5 AS amount, (i % 4) / 4.0 AS quarter, 'x' || i % 3 AS kind, "
                                "CASE WHEN i % 10 = 0 THEN 'nan'::DOUBLE ELSE i END AS gaps, 7 AS same, NULL::INTEGER AS nothing FROM range(1000) r(i)");
    const auto task = [&](const std::string& c) { return inspectTarget(db.conn, t, c)->proposed; };
    EXPECT_EQ(task("flag"), ModelTask::Classification);
    EXPECT_EQ(task("grade"), ModelTask::Classification);
    EXPECT_EQ(task("kind"), ModelTask::Classification);
    EXPECT_EQ(task("amount"), ModelTask::Regression);
    EXPECT_EQ(task("quarter"), ModelTask::Regression) << "numbers with a fraction are amounts";
    const auto gaps = inspectTarget(db.conn, t, "gaps");
    ASSERT_TRUE(gaps.isOk());
    EXPECT_EQ(gaps->usable, 900u);
    const auto kind = inspectTarget(db.conn, t, "kind");
    ASSERT_EQ(kind->classes.size(), 3u);
    EXPECT_EQ(kind->classes[0], (std::pair<std::string, std::uint64_t>{"x0", 334}));
    EXPECT_NE(inspectTarget(db.conn, t, "same").status().message().find("only one value"), std::string::npos);
    EXPECT_NE(inspectTarget(db.conn, t, "nothing").status().message().find("no values"), std::string::npos);
}

// The customers sample: cancel_form is only known after a customer left.
TEST_F(ModelAdvisorTest, CustomersSampleLeavesOutTheLeakAndTheId) {
    const DatasetInfo t = table(data::samples::sampleSql(data::samples::Sample::Customers));
    const AdvisorPlan p = plan("outcome", ModelTask::Classification);
    const AdvisorFacts f = facts(t, p);
    EXPECT_EQ(f.rows, 2006u);
    EXPECT_EQ(f.usable, 2006u);
    EXPECT_GT(f.largestClass, f.smallestClass);
    EXPECT_EQ(f.largestClass + f.smallestClass, 2006u);
    EXPECT_TRUE(input(f, "cancel_form").suspicious);
    EXPECT_FALSE(input(f, "cancel_form").proposed);
    EXPECT_FALSE(input(f, "customer_id").allowed);
    EXPECT_FALSE(input(f, "signup_date").allowed);
    EXPECT_FALSE(input(f, "country").allowed) << "only one value";
    EXPECT_TRUE(input(f, "visits").proposed);
    EXPECT_TRUE(input(f, "plan").proposed);
    EXPECT_EQ(f.otherTime, "signup_date");

    auto audit = auditInputs(p, f, proposed(f));
    ASSERT_NE(item(audit, "may give away the target"), nullptr);
    EXPECT_NE(item(audit, "may give away the target")->detail.find("cancel_form"), std::string::npos);
    ASSERT_NE(item(audit, "order in time is ignored"), nullptr);
    EXPECT_EQ(item(audit, "order in time is ignored")->level, AuditLevel::Warning);
    ASSERT_NE(item(audit, "check yourself"), nullptr) << "what no check can know is said every time";
    auto chosen = proposed(f);
    chosen.push_back("cancel_form");
    audit = auditInputs(p, f, chosen);
    ASSERT_NE(item(audit, "'cancel_form' is an input but looks wrong"), nullptr);
    EXPECT_EQ(item(audit, "'cancel_form' is an input but looks wrong")->level, AuditLevel::Warning);
}

TEST_F(ModelAdvisorTest, ColumnsMadeFromAllRowsCannotBeInputs) {
    const DatasetInfo t = table(
        "SELECT random() AS y, random() AS a, random() AS pc1, random() AS \"PC12_mean\", random() AS pc2_right, random() AS pcb, random() AS pc1_bar, "
        "i % 3 AS text_group, random() AS text_map_x, 'x' || i % 2 AS final_label, 'x' || i % 2 AS weak_label, i % 2 = 0 AS label_issue, "
        "i % 2 = 0 AS a_outlier, i % 2 = 0 AS flag_missing_values_a, i % 4 AS near_dup_group, i % 5 AS template_id, 'x <*>' AS template, "
        "random() AS param_1 FROM range(500) r(i)");
    const AdvisorPlan p = plan("y", ModelTask::Regression);
    const AdvisorFacts f = facts(t, p);
    for (const char* c : {"pc1", "PC12_mean", "pc2_right", "text_group", "text_map_x", "final_label", "weak_label", "label_issue", "near_dup_group",
                          "template_id", "template"}) {
        EXPECT_FALSE(input(f, c).allowed) << c;
        EXPECT_FALSE(compareInputs(p, t, f, {"a", c}).isOk()) << c;
    }
    for (const char* c : {"pcb", "pc1_bar", "a", "param_1"}) EXPECT_TRUE(input(f, c).proposed) << c;
    for (const char* c : {"a_outlier", "flag_missing_values_a"}) {
        EXPECT_TRUE(input(f, c).allowed) << c;
        EXPECT_FALSE(input(f, c).proposed) << c;
        EXPECT_NE(item(auditInputs(p, f, {c}), "is an input but looks wrong"), nullptr) << c;
    }
    // Even facts that were changed cannot let one through.
    AdvisorFacts changed = f;
    for (auto& i : changed.inputs) i.allowed = true;
    EXPECT_FALSE(compareInputs(p, t, changed, {"pc1"}).isOk());
    EXPECT_TRUE(compareInputs(p, t, f, {"a"}).isOk());
    EXPECT_FALSE(compareInputs(p, t, f, {"y"}).isOk());
    EXPECT_FALSE(compareInputs(p, t, f, {"a", "a"}).isOk());
    EXPECT_FALSE(compareInputs(p, t, f, {}).isOk());
    // A label made by the app can be the target.
    EXPECT_TRUE(error(t, plan("final_label", ModelTask::Classification)).empty());
}

// v1.2 U1: clusters are inputs only when their step was fitted on the train split; otherwise refused with the reason.
TEST_F(ModelAdvisorTest, ClustersAreInputsOnlyWhenFittedOnTheTrainSplit) {
    const DatasetInfo t = table("SELECT random() AS y, random() AS a, CAST(i % 3 + 1 AS VARCHAR) AS cluster, random() AS cluster_distance, "
                                "random() AS cluster_prob, random() AS clusters FROM range(500) r(i)");
    const AdvisorPlan all = plan("y", ModelTask::Regression);
    const AdvisorFacts f = facts(t, all);
    for (const char* c : {"cluster", "cluster_distance", "cluster_prob"}) {
        EXPECT_FALSE(input(f, c).allowed) << c;
        EXPECT_NE(input(f, c).note.find("train split"), std::string::npos) << c;
        EXPECT_FALSE(compareInputs(all, t, f, {"a", c}).isOk()) << c;
    }
    EXPECT_TRUE(input(f, "clusters").allowed);
    EXPECT_NE(item(auditInputs(all, f, {"a"}), "Left out, because the app computes them from all rows"), nullptr);
    AdvisorPlan train = all;
    train.trainFitted = {"cluster", "cluster_distance"};
    const AdvisorFacts g = facts(t, train);
    EXPECT_TRUE(input(g, "cluster").allowed);
    EXPECT_TRUE(input(g, "cluster_distance").allowed);
    EXPECT_FALSE(input(g, "cluster_prob").allowed);
    EXPECT_TRUE(compareInputs(train, t, g, {"a", "cluster", "cluster_distance"}).isOk());
}

// v1.2 U2: the anomaly columns follow the same rule.
TEST_F(ModelAdvisorTest, AnomalyScoresAreInputsOnlyWhenFittedOnTheTrainSplit) {
    const DatasetInfo t = table("SELECT random() AS y, random() AS a, random() AS anomaly_score, random() < 0.01 AS is_anomaly FROM range(500) r(i)");
    const AdvisorPlan all = plan("y", ModelTask::Regression);
    const AdvisorFacts f = facts(t, all);
    for (const char* c : {"anomaly_score", "is_anomaly"}) {
        EXPECT_FALSE(input(f, c).allowed) << c;
        EXPECT_NE(input(f, c).note.find("Discover > Anomalies"), std::string::npos) << input(f, c).note;
        EXPECT_FALSE(compareInputs(all, t, f, {"a", c}).isOk()) << c;
    }
    AdvisorPlan train = all;
    train.trainFitted = {"anomaly_score", "is_anomaly"};
    const AdvisorFacts g = facts(t, train);
    EXPECT_TRUE(input(g, "anomaly_score").allowed);
    EXPECT_TRUE(compareInputs(train, t, g, {"a", "anomaly_score"}).isOk());
}

TEST_F(ModelAdvisorTest, FindsInputsThatGiveAwayTheTarget) {
    const DatasetInfo t = table(
        "SELECT y, 2 * y + 1 AS scaled, y_class, CASE WHEN y_class = 'high' THEN i % 3 ELSE 3 + i % 4 END AS code, noise, i AS counter, "
        "CASE WHEN y_class = 'high' THEN 'x' END AS only_high FROM (SELECT i, random() AS y, random() AS noise, "
        "CASE WHEN i % 3 = 0 THEN 'high' ELSE 'low' END AS y_class FROM range(600) r(i))");
    const AdvisorFacts number = facts(t, plan("y", ModelTask::Regression));
    EXPECT_TRUE(input(number, "scaled").suspicious);
    EXPECT_NEAR(input(number, "scaled").correlation, 1.0, 1e-9);
    EXPECT_FALSE(input(number, "counter").proposed);
    EXPECT_TRUE(input(number, "noise").proposed);
    const AdvisorFacts classes = facts(t, plan("y_class", ModelTask::Classification));
    EXPECT_TRUE(input(classes, "code").suspicious) << "each value belongs to one class";
    EXPECT_FALSE(input(classes, "noise").suspicious);

    const DatasetInfo w = table("SELECT i AS window_no, random() AS flow_mean, random() AS flow_max, random() AS temp_mean, random() AS flow FROM range(200) r(i)");
    const AdvisorFacts windows = facts(w, plan("flow_mean", ModelTask::Regression));
    EXPECT_TRUE(input(windows, "flow_max").suspicious);
    EXPECT_TRUE(input(windows, "flow").suspicious);
    EXPECT_FALSE(input(windows, "temp_mean").suspicious);
    EXPECT_TRUE(input(facts(w, plan("flow", ModelTask::Regression)), "flow_max").suspicious);
}

TEST_F(ModelAdvisorTest, CountsUsableRowsGroupsAndTimes) {
    const DatasetInfo t = table(
        "SELECT CASE WHEN i = 0 THEN 'nan'::DOUBLE WHEN i = 1 THEN 'inf'::DOUBLE WHEN i = 2 THEN NULL ELSE i % 17 + random() END AS y, "
        "CASE WHEN i = 3 THEN NULL WHEN i = 4 THEN 'infinity'::TIMESTAMP ELSE TIMESTAMP '2024-01-01' + INTERVAL (i // 4) HOUR END AS ts, "
        "CASE WHEN i = 5 THEN '  ' ELSE 'm' || i % 4 END AS machine, CASE WHEN i % 10 = 0 THEN NULL ELSE random() END AS a FROM range(400) r(i)");
    const AdvisorFacts f = facts(t, plan("y", ModelTask::Regression, "ts", "machine"));
    EXPECT_EQ(f.rows, 400u);
    EXPECT_EQ(f.usable, 394u);
    EXPECT_EQ(f.groups, 4u);
    EXPECT_EQ(f.times, 99u) << "no row of the first hour can be used";
    EXPECT_TRUE(f.otherTime.empty());
    EXPECT_TRUE(f.otherGroup.empty());
    ASSERT_EQ(f.inputs.size(), 1u) << "the target, the time and the group are never inputs";
    EXPECT_NEAR(input(f, "a").missingShare, 0.1, 0.01);
    const AdvisorPlan ignoring = plan("y", ModelTask::Regression);
    const AdvisorFacts g = facts(t, ignoring);
    EXPECT_FALSE(input(g, "machine").proposed);
    const auto audit = auditInputs(ignoring, g, {"a"});
    ASSERT_NE(item(audit, "Groups are ignored"), nullptr);
    EXPECT_NE(item(audit, "3 rows left out"), nullptr);
}

TEST_F(ModelAdvisorTest, ExportsOnlyUsableRowsUnderSafeNames) {
    test::TempDir dir("advisor");
    // Columns that are called like the ones in the exported file.
    const DatasetInfo t = table("SELECT CASE WHEN i = 7 THEN NULL ELSE i * 1.0 END AS f1, TIMESTAMP '2024-01-01' + INTERVAL (i) SECOND AS g, "
                                "'m' || i % 3 AS y, CASE WHEN i % 5 = 0 THEN 'inf'::DOUBLE ELSE random() END AS t, "
                                "CASE WHEN i % 2 = 0 THEN ' a ' ELSE '' END AS \"a \"\"b\" FROM range(100) r(i)");
    const AdvisorPlan p = plan("f1", ModelTask::Regression, "g", "y");
    const auto inputs = compareInputs(p, t, facts(t, p), {"t"});
    ASSERT_TRUE(inputs.isOk()) << inputs.status().toString();
    const std::vector<CompareInput> both{{"t", true}, {"a \"b", false}};
    const auto file = dir / "data.parquet";
    ASSERT_TRUE(data::executeStatement(db.conn, compareCopySql(p, t, both, file)).isOk());
    const std::string from = " FROM read_parquet(" + data::sqlPath(file) + ")";
    EXPECT_EQ(*data::queryString(db.conn, "SELECT string_agg(column_name, ',') FROM (DESCRIBE SELECT *" + from + ")"), "y,t,g,f0,f1");
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(*)" + from), 99);
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(*)" + from + " WHERE f0 IS NULL"), 20) << "infinite counts as missing";
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(*)" + from + " WHERE f1 = 'a'"), 50);
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(*)" + from + " WHERE f1 IS NULL"), 49);
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT max(t) - min(t)" + from), 99'000'000);
}

TEST_F(ModelAdvisorTest, LargeDatasetsUseTheSameSampleEveryTime) {
    test::TempDir dir("advisor-sample");
    const DatasetInfo t = table("SELECT i * 1.0 AS y, i % 10 AS a FROM range(120000) r(i)");
    const AdvisorPlan p = plan("y", ModelTask::Regression);
    const std::vector<CompareInput> inputs{{"a", true}};
    const auto one = dir / "one.parquet", two = dir / "two.parquet";
    ASSERT_TRUE(data::executeStatement(db.conn, compareCopySql(p, t, inputs, one)).isOk());
    ASSERT_TRUE(data::executeStatement(db.conn, compareCopySql(p, t, inputs, two)).isOk());
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(DISTINCT y) FROM read_parquet(" + data::sqlPath(one) + ")"), std::int64_t(kMaxCompareRows));
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(*) FROM read_parquet(" + data::sqlPath(one) + ") JOIN read_parquet(" + data::sqlPath(two) + ") USING (y)"),
              std::int64_t(kMaxCompareRows));
    EXPECT_NEAR(*data::queryDouble(db.conn, "SELECT avg(y) FROM read_parquet(" + data::sqlPath(one) + ")"), 60000, 1000) << "from everywhere";
    const AdvisorFacts f = facts(t, p);
    EXPECT_EQ(f.comparedRows(), kMaxCompareRows);
    ASSERT_NE(item(auditInputs(p, f, {"a"}), "A sample is compared"), nullptr);
}

TEST_F(ModelAdvisorTest, EverySuggestionHasEvidenceAndCaveats) {
    const DatasetInfo t = table(data::samples::sampleSql(data::samples::Sample::Customers));
    for (const AdvisorPlan& p : {plan("outcome", ModelTask::Classification), plan("income", ModelTask::Regression, "signup_date")}) {
        const AdvisorFacts f = facts(t, p);
        const auto cards = suggestModels(p, f, proposed(f));
        ASSERT_EQ(cards.size(), 4u);
        EXPECT_EQ(cards[0].id, "baseline");
        for (const auto& c : cards) {
            EXPECT_FALSE(c.evidence.empty()) << c.id;
            EXPECT_FALSE(c.caveats.empty()) << c.id;
        }
        EXPECT_NE(cards[1].evidence[0].find(" rows and "), std::string::npos) << cards[1].evidence[0];
    }
}

TEST(ModelAdvisorResult, RecommendsTheSimplestModelWithinOneStandardError) {
    // gradient boosting is best, but the linear model is within its standard error
    auto close = recommend(comparison({{"baseline", {0.5, 0.5, 0.5, 0.5}, {}},
                                       {"linear", {0.80, 0.82, 0.78, 0.80}, {}},
                                       {"random_forest", {0.70, 0.72, 0.68, 0.70}, {}},
                                       {"gradient_boosting", {0.75, 0.90, 0.75, 0.84}, {}}}));
    EXPECT_EQ(close.model, "linear");
    EXPECT_NE(close.text.find("within one standard error"), std::string::npos) << close.text;
    EXPECT_NE(close.text.find("in 4 of 4 folds"), std::string::npos) << close.text;
    EXPECT_NE(close.text.find("check it on new rows"), std::string::npos) << close.text;

    auto clear = recommend(comparison({{"baseline", {10, 10, 10}, {}}, {"linear", {8, 8, 8}, {}}, {"gradient_boosting", {2, 2.1, 1.9}, {}}}, false));
    EXPECT_EQ(clear.model, "gradient_boosting") << "a lower error is better";

    auto none = recommend(comparison({{"baseline", {0.5, 0.5, 0.5}, {}}, {"linear", {0.3, 0.8, 0.45}, {}}}));
    EXPECT_EQ(none.model, "baseline");
    EXPECT_NE(none.text.find("No model is clearly better"), std::string::npos) << none.text;
    auto worse = recommend(comparison({{"baseline", {0.5, 0.5}, {}}, {"linear", {0.4, 0.4}, {}}}));
    EXPECT_NE(worse.text.find("No model is better"), std::string::npos) << worse.text;
    EXPECT_TRUE(recommend(ModelComparison{}).model.empty());
    EXPECT_DOUBLE_EQ(standardDeviation({1, 2, 3}), 1.0);
    EXPECT_DOUBLE_EQ(standardDeviation({1}), 0.0);
}

TEST(ModelAdvisorResult, TheAuditShowsWhatWasMeasured) {
    ModelComparison c = comparison({{"baseline", {0.5, 0.5}, {}}});
    c.validation = ModelValidation::ChronologicalGroup;
    c.alone = {{"a", 0.6}, {"b", 0.7}};
    auto audit = auditComparison(c);
    for (const auto& i : audit) EXPECT_EQ(i.level, AuditLevel::Passed) << i.title;
    for (const char* title : {"rows are separate", "come before the test rows", "Every test group is new", "Repeated rows", "on its own"})
        EXPECT_NE(item(audit, title), nullptr) << title;
    EXPECT_NE(item(audit, "on its own")->detail.find("'b'"), std::string::npos);

    c.folds[0].sharedRows = 1;
    c.folds[0].trainRowsNotBeforeTest = 2;
    c.folds[1].sharedGroups = 3;
    c.folds[1].repeatedRows = 3;
    c.folds[1].unseenClassRows = 4;
    c.skipped = {"Fold 1: too few rows"};
    c.alone.push_back({"leak", 0.99});
    audit = auditComparison(c);
    for (const char* title : {"rows are separate", "come before the test rows", "Every test group is new", "Repeated rows", "'leak' alone predicts",
                              "not in the training rows", "could not be tested"}) {
        ASSERT_NE(item(audit, title), nullptr) << title;
        EXPECT_EQ(item(audit, title)->level, AuditLevel::Warning) << title;
    }
    EXPECT_EQ(item(audit, "on its own"), nullptr);

    c = comparison({{"baseline", {0.5, 0.5}, {}}});
    audit = auditComparison(c);
    EXPECT_EQ(item(audit, "come before the test rows"), nullptr) << "nothing is claimed that was not checked";
    EXPECT_EQ(item(audit, "Every test group is new"), nullptr);
}

// v1.2 U3: so do the map columns (UMAP / t-SNE).
TEST_F(ModelAdvisorTest, MapColumnsAreInputsOnlyWhenFittedOnTheTrainSplit) {
    const DatasetInfo t = table("SELECT random() AS y, random() AS a, random() AS map_x, random() AS map_y FROM range(500) r(i)");
    const AdvisorPlan all = plan("y", ModelTask::Regression);
    const AdvisorFacts f = facts(t, all);
    for (const char* c : {"map_x", "map_y"}) {
        EXPECT_FALSE(input(f, c).allowed) << c;
        EXPECT_NE(input(f, c).note.find("Discover > Map"), std::string::npos) << input(f, c).note;
    }
    AdvisorPlan train = all;
    train.trainFitted = {"map_x", "map_y"};
    const AdvisorFacts g = facts(t, train);
    EXPECT_TRUE(input(g, "map_x").allowed);
    EXPECT_TRUE(compareInputs(train, t, g, {"a", "map_x", "map_y"}).isOk());
}
