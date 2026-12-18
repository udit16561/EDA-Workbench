// v1.0 item 6: the HTML project report (pure rendering).
#include <gtest/gtest.h>

#include <QJsonArray>
#include <QJsonObject>

#include <cmath>
#include <string>

#include "data/catalog/DatasetCatalog.h"
#include "project/Report.h"
#include "project/ReportDiscover.h"
#include "project/StepParams.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::project;

namespace {

ReportInput sample() {
    ReportInput in;
    in.project.name = "Wind <2020>";
    in.project.created = "2026-11-01T10:00:00Z";
    in.project.modified = "2026-11-02T10:00:00Z";
    in.generatedUtc = "2026-11-29T12:00:00Z";
    in.appVersion = "1.0.0";
    in.duckdbVersion = "v1.5.6";
    in.datasetName = "scada";
    in.datasetRows = 1234567;
    in.columns = {{"power_kw", "DOUBLE", 12}, {"turbine_name", "VARCHAR", 0}};
    auto imp = appendStep(in.recipe, "import.csv", QJsonObject{{"delimiter", ","}, {"header", true}}, {"src_a"}, "tester");
    EXPECT_TRUE(imp.isOk()) << imp.status().toString();
    in.rowsByOutput[imp->output] = 1234567;
    in.recipe.steps.back().params.insert("seed", 12345);  // provenance lists seeds from any step
    in.sources.push_back({"src_a", "C:/data/a.csv", 2048, "2026-10-01T00:00:00Z", "abc123"});
    data::rules::Suggestion s;
    s.severity = "warning";
    s.title = "power_kw has 12 missing values";
    s.evidence = "12 of 1,234,567 rows";
    in.suggestions.push_back(s);
    in.statistics.append(QJsonObject{{"title", "Welch's ANOVA"}, {"columns", "power_kw by turbine_name"}, {"dataset", "scada"},
                                     {"n", 1234567}, {"statistic_name", "F"}, {"statistic", 12.5}, {"df", 3}, {"df2", 600.2},
                                     {"p", 0.0001}, {"effect_name", "eta²"}, {"effect", 0.02}, {"effect_size", "small"},
                                     {"sentence", "Mean power differs between turbines."},
                                     {"checks", QJsonArray{QJsonObject{{"label", "Large sample"}, {"ok", false}, {"detail", "n > 100k"}}}},
                                     {"pairs", QJsonArray{QJsonObject{{"a", "T01"}, {"b", "T02"}, {"diff", 3.5}, {"p", 0.01},
                                                                      {"ci_low", 1.0}, {"ci_high", 6.0}}}}});
    in.charts.push_back({"Power curve", "Sampled: 10,000 of 1,234,567 rows", std::string("\x89PNG", 4), "x,y\n1,2\n"});
    return in;
}

bool has(const std::string& h, const std::string& s) { return h.find(s) != std::string::npos; }

}  // namespace

TEST(Report, HasEverySectionWithTheInputValues) {
    const std::string h = renderReportHtml(sample());
    for (const char* sec : {"Dataset summary", "Recipe", "Suggestions", "Statistics results", "Charts", "Provenance"})
        EXPECT_TRUE(has(h, std::string("<h2>") + sec + "</h2>")) << sec;
    EXPECT_TRUE(has(h, "1,234,567 rows, 2 columns"));
    EXPECT_TRUE(has(h, "<td>import.csv</td><td>src_a</td><td>1,234,567</td><td>yes</td>"));  // row count per step
    EXPECT_TRUE(has(h, "power_kw has 12 missing values"));
    EXPECT_TRUE(has(h, "F = 12.5</td><td>3, 600.2</td><td><span title=\"p = 1e-04\">&lt; 0.001</span></td>"));  // full value in the tooltip
    EXPECT_TRUE(has(h, "eta² = 0.02 (small)"));
    EXPECT_TRUE(has(h, "<b>Warning</b>: Large sample"));
    EXPECT_TRUE(has(h, "T01 – T02"));
    EXPECT_TRUE(has(h, "src=\"data:image/png;base64,iVBORw==\""));  // embedded, offline
    EXPECT_TRUE(has(h, "href=\"data:text/csv;base64,eCx5CjEsMgo=\""));  // underlying values
    EXPECT_TRUE(has(h, "Sampled: 10,000 of 1,234,567 rows"));
    EXPECT_TRUE(has(h, "abc123"));
    EXPECT_TRUE(has(h, "v1.5.6"));
    EXPECT_TRUE(has(h, "Seeds: step_1 = 12345"));
    EXPECT_FALSE(has(h, "http://"));
    EXPECT_FALSE(has(h, "https://"));
}

