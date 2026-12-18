// v1.0 item 4: the native client runs the real text grouping worker (python_label_worker with the
// local MiniLM model): manifest in, Parquet + result file out, three text families -> groups whose
// keywords name them. Skipped when the label venv is not installed.
#include <gtest/gtest.h>

#include <QCoreApplication>

#include <cstdio>
#include <set>

#include "data/duckdb/DuckDb.h"
#include "data/import/SourceTables.h"
#include "data/transform/Clusters.h"
#include "data/samples/Samples.h"
#include "data/transform/TextSimilar.h"
#include "support/TestUtil.h"
#include "workers/TextGroupJob.h"

using namespace eda;
using namespace eda::data;
using namespace eda::workers;

namespace {

TextGroupConfig config() {
    const std::filesystem::path dir = EDA_TEST_LABEL_WORKER;
    TextGroupConfig c;
    c.python = dir / ".venv" / "Scripts" / "python.exe";
    c.script = dir / "label_job.py";
    return c;
}

}  // namespace

TEST(TextGroupWorker, MissingInstallIsAReasonNotACrash) {
    TextGroupConfig c;
    c.python = "Z:/nope/python.exe";
    EXPECT_FALSE(textGroupUnavailableReason(c).empty());
    auto r = runTextGroups(c, TextGroupJob{}, nullptr);
    ASSERT_FALSE(r.isOk());
    EXPECT_EQ(r.status().code(), ErrorCode::NotFound);
}

TEST(TextGroupWorker, AiPackIsFoundOnlyWhenComplete) {
    test::TempDir app("aipack");
    const auto pack = app / "aipack";
    EXPECT_FALSE(findAiPack(app.path()));
    for (const char* d : {"python", "python_label_worker"}) std::filesystem::create_directories(pack / d);
    test::writeText(pack / "python" / "python.exe", "");
    test::writeText(pack / "python_label_worker" / "label_job.py", "");
    EXPECT_FALSE(findAiPack(app.path())) << "no models";
    std::filesystem::create_directories(pack / "models");
    const auto c = findAiPack(app.path());
    ASSERT_TRUE(c);
    EXPECT_TRUE(textGroupUnavailableReason(*c).empty());
    EXPECT_EQ(c->toolsRoot, pack) << "the models come from the pack, not from EDA_TOOLS_ROOT";
}

TEST(TextGroupWorker, AnOlderAiPackSaysThatItCannotReadPdf) {
    test::TempDir dir("old-pack");
    TextGroupConfig c;
    EXPECT_NE(pdfUnavailableReason(c).find("needs the AI pack"), std::string::npos);
    c.python = dir / "python.exe";
    c.script = dir / "label_job.py";
    test::writeText(c.python, "");
    test::writeText(c.script, "");
    EXPECT_TRUE(textGroupUnavailableReason(c).empty());
    EXPECT_NE(pdfUnavailableReason(c).find("replace it"), std::string::npos);
    test::writeText(dir / "pdf_job.py", "");
    EXPECT_TRUE(pdfUnavailableReason(c).empty());
}

