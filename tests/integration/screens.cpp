// Screenshot gallery (owner decision 2026-11-26: replaces manual "Check by eye" clicks).
// Renders every UI item offscreen in the dark and the light theme into
// <build>/screens/<item>/<shot>-<theme>.png and rewrites <build>/screens/index.html after each
// item. Synthetic fixtures only (no owner data, no non-commercial data in pictures).
// Run: scripts/dev_loop.ps1 -Mode test -Regex Screens   (label "ui"; also part of -Mode quick)
#include <gtest/gtest.h>

#include <QTimer>
#include <QRadioButton>
#include <QComboBox>
#include <QLineEdit>
#include <QTabWidget>
#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QApplication>
#include <QGroupBox>
#include <QLineEdit>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QStatusBar>
#include <QTabBar>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QFrame>
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QListWidget>
#include <QMimeData>
#include <QPixmap>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTextStream>
#include <QUrl>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>

#include "core/HostSizing.h"
#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "support/TestUtil.h"
#include "support/XlsxFixture.h"
#include "ui/CommandPalette.h"
#include "ui/DataPage.h"
#include "ui/DiagnosticsDialog.h"
#include "ui/ImportWizard.h"
#include "ui/JobController.h"
#include "ui/JoinDialog.h"
#include "ui/AssistantPanel.h"
#include "ui/AiSettingsDialog.h"
#include "assistant/AiRouter.h"
#include "assistant/AiProvider.h"
#include "ui/ChartGallery.h"
#include "ui/FormatPane.h"
#include "ui/ChartPanel.h"
#include "ui/Tour.h"
#include "ui/charts/GalleryChart.h"
#include "ui/charts/SlicerView.h"
#include "ui/CompareDialog.h"
#include "ui/LabelRulesDialog.h"
#include "data/samples/Samples.h"
#include "ui/PcaDialog.h"
#include "ui/AnomaliesView.h"
#include "ui/AnomalyDialog.h"
#include "ui/MapDialog.h"
#include "ui/MapView.h"
#include "ui/TextView.h"
#include "ui/TextHealthView.h"
#include "ui/FieldsDialog.h"
#include "ui/LogsView.h"
#include "ui/EmptyState.h"
#include "ui/charts/DensityView.h"
#include "ui/ClusterDialog.h"
#include "ui/charts/ChartFormat.h"
#include "ui/DiscoverPage.h"
#include "ui/SplitDialog.h"
#include "ui/ValidationDialog.h"
#include "ui/ModelAdvisorDialog.h"
#include "ui/ReviewDialog.h"
#include "ui/MainWindow.h"
#include "ui/OverviewPage.h"
#include "ui/AnswerPage.h"
#include "ui/ExplorePage.h"
#include "ui/StatisticsPage.h"
#include "ui/TextGroupsView.h"
#include "data/duckdb/DuckDb.h"
#include "ui/SuggestionsPanel.h"
#include "ui/charts/ChartView.h"
#include <QToolButton>
#include "ui/charts/CorrelationView.h"
#include "ui/charts/DensityView.h"
#include "ui/charts/HistogramView.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/TimeSeriesExplorer.h"
#include "ui/AppearanceDialog.h"
#include "ui/ThemeEditorDialog.h"
#include <QJsonArray>
#include "ui/PipelineDialog.h"
#include "ui/AuditPanel.h"
#include "ui/HelpDialog.h"
#include "assistant/ChatBackend.h"
#include "ui/theme/PlotStyle.h"
#include "ui/SelfCheck.h"
#include "ui/StartPage.h"
#include "ui/ProjectSettingsDialog.h"
#include "ui/charts/CategoryViews.h"
#include "ui/SourceImportDialog.h"
#include "ui/DashboardView.h"
#include "ui/Theme.h"
#include "ui/theme/Motion.h"
#include "ui/theme/Tokens.h"

using namespace eda;
using namespace eda::data;
using namespace eda::ui;

namespace {

// What each picture should show; the owner reviews these instead of clicking through the app.
const std::map<QString, QString>& captions() {
    static const std::map<QString, QString> c = {
        {"start-page", "Start page: hero \"Explore your data\", three action cards (Import data = the one violet button, with Copy into project / Read original file; Try sample dataset; Open project) and below them ten feature tiles (See what it can do), no docks; header with app name, project chip, the Ask Assistant button and the Ctrl Shift P field; 64 px rail with Start active."},
        {"workflow-rail", "After loading the sample: the rail's Import has a green dot, Quality an amber dot (warnings found); Label and Model show one muted lock; the Data page with only the Inspector dock; bottom panels collapsed to the bar in the status bar."},
        {"empty-states", "Empty states: icon, one line, one action (Overview: Try sample dataset; Data: Import data; Explore: Try it with the sensors sample; Data: a link to try it with a sample)."},
        {"project-settings", "File → Project settings: Columns (a role for every column, detected, with optional limits) and Domain packs (off by default)."},
        {"source-import", "Import options: JSON (nested fields as columns), a database file (choose tables), documents (one row per document or paragraph)."},
        {"fill-down", "Import wizard on a report layout: Site / Device written only on the first row; \"Fill down\" is offered, on, and the preview shows the filled values."},
        {"appearance", "Frame (Violet Sky, Light, Dark) around a light and a dark workspace: Explore with a histogram, and Quality with its docks. *-all.png shows all six; left light, right dark."},
        {"glass", "v1.4 S4: Glass Light and Glass Dark (Settings > Appearance > Style) on Start and Quality: translucent cards with a light edge; a grab shows the gradient the app draws until Glass is set up at the next start (the Windows material itself shows only on screen). theme-editor: Customize theme… with the preview card and the live contrast check."},
        {"plot-style", "Explore with a time series and the Chart dock at STYLE (Style button). default: Okabe-Ito, legend above. dark2-grey-no-grid: Dark2, light grey background, no grid, 2.5 px lines, legend on the right, 14 pt title."},
        {"audit", "Overview → Data audit of the machine sensors sample. before: the empty state with Run full audit (the page's one primary button). result: the Data health score, counts by severity, the top 10 findings with evidence, method, Show rows / Apply / Dismiss."},
        {"pipeline", "Model → Build pipeline… after the five confirmations (customers sample, outcome, by signup date). card: the steps by stage with their reasons, the models, Quick / Thorough. result: the chosen model, its holdout score, the scores of every model, Export as code."},
        {"system-check", "Help → System check: the report. (In the build folder a development program is reported; a package has no such file.)"},
        {"gate", "v0.1.1 gate: developer text and primary buttons counted in every shot above; WCAG text pairs."},
        {"chart-gallery", "Chart gallery (v1.1 C): the picker with six groups (Compare, Trend, Part-to-whole, Distribution, Relationship, Direction) and every gallery kind on generated shop data: line, area (stacked by plan), column, pie, donut (centre total), rose (north up, clockwise, value classes), radar, bubble, waterfall, combo (second y axis), KPI card. Format (v1.1 F): a line chart with title, subtitle, a min-max band, a LOESS trend, mean and target lines and a highlighted range, and its Format pane (Shading open). v1.4 S1: step line, range area, histogram with density, Pareto, treemap, funnel, slope and dual-axis line; trend tools (7-point moving average, linear slope per week, expected range with rings, change points) and the Customize pane with My styles."},
        {"tour", "First-start tour (v1.4 S6: eight steps), step 1 next to the Start tiles, and step 8 under the Ask Assistant button, with Skip tour, Back and Next; Esc skips; Help > Take the tour shows it again."},
        {"assistant", "The Assistant: audit and pipeline answers with citations; the Assistant panel (an answer with its SQL, the columns it reads, the result, Copy SQL and Chart this); the install card without the model; Explain this chart under a gallery chart."},
        {"command-palette", "Command palette (Ctrl+Shift+P) filtered by \"reset lay\": the Reset layout command is listed first."},
        {"drag-drop", "After dropping a .csv and a .xlsx: the CSV imports, the .xlsx is rejected with a line in Problems."},
        {"diagnostics", "Help → Diagnostics window: environment, live process numbers (memory, UI lag, profile; moved here from the status bar) and three buttons. Technical text is expected here."},
        {"theme", "Whole window in each theme: dark is the default; icons follow the text colour."},
        {"projects", "Recent projects as cards (name, dataset count, last opened; a missing one says Not found; right-click Remove from list); then the reopened project's Data page."},
        {"import-wizard", "Import wizard on a data-logger CSV: 2 comment lines skipped, '# Date and time' header, NaN tokens, thousands separators; typed preview and findings."},
        {"excel-import", "Excel sheet in the same wizard (sheet 'Data'): line-broken header joined, Excel dates as timestamps."},
        {"overview", "Overview page (bento): one tile per dataset with rows, columns, filled share, time span, conversion issues, completeness per column."},
        {"charts-timeseries", "Explore (Chart dock on the right: data, what is shown, selection, export) → Time series: stacked plots on one time axis (mean line in the min/max band), overview strip with the window, sampling badge 'min/max envelope of N rows in B buckets'; a selected period is shaded."},
        {"charts-linked", "Explore: histogram of wind speed with a dragged range (accent bars) and the scatter density with the same rows outlined (linked selection)."},
        {"answer", "Explore > Answer (AI off) on the Student results sample: the roles confirmed, \"Does tutoring improve final scores?\" answered from the rules with the result card (chart, notes incl. Simpson's paradox); then the clarifying question for \"How is performance in each school?\" with a button per column."},
        {"explore-suggestions", "Explore without open charts: suggestions from the column roles; no time column, so no time series."},
        {"charts-general", "General charts: bars per category, box and violin per group, crosstab, scatter matrix, missing values, small multiples."},
        {"charts-correlation", "Explore → Correlation heatmap (blue negative, orange positive); a click opens that pair's scatter."},
        {"suggestions", "Quality page after loading the sample: the grid with the data-check cards (severity, numbers, rows affected of rows used, period, mini timeline; Show rows / Apply / Dismiss) and Problems below."},
        {"statistics", "Statistics (rail Σ): Test tab: flow_l_min by machine → advisor recommends Welch's ANOVA; the card shows F, df, p, effect size (eta²), one sentence, the two 'Test on hourly / daily means per machine' buttons and amber warnings (large sample, lag-1 autocorrelation). Then a normality test with its Q-Q plot, the Describe table per machine, and the Results list."},
        {"report", "File → Export report… on the sample: the exported file itself (always black on white, the same text engine as the PDF): its top (dataset summary, steps with row counts), then its end (the histogram with its values, provenance)."},
        {"text-groups", "Explore after Data → Group similar texts… (a test run in place of the MiniLM worker) and two groups labelled: the map of text_map_x / text_map_y coloured by text_group, then the Text groups tab (group, rows, label, keywords; Label group… and Export labels…)."},
        {"label-rules", "Data → Label rows with rules…: one row per rule with its votes, overlap, conflict and correct votes, the totals, and the matrix of conflicts; then Data → Review labels…: a row on which the rules disagree, with the reason and the votes."},
        {"design-tokens", "Design system sample: cards, page title in Space Grotesk 24 px, big number, one primary (violet) button, a secondary and a ghost (sky) button, status text colours, skeleton."},
    };
    return c;
}

// ---- v0.1.1 gate: no developer text in the pictures, at most one primary button per view.
struct Audit {
    QString item, shot;
    int primaries = 0;
    QStringList devText;
};
std::vector<Audit>& audits() {
    static std::vector<Audit> a;
    return a;
}

QStringList visibleTexts(QWidget* root) {
    QStringList out;
    auto add = [&](const QString& t) {
        const QString plain = Qt::mightBeRichText(t) ? QTextDocumentFragment::fromHtml(t).toPlainText() : t;
        if (!plain.trimmed().isEmpty()) out << plain;
    };
    QList<QWidget*> all = root->findChildren<QWidget*>();
    all.prepend(root);
    for (QWidget* w : all) {
        if (w != root && !w->isVisibleTo(root)) continue;
        if (w->objectName() == QLatin1String("importPreview") || w->objectName() == QLatin1String("importColumns") ||
            qobject_cast<QAbstractItemView*>(w) && !qobject_cast<QListWidget*>(w))
            continue;  // user data in grids and previews
        if (auto* l = qobject_cast<QLabel*>(w)) add(l->text());
        if (auto* b = qobject_cast<QAbstractButton*>(w)) add(b->text());
        if (auto* e = qobject_cast<QLineEdit*>(w)) add(e->placeholderText());
        if (auto* g = qobject_cast<QGroupBox*>(w)) add(g->title());
        if (auto* d = qobject_cast<QDockWidget*>(w)) add(d->windowTitle());
        if (auto* t = qobject_cast<QTabBar*>(w))
            for (int i = 0; i < t->count(); ++i) add(t->tabText(i));
        if (auto* lw = qobject_cast<QListWidget*>(w))
            for (int i = 0; i < lw->count(); ++i) add(lw->item(i)->text());
    }
    if (root->isWindow()) add(root->windowTitle());
    return out;
}

int primaryButtons(QWidget* root) {
    int n = 0;
    for (QPushButton* b : root->findChildren<QPushButton*>())
        if (b->isVisibleTo(root) && (b->property("primary").toBool() || b->isDefault())) ++n;
    return n;
}

// Words that only a developer would understand: phases, engines, internal ids, paths, metrics.
const QRegularExpression& devPattern() {
    static const QRegularExpression re(
        QStringLiteral(R"(\bPhase \d|DuckDB|\bArrow\b|\bRSS\b|\bp95\b|\.duckdb|\baction\.[a-z]|\bdock\.[a-z]|\browid\b|\brelation\b|TODO|\bds_\d|)"
                       R"(std::|nullptr|[A-Za-z]:[\\/](Users|Udit|Windows|Temp)|\b[a-z]+_(anomaly|values|rated|drift|gap|duplicate)\b|)"
                       R"(\bC API\b|\bjob lane|\bworkspace table|\w\(s\)|🔒)"));
    return re;
}

std::filesystem::path screensDir() {
    return std::filesystem::path(test::setting("EDA_SCREENS_DIR", EDA_SCREENS_DIR_DEFAULT));
}

void writeIndex() {
    const auto root = screensDir();
    QFile f(QString::fromStdWString((root / "index.html").wstring()));
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QTextStream out(&f);
    out << "<!doctype html><html><head><meta charset=\"utf-8\"><title>EDA Workbench screens</title><style>"
           "body{font-family:Inter,Segoe UI,sans-serif;background:#0E0B1A;color:#ECEAF5;margin:24px}"
           "h1{font-family:'Space Grotesk',sans-serif}h2{margin-top:32px}p{color:#A19DB8;max-width:960px}"
           ".row{display:flex;gap:16px;flex-wrap:wrap}figure{margin:0}figcaption{color:#A19DB8;font-size:12px}"
           "img{max-width:640px;border:1px solid #2E2750;border-radius:10px}</style></head><body>"
           "<h1>EDA &amp; ML Intelligence Workbench, screens</h1><p>Rendered offscreen by <code>eda_screens</code> "
           "(tests/integration/screens.cpp) from synthetic fixtures. Each item: dark, then light.</p>\n";
    std::error_code ec;
    for (const auto& [item, caption] : captions()) {
        const auto dir = root / item.toStdString();
        if (!std::filesystem::is_directory(dir, ec)) continue;
        out << "<h2>" << item << "</h2><p>" << caption.toHtmlEscaped() << "</p><div class=\"row\">";
        std::vector<std::string> files;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) files.push_back(e.path().filename().string());
        std::sort(files.begin(), files.end());
        for (const auto& n : files) {
            out << "<figure><img src=\"" << item << "/" << QString::fromStdString(n) << "\"><figcaption>"
                << QString::fromStdString(n) << "</figcaption></figure>";
        }
        out << "</div>\n";
    }
    // gate section
    std::map<QString, std::vector<const Audit*>> byItem;
    for (const auto& a : audits()) byItem[a.item].push_back(&a);
    if (!byItem.empty()) {
        out << "<h2 id=\"gate\">gate</h2><p>" << captions().at("gate").toHtmlEscaped() << "</p><table cellpadding=6>"
            << "<tr><th align=left>item / shot</th><th>primary buttons</th><th align=left>developer text</th></tr>";
        for (const auto& [item, list] : byItem)
            for (const Audit* a : list)
                out << "<tr><td>" << a->item << " / " << a->shot << "</td><td align=center>" << a->primaries << "</td><td>"
                    << (a->devText.isEmpty() ? QStringLiteral("none") : a->devText.join(QStringLiteral(" | ")).toHtmlEscaped())
                    << "</td></tr>";
        out << "</table>";
        for (bool dark : {true, false}) {
            double worst = 99;
            QString worstPair;
            const auto pairs = theme::textPairs(dark);
            for (const auto& p : pairs) {
                const double r = theme::contrastRatio(p.fgColor, p.bgColor);
                if (r < worst) {
                    worst = r;
                    worstPair = QStringLiteral("%1 on %2").arg(QLatin1String(p.fg), QLatin1String(p.bg));
                }
            }
            out << "<p>WCAG, " << (dark ? "dark" : "light") << " theme: " << pairs.size() << " text pairs, lowest "
                << QString::number(worst, 'f', 2) << ":1 (" << worstPair << "); required 4.5:1.</p>";
        }
    }
    out << "</body></html>\n";
}

