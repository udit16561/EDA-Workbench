// v1.5 L2 the analyst's catalogue (src/analytics/Insight): roles detected on the seven analyst samples,
// each tool finds the effect planted in its sample (data/samples/Samples.h), Benjamini-Hochberg against
// hand values, the statistical notes, and the model-free planner (question -> tools, one clarifying question).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "analytics/Insight.h"
#include "data/samples/Samples.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::analytics::insight;
using data::samples::Sample;

namespace {

struct InsightTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;

    DatasetInfo load(Sample s) {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, samples::fileStem(s), samples::sampleSql(s));
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        if (t) EXPECT_EQ(t->rowCount, samples::rowCount(s)) << samples::fileStem(s);
        return t.isOk() ? *t : DatasetInfo{};
    }
    RoleCard roles(const DatasetInfo& ds) {
        auto c = detectRoles(db.conn, ds);
        EXPECT_TRUE(c.isOk()) << c.status().toString();
        return c.isOk() ? *c : RoleCard{};
    }
    Insight run1(const DatasetInfo& ds, const RoleCard& card, const Call& call) {
        auto r = run(db.conn, ds, card, call, "r1");
        EXPECT_TRUE(r.isOk()) << call.tool << ": " << r.status().toString();
        return r.isOk() ? *r : Insight{};
    }
};

Role roleOf(const RoleCard& c, const std::string& col) {
    const RoleColumn* r = c.find(col);
    return r ? r->role : Role::Ignore;
}
double num(const Insight& r, const std::string& key) {
    const Number* n = r.number(key);
    EXPECT_NE(n, nullptr) << r.tool << " has no number " << key;
    return n ? n->value : std::nan("");
}
bool hasNote(const Insight& r, const std::string& part) {
    return std::any_of(r.notes.begin(), r.notes.end(), [&](const std::string& n) { return n.find(part) != std::string::npos; });
}

}  // namespace

TEST(Insight, BenjaminiHochbergMatchesHandValues) {
    const auto adj = benjaminiHochberg({0.01, 0.04, 0.03, 0.005});
    ASSERT_EQ(adj.size(), 4u);
    EXPECT_NEAR(adj[0], 0.02, 1e-12);
    EXPECT_NEAR(adj[1], 0.04, 1e-12);
    EXPECT_NEAR(adj[2], 0.04, 1e-12);
    EXPECT_NEAR(adj[3], 0.02, 1e-12);
    EXPECT_NEAR(benjaminiHochberg({0.5, 0.9})[1], 0.9, 1e-12);
    EXPECT_TRUE(benjaminiHochberg({}).empty());
}

TEST_F(InsightTest, RolesAreGenericAndFoundOnEverySample) {
    const auto retail = roles(load(Sample::RetailSales));
    EXPECT_EQ(roleOf(retail, "order_date"), Role::Time);
    EXPECT_EQ(roleOf(retail, "order_id"), Role::Record);
    EXPECT_EQ(roleOf(retail, "revenue_eur"), Role::Measure);
    EXPECT_EQ(retail.find("revenue_eur")->unit, "EUR");
    EXPECT_EQ(roleOf(retail, "units"), Role::Count);
    EXPECT_EQ(roleOf(retail, "discount_pct"), Role::Rate);
    EXPECT_EQ(roleOf(retail, "store"), Role::Group);
    EXPECT_EQ(retail.find("store")->parent, "region") << "every store lies in one region";
    EXPECT_EQ(retail.vocabulary, "business");
    EXPECT_EQ(retail.timeGrain, "week");

    const auto subs = roles(load(Sample::Subscriptions));
    EXPECT_EQ(roleOf(subs, "customer_id"), Role::Entity);
    EXPECT_EQ(roleOf(subs, "churned"), Role::Outcome);
    EXPECT_EQ(subs.find("churned")->outcome, OutcomeKind::Binary);
    EXPECT_EQ(subs.find("churned")->positive, "yes");
    EXPECT_EQ(roleOf(subs, "support_tickets"), Role::Count);
    EXPECT_EQ(subs.find("tenure_months")->unit, "months");

    const auto machines = roles(load(Sample::MachineFailures));
    EXPECT_EQ(roleOf(machines, "machine_id"), Role::Entity);
    EXPECT_EQ(roleOf(machines, "failed"), Role::Outcome);
    EXPECT_EQ(machines.find("failed")->positive, "1");
    EXPECT_EQ(roleOf(machines, "line"), Role::Group);

    const auto lab = roles(load(Sample::LabExperiment));
    EXPECT_EQ(roleOf(lab, "treatment"), Role::Condition);
    EXPECT_EQ(roleOf(lab, "batch"), Role::Condition);
    EXPECT_EQ(roleOf(lab, "sample_id"), Role::Record);
    EXPECT_EQ(roleOf(lab, "temperature_c"), Role::Measure);
    EXPECT_EQ(lab.find("temperature_c")->unit, "°C");

    const auto students = roles(load(Sample::StudentResults));
    EXPECT_EQ(roleOf(students, "student_id"), Role::Entity);
    EXPECT_EQ(roleOf(students, "passed"), Role::Outcome);
    EXPECT_EQ(roleOf(students, "final_score"), Role::Measure);

    const auto clinic = roles(load(Sample::ClinicVisits));
    EXPECT_EQ(roleOf(clinic, "patient_id"), Role::Entity);
    EXPECT_EQ(roleOf(clinic, "visit_id"), Role::Record);
    EXPECT_EQ(roleOf(clinic, "readmitted"), Role::Outcome);
    EXPECT_EQ(roleOf(clinic, "treatment"), Role::Condition);
    EXPECT_EQ(clinic.find("recovery_days")->unit, "days");

    const auto logs = roles(load(Sample::ItLogs));
    EXPECT_EQ(roleOf(logs, "ts"), Role::Time);
    EXPECT_EQ(roleOf(logs, "message"), Role::Text);
    EXPECT_EQ(roleOf(logs, "failed_request"), Role::Outcome);
    EXPECT_EQ(roleOf(logs, "service"), Role::Group);
}