// A one-page PDF written by hand, read by the real worker into a documents dataset.
TEST(TextGroupWorker, PdfDocumentsEndToEnd) {
    const TextGroupConfig c = config();
    if (!pdfUnavailableReason(c).empty()) GTEST_SKIP() << pdfUnavailableReason(c);
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("pdf-worker");
    const std::string stream = "BT /F1 12 Tf 20 100 Td (The delivery arrived late) Tj ET";
    const std::string objects[] = {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                                   "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>",
                                   "<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "\nendstream",
                                   "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"};
    std::string pdf = "%PDF-1.4\n", xref = "xref\n0 6\n0000000000 65535 f \n";
    for (int i = 0; i < 5; ++i) {
        char offset[32];
        std::snprintf(offset, sizeof offset, "%010zu 00000 n \n", pdf.size());
        xref += offset;
        pdf += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    pdf += xref + "trailer << /Size 6 /Root 1 0 R >>\nstartxref\n" + std::to_string(pdf.size()) + "\n%%EOF\n";
    const auto file = dir / "r\u00e9port.pdf";
    test::writeText(file, pdf);
    TableSource s;
    s.kind = SourceKind::Documents;
    s.files = {file};
    s.name = "Docs";
    DatasetCatalog catalog;
    std::vector<std::string> warnings;
    const PdfReader reader = [&](const auto& files, const auto& parquet, const CancellationToken* token) {
        return readPdfText(c, files, parquet, dir / "job", token);
    };
    auto d = importTableSource(f.conn, catalog, s, dir / "temp", reader, warnings);
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    EXPECT_EQ(d->rowCount, 1u);
    EXPECT_EQ(*queryString(f.conn, "SELECT text FROM " + d->relation), "The delivery arrived late");
    EXPECT_TRUE(warnings.empty());

    test::writeText(dir / "broken.pdf", "not a PDF");
    s.files = {dir / "broken.pdf"};
    auto bad = importTableSource(f.conn, catalog, s, dir / "temp", reader, warnings);
    ASSERT_FALSE(bad.isOk());
    EXPECT_NE(bad.status().message().find("broken.pdf cannot be read"), std::string::npos) << bad.status().toString();
}

TEST(TextGroupWorker, GroupsThreeTextFamiliesEndToEnd) {
    const TextGroupConfig c = config();
    if (!textGroupUnavailableReason(c).empty()) GTEST_SKIP() << textGroupUnavailableReason(c);
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("textgroup-worker");
    TextGroupJob job;
    job.jobDir = dir / "job";
    job.dataPath = dir / "texts.parquet";
    job.outputPath = job.jobDir / "groups.parquet";
    job.cacheDir = dir / "emb";
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT i::BIGINT AS id, ['gearbox oil temperature high', 'pitch motor blade fault', "
                                         "'grid voltage dip phase'][i % 3 + 1] || ' ' || ['alarm', 'warning', 'event', 'stop'][i % 4 + 1] || ' ' "
                                         "|| i AS text FROM range(120) t(i)) TO " +
                                             quoteLiteral(job.dataPath.generic_string()) + " (FORMAT parquet)")
                    .isOk());
    auto r = runTextGroups(c, job, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().message();
    EXPECT_EQ(r->rows, 120);
    EXPECT_GE(r->clusters.size(), 3u);
    std::set<std::string> words;
    for (const auto& g : r->clusters)
        for (const auto& k : g.keywords) words.insert(k);
    for (const char* w : {"gearbox", "pitch", "voltage"}) EXPECT_TRUE(words.count(w)) << w;
    const std::string out = "read_parquet(" + quoteLiteral(job.outputPath.generic_string()) + ")";
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + out), 120);
    // a family never shares a group with another family
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM (SELECT cluster FROM " + out +
                                      " WHERE cluster >= 0 GROUP BY cluster HAVING count(DISTINCT id % 3) > 1)"),
              0);
    // a second run reuses every embedding
    auto again = runTextGroups(c, job, nullptr);
    ASSERT_TRUE(again.isOk()) << again.status().message();
    EXPECT_EQ(again->cacheHits, 120);
}

TEST(TextGroupWorker, LabelCheckFindsPlantedWrongLabelsEndToEnd) {
    const TextGroupConfig c = config();
    if (!labelIssuesUnavailableReason(c).empty()) GTEST_SKIP() << labelIssuesUnavailableReason(c);
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("label-issues-worker");
    LabelIssuesJob job;
    job.jobDir = dir / "job";
    job.dataPath = dir / "labels.parquet";
    job.outputPath = job.jobDir / "issues.parquet";
    job.cacheDir = dir / "emb";
    // three text families; the first 4 gearbox texts carry the label "grid"
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT i::BIGINT AS id, fam || ' ' || ['alarm', 'warning', 'event', 'stop'][i % 4 + 1] || ' ' || i AS text, "
                                         "CASE WHEN i < 4 THEN 'grid' ELSE ['gearbox', 'pitch', 'grid'][i % 3 + 1] END AS label FROM "
                                         "(SELECT i, ['gearbox oil temperature high', 'pitch motor blade fault', 'grid voltage dip phase'][i % 3 + 1] AS fam "
                                         "FROM range(120) t(i))) TO " +
                                             quoteLiteral(job.dataPath.generic_string()) + " (FORMAT parquet)")
                    .isOk());
    auto r = runLabelIssues(c, job, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().message();
    EXPECT_EQ(r->checkedRows, 120);
    EXPECT_EQ(r->labels.size(), 3u);
    const std::string out = "read_parquet(" + quoteLiteral(job.outputPath.generic_string()) + ")";
    // rows 0 and 3 are gearbox texts (i % 3 = 0) labelled grid
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + out + " WHERE id IN (0, 3) AND issue AND suggested = 'gearbox'"), 2);
    EXPECT_LE(r->issues, 10);
}