struct ScreensFixture : ::testing::Test {
    void SetUp() override {
        DatabaseConfig cfg;
        cfg.threads = lowSpecProfile().duckdbThreads;
        cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
        db = *Database::open(cfg);
        jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        controller = std::make_unique<JobController>(jobs);
        services = Services{db, &catalog, controller.get(), {}, {}};
        services.layoutFile = tmp / "cfg" / "layout.ini";
        services.workspaceDir = tmp.path();
        theme::setMotionOverride(0);  // still pictures: end states, no half-faded cards
    }
    void TearDown() override {
        theme::setMotionOverride(-1);
        jobs->shutdown();
        controller.reset();
        writeIndex();
    }
    bool waitFor(const std::function<bool()>& pred, int timeoutMs = 20000) {
        QElapsedTimer t;
        t.start();
        while (!pred() && t.elapsed() < timeoutMs) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return pred();
    }
    // Renders `w` in both themes as <item>/<shot>-dark.png and -light.png.
    void shoot(const QString& item, const QString& shot, QWidget* w, const std::function<void()>& before = {}) {
        auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
        // the gate: what the owner would read in this picture
        Audit a{item, shot, primaryButtons(w), {}};
        if (item != QLatin1String("diagnostics")) {  // Diagnostics is where technical details belong
            for (const QString& t : visibleTexts(w))
                if (devPattern().match(t).hasMatch()) a.devText << t.left(120);
        }
        EXPECT_LE(a.primaries, 1) << item.toStdString() << "/" << shot.toStdString() << ": more than one primary button";
        EXPECT_TRUE(a.devText.isEmpty()) << item.toStdString() << "/" << shot.toStdString() << ": " << a.devText.join(" | ").toStdString();
        audits().push_back(a);
        const auto dir = screensDir() / item.toStdString();
        std::filesystem::create_directories(dir);
        for (ThemeMode m : {ThemeMode::Dark, ThemeMode::Light}) {
            applyTheme(*app, m);
            if (before) before();
            QCoreApplication::processEvents();
            const QPixmap px = w->grab();
            ASSERT_FALSE(px.isNull());
            const auto file = dir / (shot.toStdString() + (m == ThemeMode::Dark ? "-dark.png" : "-light.png"));
            ASSERT_TRUE(px.save(QString::fromStdWString(file.wstring()))) << file.string();
        }
    }

    test::TempDir tmp{"screens"};
    std::shared_ptr<Database> db;
    DatasetCatalog catalog;
    std::shared_ptr<JobManager> jobs;
    std::unique_ptr<JobController> controller;
    Services services;
};

std::string loggerCsv() {
    std::string text = "# exported by a data logger\n#\n# Date and time,Wind speed (m/s),Power (kW),Status\n";
    for (int i = 0; i < 120; ++i) {
        text += "2020-01-01 " + std::string(i / 6 < 10 ? "0" : "") + std::to_string(i / 6) + ":" + std::to_string(i % 6) + "0:00," +
                (i % 17 == 5 ? std::string("NaN") : std::to_string(4 + (i % 9)) + ".2") + "," +
                (i % 10 == 3 ? std::string("\"1,250.5\"") : std::to_string(300 + 7 * i)) + ",ok\n";
    }
    return text;
}

}  // namespace

TEST_F(ScreensFixture, StartPageThemeAndRail) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    shoot("start-page", "start", &w);
    shoot("theme", "main-window", &w);
    // v1.1 A6 / v1.4 S6: the first-start tour, step 1 at the Start tiles, step 8 under the Ask Assistant button
    w.startTour();
    QCoreApplication::processEvents();
    shoot("tour", "start-tiles", &w);
    for (int i = 1; i < w.tour()->stepCount(); ++i) w.tour()->nextButton()->click();
    QCoreApplication::processEvents();
    shoot("tour", "ask-assistant", &w);
    w.tour()->skipButton()->click();
    QCoreApplication::processEvents();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 60000));
    ASSERT_TRUE(waitFor([&] { return w.suggestions()->hasResults() && !w.suggestions()->isBusy(); }, 60000));
    QCoreApplication::processEvents();
    shoot("workflow-rail", "after-sample", &w);
    // File > Project settings on the sample
    ProjectSettingsDialog dlg(w.analysisSettings(), w.suggestions()->dataset(), nullptr, &w);
    dlg.tabs()->setCurrentIndex(1);
    dlg.show();
    shoot("project-settings", "columns", &dlg);
    dlg.tabs()->setCurrentIndex(2);
    QCoreApplication::processEvents();
    shoot("project-settings", "domain-packs", &dlg);
}

TEST_F(ScreensFixture, SourceImport) {
    SourceImportDialog json(data::SourceKind::Json, {"customers.json"});
    json.show();
    shoot("source-import", "json", &json);
    SourceImportDialog tables(data::SourceKind::Database, {"shop.sqlite"}, {{"", "customers"}, {"", "orders"}, {"archive", "orders"}});
    tables.tableList()->item(1)->setCheckState(Qt::Checked);
    tables.show();
    shoot("source-import", "database", &tables);
    SourceImportDialog docs(data::SourceKind::Documents, {"letter.docx", "report.pdf", "notes.txt"});
    docs.show();
    shoot("source-import", "documents", &docs);
    SourceImportDialog word(data::SourceKind::WordTable, {"report.docx"}, {{"", "1", "4 columns, 12 rows"}, {"", "2", "3 columns, 5 rows"}});
    word.tableList()->item(0)->setCheckState(Qt::Checked);
    word.show();
    shoot("source-import", "word-tables", &word);
}

TEST_F(ScreensFixture, EmptyStates) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.showStage(WorkflowRail::Stage::Overview);
    shoot("empty-states", "overview", &w);
    w.showStage(WorkflowRail::Stage::Import);
    shoot("empty-states", "data", &w);
    w.showStage(WorkflowRail::Stage::Explore);
    shoot("empty-states", "explore", &w);
}

TEST_F(ScreensFixture, FillDown) {
    std::string text = "Site,Device,Time,Power (kW)\n";
    for (int i = 0; i < 40; ++i)
        text += std::string(i == 0 ? "Sample site" : "") + "," + (i == 0 ? "T01" : i == 20 ? "T02" : "") + ",2021-01-01 " +
                (i / 6 < 10 ? "0" : "") + std::to_string(i / 6) + ":" + std::to_string(i % 6) + "0:00," + std::to_string(900 + 13 * i) + "\n";
    const auto csv = tmp / "report.csv";
    test::writeText(csv, text);
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    wiz->resize(1200, 780);
    ASSERT_TRUE(waitFor([&] {
        return wiz->isReady() && !wiz->isBusy() && wiz->fillDownBox()->isChecked() && wiz->previewTable()->item(3, 0) &&
               wiz->previewTable()->item(3, 0)->text() == "Sample site";
    }));
    shoot("fill-down", "wizard", wiz);
    wiz->reject();
}

TEST_F(ScreensFixture, CommandPaletteAndDiagnostics) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.showCommandPalette();
    w.commandPalette()->setFilter("reset lay");
    shoot("command-palette", "filtered", w.commandPalette());
    w.commandPalette()->hide();
    w.diagnostics()->resize(900, 600);
    w.diagnostics()->show();
    shoot("diagnostics", "window", w.diagnostics());
}

TEST_F(ScreensFixture, DragAndDrop) {
    test::writeText(tmp / "drop.csv", "a,b\n1,2\n3,4\n");
    test::writeText(tmp / "notes.xlsx", "not imported by drop");
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(QString::fromStdWString((tmp / "drop.csv").wstring())),
                  QUrl::fromLocalFile(QString::fromStdWString((tmp / "notes.xlsx").wstring()))});
    w.importDropped(&mime);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }));
    shoot("drag-drop", "after-drop", &w);
}

TEST_F(ScreensFixture, ProjectsImportWizardAndExcel) {
    const auto csv = tmp / "device_log.csv";
    test::writeText(csv, loggerCsv());
    const auto book = tmp / "book.xlsx";
    test::writeXlsxFixture(book);
    const auto proj = tmp / "Field test.edaproj";
    {
        MainWindow w(services);
        w.resize(1280, 800);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Field test"));
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        wiz->resize(1200, 780);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy() && wiz->previewTable()->rowCount() > 0; }));
        shoot("import-wizard", "csv", wiz);
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }));

        ImportWizard* xw = nullptr;
        QObject::connect(w.dataPage(), &DataPage::excelWizardOpened, [&](ImportWizard* x) { xw = x; });
        w.dataPage()->openExcelImport(QString::fromStdWString(book.wstring()), StorageMode::Imported, "Data");
        ASSERT_TRUE(waitFor([&] { return xw && xw->isReady() && !xw->isBusy() && xw->previewTable()->rowCount() > 0; }));
        xw->resize(1200, 780);
        shoot("excel-import", "sheet-data", xw);
        xw->reject();
        w.closeProject();
    }
    {
        // a second, missing project in the recent list, then reopen: replay + greyed entry
        const auto gone = tmp / "Old survey.edaproj";
        {
            MainWindow w(services);
            ASSERT_TRUE(w.newProject(gone, "Old survey"));
        }
        std::filesystem::remove_all(gone);
        MainWindow w(services);
        w.resize(1280, 800);
        w.show();
        w.refreshRecent();
        ASSERT_EQ(w.startPage()->recentCount(), 2);  // newest first: the missing one, then Field test
        ASSERT_TRUE(waitFor([&] { return w.startPage()->recentDetail(1).contains("dataset"); }));
        shoot("projects", "start-recent", &w);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }));
        w.showStage(WorkflowRail::Stage::Import);
        shoot("projects", "reopened-data", &w);
    }
}

TEST_F(ScreensFixture, Overview) {
    const auto csv = tmp / "device_log.csv";
    test::writeText(csv, loggerCsv());
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 60000));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->setColumnKind(3, data::ColumnKind::Boolean);  // "ok" does not convert: shows an issue count
    ASSERT_TRUE(waitFor([&] { return !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.overviewPage()->tileCount() == 2 && !w.overviewPage()->isBusy(); }, 60000));
    w.showStage(WorkflowRail::Stage::Overview);
    shoot("overview", "two-datasets", &w);
}