// Design review 2026-12 (P1): large degrees of freedom read as in the app, not in e-notation.
TEST(Report, LargeDegreesOfFreedomAreGroupedIntegers) {
    ReportInput in = sample();
    QJsonObject r = in.statistics.at(0).toObject();
    r.insert("df", 5);
    r.insert("df2", 16914.3);
    in.statistics[0] = r;
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<td>5, 16,914</td>")) << "app shows 5, 16,914";
    EXPECT_FALSE(has(h, "e+04"));
}

// Design review 2026-12 F7, F8, F11: a readable time, the data note as the app says it, severity with weight.
TEST(Report, ReadableTimeDataNoteAndSeverityBadges) {
    ReportInput in = sample();
    QJsonObject r = in.statistics.at(0).toObject();
    r.insert("data", "rows");
    in.statistics[0] = r;
    in.statistics.append(QJsonObject{{"title", "ANOVA"}, {"data", "hourly means per machine"}});
    in.suggestions.front().severity = "error";
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<p>Generated 2026-11-29 12:00 UTC by EDA Workbench 1.0.0</p>"));
    EXPECT_TRUE(has(h, "<p>Computed on all rows.</p>"));
    EXPECT_TRUE(has(h, "<p>Computed on hourly means per machine.</p>"));
    EXPECT_FALSE(has(h, "<i>rows</i>"));
    EXPECT_TRUE(has(h, "<td><span class=\"sev sev-bad\">error</span></td>"));
}

// final polish F2: no e-notation in the p column; the full value stays in the tooltip
TEST(Report, PValuesHaveThreeDecimalsOrLessThanOneThousandth) {
    EXPECT_EQ(pValueCell(0.5), "<span title=\"p = 0.5\">0.500</span>");
    EXPECT_EQ(pValueCell(0.0449), "<span title=\"p = 0.0449\">0.045</span>");
    EXPECT_EQ(pValueCell(0.001), "<span title=\"p = 0.001\">0.001</span>");
    EXPECT_EQ(pValueCell(1e-12), "<span title=\"p = 1e-12\">&lt; 0.001</span>");
    EXPECT_EQ(pValueCell(std::nan("")), "—");
    EXPECT_EQ(pValueCell(QJsonValue()), "—");
    // the pairs table and the dataset comparison use it too
    ReportInput in = sample();
    QJsonObject r = in.statistics.at(0).toObject();
    r.insert("pairs", QJsonArray{QJsonObject{{"a", "T01"}, {"b", "T02"}, {"diff", 3.5}, {"p", 1e-12}, {"ci_low", 1.0}, {"ci_high", 6.0}}});
    in.statistics[0] = r;
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<td>3.5</td><td><span title=\"p = 1e-12\">&lt; 0.001</span></td>"));
    EXPECT_FALSE(has(h, "e-12<")) << "no e-notation in a cell";
}

