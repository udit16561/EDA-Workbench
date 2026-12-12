// AI week part 3 (W3a): the pipeline card. Each rule is checked: the card answers the audit's
// findings with linked steps, the validation follows the plan, metrics follow the task and balance.
#include <gtest/gtest.h>

#include <algorithm>

#include "analytics/Pipeline.h"

using namespace eda;
using namespace eda::analytics;
namespace pl = eda::analytics::pipeline;

namespace {

AdvisorPlan plan(ModelTask task, std::string time = {}, std::string group = {}) {
    AdvisorPlan p;
    p.target = "y";
    p.task = task;
    p.time = std::move(time);
    p.group = std::move(group);
    for (Confirmation c : kConfirmations) p.confirmed.insert(c);
    return p;
}

ModelInput input(std::string col, bool number, double missing = 0, std::uint64_t distinct = 100) {
    ModelInput in;
    in.column = std::move(col);
    in.number = number;
    in.missingShare = missing;
    in.distinct = distinct;
    return in;
}

audit::Finding finding(std::string check, std::vector<std::string> cols, std::string severity = "warning") {
    audit::Finding f;
    f.check = check;
    f.category = "structure";
    f.severity = severity;
    f.columns = cols;
    f.id = check + "/" + (cols.empty() ? "" : cols.front());
    f.title = check + " finding";
    f.evidence.text = "evidence of " + check;
    return f;
}

pl::Request request(ModelTask task) {
    pl::Request r;
    r.plan = plan(task);
    r.facts.usable = 5000;
    r.facts.largestClass = 2600;
    r.facts.smallestClass = 2400;
    r.facts.inputs = {input("age", true, 0.1), input("city", false, 0.08, 12), input("product", false, 0, 400), input("refund", true),
                      input("const", true), input("copy_of_age", true), input("signup", true), input("note", false, 0, 4000)};
    for (const auto& in : r.facts.inputs) r.chosen.push_back(in.column);
    r.timeColumns = {"signup"};
    r.textColumns = {"note"};
    return r;
}

const pl::Step* step(const pl::Card& c, const std::string& kind, const std::string& column = {}) {
    for (const auto& s : c.steps)
        if (s.kind == kind && (column.empty() || std::find(s.columns.begin(), s.columns.end(), column) != s.columns.end())) return &s;
    return nullptr;
}

}  // namespace

TEST(PipelineCard, NeedsTheFiveConfirmations) {
    auto r = request(ModelTask::Classification);
    r.plan.confirmed.erase(Confirmation::Groups);
    EXPECT_FALSE(pl::build(r).isOk());
}

TEST(PipelineCard, AnswersTheAuditFindingsWithLinkedSteps) {
    audit::Result a;
    a.findings = {finding("leakage_suspects", {"refund", "y"}, "critical"), finding("constant_columns", {"const"}),
                  finding("redundant_pairs", {"copy_of_age", "age"}, "info"), finding("missing_not_at_random", {"age", "city"}),
                  finding("outliers", {"age"}), finding("placeholders", {"city"})};
    a.findings.back().action.op = "clean.column";
    a.findings.back().action.params = {{"action", "sentinel"}, {"column", "city"}};
    auto r = request(ModelTask::Classification);
    r.audit = &a;
    r.acceptedFindings = {"placeholders/city"};
    auto c = pl::build(r);
    ASSERT_TRUE(c.isOk()) << c.status().message();
    for (const char* col : {"refund", "const", "copy_of_age"}) {
        EXPECT_NE(std::find(c->dropped.begin(), c->dropped.end(), col), c->dropped.end()) << col;
        const auto* d = step(*c, "drop", col);
        ASSERT_NE(d, nullptr) << col;
        EXPECT_FALSE(d->findings.empty()) << col << ": linked to its finding";
        EXPECT_EQ(std::find(c->inputs.begin(), c->inputs.end(), col), c->inputs.end()) << col;
    }
    const auto* clean = step(*c, "apply_finding", "city");
    ASSERT_NE(clean, nullptr);
    EXPECT_EQ(clean->findings, std::vector<std::string>{"placeholders/city"});
    EXPECT_EQ(c->steps.front().stage, "cleaning") << "accepted audit actions come first";
    // missing values: median + indicator (not at random), category with >= 5 % missing kept as "(missing)"
    ASSERT_NE(step(*c, "median", "age"), nullptr);
    const auto* ind = step(*c, "missing_indicator", "age");
    ASSERT_NE(ind, nullptr);
    EXPECT_NE(std::find(ind->findings.begin(), ind->findings.end(), "missing_not_at_random/age"), ind->findings.end());
    const auto* cat = step(*c, "constant", "city");
    ASSERT_NE(cat, nullptr);
    EXPECT_EQ(cat->params.at("fill_value"), "(missing)");
    // encoding: few levels one-hot, many levels target encoding inside folds (+ frequency)
    EXPECT_NE(step(*c, "one_hot", "city"), nullptr);
    EXPECT_NE(step(*c, "target_encoding_cv", "product"), nullptr);
    EXPECT_NE(step(*c, "frequency", "product"), nullptr);
    EXPECT_EQ(step(*c, "one_hot", "product"), nullptr);
    // features: date parts, text as TF-IDF without the AI pack
    EXPECT_NE(step(*c, "date_parts", "signup"), nullptr);
    EXPECT_NE(step(*c, "tfidf", "note"), nullptr);
    EXPECT_EQ(step(*c, "minilm"), nullptr);
    // scaling for the linear model only; robust where the audit found outliers
    const auto* rob = step(*c, "robust_scaler", "age");
    ASSERT_NE(rob, nullptr);
    EXPECT_TRUE(rob->linearOnly);
    EXPECT_EQ(rob->findings, std::vector<std::string>{"outliers/age"});
    EXPECT_EQ(step(*c, "standard_scaler", "age"), nullptr);
    // the card as JSON for the worker
    const std::string j = pl::toJson(*c);
    EXPECT_NE(j.find("\"kind\":\"target_encoding_cv\""), std::string::npos);
    EXPECT_NE(j.find("\"findings\":[\"outliers/age\"]"), std::string::npos);
}