TEST_F(ScreensFixture, Charts) {
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
    w.showStage(WorkflowRail::Stage::Explore);
    auto* ts = qobject_cast<TimeSeriesExplorer*>(ex->addChart(ChartKind::TimeSeries));
    ASSERT_TRUE(waitFor([&] { return ts->hasData() && !ts->isBusy(); }));
    const auto [f0, f1] = ts->fullRange();
    w.selection()->setRange(ex->dataset()->id, {"ts", true, f0 + (f1 - f0) * 0.4, f0 + (f1 - f0) * 0.45});
    QCoreApplication::processEvents();
    shoot("charts-timeseries", "explorer", &w);
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    ASSERT_TRUE(data::executeStatement(*connection, "CREATE TABLE maintenance AS SELECT to_timestamp(" + std::to_string(f0) + " + " + std::to_string(f1 - f0) +
                                                        " * (i + 0.5) / 9)::TIMESTAMP AS started, to_timestamp(" + std::to_string(f0) + " + " +
                                                        std::to_string(f1 - f0) + " * (i + 0.5 + (i % 3) * 0.15) / 9)::TIMESTAMP AS ended, "
                                                        "'Inspection ' || i AS note FROM range(10) r(i)")
                    .isOk());
    data::charts::EventSpec events;
    events.relation = "maintenance";
    events.time = "started";
    events.end = "ended";
    events.label = "note";
    ts->setEvents(events, "maintenance");
    ASSERT_TRUE(waitFor([&] { return !ts->isBusy() && ts->eventCaption().contains("in view"); }));
    shoot("charts-timeseries", "events", &w);
    ts->setEvents({}, {});
    auto* hist = qobject_cast<HistogramView*>(ex->addChart(ChartKind::Histogram, "pressure_bar"));
    hist->brush(6.0, 9.0);
    ASSERT_TRUE(waitFor([&] { return !hist->isBusy() && !hist->data().selected.empty(); }));
    shoot("charts-linked", "histogram-brush", &w);
    auto* dens = qobject_cast<DensityView*>(ex->addChart(ChartKind::Density));
    ASSERT_TRUE(waitFor([&] { return !dens->isBusy() && !dens->data().bins.empty(); }));
    shoot("charts-linked", "scatter-linked", &w);
    w.selection()->clear();
    auto* corr = qobject_cast<CorrelationView*>(ex->addChart(ChartKind::Correlation));
    ASSERT_TRUE(waitFor([&] { return !corr->isBusy() && !corr->data().columns.empty(); }));
    shoot("charts-correlation", "heatmap", &w);
}

TEST_F(ScreensFixture, GeneralCharts) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    ASSERT_TRUE(data::executeStatement(*connection, R"(
        CREATE TABLE customers AS
        SELECT i AS customer_id, ['North', 'South', 'East', 'West', NULL][1 + CAST(floor(sqrt(hash(i) % 25)) AS INTEGER)] AS region,
               ['basic', 'plus', 'premium'][1 + CAST(hash(i + 1) % 3 AS INTEGER)] AS plan,
               CASE WHEN i BETWEEN 400 AND 520 THEN NULL ELSE 20.0 + hash(i + 2) % 50 END AS age,
               exp(3 + (hash(i + 3) % 100) / 60.0) + 8 * CAST(hash(i + 1) % 3 AS INTEGER) AS spend,
               10.0 + hash(i + 4) % 30 + CAST(hash(i + 1) % 3 AS INTEGER) * 6 AS visits,
               CASE WHEN hash(i + 5) % 8 = 0 THEN 'left' ELSE 'stayed' END AS outcome
        FROM range(1200) t(i))")
                    .isOk());
    data::DatasetInfo ds;
    ds.id = 900;
    ds.name = "customers";
    ds.relation = "customers";
    ds.rowCount = 1200;
    ds.columns = {{"customer_id", "BIGINT"}, {"region", "VARCHAR"}, {"plan", "VARCHAR"}, {"age", "DOUBLE"},
                                                          {"spend", "DOUBLE"}, {"visits", "DOUBLE"}, {"outcome", "VARCHAR"}};
    SelectionModel selection;
    ExplorePage page(services, &selection);
    page.resize(1200, 720);
    page.setDataset(ds);
    page.show();
    shoot("explore-suggestions", "no-time-column", &page);
    const std::tuple<ChartKind, const char*, const char*, const char*> list[] = {
        {ChartKind::Bars, "region", "", "bars"},           {ChartKind::Box, "plan", "spend", "box"},  {ChartKind::Crosstab, "plan", "region", "crosstab"},
        {ChartKind::ScatterMatrix, "", "", "scatter-matrix"}, {ChartKind::Missing, "", "", "missing"}, {ChartKind::SmallMultiples, "plan", "visits", "small-multiples"}};
    for (const auto& [kind, x, y, name] : list) {
        ChartView* v = page.addChart(kind, x, y);
        ASSERT_NE(v, nullptr) << name;
        ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000)) << name;
        shoot("charts-general", name, &page);
        if (auto* box = qobject_cast<BoxView*>(v)) {
            box->violinBox()->setChecked(true);
            shoot("charts-general", "violin", &page);
        }
    }

    // a time series with an angle column: calendar heatmap and polar chart
    ASSERT_TRUE(data::executeStatement(*connection, R"(
        CREATE TABLE device_log AS
        SELECT TIMESTAMP '2023-01-01' + INTERVAL (i) HOUR AS ts, 200.0 + 150 * sin(i / 24.0 / 58.0) + hash(i) % 40 AS load_kw,
               (200.0 + 80 * sin(i / 90.0) + (hash(i + 7) % 60)) % 360 AS wind_direction
        FROM range(24 * 600) t(i) WHERE (i // 24) % 41 <> 7)")
                    .isOk());
    data::DatasetInfo ts;
    ts.id = 901;
    ts.name = "device_log";
    ts.relation = "device_log";
    ts.rowCount = 24 * 600;
    ts.columns = {{"ts", "TIMESTAMP"}, {"load_kw", "DOUBLE"}, {"wind_direction", "DOUBLE"}};
    page.setDataset(ts);
    for (const auto& [kind, x, y, name] : {std::tuple<ChartKind, const char*, const char*, const char*>{ChartKind::Calendar, "", "load_kw", "calendar"},
                                           {ChartKind::Polar, "", "", "polar"}}) {
        ChartView* v = page.addChart(kind, x, y);
        ASSERT_NE(v, nullptr) << name;
        ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000)) << name;
        shoot("charts-general", name, &page);
    }
}

// v1.1 C: the chart gallery (Explore > + Chart) and every kind it draws, on generated data.
TEST_F(ScreensFixture, ChartGallery) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    ASSERT_TRUE(data::executeStatement(*connection, R"(
        CREATE TABLE shop_days AS
        SELECT DATE '2025-01-01' + CAST(i % 365 AS INTEGER) AS day,
               ['North', 'South', 'East', 'West', 'Centre'][1 + CAST(hash(i) % 5 AS INTEGER)] AS region,
               ['basic', 'plus', 'premium'][1 + CAST(hash(i + 1) % 3 AS INTEGER)] AS plan,
               40.0 + 20 * sin(i / 58.0) + hash(i + 2) % 30 AS sales,
               10.0 + hash(i + 3) % 25 AS cost,
               100.0 + hash(i + 4) % 80 AS visits,
               (220.0 + 60 * sin(i / 31.0) + hash(i + 5) % 90) % 360 AS heading_deg
        FROM range(3000) t(i))")
                    .isOk());
    data::DatasetInfo ds;
    ds.id = 902;
    ds.name = "shop_days";
    ds.relation = "shop_days";
    ds.rowCount = 3000;
    ds.columns = {{"day", "DATE"},       {"region", "VARCHAR"}, {"plan", "VARCHAR"},       {"sales", "DOUBLE"},
                  {"cost", "DOUBLE"},    {"visits", "DOUBLE"},  {"heading_deg", "DOUBLE"}};
    const auto roles = data::rules::detectRoles(ds);
    {
        ChartGalleryDialog dlg(roles);
        dlg.show();
        shoot("chart-gallery", "picker", &dlg);
    }
    SelectionModel selection;
    ExplorePage page(services, &selection);
    page.resize(1200, 720);
    page.setDataset(ds);
    page.show();
    for (data::charts::GalleryKind k : data::charts::galleryKinds()) {
        auto spec = defaultGallerySpec(k, roles);
        ASSERT_TRUE(spec.has_value()) << data::charts::galleryKindId(k);
        if (k == data::charts::GalleryKind::Line || k == data::charts::GalleryKind::Area) spec->timeBucket = "week";
        if (k == data::charts::GalleryKind::Area) spec->split = "plan";
        ChartView* v = page.addGallery(*spec);
        ASSERT_NE(v, nullptr);
        ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000)) << data::charts::galleryKindId(k);
        if (k == data::charts::GalleryKind::Area) {
            auto* g = qobject_cast<GalleryChart*>(v);
            GalleryDisplay d = g->display();
            d.stack = GalleryDisplay::Stack::Stacked;
            g->setDisplay(d);
        }
        shoot("chart-gallery", data::charts::galleryKindId(k), &page);
    }
    // v1.1 F: a formatted line chart and its Format pane
    {
        data::charts::GallerySpec spec;
        spec.kind = data::charts::GalleryKind::Line;
        spec.x = "day";
        spec.measures = {"sales"};
        spec.agg = "avg";
        spec.timeBucket = "week";
        auto* v = qobject_cast<GalleryChart*>(page.addGallery(spec));
        ASSERT_NE(v, nullptr);
        ChartFormat f;
        f.title = "Average sales per week";
        f.subtitle = "Band: min to max of the days in the week";
        f.yTitle = "sales";
        f.dateFormat = "dd MMM";
        f.xLabelAngle = 45;
        f.band = ChartFormat::Band::MinMax;
        f.trend = ChartFormat::Trend::Loess;
        f.refLines = {{ChartFormat::RefLine::Kind::Mean, 0, {}}, {ChartFormat::RefLine::Kind::Target, 75, {}}};
        f.xRanges = {{"2025-06-02", "2025-07-28", "summer offer"}};
        f.gridXMajor = true;
        f.legendAt = ChartFormat::LegendAt::Bottom;
        v->setFormat(f);
        ASSERT_TRUE(waitFor([&] { return !v->isBusy() && !v->table().bandLo.empty(); }, 30000));
        shoot("chart-gallery", "format-chart", &page);
        ChartPanel panel(&selection);
        panel.resize(380, 1100);
        panel.setChart(v);
        panel.show();
        panel.formatPane()->openSection("Shading");
        QCoreApplication::processEvents();
        shoot("chart-gallery", "format-pane", &panel);
    }
    // v1.4 S1: the trend tools on daily sales (moving average, slope, expected range, change points) and My styles
    {
        data::charts::GallerySpec spec;
        spec.kind = data::charts::GalleryKind::Line;
        spec.x = "day";
        spec.measures = {"sales"};
        spec.agg = "avg";
        spec.timeBucket = "week";
        auto* v = qobject_cast<GalleryChart*>(page.addGallery(spec));
        ASSERT_NE(v, nullptr);
        ChartFormat f;
        f.title = "Average sales per week";
        f.movingAverage = 7;
        f.trend = ChartFormat::Trend::Linear;
        f.expectedRange = true;
        f.changePoints = true;
        f.legendAt = ChartFormat::LegendAt::Bottom;
        v->setFormat(f);
        ASSERT_TRUE(waitFor([&] { return !v->isBusy() && v->renders() > 0; }, 30000));
        shoot("chart-gallery", "trend-tools", &page);
        ChartPanel panel(&selection);
        panel.resize(380, 1100);
        panel.setChart(v);
        panel.show();
        panel.formatPane()->openSection("My styles");
        QCoreApplication::processEvents();
        shoot("chart-gallery", "styles-pane", &panel);
    }
    // v1.1 T: one column chart in each chart theme
    {
        data::charts::GallerySpec spec;
        spec.kind = data::charts::GalleryKind::Column;
        spec.x = "region";
        spec.measures = {"sales"};
        spec.agg = "avg";
        spec.split = "plan";
        auto* v = qobject_cast<GalleryChart*>(page.addGallery(spec));
        ASSERT_NE(v, nullptr);
        ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
        const char* ids[] = {"aurora", "ocean", "candy", "slate", "print"};
        for (plotstyle::Preset p : plotstyle::allPresets()) {
            v->setPlotStyle(plotstyle::presetStyle(p));
            GalleryDisplay d = v->display();
            d.labels = v->look().labels;
            v->setDisplay(d);
            QCoreApplication::processEvents();
            shoot("chart-themes", ids[int(p)], &page);
        }
        v->setPlotStyle(std::nullopt);
    }
    // v1.1 I: a picked category (the other charts follow it), a slicer, a drilled date axis
    {
        data::charts::GallerySpec spec;
        spec.kind = data::charts::GalleryKind::Column;
        spec.x = "region";
        spec.measures = {"sales"};
        spec.agg = "avg";
        auto* v = qobject_cast<GalleryChart*>(page.addGallery(spec));
        ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
        selection.pickValue(ds.id, "region", "", "South", false);
        QCoreApplication::processEvents();
        shoot("interactivity", "crossfilter", &page);
        auto* s = qobject_cast<SlicerView*>(page.addSlicer("plan"));
        ASSERT_TRUE(waitFor([&] { return !s->isBusy() && s->list()->count() == 3; }, 30000));
        s->list()->item(0)->setCheckState(Qt::Checked);
        QCoreApplication::processEvents();
        shoot("interactivity", "slicer", &page);
        selection.clear();
        data::charts::GallerySpec ls;
        ls.kind = data::charts::GalleryKind::Column;
        ls.x = "day";
        ls.timeBucket = "quarter";
        auto* d = qobject_cast<GalleryChart*>(page.addGallery(ls));
        ASSERT_TRUE(waitFor([&] { return d->renders() > 0 && !d->isBusy(); }, 30000));
        d->drillDown(1);
        ASSERT_TRUE(waitFor([&] { return !d->isBusy() && d->table().categoryKind == "month"; }, 30000));
        QCoreApplication::processEvents();
        shoot("interactivity", "drill", &page);
    }
    // v1.1 D: the dashboard view: an empty page, then Auto dashboard (KPI cards on top, a reason per tile)
    {
        selection.clear();
        page.showDashboard(true);
        QCoreApplication::processEvents();
        shoot("dashboard", "empty", &page);
        DashboardView* dash = page.dashboard();
        ASSERT_GE(dash->autoDashboard(), 4);
        for (ChartView* v : dash->tileViews()) ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
        QCoreApplication::processEvents();
        shoot("dashboard", "auto", &page);
        page.showDashboard(false);
    }
}

