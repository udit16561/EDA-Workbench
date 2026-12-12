// v1.1d: a recipe replayed without a window (src/project/Replay): the same data gives the same
// checksums in any folder and with any number of threads; other data does not.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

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