TEST(PipelineCard, ValidationFollowsThePlanAndIsNeverWeakened) {
    auto r = request(ModelTask::Regression);
    auto c = pl::build(r);
    ASSERT_TRUE(c.isOk());
    EXPECT_EQ(c->validation.splitter, "KFold");
    r.plan = plan(ModelTask::Classification);
    EXPECT_EQ(pl::build(r)->validation.splitter, "StratifiedKFold");
    r.plan = plan(ModelTask::Regression, "ts");
    c = pl::build(r);
    EXPECT_EQ(c->validation.splitter, "TimeSeriesSplit");
    EXPECT_GT(c->validation.gap, 0u);
    EXPECT_NE(c->validation.holdout.find("latest"), std::string::npos);
    EXPECT_NE(step(*c, "lags", "age"), nullptr) << "lags for data in time";
    EXPECT_NE(step(*c, "rolling_mean", "age"), nullptr);
    EXPECT_TRUE(std::any_of(c->candidates.begin(), c->candidates.end(), [](const pl::Candidate& m) { return m.id == "seasonal_naive"; }));
    r.plan = plan(ModelTask::Regression, {}, "customer");
    EXPECT_EQ(pl::build(r)->validation.splitter, "GroupKFold");
    r.plan = plan(ModelTask::Regression, "ts", "machine");
    c = pl::build(r);
    EXPECT_EQ(c->validation.splitter, "GroupTimeSeriesSplit");
    EXPECT_EQ(step(*c, "lags", "age")->params.at("group"), "machine") << "lags within the group";
    EXPECT_NE(step(*c, "ffill_in_group", "age"), nullptr) << "time and groups: carry forward within the group";
}

TEST(PipelineCard, MetricsFollowTaskAndBalance) {
    auto r = request(ModelTask::Classification);
    EXPECT_EQ(pl::build(r)->metrics.front(), "balanced_accuracy");
    r.facts.largestClass = 4800;
    r.facts.smallestClass = 200;
    auto c = pl::build(r);
    EXPECT_EQ(c->metrics.front(), "average_precision");
    EXPECT_NE(std::find(c->metrics.begin(), c->metrics.end(), "f1_macro"), c->metrics.end());
    EXPECT_FALSE(c->warnings.empty());
    r = request(ModelTask::Regression);
    EXPECT_EQ(pl::build(r)->metrics, (std::vector<std::string>{"mae", "rmse", "mape_safe"}));
}

TEST(PipelineCard, CandidatesByDataSizeAndLibrariesAndBudgets) {
    auto r = request(ModelTask::Classification);
    auto c = pl::build(r);
    ASSERT_EQ(c->candidates.front().id, "dummy") << "always a baseline first";
    const auto has = [&](const pl::Card& card, const std::string& id) {
        for (const auto& m : card.candidates)
            if (m.id == id) return m.available ? 1 : 0;
        return -1;
    };
    EXPECT_EQ(has(*c, "hist_gradient_boosting"), 1);
    EXPECT_EQ(has(*c, "lightgbm"), 0) << "listed, not installed";
    r.libraries.lightgbm = true;
    r.libraries.minilm = true;
    r.libraries.shap = true;
    c = pl::build(r);
    EXPECT_EQ(has(*c, "lightgbm"), 1);
    EXPECT_NE(step(*c, "minilm", "note"), nullptr);
    EXPECT_NE(step(*c, "shap"), nullptr);
    r.facts.usable = 400;  // small n: linear and forest only, with a warning
    c = pl::build(r);
    EXPECT_EQ(has(*c, "hist_gradient_boosting"), -1);
    EXPECT_EQ(has(*c, "random_forest"), 1);
    EXPECT_TRUE(std::any_of(c->warnings.begin(), c->warnings.end(), [](const std::string& w) { return w.find("400 usable rows") != std::string::npos; }));
    // budgets: quick fits the low-spec worker (1.5 GB, 5 minutes); thorough tunes inside CV only
    r.facts.usable = 100000;
    c = pl::build(r);
    EXPECT_EQ(c->memoryMb, 1536u);
    EXPECT_EQ(c->timeLimitS, 300);
    EXPECT_EQ(c->tuningTrials, 0);
    EXPECT_LE(c->rowLimit, 20000u);
    r.budget = pl::Budget::Thorough;
    c = pl::build(r);
    EXPECT_EQ(c->tuningTrials, 20);
    EXPECT_NE(step(*c, "grid"), nullptr) << "Optuna not installed: a small grid, inside the folds";
    EXPECT_GE(c->validation.folds, 5);
    EXPECT_EQ(c->memoryMb, 1536u);
    // the same request gives the same card
    EXPECT_EQ(pl::toJson(*pl::build(r)), pl::toJson(*c));
}

TEST(PipelineCard, RatiosOnlyWhenAsked) {
    auto r = request(ModelTask::Regression);
    EXPECT_EQ(step(*pl::build(r), "ratio"), nullptr);
    r.ratios = {{"age", "signup"}};
    EXPECT_NE(step(*pl::build(r), "ratio", "age"), nullptr);
}