// v1.1 D: the release notes' "after" picture: the built-in sample's Explore as an Auto dashboard
TEST_F(ScreensFixture, ExploreDashboard) {
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
    w.showStage(WorkflowRail::Stage::Explore);
    ex->showDashboard(true);
    ASSERT_GE(ex->dashboard()->autoDashboard(), 4);
    for (ChartView* v : ex->dashboard()->tileViews()) ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
    QCoreApplication::processEvents();
    shoot("dashboard", "explore-sample", &w);
}

// v1.5 L2: Explore > Answer with AI off on the Student results sample: an answer with its result card, then a clarifying question.
TEST_F(ScreensFixture, Answer) {
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample(data::samples::Sample::StudentResults);
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
    w.showStage(WorkflowRail::Stage::Explore);
    ex->showAnswer(true);
    AnswerPage* page = ex->answerPage();
    ASSERT_TRUE(waitFor([&] { return page->roles().has_value(); }, 30000));
    page->confirmRoles();
    page->questionEdit()->setText("Does tutoring improve final scores?");
    page->ask();
    ASSERT_TRUE(waitFor([&] { return !page->busy() && page->runs().size() == 1u; }, 30000));
    QCoreApplication::processEvents();
    shoot("answer", "answer", &w);
    page->questionEdit()->setText("How is performance in each school?");
    page->ask();
    ASSERT_TRUE(waitFor([&] { return !page->busy() && page->clarifyCard()->isVisible(); }, 30000));
    QCoreApplication::processEvents();
    shoot("answer", "clarify", &w);
}

// Final night O6: the README pictures, built-in samples only, the whole window without the Jobs dock.
TEST_F(ScreensFixture, Readme) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample(data::samples::Sample::Customers);
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
    const auto noDocks = [&] {  // the pages alone, as a reader of the README sees the app
        for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
        QCoreApplication::processEvents();
    };
    w.showStage(WorkflowRail::Stage::Explore);
    ex->showDashboard(true);
    ASSERT_GE(ex->dashboard()->autoDashboard(), 4);
    for (ChartView* v : ex->dashboard()->tileViews()) ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
    noDocks();
    shoot("readme", "dashboard", &w);
    ex->showDashboard(false);
    const auto roles = rolesOf(services, *ex->dataset());
    auto spec = defaultGallerySpec(data::charts::GalleryKind::Donut, roles);
    ASSERT_TRUE(spec.has_value());
    spec->x = "plan";
    spec->measures.clear();  // rows per plan
    ChartView* v = ex->addGallery(*spec);
    ASSERT_NE(v, nullptr);
    ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
    noDocks();
    shoot("readme", "gallery", &w);
}

TEST_F(ScreensFixture, Join) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    DatasetInfo none;
    const auto add = [&](const char* name, const char* select) { return catalog.createDerived(*connection, none, name, select); };
    auto orders = add("orders", "SELECT i AS order_no, 1000 + (i * 7) % 2100 AS customer_id, round(5 + (i * 37) % 400 / 4.0, 2) AS amount FROM range(12000) t(i)");
    ASSERT_TRUE(orders.isOk());
    ASSERT_TRUE(add("customers", "SELECT 1000 + i % 1900 AS customer_id, 'City ' || i % 12 AS city FROM range(2000) t(i)").isOk());
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);  // as in the app: before the dialog opens
    JoinDialog dlg(services, *orders);
    dlg.show();
    const auto choose = [&](const char* box) {
        auto* c = dlg.findChild<QComboBox*>(box);
        c->setCurrentIndex(c->findData("customer_id"));
    };
    choose("joinLeftKey0");
    choose("joinRightKey0");
    ASSERT_TRUE(waitFor([&] { return dlg.summary().contains("The result has"); }));
    QCoreApplication::processEvents();
    int bottom = 0;  // the fields do not overlap once the counts and warnings are there
    for (const char* name : {"joinRight", "joinLeftKey0", "joinLeftKey1", "joinType", "joinName", "joinSummary", "joinWarnings", "joinAnyway", "joinOk"}) {
        auto* field = dlg.findChild<QWidget*>(name);
        ASSERT_NE(field, nullptr) << name;
        const int top = field->mapTo(&dlg, QPoint(0, 0)).y();
        EXPECT_GE(top, bottom) << name << " overlaps the field above it";
        bottom = top + field->height();
    }
    EXPECT_LE(bottom, dlg.height());
    shoot("join", "many-to-many", &dlg);
}

// v1.1 C2: Data > Compare datasets… on two years of readings: a new column first, then the columns
// by drift (PSI), with the small overlaid histograms (outline: before, filled: after).
TEST_F(ScreensFixture, CompareDatasets) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    DatasetInfo none;
    const auto add = [&](const char* name, const char* select) { return catalog.createDerived(*connection, none, name, select); };
    auto a = add("readings_2024", "SELECT i AS id, 20 + 5 * sin(i * 0.1) + (i % 7) AS temperature, 4 + (i % 13) / 10.0 AS pressure, "
                                  "CASE WHEN i % 40 = 0 THEN NULL ELSE 'site ' || i % 4 END AS site FROM range(20000) t(i)");
    auto b = add("readings_2025", "SELECT i AS id, 23 + 6 * sin(i * 0.1) + (i % 7) AS temperature, 4 + (i % 13) / 10.0 AS pressure, "
                                  "CASE WHEN i % 10 = 0 THEN NULL ELSE 'site ' || i % 5 END AS site, i % 3 = 0 AS alarm FROM range(18000) t(i)");
    ASSERT_TRUE(a.isOk() && b.isOk());
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    CompareDialog dlg(services, *a);
    dlg.setDatasets(a->id, b->id);
    dlg.show();
    QSignalSpy done(&dlg, &CompareDialog::compared);
    dlg.run();
    ASSERT_TRUE(waitFor([&] { return done.count() == 1; }, 60000));
    ASSERT_TRUE(done.at(0).at(0).toBool());
    QCoreApplication::processEvents();
    shoot("compare", "result", &dlg);
    dlg.close();

    // Next track N2: two slices of one dataset (two values of a column), the verdict card and
    // "Can a model tell them apart?" (a scripted worker result: the gallery has no AI pack).
    services.modelCompareRunner = [](const workers::CompareJob& job, const CancellationToken*) -> Result<analytics::ModelComparison> {
        analytics::ModelComparison c;
        c.task = job.plan.task;
        c.rows = 9000;
        c.folds.resize(5);
        c.models = {{"baseline", {}, {}, std::vector<double>(5, 0.5)},
                    {"linear", {}, {}, std::vector<double>(5, 0.61)},
                    {"random_forest", {}, {}, std::vector<double>(5, 0.83)},
                    {"gradient_boosting", {}, {}, std::vector<double>(5, 0.84)}};
        for (const auto& i : job.inputs) c.aloneAuc.emplace_back(i.column, i.column == "temperature" ? 0.81 : 0.52);
        return c;
    };
    CompareDialog slices(services, *b);
    slices.show();
    slices.setSlices(b->id, "site");
    ASSERT_TRUE(waitFor([&] { return slices.sliceReady(); }, 30000));
    slices.setSliceValues("site 1", "site 3");
    QSignalSpy sliced(&slices, &CompareDialog::compared);
    slices.run();
    ASSERT_TRUE(waitFor([&] { return sliced.count() == 1; }, 60000));
    QSignalSpy adv(&slices, &CompareDialog::adversarialFinished);
    slices.runAdversarial();
    ASSERT_TRUE(waitFor([&] { return adv.count() == 1; }, 60000));
    QCoreApplication::processEvents();
    shoot("compare", "slices", &slices);
    services.modelCompareRunner = nullptr;
}

TEST_F(ScreensFixture, PrincipalComponents) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    auto pumps = catalog.createDerived(*connection, DatasetInfo{}, "pumps",
                                       "SELECT 60 + 8 * sin(i) + cos(7 * i) AS flow, 4 + sin(i) + 0.3 * cos(5 * i) AS pressure, "
                                       "CASE WHEN i % 25 = 0 THEN NULL ELSE 30 - 5 * sin(i) + 2 * cos(i * 0.37) END AS temperature, "
                                       "1 + cos(i * 0.37) AS vibration, 900 + 40 * cos(i * 1.3) AS speed, 50.0::DOUBLE AS setpoint FROM range(5000) t(i)");
    ASSERT_TRUE(pumps.isOk()) << pumps.status().toString();
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    PcaDialog dlg(services, *pumps);
    dlg.show();
    ASSERT_TRUE(waitFor([&] { return dlg.okButton()->isEnabled(); })) << dlg.problem().toStdString();
    EXPECT_TRUE(dlg.warnings().contains("setpoint"));
    shoot("principal-components", "result", &dlg);
}

