// AI week part 3 (W3b): pipeline runs in the project (pipelines.json) and in the report.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonDocument>

#include "project/PipelineExport.h"
#include "project/PipelineResults.h"
#include "project/Report.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::project;

namespace {

const char* kCard = R"({"target":"churn","task":"classification","steps":[],"candidates":[{"id":"dummy"},{"id":"linear"}],
  "validation":{"splitter":"StratifiedKFold","folds":3,"holdout":"a stratified 20 % of the rows"},"dropped":["refund"]})";

QJsonObject result() {
    return QJsonObject{{"chosen", "linear"},
                       {"metric", "balanced_accuracy"},
                       {"folds", QJsonArray{QJsonObject{{"shared_rows", 0}}}},
                       {"holdout", QJsonObject{{"balanced_accuracy", 0.81}}},
                       {"importances", QJsonArray{QJsonObject{{"input", "visits"}, {"mean", 0.1}}}},
                       {"models", QJsonArray{QJsonObject{{"model", "dummy"}, {"test", QJsonArray{0.5, 0.5, 0.5}}, {"mean", 0.5}},
                                             QJsonObject{{"model", "linear"}, {"test", QJsonArray{0.8, 0.82, 0.79}}, {"mean", 0.803}}}}};
}

}  // namespace

TEST(PipelineResults, AppendReadAndKeepTheNewest) {
    test::TempDir dir("pipelines");
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(appendPipelineResult(dir.path(), pipelineResultJson(kCard, result(), "customers", "out_1", "2026-12-05T10:00:0" + std::to_string(i) + "Z", "1.5")).isOk());
    auto a = readPipelineResults(dir.path());
    ASSERT_TRUE(a.isOk()) << a.status().message();
    ASSERT_EQ(a->size(), 3);
    EXPECT_EQ((*a)[2].toObject()["time_utc"].toString(), "2026-12-05T10:00:02Z");
    EXPECT_EQ((*a)[0].toObject()["card"].toObject()["target"].toString(), "churn");
}

TEST(PipelineResults, IncompleteEntriesAndDamagedFilesAreRefused) {
    test::TempDir dir("pipelines-bad");
    QJsonObject e = pipelineResultJson(kCard, result(), "customers", "out_1", "t", "1.5");
    QJsonObject r = e["result"].toObject();
    r.remove("chosen");
    e["result"] = r;
    EXPECT_FALSE(appendPipelineResult(dir.path(), e).isOk());
    ASSERT_TRUE(appendPipelineResult(dir.path(), pipelineResultJson(kCard, result(), "customers", "out_1", "t", "1.5")).isOk());
    const auto file = dir.path() / kPipelinesFile;
    QFile f(QString::fromStdWString(file.wstring()));
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(R"({"schema_version":1,"results":[{"dataset":3}]})");
    f.close();
    EXPECT_FALSE(readPipelineResults(dir.path()).isOk());
    EXPECT_FALSE(appendPipelineResult(dir.path(), pipelineResultJson(kCard, result(), "customers", "out_1", "t", "1.5")).isOk());
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_EQ(f.readAll(), QByteArray(R"({"schema_version":1,"results":[{"dataset":3}]})")) << "not overwritten";
}

TEST(PipelineResults, TheReportShowsTheRun) {
    ReportInput in;
    in.project.name = "p";
    EXPECT_EQ(renderReportHtml(in).find("<h2>Pipelines</h2>"), std::string::npos) << "only when some are saved";
    in.pipelines.append(pipelineResultJson(kCard, result(), "customers", "out_1", "2026-12-05T10:00:00Z", "1.5"));
    const std::string h = renderReportHtml(in);
    EXPECT_NE(h.find("<h2>Pipelines</h2>"), std::string::npos);
    EXPECT_NE(h.find("Chosen: <b>linear</b>"), std::string::npos);
    EXPECT_NE(h.find("0.81"), std::string::npos);
    EXPECT_NE(h.find("Left out: refund"), std::string::npos);
    EXPECT_NE(h.find("visits"), std::string::npos);
}

// W3c: the export holds the data, the card, the expected scores, the worker's own pipeline code
// (unchanged), the script and the notebook.
TEST(PipelineExport, WritesEveryFileAndTheWorkersOwnCode) {
    test::TempDir dir("pipeline-export");
    const auto data = dir.path() / "src.parquet";
    test::writeText(data, "PAR1");
    PipelineExport e{dir.path() / "out", kCard, {{"visits", "number"}, {"message", "text"}}, data, result()};
    auto files = exportPipelineCode(e);
    ASSERT_TRUE(files.isOk()) << files.status().toString();
    ASSERT_EQ(files->size(), 7u);
    for (const char* name : {"data.parquet", "card.json", "inputs.json", "expected.json", "pipeline_core.py", "run_pipeline.py", "pipeline.ipynb"})
        EXPECT_TRUE(std::filesystem::exists(e.folder / name)) << name;
    const std::string core = test::readBinary(e.folder / "pipeline_core.py");
    const std::string worker = test::readBinary(std::filesystem::path(EDA_SCHEMAS_DIR_DEFAULT).parent_path() / "python_worker" / "src" / "eda_worker" / "pipeline_core.py");
    EXPECT_FALSE(core.empty());
    EXPECT_EQ(core, worker) << "exported unchanged";
    const std::string nb = test::readBinary(e.folder / "pipeline.ipynb");
    EXPECT_NE(nb.find("\"nbformat\": 4"), std::string::npos);
    EXPECT_NE(test::readBinary(e.folder / "inputs.json").find("\"name\": \"message\""), std::string::npos);
}