TEST(Report, SaysWhichOutlierScoreEachTextGroupingUsed) {  // QUESTIONS #69
    ReportInput in = sample();
    EXPECT_FALSE(has(renderReportHtml(in), "Outlier score of text groups"));  // no text grouping, no line
    const QJsonObject params{{"column", "message"}, {"model", "minilm-l6-v2"}, {"seed", 42}};
    ASSERT_TRUE(appendStep(in.recipe, "text.groups", params, {in.recipe.steps.back().output}, "tester").isOk());
    QJsonObject exact = params;
    exact.insert("outlier_score", "exact");
    ASSERT_TRUE(appendStep(in.recipe, "text.groups", exact, {in.recipe.steps.back().output}, "tester").isOk());
    EXPECT_TRUE(has(renderReportHtml(in), "Outlier score of text groups: step_2 = approximate from 4,096 distinct texts on "
                                          "(the map&#39;s neighbour graph), exact below; step_3 = exact</p>"));
}

TEST(Report, EscapesUserText) {
    const std::string h = renderReportHtml(sample());
    EXPECT_TRUE(has(h, "<h1>Wind &lt;2020&gt;</h1>"));
    EXPECT_FALSE(has(h, "Wind <2020>"));
    EXPECT_TRUE(has(h, "Welch&#39;s ANOVA"));
}

TEST(Report, SameInputSameBytes) {
    EXPECT_EQ(renderReportHtml(sample()), renderReportHtml(sample()));
}

TEST(Report, EmptyProjectSaysSoInEverySection) {
    ReportInput in;
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<h1>Untitled project</h1>"));
    EXPECT_TRUE(has(h, "No dataset open."));
    EXPECT_TRUE(has(h, "The recipe has no steps."));
    EXPECT_TRUE(has(h, "No suggestions."));
    EXPECT_TRUE(has(h, "No saved statistics results."));
    EXPECT_TRUE(has(h, "No charts selected."));
    EXPECT_TRUE(has(h, "Seeds: none"));
}

// docs/TEST_PLAN.md S2: names and values from the data are text, never HTML.
TEST(Report, NothingFromTheDataBecomesHtml) {
    const std::string evil = "<script>alert('x')</script>\"><img src=x onerror=alert(1)><a href=\"javascript:alert(2)\">&lt;b&gt;";
    const QString q = QString::fromStdString(evil);
    ReportInput in = sample();
    in.project.name = in.project.created = in.project.modified = evil;
    in.generatedUtc = in.appVersion = in.duckdbVersion = in.datasetName = evil;
    in.columns = {{evil, evil, 1}};
    auto& step = in.recipe.steps.back();
    step.id = step.op = step.output = step.created = step.author = evil;
    step.inputs = {evil};
    step.params.insert(q, q);
    in.sources = {{evil, evil, 1, evil, evil}};
    in.suggestions[0].severity = in.suggestions[0].title = in.suggestions[0].evidence = evil;
    QJsonObject r;
    for (const char* k : {"title", "columns", "dataset", "data", "ci_of", "effect_name", "effect_size", "statistic_name", "sentence", "time", "test"}) r.insert(k, q);
    r.insert("effect", 1.0);
    r.insert("ci_low", 1.0);
    r.insert("ci_high", 2.0);
    r.insert("checks", QJsonArray{QJsonObject{{"label", q}, {"ok", false}, {"detail", q}}});
    r.insert("pairs", QJsonArray{QJsonObject{{"a", q}, {"b", q}, {"diff", 1.0}, {"p", 0.5}, {"ci_low", 0.0}, {"ci_high", 1.0}}});
    for (const char* k : {"n", "statistic", "p", "df"}) r.insert(k, q);  // text where a number belongs
    in.statistics = QJsonArray{r, q, 5};
    in.charts = {{evil, evil, "png", evil}};
    const std::string h = renderReportHtml(in);
    for (const char* bad : {"<script", "<img src=x", "<a href=\"javascript", "onerror=alert(1)>", "\"><img"}) EXPECT_FALSE(has(h, bad)) << bad;
    EXPECT_TRUE(has(h, "&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt;"));
    // even if something slipped through, the page may not run scripts or load anything from outside
    EXPECT_TRUE(has(h, "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src data:; style-src 'unsafe-inline'\">"));
    for (const char* outside : {"http://", "https://", "file:", "src=\"//"}) EXPECT_FALSE(has(h, outside)) << outside;
}