// v1.2 U1: Discover > Clusters… on four machines' running states (k = 2..12 scanned, k proposed), then the
// Discover stage: the empty state and the cluster profile card with its radar.
TEST_F(ScreensFixture, Clusters) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    auto pumps = catalog.createDerived(*connection, DatasetInfo{}, "pumps",
                                       "SELECT i AS id, (i % 4) * 12 + 50 + 3 * sin(i) AS flow, 4 + (i % 4) * 0.8 + 0.3 * cos(5 * i) AS pressure, "
                                       "30 - (i % 4) * 4 + 1.5 * sin(i * 0.37) AS temperature, 1 + (i % 2) + 0.2 * cos(i * 0.37) AS vibration "
                                       "FROM range(4000) t(i)");
    ASSERT_TRUE(pumps.isOk()) << pumps.status().toString();
    {
        ClusterDialog dlg(services, *pumps);
        dlg.show();
        ASSERT_TRUE(waitFor([&] { return dlg.okButton()->isEnabled(); }, 60000)) << dlg.problem().toStdString();
        shoot("clusters", "dialog", &dlg);
    }
    {  // HDBSCAN (AI pack; a stand-in runner unlocks it here): no k chart, the smallest cluster instead
        Services pack = services;
        pack.packClusterRunner = [](const workers::PackClusterJob&, const CancellationToken*) -> Result<workers::PackClusterSummary> {
            return workers::PackClusterSummary{};
        };
        ClusterDialog dlg(pack, *pumps);
        dlg.methodBox()->setCurrentIndex(2);
        dlg.show();
        ASSERT_TRUE(waitFor([&] { return dlg.okButton()->isEnabled(); }, 60000)) << dlg.problem().toStdString();
        shoot("clusters", "dialog-hdbscan", &dlg);
    }
    {  // v1.4 S3: DBSCAN: the k-distance curve with the proposed radius at its knee
        Services pack = services;
        pack.packClusterRunner = [](const workers::PackClusterJob&, const CancellationToken*) -> Result<workers::PackClusterSummary> {
            return workers::PackClusterSummary{};
        };
        ClusterDialog dlg(pack, *pumps);
        dlg.methodBox()->setCurrentIndex(4);
        dlg.show();
        ASSERT_TRUE(waitFor([&] { return dlg.okButton()->isEnabled() && !dlg.kDistance().distances.empty(); }, 60000)) << dlg.problem().toStdString();
        shoot("clusters", "dialog-dbscan", &dlg);
    }
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.showStage(WorkflowRail::Stage::Discover);
    for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
    shoot("clusters", "discover-empty", &w);
    w.openSample(data::samples::Sample::Customers);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    auto* dlg = w.createClusterDialog();
    ASSERT_NE(dlg, nullptr);
    dlg->show();
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 60000)) << dlg->problem().toStdString();
    w.acceptClusterDialog(dlg);
    delete dlg;
    DiscoverPage* d = w.discoverPage();
    ASSERT_TRUE(waitFor([&] { return d->profileReady(); }, 60000));
    shoot("clusters", "discover-profile", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

// v1.2 U2: Discover > Anomalies… and the Anomalies tab's card (Customers sample: its -999 ages stand out).
TEST_F(ScreensFixture, Anomalies) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample(data::samples::Sample::Customers);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    w.showStage(WorkflowRail::Stage::Discover);
    w.discoverPage()->tabs()->setCurrentWidget(w.discoverPage()->anomalies());
    for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
    shoot("anomalies", "discover-empty", &w);
    auto* dlg = w.createAnomalyDialog();
    ASSERT_NE(dlg, nullptr);
    dlg->show();
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 60000)) << dlg->problem().toStdString();
    shoot("anomalies", "dialog", dlg);
    w.acceptAnomalyDialog(dlg);
    delete dlg;
    AnomaliesView* view = w.discoverPage()->anomalies();
    ASSERT_TRUE(waitFor([&] { return view->ready(); }, 60000));
    shoot("anomalies", "discover-card", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

// v1.2 U3: Discover > Map… and the Map tab: clusters of the Customers sample, then its PCA map coloured by cluster.
TEST_F(ScreensFixture, Map) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample(data::samples::Sample::Customers);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    w.showStage(WorkflowRail::Stage::Discover);
    w.discoverPage()->tabs()->setCurrentWidget(w.discoverPage()->map());
    for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
    shoot("map", "discover-empty", &w);
    auto* clusters = w.createClusterDialog();
    ASSERT_NE(clusters, nullptr);
    clusters->show();
    ASSERT_TRUE(waitFor([&] { return clusters->okButton()->isEnabled(); }, 60000)) << clusters->problem().toStdString();
    w.acceptClusterDialog(clusters);
    delete clusters;
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 60000));
    auto* dlg = w.createMapDialog();
    ASSERT_NE(dlg, nullptr);
    dlg->show();
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 60000)) << dlg->problem().toStdString();
    shoot("map", "dialog", dlg);
    w.acceptMapDialog(dlg);
    delete dlg;
    MapView* view = w.discoverPage()->map();
    ASSERT_TRUE(waitFor([&] { return view->chart() && !view->chart()->data().categories.empty(); }, 60000));
    shoot("map", "discover-map", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

// v1.2 U4 a+b: the Text tab without data, and on the support tickets with an own pattern previewed.
TEST_F(ScreensFixture, Text) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.showStage(WorkflowRail::Stage::Discover);
    w.discoverPage()->tabs()->setCurrentWidget(w.discoverPage()->text());
    for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
    shoot("text", "discover-empty", &w);
    w.openSample(data::samples::Sample::Tickets);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    w.showStage(WorkflowRail::Stage::Discover);
    TextView* view = w.discoverPage()->text();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    view->patternBox()->setCurrentIndex(view->patternBox()->findData("own"));
    view->regexEdit()->setText("(lamp|chair|desk|kettle|backpack|printer)");
    view->outputEdit()->setText("product");
    ASSERT_TRUE(waitFor([&] { return view->previewReady(); }, 60000));
    shoot("text", "discover-text", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

// v1.4 S2: Text health on the support tickets (score, cards with fixes and Improve with Assistant)
TEST_F(ScreensFixture, TextHealth) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample(data::samples::Sample::Tickets);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    w.showStage(WorkflowRail::Stage::Discover);
    TextHealthView* view = w.discoverPage()->textHealth();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    ASSERT_TRUE(waitFor([&] { return view->hasResult() && !view->isBusy(); }, 60000));
    shoot("text", "text-health", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

// v1.2 U4d/e: near-duplicate groups and texts found by meaning on the support tickets (stand-in runs with the
// worker's file contract: the pack is not part of the screen build).
TEST_F(ScreensFixture, TextSimilar) {
    services.nearDupRunner = [this](const workers::NearDupJob& job, const CancellationToken*) -> Result<workers::NearDupSummary> {
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CASE WHEN text LIKE '%courier%' THEN 1 WHEN text LIKE '%charged twice%' THEN 2 "
                                                "WHEN text LIKE '%reset link%' THEN 3 END::INTEGER AS near_dup_group FROM read_parquet(" +
                                                    quoteLiteral(job.dataPath.generic_string()) + ")) TO " + quoteLiteral(job.outputPath.generic_string()) +
                                                    " (FORMAT parquet)"));
        return workers::NearDupSummary{};
    };
    services.similarSearchRunner = [this](const workers::SimilarSearchJob& job, const CancellationToken*) -> Result<std::vector<workers::SimilarHit>> {
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        EDA_ASSIGN_OR_RETURN(std::string ids, queryString(c, "SELECT string_agg(id, ',' ORDER BY id) FROM (SELECT id FROM read_parquet(" +
                                                                 quoteLiteral(job.dataPath.generic_string()) + ") WHERE text LIKE '%delivery%' OR text LIKE '%parcel%' LIMIT 8)"));
        std::vector<workers::SimilarHit> hits;
        double score = 0.83;
        for (const auto& id : QString::fromStdString(ids).split(',')) hits.push_back({id.toLongLong(), score -= 0.02});
        return hits;
    };
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample(data::samples::Sample::Tickets);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    w.showStage(WorkflowRail::Stage::Discover);
    TextView* view = w.discoverPage()->text();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    view->sections()->setCurrentIndex(1);
    view->nearDupButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && view->nearDupReady(); }, 60000)) << view->nearDupSummary().toStdString();
    view->searchEdit()->setText("my parcel did not arrive");
    view->searchButton()->click();
    ASSERT_TRUE(waitFor([&] { return view->searchTable()->rowCount() > 0; }, 60000)) << view->searchSummary().toStdString();
    shoot("text", "similar", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

TEST_F(ScreensFixture, Logs) {
    services.logTemplatesRunner = [this](const workers::LogTemplatesJob& job, const CancellationToken*) -> Result<workers::LogTemplatesSummary> {
        // a stand-in for Drain3: the sample's message shapes (the pack finds the same on this sample)
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        const std::string t =
            "CASE WHEN text LIKE '%] GET %' THEN '[<*>] GET <*> took <*> ms' WHEN text LIKE '%logged in%' THEN '[auth] User <*> logged in from <*>' "
            "WHEN text LIKE '%Cache miss%' THEN '[cache] Cache miss for key <*>' WHEN text LIKE '%Order%placed%' THEN '[orders] Order <*> placed with <*> items' "
            "WHEN text LIKE '%Payment provider%' THEN '[payments] Payment provider timeout after <*> ms, retry <*> of 3' "
            "WHEN text LIKE '%Disk usage%' THEN '[disk] Disk usage at <*> on /var/data' WHEN text LIKE '%cleanup%' THEN '[scheduler] Job cleanup finished in <*> s' "
            "WHEN text LIKE '%Failed to send%' THEN '[mail] Failed to send email to user <*> connection refused java.net.ConnectException: Connection "
            "refused at shop.mail.Sender.send(Sender.java:88) at shop.jobs.Notify.run(Notify.java:41)' ELSE text END";
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CAST(dense_rank() OVER (ORDER BY n DESC, t) AS INTEGER) AS template_id, t AS template, "
                                                "NULL::VARCHAR AS param_1, NULL::VARCHAR AS param_2, NULL::VARCHAR AS param_3, NULL::VARCHAR AS param_4 FROM ("
                                                "SELECT id, t, count(*) OVER (PARTITION BY t) AS n FROM (SELECT id, " + t + " AS t FROM read_parquet(" +
                                                    quoteLiteral(job.dataPath.generic_string()) + "))) ORDER BY id) TO " +
                                                    quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        return workers::LogTemplatesSummary{};
    };
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.showStage(WorkflowRail::Stage::Discover);
    LogsView* view = w.discoverPage()->logs();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    shoot("logs", "empty", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
    view->empty()->button()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && view->ready(); }, 60000));
    view->findButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && view->ready() && view->rareTable()->rowCount() > 0; }, 60000))
        << view->templatesSummary().toStdString();
    shoot("logs", "templates", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
}

TEST_F(ScreensFixture, Split) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    auto plant = catalog.createDerived(*connection, DatasetInfo{}, "plant",
                                       "SELECT 'm' || (i % 6) AS machine, TIMESTAMP '2026-01-01' + to_minutes(i * 10) AS ts, "
                                       "CASE WHEN i % 9 = 0 THEN 'fault' ELSE 'ok' END AS state, 50 + 8 * sin(i) AS flow FROM range(3000) t(i)");
    ASSERT_TRUE(plant.isOk()) << plant.status().toString();
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    SplitDialog dlg(services, *plant);
    auto* method = dlg.findChild<QComboBox*>("splitMethod");
    method->setCurrentIndex(method->findData(QStringLiteral("random")));
    auto* group = dlg.findChild<QComboBox*>("splitGroup");
    group->setCurrentIndex(group->findData(QStringLiteral("machine")));
    dlg.show();
    ASSERT_TRUE(waitFor([&] { return dlg.checked(); })) << dlg.problem().toStdString();
    shoot("split", "leakage-check", &dlg);
}

// v1.1 C4: Data > Validation rules… after Suggest from data, with a max on flow, checked: the rules
// table and two failures (values above the max, a value that is not allowed).
TEST_F(ScreensFixture, ValidationRules) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    auto plant = catalog.createDerived(*connection, DatasetInfo{}, "plant",
                                       "SELECT i AS reading_id, 'm' || (i % 6) AS machine, CASE WHEN i % 9 = 0 THEN 'fault' ELSE 'ok' END AS state, "
                                       "50 + 8 * sin(i) AS flow FROM range(3000) t(i)");
    ASSERT_TRUE(plant.isOk()) << plant.status().toString();
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    ValidationDialog dlg(services, *plant, std::nullopt);
    dlg.show();
    ASSERT_TRUE(waitFor([&] { return !dlg.busy(); }));
    dlg.table()->item(3, 4)->setText("57");
    dlg.table()->item(2, 6)->setText("ok, warning");
    dlg.runCheck();
    ASSERT_TRUE(waitFor([&] { return !dlg.busy() && !dlg.resultText().isEmpty(); })) << dlg.problem().toStdString();
    QCoreApplication::processEvents();
    shoot("validation", "check", &dlg);
}

// Two pages in all six combinations of frame and workspace, and an overview picture of each page.
TEST_F(ScreensFixture, AppearanceCombinations) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.explorePage()->dataset() && controller->activeCount() == 0; }, 60000));
    ChartView* chart = w.explorePage()->addChart(ChartKind::Histogram, "pressure_bar");
    ASSERT_NE(chart, nullptr);
    ASSERT_TRUE(waitFor([&] { return !chart->isBusy() && chart->lastRenderMs() > 0; }));
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    const auto dir = screensDir() / "appearance";
    std::filesystem::create_directories(dir);
    const std::pair<theme::FrameTheme, const char*> frames[] = {
        {theme::FrameTheme::VioletSky, "violet-sky"}, {theme::FrameTheme::Light, "light-frame"}, {theme::FrameTheme::Dark, "dark-frame"}};
    const std::pair<WorkflowRail::Stage, const char*> pages[] = {{WorkflowRail::Stage::Explore, "explore"}, {WorkflowRail::Stage::Quality, "quality"}};
    for (const auto& [stage, page] : pages) {
        w.showStage(stage);
        QCoreApplication::processEvents();
        QImage all(2 * 800, 3 * 500, QImage::Format_ARGB32);
        QPainter painter(&all);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 2; ++col) {
                theme::Appearance a;
                a.frame = frames[row].first;
                a.workspaceDark = col == 1;
                applyAppearance(*app, a);
                waitFor([&] { return controller->activeCount() == 0; }, 5000);
                QCoreApplication::processEvents();
                const QPixmap px = w.grab();
                const std::string name = std::string(page) + "-" + frames[row].second + (col ? "-dark" : "-light") + ".png";
                ASSERT_TRUE(px.save(QString::fromStdWString((dir / name).wstring()))) << name;
                painter.drawPixmap(QRect(col * 800, row * 500, 800, 500), px);
            }
        }
        painter.end();
        ASSERT_TRUE(all.save(QString::fromStdWString((dir / (std::string(page) + "-all.png")).wstring())));
    }
    applyAppearance(*app, {});
    w.showStage(WorkflowRail::Stage::Quality);
    AppearanceDialog* dlg = w.showAppearance();
    QCoreApplication::processEvents();
    ASSERT_TRUE(dlg->grab().save(QString::fromStdWString((dir / "settings-dialog.png").wstring())));
    dlg->reject();
    QImage sizes(1280, 1600, QImage::Format_ARGB32);
    QPainter painter(&sizes);
    int y = 0;
    for (const theme::Appearance& a : {theme::Appearance{theme::FrameTheme::VioletSky, false, theme::UiFont::SegoeUi, theme::kMinPt, false, theme::Density::Compact},
                                       theme::Appearance{theme::FrameTheme::VioletSky, false, theme::UiFont::Roboto, theme::kMaxPt, true, theme::Density::Comfortable}}) {
        applyAppearance(*app, a);
        QCoreApplication::processEvents();
        EXPECT_EQ(w.size(), QSize(1280, 800)) << "the window must not grow with the font";
        painter.drawPixmap(0, y, w.grab());
        y += 800;
    }
    painter.end();
    ASSERT_TRUE(sizes.save(QString::fromStdWString((dir / "sizes-smallest-and-largest.png").wstring())));
    applyAppearance(*app, {});
}

// v1.4 S4: Glass Light and Dark on the Start page and the Quality page (a grab cannot show the Windows
// material, so these are the gradient the app draws where Glass is not set up yet), and the theme editor.
TEST_F(ScreensFixture, GlassThemes) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    const auto dir = screensDir() / "glass";
    std::filesystem::create_directories(dir);
    for (const bool dark : {false, true}) {
        applyAppearance(*app, theme::glassPreset({}, dark));
        w.showStage(WorkflowRail::Stage::Start);
        QCoreApplication::processEvents();
        ASSERT_TRUE(w.grab().save(QString::fromStdWString((dir / (dark ? "start-glass-dark.png" : "start-glass-light.png")).wstring())));
    }
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && controller->activeCount() == 0; }, 60000));
    for (const bool dark : {false, true}) {
        applyAppearance(*app, theme::glassPreset({}, dark));
        w.showStage(WorkflowRail::Stage::Quality);
        waitFor([&] { return controller->activeCount() == 0; }, 10000);
        QElapsedTimer settle;  // the cards fade in
        settle.start();
        while (settle.elapsed() < 600) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        ASSERT_TRUE(w.grab().save(QString::fromStdWString((dir / (dark ? "quality-glass-dark.png" : "quality-glass-light.png")).wstring())));
    }
    applyAppearance(*app, theme::glassPreset({}, false));
    ThemeEditorDialog editor(currentAppearance());
    editor.resize(820, 560);
    editor.show();
    shoot("glass", "theme-editor", &editor);
    applyAppearance(*app, {});
}

