// v1.1d: a recipe replayed without a window (src/project/Replay): the same data gives the same
// checksums in any folder and with any number of threads; other data does not.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "data/import/CsvSniffer.h"
#include "data/samples/Samples.h"
#include "project/ProjectSession.h"
#include "project/Replay.h"
#include "project/StepParams.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;

namespace {

QJsonObject readRun(const fs::path& out) {
    QFile f(QString::fromStdU16String((out / kRunFile).u16string()));
    EXPECT_TRUE(f.open(QIODevice::ReadOnly));
    return QJsonDocument::fromJson(f.readAll()).object();
}

std::string checksumOf(const std::string& select) {
    auto f = test::openMemoryDb();
    auto r = datasetChecksum(f.conn, "(" + select + ")");
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    return r ? *r : std::string();
}

std::unique_ptr<ProjectSession> newProject(const fs::path& dir) {
    auto s = ProjectSession::create(dir, "replay", "1.1");
    EXPECT_TRUE(s.isOk()) << s.status().toString();
    return s ? std::move(s).value() : nullptr;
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

std::string addCsv(ProjectSession& p, const fs::path& csv) {
    auto sniff = data::sniffCsv(csv);
    EXPECT_TRUE(sniff.isOk()) << sniff.status().toString();
    QJsonObject params = csvImportParams(data::specFromSniff(*sniff));
    params.insert("name", "measurements");
    params.insert("storage", "imported");
    return addStep(p, "import.csv", params, {addSource(p, csv)});
}

Result<QJsonObject> replay(const fs::path& recipe, const fs::path& input, const fs::path& out, int threads = 2) {
    auto f = test::openMemoryDb(threads);
    ReplayOptions o;
    o.recipe = recipe;
    o.input = input;
    o.out = out;
    o.workDir = out.parent_path() / (out.filename().string() + "-work");
    o.appVersion = "1.1";
    auto r = replayRecipe(f.db, o);
    // the thread setting comes back after the derived steps
    EXPECT_EQ(*data::queryInt64(f.conn, "SELECT CAST(current_setting('threads') AS BIGINT)"), threads);
    return r;
}

}  // namespace

TEST(Replay, ChecksumCoversValuesNamesAndTypesButNotTheRowOrder) {
    const std::string base = checksumOf("SELECT * FROM (VALUES (1, 'a'), (2, 'b')) t(x, y)");
    EXPECT_EQ(base.size(), 64u);
    EXPECT_EQ(base, checksumOf("SELECT * FROM (VALUES (2, 'b'), (1, 'a')) t(x, y)"));
    EXPECT_NE(base, checksumOf("SELECT * FROM (VALUES (1, 'a'), (2, 'c')) t(x, y)"));
    EXPECT_NE(base, checksumOf("SELECT * FROM (VALUES (1, 'a'), (2, 'b')) t(x, z)"));
    EXPECT_NE(base, checksumOf("SELECT x::BIGINT AS x, y FROM (VALUES (1, 'a'), (2, 'b')) t(x, y)"));
    // duplicate rows do not cancel out
    EXPECT_NE(checksumOf("SELECT 1 AS x FROM range(2)"), checksumOf("SELECT 2 AS x FROM range(2)"));
    // missing, empty and "N" are three values; values do not run into the next column
    const std::string missing = checksumOf("SELECT NULL::VARCHAR AS x"), empty = checksumOf("SELECT '' AS x"), n = checksumOf("SELECT 'N' AS x");
    EXPECT_NE(missing, empty);
    EXPECT_NE(missing, n);
    EXPECT_NE(empty, n);
    EXPECT_NE(checksumOf("SELECT 'ab' AS x, 'c' AS y"), checksumOf("SELECT 'a' AS x, 'bc' AS y"));
    EXPECT_EQ(checksumOf("SELECT 1 AS x WHERE false").size(), 64u);
}

TEST(Replay, SameDataGivesTheSameChecksumsInAnyFolderAndWithAnyThreads) {
    test::TempDir tmp("replay");
    const fs::path first = tmp / "first", second = tmp / "second";
    fs::create_directories(first);
    fs::create_directories(second);
    data::samples::SensorSpec spec;
    spec.rows = 250000;  // more than one DuckDB row group, so the threads share the work
    const Status written = data::samples::writeFile(data::samples::sensorSql(spec), first / "sensors.csv", {});
    ASSERT_TRUE(written.isOk()) << written.toString();
    fs::copy_file(first / "sensors.csv", second / "sensors.csv");
    const std::string before = test::readBinary(first / "sensors.csv");

    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, first / "sensors.csv");
    const std::string distinct = addStep(*project, "suggestion.apply",
                                         {{"suggestion_id", "s1"}, {"kind", "duplicate_rows"}, {"action", "drop_duplicates"}, {"predicate", ""},
                                          {"name", "no duplicates"}},
                                         {raw});
    data::transform::CleanSpec clean;
    clean.action = "outlier_flag";
    clean.column = "flow_l_min";
    clean.method = "zscore";
    clean.k = 3;
    const std::string flagged = addStep(*project, "clean.column", cleanParams(clean, "flagged"), {distinct});
    addStep(*project, "suggestion.dismiss", {{"suggestion_id", "s2"}, {"kind", "extreme_skew"}}, {flagged});
    data::transform::WindowSpec windows;
    windows.entity = "machine";
    windows.time = "ts";
    windows.signalColumns = {"flow_l_min"};
    windows.length = 5000;  // long enough for the rounding of an average to depend on the order
    windows.stride = 2500;
    addStep(*project, "window.fixed", windowParams(windows, "../windows of 5000"), {flagged});

    auto a = replay(project->dir(), {}, tmp / "out-a", 1);  // the recorded path
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    auto b = replay(project->dir() / "recipe.json", second, tmp / "out-b", 4);
    ASSERT_TRUE(b.isOk()) << b.status().toString();