TEST_F(InsightTest, UserChoicesOverrideTheDetectedRoles) {
    auto card = roles(load(Sample::LabExperiment));
    applyOverrides(card, {{"batch", "group"}, {"yield_pct", "outcome"}, {"nope", "measure"}, {"operator", "not-a-role"}});
    EXPECT_EQ(roleOf(card, "batch"), Role::Group);
    EXPECT_EQ(roleOf(card, "yield_pct"), Role::Outcome);
    EXPECT_EQ(card.find("yield_pct")->outcome, OutcomeKind::Numeric);
    EXPECT_EQ(card.find("batch")->why, "chosen by you");
    EXPECT_EQ(roleOf(card, "operator"), Role::Group) << "an unknown role id changes nothing";
}

TEST_F(InsightTest, EachToolFindsThePlantedEffect) {
    {  // retail: the Pareto leaders, the December peak, discount and units
        const auto ds = load(Sample::RetailSales);
        const auto card = roles(ds);
        const auto cat = run1(ds, card, {.tool = "ranking", .measure = "revenue_eur", .group = "product_category"});
        ASSERT_FALSE(cat.categories.empty());
        EXPECT_EQ(cat.categories[0], "Electronics");
        EXPECT_EQ(cat.chart, "pareto");
        EXPECT_GT(num(cat, "top1_share"), 50);
        const auto store = run1(ds, card, {.tool = "ranking", .measure = "revenue_eur", .group = "store"});
        ASSERT_FALSE(store.categories.empty());
        EXPECT_EQ(store.categories[0], "Store C");
        const auto month = run1(ds, card, {.tool = "time_trend", .measure = "revenue_eur", .time = "order_date", .grain = "month", .agg = "sum"});
        ASSERT_EQ(month.categories.size(), 12u);
        const auto& v = month.values[0];
        EXPECT_EQ(std::max_element(v.begin(), v.end()) - v.begin(), 11) << "December is the peak";
        EXPECT_GT(v[11], 1.8 * v[5]);
        const auto rel = run1(ds, card, {.tool = "relationship", .x = "discount_pct", .y = "units"});
        EXPECT_GT(num(rel, "pearson_r"), 0.3);
        EXPECT_LT(num(rel, "r_low"), num(rel, "pearson_r"));
        EXPECT_TRUE(rel.causal);
        EXPECT_TRUE(hasNote(rel, "not causation"));
        const auto changed = run1(ds, card, {.tool = "what_changed", .measure = "revenue_eur", .group = "product_category", .column = "channel", .a = "in-store", .b = "online"});
        EXPECT_EQ(changed.chart, "waterfall");
        EXPECT_NEAR(num(changed, "total_b") - num(changed, "total_a"), num(changed, "change"), 1e-6);
    }
    {  // subscriptions: the drivers, the leak, and premium staying longer
        const auto ds = load(Sample::Subscriptions);
        const auto card = roles(ds);
        const auto drv = run1(ds, card, {.tool = "drivers", .outcome = "churned"});
        ASSERT_FALSE(drv.categories.empty());
        EXPECT_EQ(drv.categories[0], "support_tickets");
        EXPECT_TRUE(hasNote(drv, "refund_issued")) << "the column known only after churn is left out as leakage";
        EXPECT_EQ(std::find(drv.categories.begin(), drv.categories.end(), "refund_issued"), drv.categories.end());
        EXPECT_TRUE(hasNote(drv, "Benjamini-Hochberg"));
        EXPECT_GT(num(drv, "odds_ratio_support_tickets"), 2);
        const auto km = run1(ds, card, {.tool = "lifecycle", .group = "plan", .outcome = "churned", .column = "tenure_months"});
        EXPECT_EQ(km.chart, "survival");
        ASSERT_EQ(km.series.size(), 3u);  // basic, plus, premium
        EXPECT_EQ(km.series[2], "premium");
        EXPECT_GT(km.values[2].back(), km.values[0].back() + 10) << "more premium customers are still there at the end";
        EXPECT_FALSE(km.number("median_time_basic")) << "fewer than half of basic customers churn: no median";
        EXPECT_LT(num(km, "p"), 0.001);
    }
    {  // machines: Line 3 fails most; the time to failure per machine
        const auto ds = load(Sample::MachineFailures);
        const auto card = roles(ds);
        const auto rank = run1(ds, card, {.tool = "ranking", .measure = "failed", .group = "line"});
        ASSERT_FALSE(rank.categories.empty());
        EXPECT_EQ(rank.categories[0], "Line 3");
        const auto km = run1(ds, card, {.tool = "lifecycle", .outcome = "failed", .time = "day", .entity = "machine_id"});
        EXPECT_NEAR(num(km, "events_all"), 15, 0.5);
        EXPECT_NEAR(num(km, "n_all"), 40, 0.5);
        const auto rel = run1(ds, card, {.tool = "relationship", .x = "vibration_mm_s", .y = "failed"});
        EXPECT_GT(num(rel, "pearson_r"), 0.1);
    }
    {  // lab: additive_A +5, randomisation note; batch B3 lower
        const auto ds = load(Sample::LabExperiment);
        const auto card = roles(ds);
        const auto cmp = run1(ds, card, {.tool = "compare", .measure = "yield_pct", .group = "treatment", .a = "additive_A", .b = "control"});
        EXPECT_NEAR(num(cmp, "difference"), 5, 1.5);
        EXPECT_LT(num(cmp, "p"), 0.001);
        EXPECT_GT(num(cmp, "cohens_d"), 0.8);
        EXPECT_TRUE(hasNote(cmp, "assigned at random"));
        const auto noeff = run1(ds, card, {.tool = "compare", .measure = "yield_pct", .group = "treatment", .a = "additive_B", .b = "control"});
        EXPECT_LT(std::abs(num(noeff, "difference")), 1.5);
        const auto batches = run1(ds, card, {.tool = "compare", .measure = "yield_pct", .group = "batch"});
        EXPECT_LT(num(batches, "mean_B3"), num(batches, "mean_B1") - 2);
        EXPECT_GT(num(batches, "eta_squared"), 0.05);
    }
    {  // students: tutoring looks worse overall, better inside every school (Simpson)
        const auto ds = load(Sample::StudentResults);
        const auto card = roles(ds);
        const auto cmp = run1(ds, card, {.tool = "compare", .measure = "final_score", .group = "tutoring", .a = "yes", .b = "no"});
        EXPECT_LT(num(cmp, "difference"), 0);
        EXPECT_TRUE(hasNote(cmp, "Simpson")) << "inside each school tutoring is ahead";
        EXPECT_GT(num(cmp, "simpson_share"), 90);
        const auto rel = run1(ds, card, {.tool = "relationship", .x = "study_hours_week", .y = "final_score", .controls = {"prior_score"}});
        EXPECT_GT(num(rel, "pearson_r"), 0.4);
        EXPECT_GT(num(rel, "partial_r"), 0.4);
        EXPECT_NEAR(num(rel, "slope"), 1.8, 0.4);
    }
    {  // clinic: the new treatment shortens recovery; Clinic D waits longest; wait times are skewed
        const auto ds = load(Sample::ClinicVisits);
        const auto card = roles(ds);
        const auto cmp = run1(ds, card, {.tool = "compare", .measure = "recovery_days", .group = "treatment", .a = "new", .b = "standard"});
        EXPECT_NEAR(num(cmp, "difference"), -3, 0.6);
        const auto wait = run1(ds, card, {.tool = "ranking", .measure = "wait_minutes", .group = "clinic", .agg = "avg"});
        ASSERT_FALSE(wait.categories.empty());
        EXPECT_EQ(wait.categories[0], "Clinic D");
        const auto dist = run1(ds, card, {.tool = "distribution", .measure = "wait_minutes"});
        EXPECT_GT(num(dist, "skewness"), 0.5);
        EXPECT_EQ(dist.chart, "combo");
        EXPECT_LT(num(dist, "median"), num(dist, "mean"));
        const auto readm = run1(ds, card, {.tool = "compare", .group = "age_band", .outcome = "readmitted"});
        EXPECT_LT(num(readm, "p"), 0.001);
        EXPECT_GT(num(readm, "rate_70+"), 2 * num(readm, "rate_30-44"));
    }
    {  // IT logs: payments fails most, the slow search window, the words of the errors
        const auto ds = load(Sample::ItLogs);
        const auto card = roles(ds);
        const auto rank = run1(ds, card, {.tool = "ranking", .measure = "failed_request", .group = "service"});
        ASSERT_FALSE(rank.categories.empty());
        EXPECT_EQ(rank.categories[0], "payments");
        const auto hour = run1(ds, card, {.tool = "time_trend", .measure = "latency_ms", .time = "ts", .grain = "hour"});
        EXPECT_GE(num(hour, "spikes"), 1);
        EXPECT_NE(hour.summary.find("2024-05-10 1"), std::string::npos) << hour.summary;
        const auto words = run1(ds, card, {.tool = "text_terms", .column = "message"});
        ASSERT_GE(words.categories.size(), 2u);
        EXPECT_EQ(words.categories[0], "client") << "ties are broken by the word";
        EXPECT_EQ(words.categories[1], "handled");
    }
}