// v1.4 S7: frame sequences of the built-in samples for the README (scripts/make_gifs.py turns each folder
// into a GIF): trend tools (the last frame is the hero), a dashboard cross-filter, finding groups, Glass.
TEST_F(ScreensFixture, ShowcaseFrames) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    const auto root = screensDir() / "showcase";
    const auto settle = [&](int ms = 400) {
        waitFor([&] { return controller->activeCount() == 0; }, 60000);
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    int frame = 0;
    std::filesystem::path dir;
    const auto begin = [&](const char* name) {
        dir = root / name;
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        frame = 0;
    };
    const auto grab = [&] {
        settle();
        // a finished job opens the Jobs dock: close the docks after the jobs, then let the layout settle
        for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 150) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        const QString f = QStringLiteral("%1.png").arg(frame++, 2, 10, QLatin1Char('0'));
        ASSERT_TRUE(w.grab().save(QString::fromStdWString((dir / f.toStdWString()).wstring())));
    };
    // trend tools, one at a time, on the sensors sample (the Trends tile opens the chart with three on)
    ASSERT_TRUE(w.openFeatureTile("trends"));
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->chartCount() > 0; }, 60000));
    ChartView* line = w.explorePage()->currentChart();
    ASSERT_NE(line, nullptr);
    begin("trends");
    ChartFormat f = line->format();
    f.movingAverage = 0, f.trend = ChartFormat::Trend::None, f.changePoints = false, f.expectedRange = false;
    line->setFormat(f);
    grab();
    f.movingAverage = 7;
    line->setFormat(f);
    grab();
    f.trend = ChartFormat::Trend::Linear;
    line->setFormat(f);
    grab();
    f.expectedRange = true;
    line->setFormat(f);
    grab();
    f.changePoints = true;
    line->setFormat(f);
    grab();
    // the hero: the line chart with every trend tool on
    const auto trendsDir = dir;
    begin("hero");
    std::filesystem::copy_file(trendsDir / "04.png", dir / "00.png");

    // a dashboard of the same data, cross-filtered by one machine, then another
    ASSERT_TRUE(w.openFeatureTile("explore"));
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && !w.explorePage()->dashboard()->tileViews().empty(); }, 60000));
    begin("dashboard");
    grab();
    const int id = w.dataPage()->currentDataset()->id;
    for (const char* m : {"Machine 01", "Machine 04"}) {
        w.selection()->setValues(id, "machine", "", {m});
        grab();
    }
    w.selection()->clear();
    grab();

    // find groups on the customers sample: the k scan, then the groups' profile in Discover
    ASSERT_TRUE(w.openFeatureTile("groups"));
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 60000));
    settle();
    auto* dlg = w.findChild<ClusterDialog*>();
    ASSERT_NE(dlg, nullptr);
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 60000)) << dlg->problem().toStdString();
    begin("groups");
    settle();
    ASSERT_TRUE(dlg->grab().save(QString::fromStdWString((dir / "00.png").wstring())));
    frame = 1;
    w.acceptClusterDialog(dlg);
    dlg->deleteLater();
    ASSERT_TRUE(waitFor([&] { return w.discoverPage()->profileReady(); }, 60000));
    grab();
    // the 2-D map of the rows, coloured by group
    auto* mapDlg = w.createMapDialog();
    ASSERT_NE(mapDlg, nullptr);
    ASSERT_TRUE(waitFor([&] { return mapDlg->okButton()->isEnabled(); }, 60000)) << mapDlg->problem().toStdString();
    w.acceptMapDialog(mapDlg);
    delete mapDlg;
    MapView* mapView = w.discoverPage()->map();
    ASSERT_TRUE(waitFor([&] { return mapView->chart() && !mapView->chart()->data().categories.empty(); }, 60000));
    grab();

    // Glass: the Start page in Standard, Glass Light and Glass Dark
    begin("glass");
    w.showStage(WorkflowRail::Stage::Start);
    grab();
    for (const bool dark : {false, true}) {
        applyAppearance(*app, theme::glassPreset({}, dark));
        grab();
    }
    applyAppearance(*app, {});
}

// v1.5 L8: README GIFs of the analyst (AI off) on two domains; built-in samples only (scripts/make_gifs.py)
TEST_F(ScreensFixture, ShowcaseAnalyst) {
    const std::tuple<data::samples::Sample, const char*, const char*> runs[] = {
        {data::samples::Sample::RetailSales, "analyst-sales", "Which products drive sales?"},
        {data::samples::Sample::LabExperiment, "analyst-lab", "Does temperature affect yield?"},
    };
    for (const auto& [sample, name, question] : runs) {
        MainWindow w(services);
        w.resize(1280, 800);
        w.show();
        w.openSample(sample);
        ExplorePage* ex = w.explorePage();
        ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
        w.showStage(WorkflowRail::Stage::Explore);
        ex->showAnswer(true);
        AnswerPage* page = ex->answerPage();
        ASSERT_TRUE(waitFor([&] { return page->roles().has_value(); }, 30000));
        const auto dir = screensDir() / "showcase" / name;
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        int frame = 0;
        const auto grab = [&] {
            waitFor([&] { return controller->activeCount() == 0; }, 60000);
            for (auto* d : w.findChildren<QDockWidget*>()) d->hide();
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            const QString f = QStringLiteral("%1.png").arg(frame++, 2, 10, QLatin1Char('0'));
            ASSERT_TRUE(w.grab().save(QString::fromStdWString((dir / f.toStdWString()).wstring())));
        };
        grab();  // the roles banner
        page->confirmRoles();
        page->questionEdit()->setText(question);
        grab();
        page->ask();
        ASSERT_TRUE(waitFor([&] { return !page->busy() && page->runs().size() == 1u; }, 30000));
        grab();  // the answer with its citations
        auto* scroll = page->findChild<QScrollArea*>("answer.scroll");
        ASSERT_NE(scroll, nullptr);
        if (scroll->verticalScrollBar()->maximum() > 0) {
            scroll->verticalScrollBar()->setValue(std::min(scroll->verticalScrollBar()->maximum(), scroll->viewport()->height() * 3 / 4));
            grab();  // the chart and the notes
        }
    }
}

TEST_F(ScreensFixture, PlotStyle) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.explorePage()->dataset() && controller->activeCount() == 0; }, 60000));
    ChartView* chart = w.explorePage()->addChart(ChartKind::TimeSeries);
    ASSERT_NE(chart, nullptr);
    ASSERT_TRUE(waitFor([&] { return !chart->isBusy() && chart->lastRenderMs() > 0; }));
    w.showStage(WorkflowRail::Stage::Explore);
    chart->findChild<QToolButton*>("chartStyle")->click();
    const auto settle = [&] {
        waitFor([&] { return controller->activeCount() == 0 && !chart->isBusy(); }, 10000);
        QCoreApplication::processEvents();
    };
    shoot("plot-style", "default", &w, settle);
    plotstyle::PlotStyle s;
    s.palette = plotstyle::Palette::Dark2;
    s.background = plotstyle::Background::LightGrey;
    s.grid = false;
    s.lineWidth = 2.5;
    s.legend = plotstyle::Legend::Right;
    s.titlePt = 14;
    chart->setPlotStyle(s);
    shoot("plot-style", "dark2-grey-no-grid", &w, settle);
    chart->setPlotStyle(std::nullopt);
}

TEST_F(ScreensFixture, DataAudit) {
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && controller->activeCount() == 0; }, 60000));
    w.showStage(WorkflowRail::Stage::Overview);
    QCoreApplication::processEvents();
    shoot("audit", "before", &w);
    w.runAudit();
    ASSERT_TRUE(waitFor([&] { return !w.isAuditRunning() && w.overviewPage()->auditPanel()->result().has_value(); }, 120000));
    const auto settle = [&] {
        waitFor([&] { return controller->activeCount() == 0; }, 10000);
        QCoreApplication::processEvents();
    };
    shoot("audit", "result", &w, settle);
}

TEST_F(ScreensFixture, BuildPipeline) {
    services.pipelineRunner = [](const workers::PipelineJob& job, const CancellationToken*) -> Result<workers::PipelineOutcome> {
        workers::PipelineOutcome o;
        o.chosen = "hist_gradient_boosting";
        o.metric = job.card.metrics.front();
        o.result = QJsonObject{{"metric", QString::fromStdString(o.metric)}, {"higher_is_better", true}, {"chosen", "hist_gradient_boosting"}, {"holdout_rows", 401},
                               {"holdout", QJsonObject{{QString::fromStdString(o.metric), 0.874}}},
                               {"importances", QJsonArray{QJsonObject{{"input", "visits"}}, QJsonObject{{"input", "monthly_spend_eur"}}, QJsonObject{{"input", "plan"}}}},
                               {"models", QJsonArray{QJsonObject{{"model", "dummy"}, {"mean", 0.5}, {"std", 0.0}},
                                                     QJsonObject{{"model", "seasonal_naive"}, {"mean", 0.52}, {"std", 0.02}},
                                                     QJsonObject{{"model", "linear"}, {"mean", 0.84}, {"std", 0.02}},
                                                     QJsonObject{{"model", "random_forest"}, {"mean", 0.86}, {"std", 0.02}},
                                                     QJsonObject{{"model", "hist_gradient_boosting"}, {"mean", 0.87}, {"std", 0.01}}}}};
        return o;
    };
    auto conn = *data::Connection::connect(db);
    const auto t = catalog.createDerived(conn, data::DatasetInfo{}, "customers", data::samples::sampleSql(data::samples::Sample::Customers));
    ASSERT_TRUE(t.isOk());
    analytics::AdvisorPlan plan{"outcome", analytics::ModelTask::Classification, "signup_date", "", 5, {}};
    for (auto c : analytics::kConfirmations) plan.confirmed.insert(c);
    auto facts = analytics::inspectInputs(conn, *t, data::rules::detectRoles(*t), plan);
    ASSERT_TRUE(facts.isOk());
    analytics::pipeline::Request rq;
    rq.plan = plan;
    rq.facts = *facts;
    for (const auto& i : facts->inputs)
        if (i.proposed) rq.chosen.push_back(i.column);
    PipelineDialog dlg(services, *t, rq);
    dlg.show();
    QCoreApplication::processEvents();
    shoot("pipeline", "card", &dlg);
    dlg.runButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg.hasResult(); }, 60000));
    shoot("pipeline", "result", &dlg);
    services.pipelineRunner = nullptr;
}

