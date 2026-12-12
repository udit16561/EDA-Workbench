// C1: a recipe exported as Python code (src/project/RecipeExport) makes the same datasets as the
// app: run in the worker venv on the three samples, every checksum matches the app's.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>

#include <filesystem>
#include <string>
#include <vector>

#include "data/import/CsvSniffer.h"
#include "data/samples/Samples.h"
#include "project/ProjectSession.h"
#include "project/RecipeExport.h"
#include "project/StepParams.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;

namespace {

struct Ran {
    int code = -1;
    std::string output;
};

Ran python(const std::vector<QString>& args, const fs::path& dir) {
    QProcess p;
    p.setProgram(QString::fromStdString(test::setting("EDA_PYTHON", EDA_TEST_PYTHON_DEFAULT)));
    QStringList a{"-I"};
    for (const auto& s : args) a << s;
    p.setArguments(a);
    p.setWorkingDirectory(QString::fromStdU16String(dir.u16string()));
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start();
    if (!p.waitForFinished(300000)) return {};
    return {p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1, p.readAll().toStdString()};
}

bool pythonWithDuckdb() {
    return !test::setting("EDA_PYTHON", EDA_TEST_PYTHON_DEFAULT).empty() && python({"-c", "import duckdb, pandas"}, fs::current_path()).code == 0;
}

std::string addSource(ProjectSession& p, const fs::path& file) {
    auto rec = describeSource(file);
    EXPECT_TRUE(rec.isOk()) << rec.status().toString();
    EXPECT_TRUE(p.registerSource(*rec).isOk());
    return rec->id;
}

std::string addStep(ProjectSession& p, const std::string& op, const QJsonObject& params, const std::vector<std::string>& inputs) {
    auto step = p.appendStep(op, params, inputs, "user");
    EXPECT_TRUE(step.isOk()) << step.status().toString();
    return step ? step->output : std::string();
}

std::string addCsv(ProjectSession& p, const fs::path& csv, const char* name) {
    auto sniff = data::sniffCsv(csv);
    EXPECT_TRUE(sniff.isOk()) << sniff.status().toString();
    QJsonObject params = csvImportParams(data::specFromSniff(*sniff));
    params.insert("name", name);
    params.insert("storage", "imported");
    return addStep(p, "import.csv", params, {addSource(p, csv)});
}

QString q(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }

}  // namespace