TEST_F(InsightTest, CorrelationsAreAdjustedAndCallsAreValidated) {
    const auto ds = load(Sample::StudentResults);
    const auto card = roles(ds);
    const auto c = run1(ds, card, {.tool = "correlations"});
    EXPECT_EQ(c.chart, "matrix");
    EXPECT_EQ(c.rowLabels.size(), c.categories.size());
    EXPECT_GT(num(c, "pairs"), 2);
    EXPECT_TRUE(hasNote(c, "Benjamini-Hochberg"));
    EXPECT_FALSE(validate({.tool = "distribution", .measure = "nope"}, card, ds).isOk());
    EXPECT_FALSE(validate({.tool = "distribution", .measure = "school"}, card, ds).isOk()) << "a text is not a measure";
    EXPECT_FALSE(validate({.tool = "run_sql"}, card, ds).isOk());
    EXPECT_FALSE(validate({.tool = "relationship", .x = "final_score", .y = "final_score"}, card, ds).isOk());
    EXPECT_TRUE(validate({.tool = "compare", .group = "school", .outcome = "passed"}, card, ds).isOk());
}

TEST_F(InsightTest, AutoInsightsNeedNoModel) {
    const auto ds = load(Sample::Subscriptions);
    const auto card = roles(ds);
    const auto calls = autoInsights(card);
    ASSERT_FALSE(calls.empty());
    EXPECT_LE(calls.size(), 6u);
    EXPECT_EQ(calls[0].tool, "drivers");
    EXPECT_EQ(calls[0].outcome, "churned");
    EXPECT_TRUE(std::any_of(calls.begin(), calls.end(), [](const Call& c) { return c.tool == "lifecycle" && c.column == "tenure_months"; }));
    for (const auto& c : calls) {
        EXPECT_TRUE(validate(c, card, ds).isOk()) << c.tool;
        auto r = run(db.conn, ds, card, c, "a");
        EXPECT_TRUE(r.isOk()) << c.tool << ": " << r.status().toString();
        if (r) EXPECT_FALSE(r->summary.empty());
    }
}