// A long parameter is shortened for the table, but never in the middle of a character.
TEST(Report, ShortenedTextStaysValidUtf8) {
    for (int pad = 0; pad < 4; ++pad) {
        ReportInput in = sample();
        in.recipe.steps.back().params.insert("text", QString(pad, QLatin1Char('x')) + QString(200, QChar(0x0909)));
        const std::string h = renderReportHtml(in);
        EXPECT_EQ(QString::fromUtf8(h.data(), qsizetype(h.size())).count(QChar(0xFFFD)), 0) << pad;
    }
}

// v1.1 C2: saved dataset comparisons get their own section (only when there are some), most drift
// first, with the before/after distributions as bar lines; names and values from the data stay text.
TEST(Report, DatasetComparisons) {
    ReportInput in = sample();
    EXPECT_FALSE(has(renderReportHtml(in), "Dataset comparisons"));
    QJsonObject col{{"column", "power_kw"}, {"change", ""}, {"kind", "numeric"}, {"test", "ks_2samp"}, {"statistic_name", "D"},
                    {"statistic", 0.25}, {"p", 0.001}, {"psi", 0.31}, {"psi_level", "large"}, {"missing_a", 0.0}, {"missing_b", 0.05},
                    {"mean_a", 100.0}, {"mean_b", 120.0}, {"median_a", 90.0}, {"median_b", 115.0}, {"effect_name", "Cohen's d"},
                    {"effect", 0.4}, {"effect_size", "small"},
                    {"histogram", QJsonArray{QJsonObject{{"label", "[0, 1)"}, {"a", 0.5}, {"b", 0.0}},
                                             QJsonObject{{"label", "[1, 2]"}, {"a", 0.5}, {"b", 1.0}}}}};
    QJsonObject gone{{"column", "<b>old</b>"}, {"change", "only in A"}, {"kind", "other"}, {"note", ""}, {"missing_a", 0.0}};
    in.comparisons.append(QJsonObject{{"dataset_a", "scada 2023"}, {"dataset_b", "scada <2024>"}, {"rows_a", 1000}, {"rows_b", 1200},
                                      {"time", "2026-12-02T10:00:00Z"},
                                      {"warnings", QJsonArray{"With many rows even tiny differences get p < 0.05"}},
                                      {"columns", QJsonArray{gone, col}}});
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<h2>Dataset comparisons</h2>"));
    EXPECT_TRUE(has(h, "<h3>scada 2023 → scada &lt;2024&gt;</h3>"));
    EXPECT_TRUE(has(h, "1,000 → 1,200 rows"));
    EXPECT_TRUE(has(h, "tiny differences get p &lt; 0.05"));
    EXPECT_TRUE(has(h, "<td>&lt;b&gt;old&lt;/b&gt;</td><td>—</td><td>only in A</td><td>0% → —</td>"));
    EXPECT_TRUE(has(h, "<td>power_kw</td><td>—</td><td></td><td>0% → 5%</td><td>D = 0.25</td><td><span title=\"p = 0.001\">0.001</span></td><td>0.31 (large)</td>"
                       "<td>100 → 120 / 90 → 115</td><td>Cohen&#39;s d = 0.4 (small)</td>"));
    EXPECT_TRUE(has(h, "▄▄<br> █")) << "half and half before, all in the second bin after";
    EXPECT_FALSE(has(h, "<b>old"));
    EXPECT_EQ(h, renderReportHtml(in));
}