TEST(RecipeExport, PythonCodeMakesTheSameDatasetsAsTheApp) {
    if (!pythonWithDuckdb()) GTEST_SKIP() << "no Python with duckdb and pandas (python_worker venv)";
    test::TempDir tmp("recipe-export");
    const fs::path data = tmp.path() / u8"o'brien ü", copy = tmp / "copy";  // a quote and a non-ASCII letter in the SQL path
    fs::create_directories(data);
    for (const auto sample : data::samples::allSamples()) {
        const Status st = data::samples::writeFile(data::samples::sampleSql(sample), data / (std::string(data::samples::fileStem(sample)) + ".csv"), {});
        ASSERT_TRUE(st.isOk()) << st.toString();
    }
    test::writeText(data / "u1.csv", "x,note\n1,late delivery\n2,\"say \"\"hi\"\"\"\n");
    test::writeText(data / "u2.csv", "x,note\n3,wrong invoice\n4,\n");
    fs::copy(data, copy);

    auto created = ProjectSession::create(tmp / "p.edaproj", "export", "1.1");
    ASSERT_TRUE(created.isOk()) << created.status().toString();
    ProjectSession& p = **created;
    const std::string customers = addCsv(p, data / "sample_customers.csv", "customers");
    const std::string distinct = addStep(p, "suggestion.apply",
                                         {{"suggestion_id", "s1"}, {"kind", "duplicate_rows"}, {"action", "drop_duplicates"}, {"predicate", ""},
                                          {"name", "no duplicates"}},
                                         {customers});
    data::transform::CleanSpec clean;
    clean.action = "outlier_flag";
    clean.column = "income";
    const std::string flagged = addStep(p, "clean.column", cleanParams(clean, "flagged"), {distinct});
    addStep(p, "pca.scores", pcaParams({{"age", "income"}, {40, 50000}, {12, 20000}, {{0.6, 0.8}, {0.8, -0.6}}}, "scores"), {flagged});
    addStep(p, "join.tables", joinParams({"left", {{"customer_id", "customer_id"}}}, "with all rows"), {flagged, customers});

    const std::string sensors = addCsv(p, data / "sample_sensors.csv", "sensors");
    data::transform::WindowSpec windows{"machine", "ts", {"flow_l_min", "temperature_c"}, 60, 30};
    addStep(p, "window.fixed", windowParams(windows, "hourly windows"), {sensors});

    const std::string tickets = addCsv(p, data / "sample_tickets.csv", "tickets");
    const std::string groups = addStep(p, "text.groups", {{"column", "message"}, {"model", "minilm-l6-v2"}, {"seed", 42}, {"name", "groups"}}, {tickets});
    addStep(p, "label.cluster", {{"group", 1}, {"label", "invoices"}, {"name", "labelled"}}, {groups});
    addStep(p, "import.union", {{"name", "both"}, {"source_column", "source"}}, {addSource(p, data / "u1.csv"), addSource(p, data / "u2.csv")});
    data::transform::SplitSpec bySegment;  // v1.1 C3: the split steps after the union, so the numbers above stay
    bySegment.method = data::transform::SplitMethod::Stratified;
    bySegment.target = "outcome";
    addStep(p, "split.assign", splitParams(bySegment, "customers split"), {customers});
    data::transform::SplitSpec byTime;
    byTime.method = data::transform::SplitMethod::Chronological;
    byTime.time = "ts";
    byTime.group = "machine";
    addStep(p, "split.assign", splitParams(byTime, "sensors split"), {sensors});

    auto f = test::openMemoryDb(4);
    RecipeExportOptions o;
    o.replay.recipe = p.dir();
    o.replay.workDir = tmp / "work";
    o.replay.appVersion = "1.1";
    o.replay.textGroupRunner = [&f](const workers::TextGroupJob& job, const CancellationToken*) -> Result<workers::TextGroupSummary> {
        EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
        EDA_RETURN_IF_ERROR(data::executeStatement(
            c, "COPY (SELECT id, 0.5::FLOAT AS x, 0.5::FLOAT AS y, (id % 3)::INTEGER AS cluster, 0::FLOAT AS outlier FROM read_parquet(" +
                   data::sqlPath(job.dataPath) + ")) TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
        return workers::TextGroupSummary{};
    };
    o.out = tmp / "code";
    o.title = "export";
    auto exported = exportRecipeCode(f.db, o);
    ASSERT_TRUE(exported.isOk()) << exported.status().toString();
    EXPECT_EQ(exported->datasets, 13);
    EXPECT_EQ(exported->fromFiles, std::vector<std::string>{"groups"});  // only the worker's step is read from a file
    EXPECT_TRUE(fs::exists(o.out / "data" / "09_groups.parquet"));
    const QJsonArray made = exported->run.value("datasets").toArray();
    ASSERT_EQ(made.size(), 13);

    // the script: every checksum is the app's; Parquet files as the app writes them
    const Ran script = python({"recipe.py", "--check", "--out", q(tmp / "py-out")}, o.out);
    EXPECT_EQ(script.code, 0) << script.output;
    std::size_t same = 0;
    for (std::size_t at = script.output.find("same as in the app"); at != std::string::npos; at = script.output.find("same as in the app", at + 1)) ++same;
    EXPECT_EQ(same, 13u) << script.output;
    for (const auto& v : made) EXPECT_TRUE(fs::exists(tmp / "py-out" / v.toObject().value("file").toString().toStdString())) << script.output;

    // the notebook: its code cells in order, from its folder, as Jupyter runs them
    test::writeText(tmp / "nb.py",
                    "import json, sys\n"
                    "nb = json.load(open('recipe.ipynb', encoding='utf-8'))\n"
                    "assert nb['nbformat'] == 4\n"
                    "g = {'__name__': '__main__'}\n"
                    "for c in nb['cells']:\n"
                    "    if c['cell_type'] == 'code': exec(compile(c['source'], 'cell', 'exec'), g)\n"
                    "sys.exit(0 if g['checksums'] == g['APP_CHECKSUMS'] and len(g['checksums']) == 13 else 1)\n");
    const Ran notebook = python({q(tmp / "nb.py")}, o.out);
    EXPECT_EQ(notebook.code, 0) << notebook.output;

    // other files: a copy gives the same datasets, changed data does not
    EXPECT_EQ(python({"recipe.py", "--check", "--input", q(copy)}, o.out).code, 0);
    test::writeText(copy / "u2.csv", "x,note\n3,wrong invoice\n5,\n");
    const Ran changed = python({"recipe.py", "--check", "--input", q(copy)}, o.out);
    EXPECT_EQ(changed.code, 1) << changed.output;
    EXPECT_NE(changed.output.find("step_11: DIFFERENT"), std::string::npos) << changed.output;

    // the folder must be new or empty
    auto again = exportRecipeCode(f.db, o);
    ASSERT_FALSE(again.isOk());
    EXPECT_NE(again.status().message().find("not empty"), std::string::npos);
}