TEST_F(InsightTest, TheRulePlannerMapsQuestionsToTools) {
    const auto retail = roles(load(Sample::RetailSales));
    auto p = rulePlan("Which product category brings the most revenue?", retail);
    ASSERT_EQ(p.calls.size(), 1u);
    EXPECT_EQ(p.calls[0].tool, "ranking");
    EXPECT_EQ(p.calls[0].group, "product_category");
    EXPECT_EQ(p.calls[0].measure, "revenue_eur");
    p = rulePlan("How did revenue develop by month?", retail);
    ASSERT_FALSE(p.calls.empty());
    EXPECT_EQ(p.calls[0].tool, "time_trend");
    EXPECT_EQ(p.calls[0].grain, "month");
    p = rulePlan("Does the discount affect the units sold?", retail);
    ASSERT_FALSE(p.calls.empty());
    EXPECT_EQ(p.calls[0].tool, "relationship");
    p = rulePlan("Does temperature affect yield?", roles(load(Sample::LabExperiment)));
    ASSERT_FALSE(p.calls.empty());
    EXPECT_EQ(p.calls[0].x, "temperature_c") << "the cause goes on x";
    EXPECT_EQ(p.calls[0].y, "yield_pct");

    const auto subs = roles(load(Sample::Subscriptions));
    p = rulePlan("Why do customers churn?", subs);
    ASSERT_FALSE(p.calls.empty());
    EXPECT_EQ(p.calls.back().tool, "drivers");
    EXPECT_EQ(p.calls.back().outcome, "churned");
    p = rulePlan("How long do customers stay before they churn?", subs);
    ASSERT_FALSE(p.calls.empty());
    EXPECT_EQ(p.calls[0].tool, "lifecycle");
    EXPECT_EQ(p.calls[0].column, "tenure_months");

    const auto lab = roles(load(Sample::LabExperiment));
    p = rulePlan("Does the treatment improve the yield?", lab);
    ASSERT_FALSE(p.calls.empty());
    EXPECT_EQ(p.calls[0].tool, "compare");
    EXPECT_EQ(p.calls[0].group, "treatment");
    EXPECT_EQ(p.calls[0].measure, "yield_pct");

    const auto students = roles(load(Sample::StudentResults));
    p = rulePlan("How is performance in each school?", students);
    EXPECT_TRUE(p.calls.empty());
    EXPECT_FALSE(p.clarify.empty()) << "'performance' fits several columns: one clarifying question";
    EXPECT_GE(p.choices.size(), 2u);
    for (const auto& c : rulePlan("Which school has the highest final score and why?", students).calls) EXPECT_TRUE(c.tool == "ranking" || c.tool == "drivers") << c.tool;
}

