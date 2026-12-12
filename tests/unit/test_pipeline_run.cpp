// AI week part 3 (W3b): the native side of running a pipeline card: the manifest carries the card and
// the confirmations; a result whose measured folds leak is refused.
#include <gtest/gtest.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "workers/PipelineRun.h"

using namespace eda;
using namespace eda::workers;
namespace pl = eda::analytics::pipeline;

namespace {

PipelineJob job(analytics::ModelValidation kind = analytics::ModelValidation::Chronological) {
    PipelineJob j;
    j.card.plan.target = "y";
    j.card.plan.task = analytics::ModelTask::Regression;
    j.card.plan.time = "ts";
    for (auto c : analytics::kConfirmations) j.card.plan.confirmed.insert(c);
    j.card.validation.kind = kind;
    j.card.validation.splitter = "TimeSeriesSplit";
    j.card.metrics = {"mae", "rmse"};
    j.card.inputs = {"x", "note"};
    j.inputs = {{"x", "number"}, {"note", "text"}};
    j.dataPath = "C:/data/d.parquet";
    return j;
}

std::string result(int sharedRows, int afterTest, const std::string& validation = "chronological") {
    QJsonObject fold{{"fold", 1}, {"train_rows", 100}, {"test_rows", 20}, {"shared_rows", sharedRows}, {"train_rows_not_before_test", afterTest}};
    QJsonObject p{{"validation", QString::fromStdString(validation)}, {"metric", "mae"}, {"seed", 20261203}, {"chosen", "linear"},
                  {"models", QJsonArray{QJsonObject{{"model", "linear"}}}}, {"folds", QJsonArray{fold, fold}}, {"holdout", QJsonObject{{"mae", 1.5}}}};
    QJsonObject doc{{"schema_version", 1}, {"job_id", "j1"}, {"status", "ok"}, {"exit_code", 0}, {"pipeline", p},
                    {"worker", QJsonObject{{"version", "0"}, {"python", "3"}, {"pid", 1}}}, {"versions", QJsonObject{}}};
    return QJsonDocument(doc).toJson().toStdString();
}

}  // namespace

TEST(PipelineRun, TheManifestCarriesTheCardAndTheConfirmations) {
    const auto j = job();
    const QJsonObject m = QJsonDocument::fromJson(QByteArray::fromStdString(pipelineManifest(j, "j1", "C:/tmp/cancel"))).object();
    EXPECT_EQ(m["kind"].toString(), "pipeline");
    EXPECT_EQ(m["confirmed"].toArray().size(), 5);
    EXPECT_EQ(m["card"].toObject()["validation"].toObject()["splitter"].toString(), "TimeSeriesSplit");
    const QJsonArray in = m["inputs"].toArray();
    ASSERT_EQ(in.size(), 2);
    EXPECT_EQ(in[1].toObject()["column"].toString(), "f1");
    EXPECT_EQ(in[1].toObject()["name"].toString(), "note");
    EXPECT_EQ(in[1].toObject()["type"].toString(), "text");
}

TEST(PipelineRun, AcceptsAnHonestResultAndRefusesLeakingFolds) {
    const auto j = job();
    auto ok = parsePipeline(result(0, 0), "j1", j);
    ASSERT_TRUE(ok.isOk()) << ok.status().toString();
    EXPECT_EQ(ok->chosen, "linear");
    EXPECT_DOUBLE_EQ(ok->holdout, 1.5);
    EXPECT_FALSE(parsePipeline(result(3, 0), "j1", j).isOk()) << "shared rows";
    EXPECT_FALSE(parsePipeline(result(0, 5), "j1", j).isOk()) << "training rows after the test rows";
    EXPECT_FALSE(parsePipeline(result(0, 0, "random"), "j1", j).isOk()) << "another validation than the card";
}

TEST(PipelineRun, NeverStartsWithoutTheFiveConfirmations) {
    auto j = job();
    j.card.plan.confirmed.erase(analytics::Confirmation::Time);
    WorkerConfig cfg;
    EXPECT_FALSE(runPipeline(cfg, j).isOk());
}