// Next track N2: a verdict per column, the adversarial validation and the checked AI explanation.
TEST(Report, DatasetComparisonVerdictsAndAdversarialValidation) {
    ReportInput in = sample();
    QJsonObject col{{"column", "pressure_bar"}, {"change", ""}, {"kind", "numeric"}, {"verdict", "drift"},
                    {"reason", "PSI 0.41 (large); Cohen's d = 1.2 (large)"}, {"histogram", QJsonArray{}}};
    QJsonObject adv{{"auc", 0.87}, {"verdict", "clearly"}, {"model", "random_forest"}, {"rows", 50000},
                    {"separating", QJsonArray{QJsonObject{{"column", "pressure_bar"}, {"auc", 0.86}}, QJsonObject{{"column", "<site>"}, {"auc", 0.55}}}}};
    in.comparisons.append(QJsonObject{{"dataset_a", "readings before 2024-03-01"}, {"dataset_b", "readings from 2024-03-01"}, {"rows_a", 1000},
                                      {"rows_b", 1200}, {"time", "2026-12-09T10:00:00Z"}, {"columns", QJsonArray{col}}, {"adversarial", adv},
                                      {"explanation", "pressure_bar drifted most: PSI 0.41 [psi]."}});
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<td>pressure_bar</td><td><b>drift</b><br>PSI 0.41 (large); Cohen&#39;s d = 1.2 (large)</td>"));
    EXPECT_TRUE(has(h, "Can a model tell the two apart? <b>clearly</b>: AUC 0.87 (0.5 = not at all), 50,000 rows; columns that separate them "
                       "most: pressure_bar (0.86), &lt;site&gt; (0.55)."));
    EXPECT_TRUE(has(h, "Assistant (checked against the comparison):</i> pressure_bar drifted most: PSI 0.41 [psi]."));
}

// AI week part 2: the report has the audit (score, top findings) and leaves out dismissed findings.
TEST(Report, DataAuditSectionWithScoreAndTopFindings) {
    ReportInput in = sample();
    EXPECT_TRUE(has(renderReportHtml(in), "No audit has been run"));
    analytics::audit::Result a;
    for (int i = 0; i < 12; ++i) {
        analytics::audit::Finding f;
        f.id = "completeness/missing_rows/c" + std::to_string(i);
        f.category = "completeness";
        f.check = "missing_rows";
        f.severity = i == 0 ? "critical" : "warning";
        f.title = "Finding number " + std::to_string(i);
        f.evidence.text = "evidence " + std::to_string(i);
        f.evidence.method = "method " + std::to_string(i);
        f.affectedShare = 0.1;
        a.findings.push_back(f);
    }
    in.audit = a;
    in.auditDismissed = {"completeness/missing_rows/c1"};
    const std::string h = renderReportHtml(in);
    EXPECT_TRUE(has(h, "<h2>Data audit</h2>"));
    EXPECT_TRUE(has(h, "Data health score: "));
    EXPECT_TRUE(has(h, "Finding number 0"));
    EXPECT_FALSE(has(h, "Finding number 1<")) << "dismissed";
    EXPECT_TRUE(has(h, "Finding number 10"));
    EXPECT_FALSE(has(h, "Finding number 11")) << "top 10 only";
    EXPECT_TRUE(has(h, "1 more findings are in the project"));
}