// AI week part 4 (W4d): the Assistant's answers on the audit and the pipeline card. The backend is a
// stand-in that answers from the request's own facts (a real model's wording differs on every run).
class GalleryAssistant : public assistant::IChatBackend {
public:
    Result<assistant::ChatReply> chat(const assistant::ChatRequest& r, const CancellationToken*) override {
        const QString u = QString::fromStdString(r.user);
        const auto get = [&](const char* rx) {
            const auto m = QRegularExpression(QString::fromLatin1(rx)).match(u);
            return m.hasMatch() ? m.captured(1).toStdString() : std::string();
        };
        assistant::ChatReply reply;
        if (!r.grammar.empty() && r.user.rfind("Fields:\n", 0) == 0) {  // v1.2 U4f: the product and whether a refund is asked
            const std::string text = r.user.substr(r.user.find("\nText:\n") + 7);
            std::string product = "null";
            for (const char* p : {"lamp", "chair", "desk", "kettle", "backpack", "printer"})
                if (text.find(p) != std::string::npos) product = std::string("\"") + p + "\"";
            reply.text = "{\"product\": " + product + ", \"wants_refund\": " + (text.find("refund") != std::string::npos ? "true" : "false") + "}";
        } else if (!r.grammar.empty() && r.system.find("chart spec (JSON)") != std::string::npos) {  // v1.1 A5: Make chart
            reply.text = R"({"kind": "donut", "x": "plan", "agg": "count", "measures": [], "split": "", "bucket": "auto"})";
        } else if (!r.grammar.empty()) {  // v1.1 R2: Ask, one query (the sample's customers table)
            reply.text = "SELECT plan, avg(monthly_spend_eur) AS avg_spend_eur FROM customers GROUP BY plan ORDER BY avg_spend_eur DESC";
        } else if (u.contains("Chart (JSON)")) {  // v1.1 A4: Explain this chart
            reply.text = "Average monthly spend is highest for the " + get(R"x("monthly_spend_eur_at_max":"([^"]+)")x") +
                         " [monthly_spend_eur_at_max] plan at " + get(R"x("monthly_spend_eur_max":([0-9.]+))x") +
                         " [monthly_spend_eur_max] and lowest for " + get(R"x("monthly_spend_eur_at_min":"([^"]+)")x") +
                         " [monthly_spend_eur_at_min]. The chart shows every row.";
        } else if (u.contains("Help sections (JSON)")) {
            reply.text = "Import both files, then use Data > Join datasets… and choose the key columns that match in both [H1]. "
                         "Keep decides which rows stay: all rows of the first dataset, only rows that match, or all rows of both [H1]. "
                         "Files with the same columns, such as one per month, are stacked with Several files as one dataset… instead [H2].";
        } else if (u.contains("Data audit (JSON)")) {
            reply.text = "The dataset has " + get(R"x("rows":(\d+))x") + " [rows] rows and a data health score of " + get(R"x("health_score":(\d+))x") +
                         " [health_score]. The most important open finding is [F1]: " + get(R"x("id":"F1"[^}]*"title":"([^"]+)")x") +
                         ". Look at it before modelling; the other findings are ranked below it.";
        } else if (u.contains("Pipeline card (JSON)")) {
            reply.text = "The " + get(R"x("chosen":"([a-z_]+)")x") + " [chosen] model was chosen because it is the simplest one within one standard error of the best. "
                         "It scored " + get(R"x("holdout_score":([0-9.]+))x") + " [holdout_score] on held-out rows that were never used to fit or choose it, "
                         "and it was tested with " + get(R"x("splitter":"([A-Za-z]+)")x") + " [splitter], always on later rows than it learned from.";
        } else {
            reply.text = "This finding comes from [" + get(R"x("category":"([a-z_]+)")x") + "]: " + get(R"x("evidence":"([^"]+)")x") +
                         " Look at the affected rows before you apply the proposed action [action].";
        }
        return reply;
    }
};

TEST_F(ScreensFixture, TextFields) {
    services.assistant = std::make_shared<GalleryAssistant>();
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.openSample(data::samples::Sample::Tickets);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    w.showStage(WorkflowRail::Stage::Discover);
    TextView* view = w.discoverPage()->text();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    view->sections()->setCurrentIndex(2);
    shoot("text", "fields", &w, [&] {
        for (auto* dock : w.findChildren<QDockWidget*>()) dock->hide();
    });
    FieldsDialog* dlg = w.createFieldsDialog("message");
    ASSERT_NE(dlg, nullptr);
    dlg->fieldTable()->removeRow(0);
    dlg->addField("product", "category", "the product the ticket is about", "lamp, chair, desk, kettle, backpack, printer");
    dlg->addField("wants_refund", "yesno", "the customer asks for their money back");
    dlg->show();
    shoot("text", "fields-dialog", dlg);
    dlg->previewButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg->previewDone(); }, 60000)) << dlg->summary().toStdString();
    shoot("text", "fields-preview", dlg);
    delete dlg;
}

TEST_F(ScreensFixture, AssistantAnswers) {
    services.assistant = std::make_shared<GalleryAssistant>();
    {
        MainWindow w(services);
        w.resize(1280, 800);
        w.show();
        w.openSample();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && controller->activeCount() == 0; }, 60000));
        w.showStage(WorkflowRail::Stage::Overview);
        w.runAudit();
        AuditPanel* panel = w.overviewPage()->auditPanel();
        ASSERT_TRUE(waitFor([&] { return !w.isAuditRunning() && panel->result().has_value(); }, 120000));
        panel->findChild<QPushButton*>("audit.summary")->click();
        ASSERT_TRUE(waitFor([&] { return !panel->answerText("summary").isEmpty(); }, 15000));
        ASSERT_FALSE(panel->cards().empty());
        const std::string first = panel->cards().front()->property("findingId").toString().toStdString();
        panel->cards().front()->findChild<QPushButton*>("audit.explain")->click();
        ASSERT_TRUE(waitFor([&] { return !panel->answerText(first).isEmpty(); }, 15000)) << first;
        const auto settle = [&] {
            waitFor([&] { return controller->activeCount() == 0; }, 10000);
            QCoreApplication::processEvents();
        };
        shoot("assistant", "audit", &w, settle);
    }
    services.pipelineRunner = [](const workers::PipelineJob& job, const CancellationToken*) -> Result<workers::PipelineOutcome> {
        workers::PipelineOutcome o;
        o.chosen = "linear";
        o.metric = job.card.metrics.front();
        o.result = QJsonObject{{"metric", QString::fromStdString(o.metric)}, {"higher_is_better", true}, {"chosen", "linear"}, {"holdout_rows", 401},
                               {"holdout", QJsonObject{{QString::fromStdString(o.metric), 0.842}}},
                               {"models", QJsonArray{QJsonObject{{"model", "dummy"}, {"mean", 0.5}, {"std", 0.0}},
                                                     QJsonObject{{"model", "linear"}, {"mean", 0.85}, {"std", 0.02}},
                                                     QJsonObject{{"model", "random_forest"}, {"mean", 0.86}, {"std", 0.02}}}}};
        return o;
    };
    auto conn = *data::Connection::connect(db);
    const auto t = catalog.createDerived(conn, data::DatasetInfo{}, "customers", data::samples::sampleSql(data::samples::Sample::Customers));
    ASSERT_TRUE(t.isOk());
    analytics::AdvisorPlan plan{"outcome", analytics::ModelTask::Classification, "signup_date", "", 5, {}};
    for (auto c : analytics::kConfirmations) plan.confirmed.insert(c);
    auto facts = analytics::inspectInputs(conn, *t, data::rules::detectRoles(*t), plan);
    ASSERT_TRUE(facts.isOk());
    analytics::pipeline::Request rq;
    rq.plan = plan;
    rq.facts = *facts;
    for (const auto& i : facts->inputs)
        if (i.proposed) rq.chosen.push_back(i.column);
    PipelineDialog dlg(services, *t, rq);
    dlg.show();
    dlg.runButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg.hasResult() && dlg.whyButton()->isEnabled(); }, 60000));
    dlg.whyButton()->click();
    ASSERT_TRUE(waitFor([&] { return !dlg.answerText().isEmpty(); }, 15000));
    shoot("assistant", "pipeline-why", &dlg);
    dlg.close();
    // v1.1 A2: the Assistant panel, an answer with its query, the columns it reads, the result and Chart this
    {
        AssistantPanel ask(services);
        ask.resize(440, 760);
        ask.setDataset(*t);
        ask.show();
        ask.questionEdit()->setText("Which plan has the highest average monthly spend?");
        ask.ask();
        ASSERT_TRUE(waitFor([&] { return !ask.busy(); }, 30000));
        ASSERT_EQ(ask.entries().size(), 1u);
        ASSERT_TRUE(ask.entries().front().answered) << ask.entries().front().problem.toStdString();
        shoot("assistant", "ask", &ask);
        // v1.2 U7: a Discover task in Ask: the card that opens the tool with the choices filled in
        ask.questionEdit()->setText("Cluster these customers into 4 groups by age, income and monthly_spend_eur");
        ask.ask();
        ASSERT_TRUE(ask.suggestionCard()->isVisibleTo(&ask));
        shoot("assistant", "ask-discover", &ask);
        ask.suggestionCard()->hide();
        // v1.1 A5: a chart from a sentence, "Assistant made: …" in the history
        ask.questionEdit()->setText("Share of customers per plan as a donut");
        ask.makeChart();
        ASSERT_TRUE(waitFor([&] { return !ask.busy(); }, 30000));
        ASSERT_EQ(ask.entries().size(), 2u);
        ASSERT_TRUE(ask.entries().back().answered) << ask.entries().back().problem.toStdString();
        shoot("assistant", "make-chart", &ask);
    }
    // v1.1 A4: Explain this chart, on a gallery column chart of the sample
    {
        SelectionModel sel;
        data::charts::GallerySpec spec;
        spec.kind = data::charts::GalleryKind::Column;
        spec.x = "plan";
        spec.measures = {"monthly_spend_eur"};
        spec.agg = "avg";
        GalleryChart chart(services, &sel, *t, spec);
        chart.resize(760, 560);
        chart.show();
        ASSERT_TRUE(waitFor([&] { return !chart.isBusy() && chart.renders() > 0; }, 20000));
        chart.explain();
        ASSERT_TRUE(waitFor([&] { return !chart.isExplaining(); }, 15000));
        shoot("assistant", "explain-chart", &chart);
    }
    services.pipelineRunner = nullptr;
    services.assistant = nullptr;
    // v1.1 A3: without the model, the install card
    {
        services.assistantInstallRoot = std::filesystem::temp_directory_path() / "eda-screens-assistant";  // never written: no click
        AssistantPanel card(services);
        card.resize(440, 560);
        card.setDataset(*t);
        card.show();
        shoot("assistant", "install", &card);
        services.assistantInstallRoot.clear();
    }
}

// v1.3 K7: Settings > AI (Model with a free preset, Costs and log), the first-run choice, the panel when the
// Assistant is off and in Cloud mode (mode and sharing chips), and the payload preview. A dummy key only, never saved.
// A cloud provider that answers at once, so the panel's cost meter has a call to show (no network).
class ShotProvider : public assistant::AiProvider {
public:
    Result<assistant::ChatReply> chat(const assistant::ChatRequest&, const CancellationToken*) override {
        assistant::ChatReply r;
        r.text = "ok";
        r.promptTokens = 1200;
        r.predictedTokens = 80;
        return r;
    }
    assistant::ProviderKind kind() const override { return assistant::ProviderKind::Anthropic; }
    std::string label() const override { return "Anthropic (paid)"; }
    std::string model() const override { return "claude-sonnet-5-5"; }
};

TEST_F(ScreensFixture, AiSettings) {
    const QString ini = QString::fromStdWString((tmp.path() / "ai" / "layout.ini").wstring());
    auto router = std::make_shared<assistant::AiRouter>(
        nullptr, [](const assistant::ProviderSpec&) { return std::make_shared<ShotProvider>(); });
    services.ai = router;
    {
        AiSettingsDialog dlg(services, ini, QStringLiteral("not installed yet (Help > Install Assistant…)."));
        dlg.modeButton(assistant::AiMode::Cloud)->setChecked(true);
        dlg.presetBox()->setCurrentIndex(dlg.presetBox()->findData(QStringLiteral("groq-free")));
        dlg.keyEdit()->setText(QStringLiteral("dummy-screenshot-key"));
        dlg.show();
        shoot("ai-settings", "model-cloud-free", &dlg);
        dlg.presetBox()->setCurrentIndex(dlg.presetBox()->findData(QStringLiteral("anthropic")));  // v1.5 L3: the tier box
        shoot("ai-settings", "model-cloud-tiers", &dlg);
        dlg.tabs()->setCurrentIndex(2);
        shoot("ai-settings", "costs-and-log", &dlg);
    }
    {
        AiFirstRunDialog first(false);
        first.show();
        shoot("ai-settings", "first-run", &first);
    }
    {
        AssistantPanel off(services);
        off.resize(440, 560);
        off.show();
        shoot("ai-settings", "panel-off", &off);
    }
    assistant::AiSettings s;
    s.mode = assistant::AiMode::Cloud;
    s.cloud = assistant::findPreset("anthropic")->spec;
    router->setSettings(s);
    services.assistant = router;
    {
        AssistantPanel cloud(services);
        cloud.resize(440, 560);
        cloud.show();
        shoot("ai-settings", "panel-cloud", &cloud);
        assistant::ProjectAi p = router->project();
        p.previewConfirmed = true;
        router->setProject(p);
        assistant::ChatRequest rq;
        rq.feature = "ask";
        rq.dataLevel = assistant::kLevelAggregates;
        rq.user = "How many rows per region?";
        EXPECT_TRUE(router->chat(rq, nullptr).isOk());
        cloud.refreshAi();
        shoot("ai-settings", "panel-cloud-meter", &cloud);
    }
    {  // v1.3 K4b: an answer of the Assistant with tools, its trace open, a proposed chart and step
        AssistantPanel tools(services);
        tools.resize(440, 640);
        tools.show();
        const QJsonObject entry{{"question", "Which plan has the highest average monthly spend?"}, {"dataset", "Customers"},
                                {"time", "2026-12-17T10:00:00"}, {"sql", ""}, {"table", ""}, {"problem", ""}, {"answered", true},
                                {"repaired", false}, {"truncated", false}, {"columns", QJsonArray{}}, {"header", QJsonArray{}},
                                {"rows", QJsonArray{}}, {"numeric", QJsonArray{}},
                                {"answer", "Premium has the highest average monthly spend, 61.20 EUR [run_sql 1], about twice Basic's 30.85 EUR "
                                           "[run_sql 1]. 4 % of monthly_spend_eur is missing [column_profile 2]."},
                                {"trace", QJsonArray{"run_sql {\"sql\":\"SELECT plan, avg(monthly_spend_eur) AS avg FROM customers GROUP BY 1 ORDER BY 2 DESC\"} → "
                                                     "plan\tavg\npremium\t61.2\nstandard\t44.1\nbasic\t30.85",
                                                     "column_profile {\"column\":\"monthly_spend_eur\"} → rows 2400, missing 96"}},
                                {"step", "fill the missing monthly_spend_eur with the median of each plan"},
                                {"chart", QJsonObject{{"kind", "column"}, {"x", "plan"}, {"measures", QJsonArray{"monthly_spend_eur"}}, {"agg", "avg"},
                                                      {"split", ""}, {"bucket", "auto"}}},
                                {"made", "Column chart: average of monthly_spend_eur by plan"}};
        EXPECT_EQ(tools.setHistory(QJsonArray{entry}), 0);
        if (auto* show = tools.findChild<QPushButton*>("assistantShowTrace")) show->click();
        shoot("ai-settings", "tools-answer", &tools);
    }
    {
        QWidget host;
        host.resize(800, 600);
        host.show();
        installAiHooks(*router, &host);
        assistant::PayloadPreview pv;
        pv.provider = "Anthropic";
        pv.url = "https://api.anthropic.com/v1/messages";
        pv.model = "claude-sonnet-5-5";
        pv.level = assistant::kLevelAggregates;
        pv.body = R"({"system":"…","messages":[{"role":"user","content":"Columns:\n- plan VARCHAR\n- monthly_spend_eur DOUBLE\nRows: 2400\n\nWhich plan has the highest average monthly spend?"}]})";
        QTimer::singleShot(200, [&] {
            if (QWidget* m = QApplication::activeModalWidget()) {
                shoot("ai-settings", "payload-preview", m);
                m->close();
            }
        });
        EXPECT_FALSE(router->confirmFirstSend(pv)) << "closed without Send: nothing is sent";
    }
    services.assistant = nullptr;
    services.ai = nullptr;
}

// AI week part 5: Help, without the AI pack (keywords) and with it and the Assistant (an answer citing its sources).
TEST_F(ScreensFixture, Help) {
    {
        HelpDialog dlg(services);
        dlg.show();
        dlg.ask("how do I merge two files?");
        shoot("help", "keywords", &dlg);
    }
    services.helpSearchRunner = [](const workers::HelpSearchJob&, const CancellationToken*) -> Result<std::vector<workers::HelpSearchHit>> {
        return std::vector<workers::HelpSearchHit>{{"combine#merge-two-files-by-a-key-join", 0.55}, {"combine#stack-files-under-each-other", 0.55},
                                                   {"import#several-files-as-one-dataset", 0.5}};
    };
    services.assistant = std::make_shared<GalleryAssistant>();
    HelpDialog dlg(services);
    dlg.show();
    dlg.ask("how do I merge two files?");
    ASSERT_TRUE(waitFor([&] { return !dlg.isBusy() && !dlg.answerText().isEmpty(); }, 15000));
    shoot("help", "answer", &dlg);
    services.helpSearchRunner = nullptr;
    services.assistant = nullptr;
}

TEST_F(ScreensFixture, SystemCheck) {
    services.assistantLockedReason = "the Assistant is not installed. Use Help > Install Assistant… to download it.";
    auto* dlg = new SelfCheckDialog(services);
    dlg->setAttribute(Qt::WA_DeleteOnClose, false);
    dlg->show();
    ASSERT_TRUE(waitFor([&] { return !dlg->reportText().isEmpty(); }));
    shoot("system-check", "report", dlg);
    delete dlg;
}