// v1.5 L8: every example question of STEP_GUIDE section 14 gets a plan from the rules alone (AI off), names the
// expected column and runs on its sample.
TEST_F(InsightTest, TheGuidesExampleQuestionsWorkWithoutAModel) {
    struct Example {
        Sample sample;
        const char* question;
        const char* column;
    };
    const Example examples[] = {
        {Sample::RetailSales, "Which store has the highest revenue?", "revenue_eur"},
        {Sample::RetailSales, "Which products drive sales?", "product"},
        {Sample::RetailSales, "How did revenue change over time?", "revenue_eur"},
        {Sample::Subscriptions, "What drives churn?", "churned"},
        {Sample::Subscriptions, "Does churn differ by plan?", "plan"},
        {Sample::MachineFailures, "Which machine has the highest temperature?", "temperature"},
        {Sample::MachineFailures, "Are there spikes in the vibration?", "vibration"},
        {Sample::LabExperiment, "Does temperature affect yield?", "yield"},
        {Sample::LabExperiment, "Which batch has the highest yield?", "batch"},
        {Sample::StudentResults, "Does tutoring affect the final score?", "tutoring"},
        {Sample::StudentResults, "How is the final score distributed?", "score"},
        {Sample::ItLogs, "Which service has the most errors?", "service"},
        {Sample::ItLogs, "When do errors peak?", "time"},
    };
    std::map<int, std::pair<DatasetInfo, RoleCard>> open;
    for (const auto& e : examples) {
        auto [it, fresh] = open.try_emplace(int(e.sample));
        if (fresh) it->second.first = load(e.sample), it->second.second = roles(it->second.first);
        const auto& [ds, card] = it->second;
        const Plan plan = rulePlan(e.question, card);
        EXPECT_TRUE(plan.clarify.empty()) << e.question << ": " << plan.clarify;
        ASSERT_FALSE(plan.calls.empty()) << e.question;
        bool named = false;
        std::string calls;
        for (const auto& call : plan.calls) {
            const Insight r = run1(ds, card, call);
            EXPECT_FALSE(r.summary.empty()) << e.question;
            const std::string text = call.tool + "(" + call.measure + "," + call.group + "," + call.outcome + "," + call.x + "," + call.y + "," + call.time + "," + call.column + ")";
            calls += text + " ";
            named = named || text.find(e.column) != std::string::npos;
        }
        EXPECT_TRUE(named) << e.question << ": " << calls;
    }
}