// v1.2 U8: the Discover section: cluster profile, unusual rows with their reasons, text groups and extracted columns.
TEST(Report, DiscoverSectionHasClustersUnusualRowsTopicsAndExtraction) {
    using namespace eda;
    auto f = test::openMemoryDb();
    data::DatasetCatalog catalog;
    auto ds = catalog.createDerived(f.conn, data::DatasetInfo{}, "d",
        "SELECT i AS id, CASE WHEN i % 2 = 0 THEN 10.0 + (i % 5) * 0.1 ELSE 50.0 + (i % 7) * 0.1 END AS load, "
        "CASE WHEN i = 7 THEN 500.0 ELSE 1.0 + (i % 3) * 0.1 END AS speed, "
        "CASE WHEN i % 2 = 0 THEN '1' ELSE '2' END AS cluster, "
        "CASE WHEN i = 7 THEN 9.0 ELSE (i % 4) * 0.1 END AS anomaly_score, i = 7 AS is_anomaly, "
        "CASE WHEN i < 60 THEN 0 WHEN i < 90 THEN 1 ELSE -1 END AS text_group, "
        "CASE WHEN i < 60 THEN 'refunds' END AS text_label, "
        "CASE WHEN i % 4 = 0 THEN 'SO-' || i END AS order_no "
        "FROM range(100) t(i)");
    ASSERT_TRUE(ds.isOk()) << ds.status().toString();
    project::Recipe recipe;
    data::transform::TextExtractSpec pattern;
    pattern.column = "note";
    pattern.kind = "pattern";
    pattern.pattern = "code";
    pattern.output = "order_no";
    recipe.steps.push_back({"step_1", "text.extract", project::textExtractParams(pattern, "codes"), {}, "x", "", "user", true});
    auto tables = project::discoverReportTables(f.conn, *ds, recipe, {"load", "speed"}, {"load", "speed"});
    ASSERT_TRUE(tables.isOk()) << tables.status().toString();
    ASSERT_EQ(tables->size(), 4u);
    const auto& c = (*tables)[0];
    EXPECT_EQ(c.title, "Clusters");
    ASSERT_EQ(c.rows.size(), 2u);
    EXPECT_EQ(c.rows[0][0], "1");
    EXPECT_EQ(c.rows[0][1], "50");
    EXPECT_NE(c.rows[0].back().find("load lower"), std::string::npos) << c.rows[0].back();
    const auto& a = (*tables)[1];
    EXPECT_EQ(a.title, "Unusual rows");
    EXPECT_NE(a.note.find("1 of 100"), std::string::npos) << a.note;
    ASSERT_FALSE(a.rows.empty());
    EXPECT_EQ(a.rows[0][0], "7");
    EXPECT_EQ(a.rows[0][2], "yes");
    EXPECT_NE(a.rows[0][3].find("speed = 500"), std::string::npos) << a.rows[0][3];
    const auto& g = (*tables)[2];
    EXPECT_EQ(g.title, "Text groups");
    ASSERT_EQ(g.rows.size(), 3u);
    EXPECT_EQ(g.rows[0], (std::vector<std::string>{"0", "60", "60.0 %", "refunds"}));
    const auto& x = (*tables)[3];
    EXPECT_EQ(x.title, "Extracted from text");
    ASSERT_EQ(x.rows.size(), 1u);
    EXPECT_EQ(x.rows[0], (std::vector<std::string>{"Pattern in note", "order_no", "25", "25.0 %"}));

    project::ReportInput in;
    in.discover = *tables;
    const std::string html = project::renderReportHtml(in);
    EXPECT_NE(html.find("<h2>Discover</h2>"), std::string::npos);
    EXPECT_NE(html.find("<h3>Unusual rows</h3>"), std::string::npos);
    EXPECT_EQ(project::renderReportHtml(project::ReportInput{}).find("<h2>Discover</h2>"), std::string::npos) << "no Discover results, no section";
}

// v1.3 K4a: the user's saved data story is its own section, paragraph by paragraph, escaped, with who drafted it.
TEST(Report, DataStoryIsTheUsersEscapedTextWithItsDrafter) {
    ReportInput in = sample();
    EXPECT_EQ(renderReportHtml(in).find("<h2>Data story</h2>"), std::string::npos) << "no story, no section";
    in.story = "The table has 1,234,567 rows [rows].\n\nTwo checks <b>failed</b> [F1].";
    in.storyBy = "Anthropic, claude-sonnet-5-5";
    const std::string html = renderReportHtml(in);
    const auto at = html.find("<h2>Data story</h2>");
    ASSERT_NE(at, std::string::npos);
    EXPECT_LT(at, html.find("<h2>Recipe</h2>")) << "after the dataset summary";
    EXPECT_NE(html.find("<p>The table has 1,234,567 rows [rows].</p>"), std::string::npos);
    EXPECT_NE(html.find("<p>Two checks &lt;b&gt;failed&lt;/b&gt; [F1].</p>"), std::string::npos);
    EXPECT_NE(html.find("Drafted by Anthropic, claude-sonnet-5-5"), std::string::npos);
}