TEST_F(ScreensFixture, ModelAdvisor) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    auto customers = catalog.createDerived(*connection, DatasetInfo{}, "customers", data::samples::sampleSql(data::samples::Sample::Customers));
    ASSERT_TRUE(customers.isOk()) << customers.status().toString();
    // The numbers of a real run would differ a little on every PC; these are made up for the picture.
    services.modelCompareRunner = [](const workers::CompareJob& job, const CancellationToken*) -> Result<analytics::ModelComparison> {
        analytics::ModelComparison c;
        c.task = job.plan.task;
        c.validation = analytics::validationFor(job.plan);
        c.metric = "balanced_accuracy";
        c.higherIsBetter = true;
        c.rows = 2006;
        for (int i = 1; i <= 3; ++i)
            c.folds.push_back({i, std::uint64_t(500 * i), 500, 0, 1, 0, 1640995200000000 + i * 15552000000000, 1641081600000000 + i * 15552000000000,
                               1656547200000000 + i * 15552000000000, 0, 0, 0, 0});
        c.models = {{"baseline", {0.5, 0.5, 0.5}, {0.5, 0.5, 0.5}},
                    {"linear", {0.74, 0.76, 0.75}, {0.78, 0.77, 0.77}},
                    {"random_forest", {0.71, 0.70, 0.73}, {0.93, 0.92, 0.92}},
                    {"gradient_boosting", {0.66, 0.69, 0.70}, {1.0, 1.0, 1.0}}};
        for (const auto& i : job.inputs) c.alone.emplace_back(i.column, i.column == "visits" ? 0.72 : 0.5);
        return c;
    };
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    ModelAdvisorDialog dlg(services, *customers);
    dlg.show();
    for (int step = 0; step < 5; ++step) {
        auto* confirm = dlg.findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step + 1));
        ASSERT_NE(confirm, nullptr);
        ASSERT_TRUE(waitFor([&] { return confirm->isEnabled(); })) << step;
        confirm->setChecked(true);
        if (step == 2) shoot("model-advisor", "time", &dlg);
        ASSERT_TRUE(dlg.nextButton()->isEnabled()) << step;
        dlg.nextButton()->click();
    }
    ASSERT_TRUE(waitFor([&] { return dlg.nextButton()->isEnabled(); })) << dlg.problem().toStdString();
    shoot("model-advisor", "audit", &dlg);
    dlg.nextButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg.hasResult(); })) << dlg.problem().toStdString();
    shoot("model-advisor", "result", &dlg);
}

TEST_F(ScreensFixture, LabelRules) {
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    DatasetInfo none;
    auto tickets = catalog.createDerived(*connection, none, "tickets",
                                         "SELECT i AS ticket, ['The parcel is late', 'Wrong invoice for my parcel', 'Invoice missing', 'I cannot sign in', "
                                         "'Thank you'][1 + i % 5] AS message, i % 4 AS priority, CASE WHEN i % 50 = 1 THEN 'billing' END AS reviewed_label "
                                         "FROM range(4000) t(i)");
    ASSERT_TRUE(tickets.isOk());
    const std::vector<data::transform::LabelRule> rules = {{"parcel", "pattern", "message", {}, "parcel|delivery", {}, "delivery"},
                                                           {"invoice", "pattern", "message", {}, "invoice", {}, "billing"},
                                                           {"urgent sign-in", "sql", {}, {}, {}, "message LIKE '%sign in%' AND priority < 2", "account"}};
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    LabelRulesDialog dlg(services, *tickets, rules);
    dlg.show();
    ASSERT_TRUE(waitFor([&] { return dlg.okButton()->isEnabled(); })) << dlg.problem().toStdString();
    shoot("label-rules", "rules", &dlg);

    auto sql = data::transform::labelRulesSelectSql(rules, *tickets);
    ASSERT_TRUE(sql.isOk());
    auto labelled = catalog.createDerived(*connection, *tickets, "tickets · rule labels", *sql);
    ASSERT_TRUE(labelled.isOk()) << labelled.status().toString();
    ReviewDialog review(services, *labelled);
    review.show();
    ASSERT_TRUE(waitFor([&] { return review.ready(); }));
    shoot("label-rules", "review", &review);
}

TEST_F(ScreensFixture, Suggestions) {
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.suggestions()->hasResults() && !w.suggestions()->isBusy(); }, 60000));
    w.findChild<QAction*>("action.suggestions.show")->trigger();  // the Quality page
    QCoreApplication::processEvents();
    shoot("suggestions", "quality-page", &w);
}

TEST_F(ScreensFixture, Statistics) {
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    StatisticsPage* page = w.statisticsPage();
    ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, 60000));
    w.showStage(WorkflowRail::Stage::Statistics);
    page->tabs()->setCurrentIndex(1);
    auto* column = page->findChild<QComboBox*>("stats.column");
    auto* other = page->findChild<QComboBox*>("stats.other");
    auto* test = page->findChild<QComboBox*>("stats.test");
    QSignalSpy ready(page, &StatisticsPage::resultReady);
    column->setCurrentIndex(column->findData("flow_l_min"));
    other->setCurrentIndex(other->findData("machine"));
    ASSERT_TRUE(waitFor([&] { return test->count() > 0; }, 30000));
    page->findChild<QPushButton*>("stats.run")->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 60000));
    shoot("statistics", "anova-card", &w);
    column->setCurrentIndex(column->findData("pressure_bar"));
    other->setCurrentIndex(0);
    ASSERT_TRUE(waitFor([&] { return test->currentData().toString() == "normality"; }));
    page->findChild<QPushButton*>("stats.run")->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 2; }, 60000));
    shoot("statistics", "normality-qq", &w);
    page->tabs()->setCurrentIndex(0);
    auto* group = page->findChild<QComboBox*>("stats.describe.group");
    group->setCurrentIndex(group->findData("machine"));
    page->findChild<QPushButton*>("stats.describe.run")->click();
    ASSERT_TRUE(waitFor([&] { return page->findChild<QTableWidget*>("stats.describe.table")->rowCount() > 0; }, 60000));
    shoot("statistics", "describe-per-machine", &w);
    page->tabs()->setCurrentIndex(2);
    shoot("statistics", "results", &w);
}

// The exported file itself, in the rich-text engine that also writes the PDF (always black on white).
TEST_F(ScreensFixture, Report) {
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    ASSERT_TRUE(w.newProject(tmp / "Sample site.edaproj", "Sample site"));
    w.openSample();
    StatisticsPage* page = w.statisticsPage();
    ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr && w.suggestions()->hasResults() && !w.suggestions()->isBusy(); }, 60000));
    page->tabs()->setCurrentIndex(1);
    auto* column = page->findChild<QComboBox*>("stats.column");
    auto* other = page->findChild<QComboBox*>("stats.other");
    column->setCurrentIndex(column->findData("flow_l_min"));
    other->setCurrentIndex(other->findData("machine"));
    ASSERT_TRUE(waitFor([&] { return page->findChild<QComboBox*>("stats.test")->count() > 0; }, 30000));
    QSignalSpy ready(page, &StatisticsPage::resultReady);
    page->findChild<QPushButton*>("stats.run")->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 60000));
    w.showStage(WorkflowRail::Stage::Explore);
    auto* hist = qobject_cast<HistogramView*>(w.explorePage()->addChart(ChartKind::Histogram, "pressure_bar"));
    ASSERT_NE(hist, nullptr);
    ASSERT_TRUE(waitFor([&] { return !hist->isBusy() && !hist->data().counts.empty(); }));
    const std::filesystem::path html = w.exportReport().toStdU16String();
    auto pdf = html;
    pdf.replace_extension(".pdf");
    ASSERT_TRUE(waitFor([&] { return std::filesystem::exists(pdf) && std::filesystem::file_size(pdf) > 1000; }, 60000));

    QTextBrowser view;
    view.setStyleSheet("background: white; color: black;");
    view.resize(1000, 1300);
    view.setHtml(QString::fromStdString(test::readBinary(html)));
    view.show();
    QCoreApplication::processEvents();
    waitFor([&] { return view.horizontalScrollBar()->maximum() == 0; }, 2000);  // the layout settles once the vertical scroll bar is there
    EXPECT_EQ(view.horizontalScrollBar()->maximum(), 0) << "the chart is wider than the page";
    QTextDocument a4;  // the PDF page is narrower than the chart
    a4.setHtml(view.toHtml());
    a4.setPageSize(QSizeF(700, 1000));
    EXPECT_LE(a4.size().width(), 700) << "the chart is cut off in the PDF";
    shoot("report", "1-top", &view);
    shoot("report", "2-end", &view, [&] { view.verticalScrollBar()->setValue(view.verticalScrollBar()->maximum()); });
}

TEST_F(ScreensFixture, TextGroups) {
    // a test run with the worker's file contract: group = first word (gear 0, pitch 1, other -1)
    services.textGroupRunner = [this](const workers::TextGroupJob& job, const CancellationToken*) -> Result<workers::TextGroupSummary> {
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        const std::string in = "read_parquet(" + quoteLiteral(job.dataPath.generic_string()) + ")";
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CAST(id % 40 AS FLOAT) + random() * 3 AS x, CASE split_part(text, ' ', 1) "
                                                "WHEN 'gear' THEN 0 WHEN 'pitch' THEN 8 ELSE 4 END + random() * 3 AS y, CASE split_part(text, ' ', 1) "
                                                "WHEN 'gear' THEN 0 WHEN 'pitch' THEN 1 ELSE -1 END::INTEGER AS cluster, 0::FLOAT AS outlier FROM " +
                                                    in + ") TO " + quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        const std::string json = R"({"status":"ok","rows":400,"distinct_texts":400,"noise_rows":80,"cache_hits":0,"clusters":[)"
                                 R"({"cluster":0,"rows":200,"keywords":["gear","oil","leak"]},{"cluster":1,"rows":120,"keywords":["pitch","motor","fault"]}]})";
        test::writeText(workers::textGroupResultPath(job.jobDir), json);
        return workers::parseTextGroupResult(json);
    };
    std::string text = "n,note\n";
    for (int i = 0; i < 400; ++i)
        text += std::to_string(i) + "," + (i < 200 ? "gear oil leak " : i < 320 ? "pitch motor fault " : "yaw stop ") + std::to_string(i) + "\n";
    const auto csv = tmp / "log.csv";
    test::writeText(csv, text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    w.groupTexts("note");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && w.findChild<TextGroupsView*>("textGroupsView"); }, 30000));
    w.findChild<TextGroupsView*>("textGroupsView")->requestLabel(0, "gearbox oil");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
    w.findChild<TextGroupsView*>("textGroupsView")->requestLabel(1, "pitch system");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4; }, 30000));
    QTabWidget* tabs = w.explorePage()->tabs();
    tabs->setCurrentIndex(0);
    QCoreApplication::processEvents();
    auto* dens = qobject_cast<DensityView*>(w.explorePage()->chart(0));
    ASSERT_NE(dens, nullptr);
    ASSERT_TRUE(waitFor([&] { return !dens->isBusy() && !dens->data().bins.empty(); }));
    shoot("text-groups", "map", &w);
    auto* groups = w.findChild<TextGroupsView*>("textGroupsView");
    ASSERT_NE(groups, nullptr);
    tabs->setCurrentWidget(groups);
    groups->table()->selectRow(1);
    shoot("text-groups", "labelled-list", &w);
}

// v1.2 U4c: the group list after Suggest names (the Assistant's names, editable, citing their terms).
TEST_F(ScreensFixture, TextGroupNames) {
    services.assistant = std::make_shared<GalleryAssistant>();  // Suggest names is open
    MainWindow w(services);  // its selection model
    const auto s = workers::parseTextGroupResult(
        R"({"status":"ok","rows":420,"distinct_texts":151,"noise_rows":12,"cache_hits":0,"clusters":[)"
        R"({"cluster":0,"rows":86,"keywords":["parcel","delivery","courier","arrived"]},)"
        R"({"cluster":1,"rows":84,"keywords":["password","account","locked","reset"]},)"
        R"({"cluster":2,"rows":81,"keywords":["invoice","charged","payment","amount"]}]})");
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    TextGroupsView view(1, "message", *s, w.selection());
    view.resize(1000, 380);
    view.show();
    view.setSuggestedName(0, "Late deliveries", {"delivery", "parcel"});
    view.setSuggestedName(1, "Account access problems", {"account", "password"});
    view.setSuggestedName(2, "Invoice and payment errors", {"invoice", "payment"});
    view.namingFinished("Named 3 of 3 groups. Check each name against its texts; double-click to change it.");
    view.table()->selectRow(1);
    shoot("text-groups", "named-list", &view);
}

TEST_F(ScreensFixture, DesignTokens) {
    // A small specimen built from the tokens (style sheet object names), not a product page.
    QWidget page;
    page.resize(900, 420);
    page.setObjectName("specimen");
    auto* title = new QLabel("Site 2020 · overview", &page);
    title->setObjectName("pageTitle");
    title->setGeometry(24, 16, 600, 32);
    const char* labels[] = {"Rows", "Columns", "Completeness"};
    const char* values[] = {"52,704", "299", "97.4 %"};
    for (int i = 0; i < 3; ++i) {
        auto* card = new QFrame(&page);
        card->setObjectName("card");
        card->setGeometry(24 + i * 284, 64, 268, 120);
        auto* l = new QLabel(labels[i], card);
        l->setObjectName("sectionHeader");
        l->setGeometry(16, 12, 200, 20);
        auto* v = new QLabel(values[i], card);
        v->setObjectName("bigNumber");
        v->setGeometry(16, 40, 240, 48);
    }
    auto* ok = new QPushButton("Import data", &page);
    ok->setProperty("primary", true);
    ok->setGeometry(24, 204, 130, 34);
    auto* cancel = new QPushButton("Cancel", &page);
    cancel->setGeometry(166, 204, 110, 34);
    auto* ghost = new QPushButton("See data checks", &page);
    ghost->setProperty("ghost", true);
    ghost->setGeometry(288, 204, 150, 34);
    int y = 256;
    for (const char* sev : {"success", "warning", "danger"}) {
        auto* l = new QLabel(QStringLiteral("%1: status text colour").arg(QLatin1String(sev)), &page);
        l->setProperty("severity", sev);
        l->setGeometry(24, y, 400, 22);
        y += 26;
    }
    auto* sk = new motion::Skeleton(3, &page);
    sk->setGeometry(460, 204, 400, 72);
    page.show();
    shoot("design-tokens", "specimen", &page);
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    // The offscreen platform has no emoji fallback (on a real desktop Windows supplies Segoe UI
    // Emoji): register it for the pictures so the rail's lock badge renders as in the app.
    const int emoji = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/seguiemj.ttf"));
    if (emoji >= 0) {
        const QStringList fams = QFontDatabase::applicationFontFamilies(emoji);
        if (!fams.isEmpty()) {
            for (const char* f : {"Inter", "Space Grotesk", "JetBrains Mono"}) QFont::insertSubstitution(QString::fromLatin1(f), fams.first());
        }
    }
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
