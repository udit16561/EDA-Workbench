// v1.1 C5: saved model advisor results (advisor.json): what goes into an entry, strict reading, the
// version of the dataset a result belongs to, and the report section.

#include <gtest/gtest.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <limits>

#include "project/ModelResults.h"
#include "project/ProjectFormat.h"
#include "project/Report.h"
#include "support/TestUtil.h"

namespace eda::project {
namespace {

namespace fs = std::filesystem;

QJsonObject entry(const std::string& output = "ds_a", double score = 0.8) {
    analytics::AdvisorPlan plan;
    plan.target = "outcome<1>";
    plan.task = analytics::ModelTask::Classification;
    plan.time = "ts";
    plan.folds = 2;
    analytics::AdvisorFacts facts;
    facts.rows = facts.usable = 400;
    analytics::ModelComparison c;
    c.task = plan.task;
    c.validation = analytics::ModelValidation::Chronological;
    c.metric = "balanced_accuracy";
    c.higherIsBetter = true;
    c.rows = 400;
    c.folds = {{1, 100, 50, 0, 0, 0, 1, 2, 3, 0, 0, 0, 0}, {2, 150, 50, 0, 0, 0, 3, 4, 5, 0, 0, 0, 0}};
    c.skipped = {"Fold 3: too few rows"};
    c.models = {{"baseline", {0.5, 0.5}, {0.5, 0.5}}, {"linear", {score, 0.82}, {0.9, 0.9}}};
    return modelResultJson(plan, facts, {"speed", "load"}, c, "scada <1>", output, "2026-12-02T10:00:00Z", "1.1.0");
}

TEST(ModelResults, AnEntryKeepsTheAnswersScoresSuggestionAndAudit) {
    const QJsonObject o = entry();
    ASSERT_TRUE(checkModelResult(o).isOk()) << checkModelResult(o).message();
    const QJsonObject c = o.value("confirmed").toObject();
    EXPECT_EQ(c.value("target").toString(), "outcome<1>");
    EXPECT_EQ(c.value("task").toString(), "classification");
    EXPECT_EQ(c.value("time").toString(), "ts");
    EXPECT_EQ(c.value("groups").toString(), "");
    EXPECT_EQ(c.value("validation").toString(), "chronological");
    EXPECT_EQ(c.value("folds").toInt(), 2);
    EXPECT_EQ(o.value("dataset_output").toString(), "ds_a");
    EXPECT_EQ(o.value("inputs").toArray().size(), 2);
    EXPECT_EQ(o.value("models").toArray()[1].toObject().value("test").toArray()[1].toDouble(), 0.82);
    EXPECT_EQ(o.value("suggested").toObject().value("model").toString(), "linear");
    bool before = false, measured = false;
    for (const auto& a : o.value("audit").toArray()) {
        before |= a.toObject().value("when").toString() == "before";
        measured |= a.toObject().value("when").toString() == "measured";
    }
    EXPECT_TRUE(before && measured);
}

TEST(TamperedModelResults, WrongTypesAndSizesAreRefusedAndTheFileIsNotOverwritten) {
    test::TempDir tmp("advisor-file");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "1.1.0").isOk());
    auto none = readModelResults(dir);
    ASSERT_TRUE(none.isOk());
    EXPECT_TRUE(none->isEmpty());
    EXPECT_FALSE(fs::exists(dir / kModelResultsFile));
    ASSERT_TRUE(writeModelResults(dir, QJsonArray{entry()}).isOk());
    auto back = readModelResults(dir);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(*back, QJsonArray{entry()});

    QJsonArray tooManyInputs;
    for (int i = 0; i < 61; ++i) tooManyInputs.append("x");
    const std::vector<std::pair<const char*, QJsonValue>> changes = {
        {"metric", 1},          {"confirmed", "yes"},     {"inputs", tooManyInputs},       {"rows", -1},
        {"rows", 1.5},          {"higher_is_better", 1},  {"models", QJsonArray{1}},       {"folds", QJsonArray{}},
        {"suggested", QJsonObject{}}, {"audit", QJsonObject{}}, {"dataset", QString(20000, 'x')}};
    for (const auto& [key, value] : changes) {
        QJsonObject o = entry();
        o.insert(key, value);
        EXPECT_FALSE(checkModelResult(o).isOk()) << key;
    }
    EXPECT_FALSE(checkModelResult(entry("ds_a", std::numeric_limits<double>::quiet_NaN())).isOk()) << "a score that is not a number";