    const QJsonArray da = a->value("datasets").toArray(), db = b->value("datasets").toArray();
    ASSERT_EQ(da.size(), 4);  // the dismissed suggestion makes no dataset
    ASSERT_EQ(db.size(), 4);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(da[i].toObject().value("checksum"), db[i].toObject().value("checksum")) << i;
        EXPECT_GT(da[i].toObject().value("rows").toDouble(), 0) << i;
    }
    EXPECT_EQ(a->value("checksum"), b->value("checksum"));
    EXPECT_EQ(b->value("status").toString(), "ok");
    EXPECT_FALSE(b->value("sources").toArray()[0].toObject().value("changed").toBool());
    EXPECT_EQ(readRun(tmp / "out-b"), *b);

    // the Parquet files hold exactly the datasets; their names never leave the output folder
    EXPECT_EQ(db[3].toObject().value("file").toString(), "04_windows_of_5000.parquet");
    for (const auto& v : db) {
        const QJsonObject d = v.toObject();
        const fs::path file = tmp / "out-b" / d.value("file").toString().toStdString();
        EXPECT_EQ(checksumOf("SELECT * FROM read_parquet(" + data::sqlPath(file) + ")"), d.value("checksum").toString().toStdString()) << file;
    }
    EXPECT_EQ(test::readBinary(first / "sensors.csv"), before);  // sources are only read

    // an output folder in use is never written to
    auto again = replay(project->dir(), {}, tmp / "out-a");
    ASSERT_FALSE(again.isOk());
    EXPECT_NE(again.status().message().find("not empty"), std::string::npos);
}