// v1.2 U1: HDBSCAN through the real worker: the app's copy of the scaled rows in, its join out. Three
// blobs of 40 rows (one at -9 too far to belong) and a row with a missing value (no cluster).
TEST(TextGroupWorker, PackClustersFindBlobsAndNoiseEndToEnd) {
    const TextGroupConfig c = config();
    if (!packClustersUnavailableReason(c).empty()) GTEST_SKIP() << packClustersUnavailableReason(c);
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("pack-clusters-worker");
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE t AS SELECT i, CASE WHEN i = 120 THEN -900.0 WHEN i = 121 THEN NULL ELSE "
                                         "[0.0, 60.0, 0.0][i % 3 + 1] + sin(i) END AS a, [0.0, 0.0, 60.0][i % 3 + 1] + cos(i * 1.7) AS b FROM range(122) r(i)")
                    .isOk());
    DatasetInfo base;
    base.relation = "t";
    base.columns = {{"i", "BIGINT"}, {"a", "DOUBLE"}, {"b", "DOUBLE"}};
    transform::PackClusterSpec spec;
    spec.columns = {"a", "b"};
    spec.center = {20, 20};
    spec.scale = {10, 10};
    spec.minClusterSize = 10;
    PackClusterJob job;
    job.jobDir = dir / "job";
    job.dataPath = job.jobDir / "rows.parquet";
    job.outputPath = job.jobDir / "clusters.parquet";
    job.minClusterSize = spec.minClusterSize;
    std::filesystem::create_directories(job.jobDir);
    ASSERT_TRUE(executeStatement(f.conn, *transform::packClusterInputCopySql(spec, base, job.dataPath)).isOk());
    auto r = runPackClusters(c, job, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().message();
    EXPECT_EQ(r->rows, 121);
    ASSERT_EQ(r->clusters.size(), 3u);
    EXPECT_GE(r->noiseRows, 1);
    const std::string joined = "(" + *transform::packClusterSelectSql(spec, base, job.outputPath) + ")";
    EXPECT_EQ(*queryString(f.conn, "SELECT cluster FROM " + joined + " WHERE i = 120"), "noise");
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + joined + " WHERE i = 121 AND cluster IS NULL"), 1);
    // one cluster per blob: every blob's rows share their label
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(DISTINCT cluster) FROM " + joined + " WHERE i < 120 AND cluster <> 'noise' GROUP BY i % 3 ORDER BY 1 DESC LIMIT 1"), 1);
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(DISTINCT cluster) FROM " + joined + " WHERE i < 120 AND cluster <> 'noise'"), 3);
}

// v1.2 U5: the sample application log read by the core log import, then the real Drain3 templates.
TEST(TextGroupWorker, LogTemplatesOfTheSampleLogEndToEnd) {
    const TextGroupConfig c = config();
    if (!logTemplatesUnavailableReason(c).empty()) GTEST_SKIP() << logTemplatesUnavailableReason(c);
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("log-templates-worker");
    test::writeText(dir / "app.log", samples::appLogText());
    DatasetCatalog catalog;
    TableSource source;
    source.kind = SourceKind::Log;
    source.files = {dir / "app.log"};
    std::vector<std::string> warnings;
    auto log = importTableSource(f.conn, catalog, source, dir / "tmp", {}, warnings);
    ASSERT_TRUE(log.isOk()) << log.status().toString();
    EXPECT_EQ(log->rowCount, 2000u);
    LogTemplatesJob job;
    job.jobDir = dir / "job";
    job.dataPath = job.jobDir / "messages.parquet";
    job.outputPath = job.jobDir / "templates.parquet";
    std::filesystem::create_directories(job.jobDir);
    ASSERT_TRUE(executeStatement(f.conn, *transform::textRowsCopySql("message", *log, job.dataPath)).isOk());
    auto r = runLogTemplates(c, job, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().message();
    EXPECT_EQ(r->rows, 2000);
    EXPECT_GE(r->templates, 8);
    EXPECT_LE(r->templates, 14) << "the values vary, the shapes do not";
    std::set<std::string> rare;
    for (const auto& t : r->rare) rare.insert(t.text);
    EXPECT_TRUE(rare.count("[admin] Configuration reloaded by admin")) << r->rare.size();
    EXPECT_TRUE(rare.count("[worker-3] Out of memory while building the nightly report"));
    transform::LogTemplatesSpec spec;
    spec.column = "message";
    const std::string joined = "(" + *transform::logTemplatesSelectSql(spec, *log, job.outputPath) + ")";
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(DISTINCT template_id) FROM " + joined + " WHERE message LIKE '%Payment provider timeout%'"), 1);
    EXPECT_EQ(*queryString(f.conn, "SELECT any_value(template) FROM " + joined + " WHERE message LIKE '%Cache miss%'"), "[cache] Cache miss for key <*>");
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + joined + " WHERE message LIKE '%Cache miss%' AND param_1 LIKE 'product:%'"),
              *queryInt64(f.conn, "SELECT count(*) FROM " + joined + " WHERE message LIKE '%Cache miss%'"));
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// AI week part 5: Help retrieval with the real worker and MiniLM over the app's own Help pages.
TEST(TextGroupWorker, HelpSearchByMeaningEndToEnd) {
    TextGroupConfig c = config();
    if (!helpSearchUnavailableReason(c).empty()) GTEST_SKIP() << helpSearchUnavailableReason(c);
    test::TempDir dir("help-worker");
    HelpSearchJob job;
    job.query = "how do I merge two files?";
    job.sections = {{"combine#join", "Merge and combine datasets. Merge two files by a key (join). Import both files, then use Data > Join datasets."},
                    {"charts#add", "Explore with charts. Add a chart. Use the Charts menu to add a histogram."},
                    {"stats#test", "Statistical tests. Choose and run a test on two groups."}};
    job.cacheDir = dir / "cache";
    job.jobDir = dir / "job";
    job.topK = 2;
    auto r = searchHelp(c, job, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().message();
    ASSERT_EQ(r->size(), 2u);
    EXPECT_EQ(r->front().id, "combine#join");
    EXPECT_GT(r->front().score, 0.3);
    job.query = "";
    EXPECT_FALSE(searchHelp(c, job, nullptr).isOk()) << "the worker's error comes back as a status";
}