    for (const char* text : {"{ not json", "{\"schema_version\": 2, \"results\": []}", "{\"schema_version\": 1, \"results\": {}}",
                             "{\"schema_version\": 1, \"results\": [{}]}"}) {
        test::writeText(dir / kModelResultsFile, text);
        EXPECT_FALSE(readModelResults(dir).isOk()) << text;
        EXPECT_FALSE(writeModelResults(dir, QJsonArray{entry()}).isOk()) << text;
        EXPECT_EQ(test::readBinary(dir / kModelResultsFile), text) << "kept as it is";
    }
}

Recipe versions() {
    // a -> b -> c, and d on its own
    Recipe r;
    const auto step = [&](const char* id, const char* output, std::vector<std::string> inputs) {
        RecipeStep s;
        s.id = id;
        s.output = output;
        s.inputs = std::move(inputs);
        r.steps.push_back(s);
    };
    step("s1", "ds_a", {"src_1"});
    step("s2", "ds_b", {"ds_a"});
    step("s3", "ds_c", {"ds_b"});
    step("s4", "ds_d", {"src_2"});
    return r;
}

TEST(ModelResults, ResultsOfAnotherVersionOfTheDataAreOutdated) {
    Recipe r = versions();
    EXPECT_EQ(versionState(r, "ds_b", "ds_b"), VersionState::Same);
    EXPECT_EQ(versionState(r, "ds_a", "ds_c"), VersionState::Outdated) << "the data has a newer version";
    EXPECT_EQ(versionState(r, "ds_c", "ds_a"), VersionState::Outdated) << "the report is about an older one";
    EXPECT_EQ(versionState(r, "ds_a", "ds_d"), VersionState::OtherDataset);
    EXPECT_EQ(versionState(r, "", "ds_a"), VersionState::Unknown);
    EXPECT_EQ(versionState(r, "ds_a", ""), VersionState::Unknown);
    EXPECT_EQ(versionState(r, "ds_gone", "ds_a"), VersionState::Outdated);
    r.steps[1].enabled = false;
    EXPECT_EQ(versionState(r, "ds_b", "ds_a"), VersionState::Outdated) << "its step was disabled";
}

TEST(Report, ModelComparisons) {
    ReportInput in;
    in.recipe = versions();
    in.datasetOutput = "ds_c";
    EXPECT_EQ(renderReportHtml(in).find("Model comparisons"), std::string::npos);
    in.modelResults = QJsonArray{entry("ds_a")};
    const std::string h = renderReportHtml(in);
    const auto has = [&](const char* part) { return h.find(part) != std::string::npos; };
    EXPECT_TRUE(has("<h2>Model comparisons</h2>"));
    EXPECT_TRUE(has("<h3>outcome&lt;1&gt; · dataset scada &lt;1&gt;</h3>")) << h;
    EXPECT_TRUE(has("<b>Outdated:</b>"));
    EXPECT_TRUE(has("<td>Groups</td><td>do not matter</td>"));
    EXPECT_TRUE(has("<p>Inputs: speed, load</p>"));
    EXPECT_TRUE(has("<th>Fold 2 (150 / 50)</th>"));
    EXPECT_TRUE(has("<td>Logistic regression</td><td>0.81</td>")) << h;
    EXPECT_TRUE(has("Fold 3: too few rows"));
    EXPECT_TRUE(has("Leakage audit, measured"));
    EXPECT_EQ(h, renderReportHtml(in));
    in.datasetOutput = "ds_a";
    EXPECT_EQ(renderReportHtml(in).find("Outdated"), std::string::npos);
}

}  // namespace
}  // namespace eda::project