TEST(Replay, NewDataIsReadAgainAndMovedColumnsAreRefused) {
    test::TempDir tmp("replay-new");
    for (const char* d : {"old", "new", "moved", "renamed", "fewer", "empty"}) fs::create_directories(tmp / d);
    test::writeText(tmp / "old" / "m.csv", "id,low,high\n1,1.5,10.5\n2,2.5,20.5\n3,3.5,30.5\n");
    test::writeText(tmp / "new" / "m.csv", "id,low,high\n1,1.5,10.5\n2,2.5,20.5\n3,3.5,x\n4,4.5,40.5\n");
    test::writeText(tmp / "moved" / "m.csv", "id,high,low\n1,10.5,1.5\n2,20.5,2.5\n3,30.5,3.5\n");
    test::writeText(tmp / "renamed" / "m.csv", "id,lowest,high\n1,1.5,10.5\n2,2.5,20.5\n3,3.5,30.5\n");
    test::writeText(tmp / "fewer" / "m.csv", "id,low\n1,1.5\n2,2.5\n3,3.5\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    addCsv(*project, tmp / "old" / "m.csv");

    auto old = replay(project->dir(), tmp / "old", tmp / "out-old");
    ASSERT_TRUE(old.isOk()) << old.status().toString();
    auto fresh = replay(project->dir(), tmp / "new", tmp / "out-new");
    ASSERT_TRUE(fresh.isOk()) << fresh.status().toString();
    EXPECT_NE(old->value("checksum"), fresh->value("checksum"));
    EXPECT_TRUE(fresh->value("sources").toArray()[0].toObject().value("changed").toBool());
    EXPECT_EQ(fresh->value("datasets").toArray()[0].toObject().value("rows").toInt(), 4);
    ASSERT_EQ(fresh->value("warnings").toArray().size(), 1);  // "x" is not a number
    EXPECT_TRUE(fresh->value("warnings").toArray()[0].toString().contains("\"high\""));

    auto renamed = replay(project->dir(), tmp / "renamed", tmp / "out-renamed");
    ASSERT_TRUE(renamed.isOk()) << renamed.status().toString();
    ASSERT_EQ(renamed->value("warnings").toArray().size(), 1);
    EXPECT_TRUE(renamed->value("warnings").toArray()[0].toString().contains("lowest"));

    // a failed step is reported in run.json too
    auto moved = replay(project->dir(), tmp / "moved", tmp / "out-moved");
    ASSERT_FALSE(moved.isOk());
    EXPECT_NE(moved.status().message().find("another order"), std::string::npos) << moved.status().message();
    EXPECT_EQ(readRun(tmp / "out-moved").value("status").toString(), "failed");
    EXPECT_FALSE(readRun(tmp / "out-moved").contains("checksum"));
    auto fewer = replay(project->dir(), tmp / "fewer", tmp / "out-fewer");
    ASSERT_FALSE(fewer.isOk());
    EXPECT_NE(fewer.status().message().find("2 columns"), std::string::npos) << fewer.status().message();

    // a missing source: nothing is written
    auto missing = replay(project->dir(), tmp / "empty", tmp / "out-missing");
    ASSERT_FALSE(missing.isOk());
    EXPECT_EQ(missing.status().code(), ErrorCode::NotFound);
    EXPECT_FALSE(fs::exists(tmp / "out-missing"));
}

TEST(Replay, SeveralFilesOtherInputsTextGroupsAndLabels) {
    test::TempDir tmp("replay-inputs");
    const fs::path a = tmp / "a", b = tmp / "b";
    fs::create_directories(a);
    test::writeText(a / "u1.csv", "x,note\n1,late delivery\n2,late parcel\n");
    test::writeText(a / "u2.csv", "x,note\n3,wrong invoice\n4,\n");
    test::writeText(a / "r.json", R"([{"id": 1, "at": {"city": "Oslo"}}, {"id": 2, "at": {"city": "Rome"}}])");
    fs::copy(a, b);

    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string both = addStep(*project, "import.union", {{"name", "both"}, {"source_column", "source"}},
                                     {addSource(*project, a / "u1.csv"), addSource(*project, a / "u2.csv")});
    addStep(*project, "import.source", {{"name", "records"}, {"kind", "json"}, {"flatten", true}}, {addSource(*project, a / "r.json")});
    const std::string groups = addStep(*project, "text.groups", {{"column", "note"}, {"model", "minilm-l6-v2"}, {"seed", 42}, {"name", "groups"}}, {both});
    addStep(*project, "label.cluster", {{"group", 0}, {"label", "delivery"}, {"name", "labelled"}}, {groups});

    const auto run = [&](const fs::path& input, const fs::path& out) {
        auto f = test::openMemoryDb();
        ReplayOptions o;
        o.recipe = project->dir();
        o.input = input;
        o.out = out;
        o.workDir = tmp / "work" / out.filename();
        o.textGroupRunner = [&f](const workers::TextGroupJob& job, const CancellationToken*) -> Result<workers::TextGroupSummary> {
            EXPECT_EQ(job.seed, 42);
            EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
            EDA_RETURN_IF_ERROR(data::executeStatement(
                c, "COPY (SELECT id, 0.5::FLOAT AS x, 0.5::FLOAT AS y, (text LIKE 'wrong%')::INTEGER AS cluster, 0::FLOAT AS outlier FROM read_parquet(" +
                       data::sqlPath(job.dataPath) + ")) TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
            return workers::TextGroupSummary{};
        };
        return replayRecipe(f.db, o);
    };
    auto r1 = run(a, tmp / "o1");
    ASSERT_TRUE(r1.isOk()) << r1.status().toString();
    auto r2 = run(b, tmp / "o2");
    ASSERT_TRUE(r2.isOk()) << r2.status().toString();
    EXPECT_EQ(r1->value("checksum"), r2->value("checksum"));
    ASSERT_EQ(r1->value("datasets").toArray().size(), 4);

    auto f = test::openMemoryDb();
    const std::string labelled = "read_parquet(" + data::sqlPath(tmp / "o2" / "04_labelled.parquet") + ")";
    EXPECT_EQ(*data::queryInt64(f.conn, "SELECT count(*) FROM " + labelled + " WHERE text_label = 'delivery' AND source = 'u1'"), 2);
    EXPECT_EQ(*data::queryInt64(f.conn, "SELECT count(*) FROM " + labelled + " WHERE text_label IS NULL"), 2);

    // without the worker the step fails with the reason
    auto db = test::openMemoryDb();
    ReplayOptions o;
    o.recipe = project->dir();
    o.out = tmp / "o3";
    o.workDir = tmp / "work3";
    auto none = replayRecipe(db.db, o);
    ASSERT_FALSE(none.isOk());
    EXPECT_NE(none.status().message().find("text.groups"), std::string::npos) << none.status().message();
}

TEST(Replay, LabelRulesAndReviewsNeverLabelAnotherRow) {
    namespace tf = data::transform;
    test::TempDir tmp("replay-labels");
    for (const char* d : {"old", "new"}) fs::create_directories(tmp / d);
    test::writeText(tmp / "old" / "t.csv", "id,note\n1,late parcel\n2,wrong invoice\n3,hello there\n");
    test::writeText(tmp / "new" / "t.csv", "id,note\n0,new first row\n1,late parcel\n2,wrong invoice\n3,hello there\n");
    const std::vector<tf::LabelRule> rules = {{"parcel", "pattern", "note", {}, "parcel", {}, "delivery"},
                                              {"two", "values", "id", {"2"}, {}, {}, "billing"},
                                              {"short", "sql", {}, {}, {}, "length(note) < 5", "other"}};
    auto back = labelRulesFromParams(labelRulesParams(rules, "x"));
    ASSERT_TRUE(back.isOk());
    EXPECT_EQ(labelRulesParams(*back, "x"), labelRulesParams(rules, "x"));
    EXPECT_FALSE(reviewFromParams({{"rows", QJsonArray{QJsonObject{{"row", 1}, {"check", "c"}}}}}).isOk());

    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string imported = addCsv(*project, tmp / "old" / "t.csv");
    const std::string ruled = addStep(*project, "label.functions", labelRulesParams(rules, "ruled"), {imported});
    auto first = replay(project->dir(), {}, tmp / "o1");
    ASSERT_TRUE(first.isOk()) << first.status().toString();

    // the decision as the review window makes it: from the queue of the labelled dataset
    auto f = test::openMemoryDb();
    ASSERT_TRUE(data::executeStatement(f.conn, "CREATE TABLE ruled AS SELECT * FROM read_parquet(" + data::sqlPath(tmp / "o1" / "02_ruled.parquet") + ")").isOk());
    data::DatasetInfo info;
    info.relation = "ruled";
    info.columns = {{"id", "BIGINT"}, {"note", "VARCHAR"}, {"weak_label", "VARCHAR"}, {"weak_margin", "DOUBLE"}, {"weak_rules", "VARCHAR"}, {"final_label", "VARCHAR"}};
    auto queue = tf::reviewQueue(f.conn, info, 1);
    ASSERT_TRUE(queue.isOk()) << queue.status().toString();
    ASSERT_EQ(queue->items.size(), 1u);
    ASSERT_EQ(queue->items[0].row, 2);  // no rule votes on "hello there"
    addStep(*project, "label.rows", reviewParams({{2, queue->items[0].check, "greeting"}}, "reviewed"), {ruled});

    auto same = replay(project->dir(), tmp / "old", tmp / "o2", 4);
    ASSERT_TRUE(same.isOk()) << same.status().toString();
    EXPECT_TRUE(same->value("warnings").toArray().isEmpty());
    const auto labels = [&](const char* out) {
        return *data::queryString(f.conn, "SELECT string_agg(id || coalesce(final_label, '-'), ' ' ORDER BY id) FROM read_parquet(" +
                                              data::sqlPath(tmp / out / "03_reviewed.parquet") + ")");
    };
    EXPECT_EQ(labels("o2"), "1delivery 2billing 3greeting");

    // a new first row moves all others: the rules still fit, the decision is left out with a warning
    auto moved = replay(project->dir(), tmp / "new", tmp / "o3");
    ASSERT_TRUE(moved.isOk()) << moved.status().toString();
    EXPECT_EQ(labels("o3"), "0- 1delivery 2billing 3-");
    ASSERT_EQ(moved->value("warnings").toArray().size(), 1);
    EXPECT_TRUE(moved->value("warnings").toArray()[0].toString().contains("1 of 1 reviewed rows"));

    // a recipe cannot read files through a condition
    const std::vector<tf::LabelRule> evil = {{"x", "sql", {}, {}, {}, "id IN (SELECT 1 FROM read_csv('C:/secret.csv'))", "y"}};
    addStep(*project, "label.functions", labelRulesParams(evil, "evil"), {imported});
    auto refused = replay(project->dir(), {}, tmp / "o4");
    ASSERT_FALSE(refused.isOk());
    EXPECT_NE(refused.status().message().find("label rules"), std::string::npos) << refused.status().message();
}

TEST(Replay, PrincipalComponentsUseTheStoredNumbersOnNewData) {
    test::TempDir tmp("replay-pca");
    for (const char* d : {"old", "new"}) fs::create_directories(tmp / d);
    test::writeText(tmp / "old" / "m.csv", "a,b\n1,10.5\n2,20.5\n3,40.5\n");
    test::writeText(tmp / "new" / "m.csv", "a,b\n3,40.5\n9,\n100,900.5\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "m.csv");
    data::transform::PcaSpec spec{{"a", "b"}, {2, 1.0 / 3}, {1, 10}, {{0.6, 0.8}, {0.8, -0.6}}};
    addStep(*project, "pca.scores", pcaParams(spec, "scores"), {raw});
    // numbers that could be written in more than one way: the step's id must survive the file
    data::transform::PcaSpec odd{{"a", "b"}, {1e20, -0.0}, {1e-7, 1e16}, {{1e15, -1.0 / 3}, {123456789012345680.0, 5e-324}}};
    addStep(*project, "pca.scores", pcaParams(odd, "odd"), {raw});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    ASSERT_EQ(loaded->steps.size(), 3u);
    auto back = pcaSpecFromParams(loaded->steps[2].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->columns, odd.columns);
    EXPECT_EQ(back->center, odd.center);
    EXPECT_EQ(back->scale, odd.scale);
    EXPECT_EQ(back->weights, odd.weights);

    auto first = replay(project->dir(), {}, tmp / "o1", 1);
    ASSERT_TRUE(first.isOk()) << first.status().toString();
    auto again = replay(project->dir(), tmp / "old", tmp / "o2", 4);
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    EXPECT_EQ(first->value("checksum"), again->value("checksum"));

    auto other = replay(project->dir(), tmp / "new", tmp / "o3");
    ASSERT_TRUE(other.isOk()) << other.status().toString();
    const QJsonObject scores = other->value("datasets").toArray()[1].toObject();
    const std::string file = data::sqlPath(tmp / "o3" / scores.value("file").toString().toStdString());
    auto db = test::openMemoryDb();
    auto same = data::queryDouble(db.conn, "SELECT pc1 FROM read_parquet(" + file + ") WHERE a = 3");
    ASSERT_TRUE(same.isOk()) << same.status().toString();
    EXPECT_NEAR(*same, (3 - 2) * 0.6 + (40.5 - 1.0 / 3) / 10 * 0.8, 1e-12);
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(*) FROM read_parquet(" + file + ") WHERE pc1 IS NULL AND pc2 IS NULL"), 1);

    QJsonObject broken = pcaParams(spec, "x");
    broken.insert("center", QJsonArray{"1; DROP TABLE t", 2});
    EXPECT_FALSE(pcaSpecFromParams(broken).isOk());
}

// v1.2 U1: cluster.assign keeps its fit; new rows go to the nearest stored centre (k-means) or the
// most likely stored component (mixture), never to a new fit, with the same checksums in any thread count.
TEST(Replay, ClustersUseTheStoredFitOnNewData) {
    test::TempDir tmp("replay-clusters");
    for (const char* d : {"old", "new"}) fs::create_directories(tmp / d);
    test::writeText(tmp / "old" / "m.csv", "a,b\n0,0\n1,1\n10,10\n11,11\n");
    test::writeText(tmp / "new" / "m.csv", "a,b\n-5,-5\n9,\n30,30\n4,4\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "m.csv");
    data::transform::ClusterSpec km;
    km.columns = {"a", "b"};
    km.center = {5.5, 5.5};
    km.scale = {1.0 / 3, 5.5};
    km.centers = {{-15, -0.9}, {15, 0.9}};
    addStep(*project, "cluster.assign", clusterParams(km, false, "kmeans"), {raw});
    data::transform::ClusterSpec mix = km;
    mix.method = data::transform::ClusterMethod::Mixture;
    mix.variances = {{1e-7, 0.1}, {2.5, 1.0 / 7}};
    mix.weights = {0.25, 0.75};
    addStep(*project, "cluster.assign", clusterParams(mix, true, "mixture"), {raw});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    ASSERT_EQ(loaded->steps.size(), 3u);
    auto back = clusterSpecFromParams(loaded->steps[2].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->method, data::transform::ClusterMethod::Mixture);
    EXPECT_EQ(back->center, mix.center);
    EXPECT_EQ(back->scale, mix.scale);
    EXPECT_EQ(back->centers, mix.centers);
    EXPECT_EQ(back->variances, mix.variances);
    EXPECT_EQ(back->weights, mix.weights);
    EXPECT_EQ(loaded->steps[2].params.value("fit_rows").toString(), "train");

    auto first = replay(project->dir(), {}, tmp / "o1", 1);
    ASSERT_TRUE(first.isOk()) << first.status().toString();
    auto again = replay(project->dir(), tmp / "old", tmp / "o2", 4);
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    EXPECT_EQ(first->value("checksum"), again->value("checksum"));

    auto other = replay(project->dir(), tmp / "new", tmp / "o3");
    ASSERT_TRUE(other.isOk()) << other.status().toString();
    const QJsonObject out = other->value("datasets").toArray()[1].toObject();
    const std::string file = data::sqlPath(tmp / "o3" / out.value("file").toString().toStdString());
    auto db = test::openMemoryDb();
    auto label = [&](int a) { return data::queryString(db.conn, "SELECT coalesce(cluster, 'none') FROM read_parquet(" + file + ") WHERE a = " + std::to_string(a)); };
    EXPECT_EQ(*label(-5), "1");
    EXPECT_EQ(*label(30), "2");
    EXPECT_EQ(*label(4), "1");
    EXPECT_EQ(*label(9), "none");
    // the distance is in scaled units: a = 30 is (30 - 5.5) * 3 = 73.5 from 15 on a, (30 - 5.5) / 5.5 - 0.9 on b
    auto d = data::queryDouble(db.conn, "SELECT cluster_distance FROM read_parquet(" + file + ") WHERE a = 30");
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    EXPECT_NEAR(*d, std::hypot(73.5 - 15, 24.5 / 5.5 - 0.9), 1e-9);

    QJsonObject broken = clusterParams(km, false, "x");
    broken.insert("scale", QJsonArray{"1; DROP TABLE t", "2"});
    EXPECT_FALSE(clusterSpecFromParams(broken).isOk());
    broken = clusterParams(km, false, "x");
    broken.insert("method", "dbscan");
    EXPECT_FALSE(clusterSpecFromParams(broken).isOk());
}

// v1.2 U1: HDBSCAN / agglomerative from the AI pack: the worker gets the scaled complete rows with the
// fit flag (the train split only, when asked) and its Parquet is joined by rowid; noise stays "noise".
TEST(Replay, PackClustersReadTheWorkersParquetByRow) {
    test::TempDir tmp("replay-pack-clusters");
    fs::create_directories(tmp / "in");
    test::writeText(tmp / "in" / "m.csv", "a,b,split\n0,0,train\n1,1,test\n10,10,train\n11,,train\n50,50,train\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "in" / "m.csv");
    data::transform::PackClusterSpec spec;
    spec.method = data::transform::PackClusterMethod::Hdbscan;
    spec.columns = {"a", "b"};
    spec.center = {10, 10};
    spec.scale = {5, 5};
    spec.minClusterSize = 2;
    spec.trainOnly = true;
    addStep(*project, "cluster.pack", packClusterParams(spec, "hdb"), {raw});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    auto back = packClusterSpecFromParams(loaded->steps[1].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->method, spec.method);
    EXPECT_EQ(back->minClusterSize, 2);
    EXPECT_TRUE(back->trainOnly);

    int runs = 0;
    const auto run = [&](const fs::path& out) {
        auto f = test::openMemoryDb();
        ReplayOptions o;
        o.recipe = project->dir();
        o.input = tmp / "in";
        o.out = out;
        o.workDir = tmp / "work" / out.filename();
        o.packClusterRunner = [&f, &runs](const workers::PackClusterJob& job, const CancellationToken*) -> Result<workers::PackClusterSummary> {
            ++runs;
            EXPECT_EQ(job.method, "hdbscan");
            EXPECT_EQ(job.minClusterSize, 2);
            EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
            const std::string in = "read_parquet(" + data::sqlPath(job.dataPath) + ")";
            // what the worker gets: the complete rows, scaled, and which of them it may fit on
            EXPECT_EQ(*data::queryString(c, "SELECT string_agg(id || ':' || fit || ':' || x0, ',' ORDER BY id) FROM " + in),
                      "0:true:-2.0,1:false:-1.8,2:true:0.0,4:true:8.0");
            EDA_RETURN_IF_ERROR(data::executeStatement(
                c, "COPY (SELECT id, CASE WHEN x0 > 5 THEN 'noise' WHEN x0 < -1 THEN '1' ELSE '2' END AS cluster, 0.75 AS cluster_prob FROM " + in +
                       ") TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
            return workers::PackClusterSummary{};
        };
        return replayRecipe(f.db, o);
    };
    auto r1 = run(tmp / "o1");
    ASSERT_TRUE(r1.isOk()) << r1.status().toString();
    auto r2 = run(tmp / "o2");
    ASSERT_TRUE(r2.isOk()) << r2.status().toString();
    EXPECT_EQ(runs, 2);
    EXPECT_EQ(r1->value("checksum"), r2->value("checksum"));
    const QJsonObject out = r1->value("datasets").toArray()[1].toObject();
    const std::string file = data::sqlPath(tmp / "o1" / out.value("file").toString().toStdString());
    auto db = test::openMemoryDb();
    EXPECT_EQ(*data::queryString(db.conn, "SELECT string_agg(coalesce(cluster, 'none'), ',' ORDER BY a) FROM read_parquet(" + file + ")"),
              "1,1,2,none,noise");
    EXPECT_EQ(*data::queryInt64(db.conn, "SELECT count(cluster_prob) FROM read_parquet(" + file + ")"), 4);

    QJsonObject broken = packClusterParams(spec, "x");
    broken.insert("method", "kmeans");
    EXPECT_FALSE(packClusterSpecFromParams(broken).isOk());
    broken = packClusterParams(spec, "x");
    broken.insert("center", QJsonArray{"1; DROP TABLE t", "2"});
    EXPECT_FALSE(packClusterSpecFromParams(broken).isOk());

    // v1.4 S3: DBSCAN keeps its radius and neighbours in the step
    spec.method = data::transform::PackClusterMethod::Dbscan;
    spec.eps = 0.42;
    spec.minSamples = 6;
    const QJsonObject dbscan = packClusterParams(spec, "db");
    EXPECT_FALSE(dbscan.contains("min_cluster_size"));
    auto again = packClusterSpecFromParams(dbscan);
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    EXPECT_EQ(again->method, data::transform::PackClusterMethod::Dbscan);
    EXPECT_DOUBLE_EQ(again->eps, 0.42);
    EXPECT_EQ(again->minSamples, 6);
}

// v1.2 U2: anomaly scores: the stored robust z / Mahalanobis numbers score new rows (never fitted
// again), the same data gives the same checksum, and the AI pack's Parquet is joined by row.
TEST(Replay, AnomalyScoresUseTheStoredFitAndThePacksParquet) {
    test::TempDir tmp("replay-anomalies");
    for (const char* d : {"old", "new"}) fs::create_directories(tmp / d);
    test::writeText(tmp / "old" / "m.csv", "a,b\n0,0\n1,1\n2,2\n30,3\n");
    test::writeText(tmp / "new" / "m.csv", "a,b\n-50,0\n1,\n2,2\n4,-4\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "m.csv");
    data::transform::AnomalySpec z;
    z.columns = {"a", "b"};
    z.center = {1.5, 1.5};
    z.scale = {1.0 / 3, 2};
    z.threshold = 10;
    addStep(*project, "anomaly.assign", anomalyParams(z, false, "robust"), {raw});
    data::transform::AnomalySpec m = z;
    m.method = data::transform::AnomalyMethod::Mahalanobis;
    m.precision = {{1.0 / 0.19, -0.9 / 0.19}, {-0.9 / 0.19, 1.0 / 0.19}};
    m.threshold = 3;
    addStep(*project, "anomaly.assign", anomalyParams(m, true, "mahalanobis"), {raw});
    data::transform::PackAnomalySpec pack;
    pack.columns = {"a"};
    pack.center = {0};
    pack.scale = {1};
    pack.method = data::transform::PackAnomalyMethod::Lof;
    addStep(*project, "anomaly.pack", packAnomalyParams(pack, "lof"), {raw});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    auto back = anomalySpecFromParams(loaded->steps[2].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->precision, m.precision);
    EXPECT_EQ(back->threshold, 3.0);
    EXPECT_EQ(loaded->steps[2].params.value("fit_rows").toString(), "train");
    auto backPack = packAnomalySpecFromParams(loaded->steps[3].params);
    ASSERT_TRUE(backPack.isOk()) << backPack.status().toString();
    EXPECT_EQ(backPack->method, data::transform::PackAnomalyMethod::Lof);

    const auto run = [&](const fs::path& input, const fs::path& out) {
        auto f = test::openMemoryDb();
        ReplayOptions o;
        o.recipe = project->dir();
        o.input = input;
        o.out = out;
        o.workDir = tmp / "work" / out.filename();
        o.packAnomalyRunner = [&f](const workers::PackAnomalyJob& job, const CancellationToken*) -> Result<workers::PackAnomalySummary> {
            EXPECT_EQ(job.method, "lof");
            EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
            EDA_RETURN_IF_ERROR(data::executeStatement(c, "COPY (SELECT id, abs(x0) AS anomaly_score, abs(x0) > 20 AS is_anomaly FROM read_parquet(" +
                                                              data::sqlPath(job.dataPath) + ")) TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
            return workers::PackAnomalySummary{};
        };
        return replayRecipe(f.db, o);
    };
    auto first = run({}, tmp / "o1");
    ASSERT_TRUE(first.isOk()) << first.status().toString();
    auto again = run(tmp / "old", tmp / "o2");
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    EXPECT_EQ(first->value("checksum"), again->value("checksum"));
    auto other = run(tmp / "new", tmp / "o3");
    ASSERT_TRUE(other.isOk()) << other.status().toString();
    auto db = test::openMemoryDb();
    const auto file = [&](int i) {
        return data::sqlPath(tmp / "o3" / other->value("datasets").toArray()[i].toObject().value("file").toString().toStdString());
    };
    const auto flags = [&](int i) {
        auto r = data::queryString(db.conn, "SELECT string_agg(coalesce(CAST(is_anomaly AS VARCHAR), 'none'), ',' ORDER BY file_row_number) FROM read_parquet(" + file(i) + ", file_row_number = true)");
        return r.isOk() ? *r : "error: " + r.status().toString();
    };
    // robust z: the largest |z|; a = -50 is (-50 - 1.5) * 3 = -154.5 -> 154.5; b missing -> no score
    EXPECT_EQ(flags(1), "true,none,false,false");
    auto score = data::queryDouble(db.conn, "SELECT anomaly_score FROM read_parquet(" + file(1) + ") WHERE a = -50");
    ASSERT_TRUE(score.isOk()) << score.status().toString();
    EXPECT_NEAR(*score, 154.5, 1e-9);
    // Mahalanobis: (4, -4) breaks the correlation; (2, 2) does not
    EXPECT_EQ(flags(2), "true,none,false,true");
    EXPECT_EQ(flags(3), "true,false,false,false");

    QJsonObject broken = anomalyParams(z, false, "x");
    broken.insert("threshold", "1; DROP TABLE t");
    EXPECT_FALSE(anomalySpecFromParams(broken).isOk());
}

// v1.2 U3: a UMAP / t-SNE map is read from the worker's Parquet by row; NaN (no place) becomes NULL.
TEST(Replay, PackMapReadsTheWorkersParquetByRow) {
    test::TempDir tmp("replay-map");
    fs::create_directories(tmp / "old");
    test::writeText(tmp / "old" / "m.csv", "a,b,split\n1,10,train\n2,,train\n3,30,test\n4,40,train\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "m.csv");
    data::transform::PackMapSpec spec;
    spec.method = data::transform::PackMapMethod::Tsne;
    spec.columns = {"a", "b"};
    spec.center = {0, 0};
    spec.scale = {1, 10};
    spec.perplexity = 5;
    spec.trainOnly = true;
    addStep(*project, "map.pack", packMapParams(spec, "map"), {raw});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    auto back = packMapSpecFromParams(loaded->steps[1].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->method, data::transform::PackMapMethod::Tsne);
    EXPECT_EQ(back->perplexity, 5.0);
    EXPECT_TRUE(back->trainOnly);

    auto f = test::openMemoryDb();
    ReplayOptions o;
    o.recipe = project->dir();
    o.out = tmp / "o1";
    o.workDir = tmp / "work";
    o.packMapRunner = [&f](const workers::PackMapJob& job, const CancellationToken*) -> Result<workers::PackMapSummary> {
        EXPECT_EQ(job.method, "tsne");
        EXPECT_EQ(job.perplexity, 5.0);
        EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
        // the fit flag is the train split; t-SNE places only those rows
        EDA_RETURN_IF_ERROR(data::executeStatement(c, "COPY (SELECT id, CASE WHEN fit THEN x0 ELSE 'NaN'::DOUBLE END AS map_x, CASE WHEN fit THEN x1 "
                                                      "ELSE 'NaN'::DOUBLE END AS map_y FROM read_parquet(" + data::sqlPath(job.dataPath) + ")) TO " +
                                                          data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
        return workers::PackMapSummary{};
    };
    auto run = replayRecipe(f.db, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    auto db = test::openMemoryDb();
    const std::string file = data::sqlPath(tmp / "o1" / run->value("datasets").toArray()[1].toObject().value("file").toString().toStdString());
    auto placed = data::queryString(db.conn, "SELECT string_agg(coalesce(CAST(map_x AS VARCHAR), '-') || '/' || coalesce(CAST(map_y AS VARCHAR), '-'), ' ' "
                                             "ORDER BY file_row_number) FROM read_parquet(" + file + ", file_row_number = true)");
    ASSERT_TRUE(placed.isOk()) << placed.status().toString();
    EXPECT_EQ(*placed, "1.0/1.0 -/- -/- 4.0/4.0") << "row 2 has no b, row 3 is a test row";
}

// v1.2 U4d: text.neardup sends the texts (id = rowid) and joins the worker's groups back by row; a second
// run on a dataset that has near_dup_group replaces the column.
TEST(Replay, NearDuplicatesJoinTheWorkersGroupsByRow) {
    test::TempDir tmp("replay-neardup");
    fs::create_directories(tmp / "old");
    test::writeText(tmp / "old" / "t.csv", "n,note\n1,parcel late\n2,\n3,late parcel\n4,invoice wrong\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "t.csv");
    data::transform::NearDupSpec spec;
    spec.column = "note";
    spec.threshold = 0.9;
    const std::string first = addStep(*project, "text.neardup", nearDupParams(spec, "dups"), {raw});
    spec.threshold = 0.99;
    addStep(*project, "text.neardup", nearDupParams(spec, "dups again"), {first});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    auto back = nearDupSpecFromParams(loaded->steps[1].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->column, "note");
    EXPECT_EQ(back->threshold, 0.9);

    auto f = test::openMemoryDb();
    ReplayOptions o;
    o.recipe = project->dir();
    o.out = tmp / "o1";
    o.workDir = tmp / "work";
    std::vector<double> thresholds;
    o.nearDupRunner = [&f, &thresholds](const workers::NearDupJob& job, const CancellationToken*) -> Result<workers::NearDupSummary> {
        thresholds.push_back(job.threshold);
        EXPECT_EQ(job.model, "minilm-l6-v2");
        EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
        // a stand-in: texts with "parcel" are group 1 (the second run: group 7)
        const std::string g = job.threshold > 0.95 ? "7" : "1";
        EDA_RETURN_IF_ERROR(data::executeStatement(c, "COPY (SELECT id, CASE WHEN text LIKE '%parcel%' THEN " + g + " END::INTEGER AS near_dup_group FROM read_parquet(" +
                                                          data::sqlPath(job.dataPath) + ")) TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
        return workers::NearDupSummary{};
    };
    auto run = replayRecipe(f.db, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    EXPECT_EQ(thresholds, (std::vector<double>{0.9, 0.99}));
    auto db = test::openMemoryDb();
    const auto datasets = run->value("datasets").toArray();
    ASSERT_EQ(datasets.size(), 3);
    for (int i : {1, 2}) {
        const std::string file = data::sqlPath(tmp / "o1" / datasets[i].toObject().value("file").toString().toStdString());
        auto groups = data::queryString(db.conn, "SELECT string_agg(coalesce(CAST(near_dup_group AS VARCHAR), '-'), ' ' ORDER BY file_row_number) "
                                                 "FROM read_parquet(" + file + ", file_row_number = true)");
        ASSERT_TRUE(groups.isOk()) << groups.status().toString();
        EXPECT_EQ(*groups, i == 1 ? "1 - 1 -" : "7 - 7 -") << "row 2 has no text";
        auto columns = data::queryString(db.conn, "SELECT string_agg(column_name, ',') FROM (DESCRIBE SELECT * FROM read_parquet(" + file + "))");
        ASSERT_TRUE(columns.isOk());
        EXPECT_EQ(*columns, "n,note,near_dup_group") << "replaced, not added twice";
    }
}

// v1.2 U5: log.templates joins the worker's templates by row; running it again replaces the columns.
TEST(Replay, LogTemplatesJoinTheWorkersTemplatesByRow) {
    test::TempDir tmp("replay-logs");
    fs::create_directories(tmp / "old");
    test::writeText(tmp / "old" / "t.csv", "n,message\n1,User u1 logged in\n2,\n3,User u2 logged in\n4,Disk full\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "t.csv");
    data::transform::LogTemplatesSpec spec;
    spec.column = "message";
    spec.params = 1;
    const std::string first = addStep(*project, "log.templates", logTemplatesParams(spec, "templates"), {raw});
    spec.similarity = 0.6;
    spec.params = 2;
    addStep(*project, "log.templates", logTemplatesParams(spec, "templates again"), {first});
    auto loaded = loadRecipe(project->dir());
    ASSERT_TRUE(loaded.isOk()) << loaded.status().toString();
    auto back = logTemplatesSpecFromParams(loaded->steps[1].params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->column, "message");
    EXPECT_EQ(back->similarity, 0.4);
    EXPECT_EQ(back->params, 1);

    auto f = test::openMemoryDb();
    ReplayOptions o;
    o.recipe = project->dir();
    o.out = tmp / "o1";
    o.workDir = tmp / "work";
    std::vector<int> params;
    o.logTemplatesRunner = [&f, &params](const workers::LogTemplatesJob& job, const CancellationToken*) -> Result<workers::LogTemplatesSummary> {
        params.push_back(job.params);
        EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
        // a stand-in: "User <*> logged in" is template 1 with the user as param_1
        EDA_RETURN_IF_ERROR(data::executeStatement(c, "COPY (SELECT id, CASE WHEN text LIKE 'User%' THEN 1 ELSE 2 END::INTEGER AS template_id, CASE WHEN text "
                                                      "LIKE 'User%' THEN 'User <*> logged in' ELSE text END AS template, CASE WHEN text LIKE 'User%' THEN "
                                                      "split_part(text, ' ', 2) END AS param_1, NULL::VARCHAR AS param_2 FROM read_parquet(" +
                                                          data::sqlPath(job.dataPath) + ")) TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
        return workers::LogTemplatesSummary{};
    };
    auto run = replayRecipe(f.db, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    EXPECT_EQ(params, (std::vector<int>{1, 2}));
    auto db = test::openMemoryDb();
    const auto datasets = run->value("datasets").toArray();
    ASSERT_EQ(datasets.size(), 3);
    for (int i : {1, 2}) {
        const std::string file = data::sqlPath(tmp / "o1" / datasets[i].toObject().value("file").toString().toStdString());
        auto ids = data::queryString(db.conn, "SELECT string_agg(coalesce(CAST(template_id AS VARCHAR), '-') || ':' || coalesce(param_1, ''), ' ' "
                                              "ORDER BY file_row_number) FROM read_parquet(" + file + ", file_row_number = true)");
        ASSERT_TRUE(ids.isOk()) << ids.status().toString();
        EXPECT_EQ(*ids, "1:u1 -: 1:u2 2:") << "row 2 has no message";
        auto columns = data::queryString(db.conn, "SELECT string_agg(column_name, ',') FROM (DESCRIBE SELECT * FROM read_parquet(" + file + "))");
        ASSERT_TRUE(columns.isOk());
        EXPECT_EQ(*columns, i == 1 ? "n,message,template_id,template,param_1" : "n,message,template_id,template,param_1,param_2") << "replaced, not added twice";
    }
}

// v1.2 U4: a text.extract step runs again on new data with the stored pattern; a damaged pattern stops the replay.
TEST(Replay, TextExtractRunsTheStoredPatternOnNewData) {
    test::TempDir tmp("replay-text");
    for (const char* d : {"old", "new"}) fs::create_directories(tmp / d);
    test::writeText(tmp / "old" / "t.csv", "id,note\n1,order 12 done\n2,none\n");
    test::writeText(tmp / "new" / "t.csv", "id,note\n1,order 7\n2,order 300 late\n3,\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string raw = addCsv(*project, tmp / "old" / "t.csv");
    data::transform::TextExtractSpec spec;
    spec.column = "note";
    spec.kind = "pattern";
    spec.pattern = "own";
    spec.regex = R"(order (\d+))";
    spec.type = "number";
    spec.output = "order_no";
    addStep(*project, "text.extract", textExtractParams(spec, "orders"), {raw});
    data::transform::TextExtractSpec words;
    words.column = "note";
    words.features = {"words"};
    addStep(*project, "text.extract", textExtractParams(words, "words"), {raw});
    auto f = test::openMemoryDb();
    ReplayOptions o;
    o.recipe = project->dir();
    o.input = tmp / "new";
    o.out = tmp / "o1";
    auto run = replayRecipe(f.db, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    auto db = test::openMemoryDb();
    const auto file = [&](int i) { return data::sqlPath(tmp / "o1" / run->value("datasets").toArray()[i].toObject().value("file").toString().toStdString()); };
    EXPECT_EQ(*data::queryString(db.conn, "SELECT string_agg(coalesce(CAST(order_no AS VARCHAR), '-'), ',' ORDER BY id) FROM read_parquet(" + file(1) + ")"),
              "7.0,300.0,-");
    EXPECT_EQ(*data::queryString(db.conn, "SELECT string_agg(coalesce(CAST(note_words AS VARCHAR), '-'), ',' ORDER BY id) FROM read_parquet(" + file(2) + ")"),
              "2,3,-");

    QJsonObject broken = textExtractParams(spec, "x");
    broken.insert("regex", "order ((");
    auto back = textExtractSpecFromParams(broken);
    ASSERT_TRUE(back.isOk()) << "read, then refused when checked";
    ASSERT_TRUE(data::executeStatement(db.conn, "CREATE TABLE t AS SELECT 'order 1' AS note").isOk());
    data::DatasetInfo t;
    t.relation = "t";
    data::ColumnInfo note;
    note.name = "note";
    note.type = "VARCHAR";
    t.columns = {note};
    EXPECT_FALSE(data::transform::checkTextExtract(db.conn, *back, t).isOk());
}

TEST(Replay, JoinsTwoDatasetsAndWarnsWhenNewDataMatchesDifferently) {
    test::TempDir tmp("replay-join");
    for (const char* d : {"old", "new"}) {
        fs::create_directories(tmp / d);
        test::writeText(tmp / d / "orders.csv", "order_no,customer\n1,10\n2,20\n3,10\n");
    }
    test::writeText(tmp / "old" / "customers.csv", "id,city\n10,Oslo\n20,Rome\n");
    test::writeText(tmp / "new" / "customers.csv", "id,city\n10,Oslo\n20,Rome\n10,Bergen\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string orders = addCsv(*project, tmp / "old" / "orders.csv");
    const std::string customers = addCsv(*project, tmp / "old" / "customers.csv");
    data::transform::JoinSpec join{"inner", {{"customer", "id"}}};
    const std::string joined = addStep(*project, "join.tables", joinParams(join, "orders with city"), {orders, customers});
    // the sides are not interchangeable
    EXPECT_NE(joined, outputIdFor("join.tables", joinParams(join, "orders with city"), {customers, orders}));
    auto back = joinSpecFromParams(joinParams(join, "x"));
    ASSERT_TRUE(back.isOk());
    EXPECT_EQ(back->type, join.type);
    EXPECT_EQ(back->keys, join.keys);

    auto one = replay(project->dir(), {}, tmp / "o1", 1);
    ASSERT_TRUE(one.isOk()) << one.status().toString();
    auto four = replay(project->dir(), tmp / "old", tmp / "o4", 4);
    ASSERT_TRUE(four.isOk()) << four.status().toString();
    EXPECT_EQ(one->value("checksum"), four->value("checksum"));
    EXPECT_EQ(one->value("datasets").toArray()[2].toObject().value("rows").toInt(), 3);
    EXPECT_TRUE(one->value("warnings").toArray().isEmpty());

    auto fresh = replay(project->dir(), tmp / "new", tmp / "o-new");
    ASSERT_TRUE(fresh.isOk()) << fresh.status().toString();
    EXPECT_EQ(fresh->value("datasets").toArray()[2].toObject().value("rows").toInt(), 5);
    ASSERT_FALSE(fresh->value("warnings").toArray().isEmpty());
    EXPECT_TRUE(fresh->value("warnings").toArray()[0].toString().contains("Many-to-many"));
}

TEST(Replay, RefusesRecipesItCannotRun) {
    test::TempDir tmp("replay-bad");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    EXPECT_NE(replay(project->dir(), {}, tmp / "o").status().message().find("no steps"), std::string::npos);

    for (const char* d : {"x", "y"}) {
        fs::create_directories(tmp / d);
        test::writeText(tmp / d / "same.csv", "v\n" + std::string(d) + "\n");
        addCsv(*project, tmp / d / "same.csv");
    }
    EXPECT_TRUE(replay(project->dir(), {}, tmp / "o-recorded").isOk());  // the recorded paths are clear
    EXPECT_NE(replay(project->dir(), tmp / "x", tmp / "o").status().message().find("two sources are called same.csv"), std::string::npos);

    // recipe.json alone: the sources are unknown
    fs::create_directories(tmp / "alone");
    fs::copy_file(project->dir() / "recipe.json", tmp / "alone" / "monthly.json");
    EXPECT_NE(replay(tmp / "alone" / "monthly.json", tmp / "x", tmp / "o").status().message().find("sources.json"), std::string::npos);
    EXPECT_FALSE(fs::exists(tmp / "o"));
}

TEST(Replay, LabelIssuesStepRunsTheCheckAndKeepsEveryRow) {
    test::TempDir tmp("replay-issues");
    test::writeText(tmp / "t.csv", "note,lab\nlate parcel,delivery\nwrong invoice,billing\nlate box,billing\n,delivery\n");
    auto project = newProject(tmp / "p.edaproj");
    ASSERT_TRUE(project);
    const std::string imported = addCsv(*project, tmp / "t.csv");
    addStep(*project, "label.issues",
            {{"column", "note"}, {"label_column", "lab"}, {"group", ""}, {"model", "minilm-l6-v2"}, {"seed", 42}, {"name", "checked"}}, {imported});

    auto f = test::openMemoryDb();
    ReplayOptions o;
    o.recipe = project->dir();
    o.out = tmp / "o1";
    o.workDir = tmp / "work";
    o.labelIssuesRunner = [&f](const workers::LabelIssuesJob& job, const CancellationToken*) -> Result<workers::LabelIssuesSummary> {
        EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(f.db));
        // the input holds the 3 rows with a text and a label, keyed by position
        EXPECT_EQ(*data::queryInt64(c, "SELECT count(*) FROM read_parquet(" + data::sqlPath(job.dataPath) + ")"), 3);
        EDA_RETURN_IF_ERROR(data::executeStatement(
            c, "COPY (SELECT id, (text LIKE 'late box') AS issue, 0.2::FLOAT AS quality, 'delivery' AS suggested FROM read_parquet(" + data::sqlPath(job.dataPath) +
                   ")) TO " + data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
        return workers::LabelIssuesSummary{};
    };
    auto r = replayRecipe(f.db, o);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    auto g = test::openMemoryDb();
    const std::string out = "read_parquet(" + data::sqlPath(tmp / "o1" / "02_checked.parquet") + ")";
    EXPECT_EQ(*data::queryInt64(g.conn, "SELECT count(*) FROM " + out), 4);
    EXPECT_EQ(*data::queryInt64(g.conn, "SELECT count(*) FROM " + out + " WHERE label_issue"), 1);
    EXPECT_EQ(*data::queryInt64(g.conn, "SELECT count(*) FROM " + out + " WHERE label_issue IS NULL"), 1);  // the row without a text
}
