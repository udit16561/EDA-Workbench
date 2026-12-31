// UI integration tests (Qt Widgets, offscreen): virtualized query-backed model,
// GUI-thread delivery of job events, stale-request handling, responsiveness.
#include <gtest/gtest.h>

#include <QAbstractItemModelTester>
#include <QDir>
#include <QAbstractButton>
#include <QComboBox>
#include <QDateTime>
#include <QJsonDocument>
#include <QDockWidget>
#include <QTimeZone>
#include <QMetaMethod>
#include <QFile>
#include <regex>
#include <QClipboard>
#include <QTimer>
#include <optional>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QStandardItemModel>
#include <qwt_plot.h>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <QMenu>
#include <QMenuBar>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>
#include <QTabWidget>
#include <QApplication>
#include <QSet>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSettings>
#include <QWheelEvent>
#include <QSlider>
#include <QSignalSpy>
#include <QStatusBar>
#include <QDoubleSpinBox>
#include <QTabBar>
#include <QRadioButton>
#include <QElapsedTimer>
#include <QTableView>
#include <QThread>

#include <cstdio>
#include <fstream>
#include <functional>
#include <thread>

#include <atomic>

#include "data/catalog/DatasetCatalog.h"
#include "data/samples/Samples.h"
#include "support/DiskFull.h"
#include "support/TestUtil.h"
#include "support/XlsxFixture.h"
#include "ui/CommandPalette.h"
#include "ui/charts/ChartFormat.h"
#include "ui/EmptyState.h"
#include "ui/StatisticsPage.h"
#include "ui/DataPage.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/theme/Motion.h"
#include "ui/theme/PlotStyle.h"
#include "ui/theme/Tokens.h"
#include <QFontDatabase>
#include <QGraphicsEffect>
#include <QRegularExpression>
#include "ui/DiagnosticsDialog.h"
#include "ui/ImportWizard.h"
#include "ui/CleanDialog.h"
#include "ui/PcaDialog.h"
#include "ui/AnomaliesView.h"
#include "ui/AnomalyDialog.h"
#include "ui/MapDialog.h"
#include "ui/MapView.h"
#include "ui/TextView.h"
#include "ui/TextHealthView.h"
#include "ui/FieldsDialog.h"
#include "ui/AiSettingsDialog.h"
#include "assistant/AiRouter.h"
#include "support/MockHttpServer.h"
#include "ui/LogsView.h"
#include "ui/charts/DensityView.h"
#include "ui/ClusterDialog.h"
#include "ui/DiscoverPage.h"
#include "ui/SplitDialog.h"
#include "ui/ValidationDialog.h"
#include "ui/ModelAdvisorDialog.h"
#include "ui/JoinDialog.h"
#include "ui/CompareDialog.h"
#include "ui/LabelRulesDialog.h"
#include "ui/ReviewDialog.h"
#include "ui/WindowDialog.h"
#include "ui/TextGroupsView.h"
#include "ui/charts/SelectionModel.h"
#include <QTableWidget>
#include <QTest>
#include <QScrollArea>
#include <QTreeWidget>
#include <QTextBrowser>
#include <QListWidget>
#include "ui/OverviewPage.h"
#include "ui/HeaderCards.h"
#include "ui/AnswerPage.h"
#include "ui/ExplorePage.h"
#include "project/Report.h"
#include "ui/SuggestionsPanel.h"
#include "ui/charts/CorrelationView.h"
#include "ui/charts/DensityView.h"
#include "ui/charts/HistogramView.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/EventDialog.h"
#include "ui/charts/TimeSeriesExplorer.h"
#include <QCheckBox>
#include <QComboBox>
#include <QListWidget>
#include <QSpinBox>
#include <QTableWidget>
#include "ui/JobsPage.h"
#include "ui/JobController.h"
#include "ui/MainWindow.h"
#include "ui/WhatsNewDialog.h"
#include "ui/ThemeEditorDialog.h"
#include "core/CrashHandler.h"
#include "core/Logger.h"
#include "ui/AppearanceDialog.h"
#include "ui/AssistantPanel.h"
#include "ui/Tour.h"
#include "ui/ChartGallery.h"
#include "ui/charts/GalleryChart.h"
#include "ui/charts/ChartStyles.h"
#include "ui/charts/DecompositionView.h"
#include "ui/charts/SlicerView.h"
#include "ui/Region.h"
#include "ui/SelfCheck.h"
#include "ui/ChartPanel.h"
#include "ui/FormatPane.h"
#include "project/PipelineResults.h"
#include "ui/PipelineDialog.h"
#include "project/AuditFile.h"
#include "ui/AuditPanel.h"
#include "ui/HelpDialog.h"
#include "ui/EnergyPackSettings.h"
#include "ui/ProjectSettingsDialog.h"
#include "ui/charts/CategoryViews.h"
#include "ui/SourceImportDialog.h"
#include "ui/Panels.h"
#include "ui/MetricsMonitor.h"
#include "ui/QueryTableModel.h"
#include "project/ProjectSession.h"
#include "project/Replay.h"
#include "ui/StartPage.h"
#include "ui/WorkflowRail.h"
#include "ui/DashboardModel.h"
#include "ui/DashboardView.h"
#include "ui/LongJobDialog.h"
#include "ui/JobListModel.h"

using namespace eda;
using namespace eda::data;
using namespace eda::ui;

namespace {

int g_modelWarnings = 0;
QtMessageHandler g_previous = nullptr;
void countingHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (type != QtDebugMsg && msg.contains("QAbstractItemModelTester")) ++g_modelWarnings;
    if (g_previous) g_previous(type, ctx, msg);
}

struct UiFixture : ::testing::Test {
    void SetUp() override {
        DatabaseConfig cfg;
        cfg.threads = lowSpecProfile().duckdbThreads;  // low-spec profile (core/HostSizing.h)
        cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
        db = *Database::open(cfg);
        conn = std::make_unique<Connection>(*Connection::connect(db));
        ASSERT_TRUE(executeStatement(*conn, "CREATE TABLE t AS SELECT range AS k, 'v' || range AS s, "
                                            "CASE WHEN range % 5 = 0 THEN NULL ELSE range * 0.5 END AS x FROM range(20000)").isOk());
        ASSERT_TRUE(executeStatement(*conn, "CREATE TABLE u AS SELECT range + 1000000 AS k FROM range(50)").isOk());
        jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        controller = std::make_unique<JobController>(jobs);
        services = Services{db, &catalog, controller.get(), {}, {}};
    }
    void TearDown() override {
        jobs->shutdown();
        controller.reset();
    }
    DatasetInfo info(const std::string& rel, std::uint64_t rows, std::vector<ColumnInfo> cols) {
        DatasetInfo d;
        d.relation = rel;
        d.name = rel;
        d.mode = StorageMode::Imported;
        d.rowCount = rows;
        d.columns = std::move(cols);
        return d;
    }
    // Waits for page loads until `pred` holds or the timeout expires.
    bool waitFor(const std::function<bool()>& pred, int timeoutMs = 10000) {
        QElapsedTimer t;
        t.start();
        while (!pred() && t.elapsed() < timeoutMs) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return pred();
    }

    std::shared_ptr<Database> db;
    std::unique_ptr<Connection> conn;
    DatasetCatalog catalog;
    std::shared_ptr<JobManager> jobs;
    std::unique_ptr<JobController> controller;
    Services services;
};

}  // namespace

TEST_F(UiFixture, ModelPassesQtModelTesterAndServesPagesAsynchronously) {
    QueryTableModel model(services);
    g_modelWarnings = 0;
    g_previous = qInstallMessageHandler(countingHandler);
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Warning);
    model.setDataset(info("t", 20000, {{"k", "BIGINT"}, {"s", "VARCHAR"}, {"x", "DOUBLE"}}));
    EXPECT_EQ(model.rowCount(), 20000);
    EXPECT_EQ(model.columnCount(), 3);

    // First access: placeholder, no blocking query on the GUI thread.
    EXPECT_EQ(model.data(model.index(0, 0), Qt::DisplayRole).toString(), QStringLiteral("…"));
    ASSERT_TRUE(waitFor([&] { return model.data(model.index(0, 0), Qt::DisplayRole).toString() == "0"; }));
    EXPECT_EQ(model.data(model.index(1, 1), Qt::DisplayRole).toString(), "v1");
    EXPECT_EQ(model.data(model.index(0, 2), Qt::DisplayRole).toString(), "NULL");  // 0 % 5 == 0
    EXPECT_EQ(model.data(model.index(3, 2), Qt::DisplayRole).toString(), "1.5");

    // Random access deep into the dataset.
    model.data(model.index(19999, 0), Qt::DisplayRole);
    ASSERT_TRUE(waitFor([&] { return model.data(model.index(19999, 0), Qt::DisplayRole).toString() == "19999"; }));
    qInstallMessageHandler(g_previous);
    EXPECT_EQ(g_modelWarnings, 0);
}

// v1.5 Z6: at 100M rows the grid's header length passed 2^31 pixels and its paint never ended (the 100M e2e froze
// right after the import). The model gives the view a window of kMaxViewRows rows; Go to row moves it.
TEST_F(UiFixture, HundredMillionRowsPaintAndEveryRowIsReachable) {
    ASSERT_TRUE(executeStatement(*conn, "CREATE VIEW big AS SELECT range AS k FROM range(100000000)").isOk());
    DatasetInfo d = info("big", 100'000'000, {{"k", "BIGINT"}});
    d.mode = StorageMode::Linked;  // a view: pages by OFFSET
    QueryTableModel model(services);
    model.setDataset(d);
    EXPECT_TRUE(model.isTruncated());
    EXPECT_EQ(model.rowCount(), static_cast<int>(QueryTableModel::kMaxViewRows));
    QTableView view;
    view.setModel(&model);
    view.resize(800, 600);
    view.show();
    QElapsedTimer paint;
    paint.start();
    (void)view.grab();  // paints the header and the rows once
    EXPECT_LT(paint.elapsed(), 5000) << "the view painted in " << paint.elapsed() << " ms";
    // the last row: the window moves, the header keeps the dataset's row number
    const int row = model.showRow(99'999'999);
    EXPECT_EQ(model.windowStart() + static_cast<std::uint64_t>(row), 99'999'999u);
    EXPECT_EQ(model.headerData(row, Qt::Vertical, Qt::DisplayRole).toString(), "100000000");
    ASSERT_TRUE(waitFor([&] { return model.data(model.index(row, 0), Qt::DisplayRole).toString() == "99999999"; }, 30000));
    paint.restart();
    view.scrollTo(model.index(row, 0));
    (void)view.grab();
    EXPECT_LT(paint.elapsed(), 5000);
    // back to the first row
    const int first = model.showRow(0);
    EXPECT_EQ(model.windowStart(), 0u);
    EXPECT_EQ(first, 0);
}

TEST_F(UiFixture, RapidScrollingDoesNotQueueStaleQueriesAndCacheIsBounded) {
    QueryTableModel model(services);
    model.setDataset(info("t", 20000, {{"k", "BIGINT"}, {"s", "VARCHAR"}, {"x", "DOUBLE"}}));
    // Touch all 79 pages in one burst, like a fast scrollbar drag.
    const int pages = 20000 / int(QueryTableModel::kPageRows) + 1;
    for (int p = 0; p < pages; ++p) model.data(model.index(p * int(QueryTableModel::kPageRows), 0), Qt::DisplayRole);
    waitFor([&] { return model.isIdle(); });
    // Only the in-flight page plus the bounded LIFO backlog may be fetched.
    EXPECT_LE(model.pagesFetched(), 1 + QueryTableModel::kMaxPendingPages);
    // The last page requested (newest viewport) is served.
    const int lastRow = (pages - 1) * int(QueryTableModel::kPageRows);
    EXPECT_NE(model.data(model.index(lastRow, 0), Qt::DisplayRole).toString(), QStringLiteral("…"));

    for (int p = 0; p < pages; ++p) {
        model.data(model.index(p * int(QueryTableModel::kPageRows), 0), Qt::DisplayRole);
        waitFor([&] { return model.isIdle(); }, 5000);
    }
    EXPECT_LE(model.cachedPageCount(), QueryTableModel::kMaxCachedPages);
}

TEST_F(UiFixture, ResultsForAPreviousDatasetAreDiscarded) {
    QueryTableModel model(services);
    model.setDataset(info("t", 20000, {{"k", "BIGINT"}, {"s", "VARCHAR"}, {"x", "DOUBLE"}}));
    model.data(model.index(5000, 0), Qt::DisplayRole);  // fetch in flight for "t"
    model.setDataset(info("u", 50, {{"k", "BIGINT"}}));
    ASSERT_TRUE(waitFor([&] { return model.data(model.index(0, 0), Qt::DisplayRole).toString() == "1000000"; }));
    waitFor([&] { return model.staleResultsDropped() >= 1; });
    EXPECT_GE(model.staleResultsDropped(), 1u);
    EXPECT_EQ(model.rowCount(), 50);
}

TEST_F(UiFixture, JobEventsArriveOnTheGuiThread) {
    std::atomic<int> offThread{0};
    int updates = 0;
    QObject::connect(controller.get(), &JobController::jobUpdated, [&](const JobSnapshot&) {
        ++updates;
        if (QThread::currentThread() != qApp->thread()) ++offThread;
    });
    bool finishedOnGui = false;
    controller->submit("bg", JobLane::Background, [](JobContext& ctx) {
        for (int i = 0; i < 5; ++i) {
            ctx.reportProgress({i / 5.0, 0, 0, ""});
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        return Status::ok();
    }, [&](const JobSnapshot& s) { finishedOnGui = QThread::currentThread() == qApp->thread() && s.state == JobState::Completed; });
    ASSERT_TRUE(waitFor([&] { return finishedOnGui; }));
    EXPECT_GT(updates, 2);
    EXPECT_EQ(offThread.load(), 0);
}

// The GUI thread stays responsive while DuckDB saturates the worker threads,
// and a cancel request on the GUI thread aborts the query promptly.
TEST_F(UiFixture, GuiStaysResponsiveDuringHeavyQueryAndCancelIsPrompt) {
    UiLagProbe probe(10, 2000);
    probe.start();
    auto dbRef = db;
    const JobId id = controller->submit("heavy", JobLane::Background, [dbRef](JobContext& ctx) -> Status {
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(dbRef));
        ExecuteOptions o;
        o.token = &ctx.token();
        return executeStatement(c, test::kLongRunningQuery, o);
    });
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 2000) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    controller->cancel(id);
    ASSERT_TRUE(waitFor([&] { return jobs->snapshot(id) && isTerminal(jobs->snapshot(id)->state); }, 5000));
    const auto snap = *jobs->snapshot(id);
    probe.stop();
    std::printf("[ ui ] lag samples=%d p50=%.2f ms p95=%.2f ms max=%.2f ms; cancel latency=%.1f ms\n",
                probe.sampleCount(), probe.percentileLagMs(0.5), probe.percentileLagMs(0.95), probe.maxLagMs(),
                snap.cancelLatencyMs);
    EXPECT_EQ(snap.state, JobState::Cancelled);
    EXPECT_GT(probe.sampleCount(), 100);
    EXPECT_LT(probe.percentileLagMs(0.95), 50.0);
    EXPECT_LT(snap.cancelLatencyMs, 1000.0);
}

// ---------------------------------------------------------------- main window on docks (Phase 0.6)
// v0.1.1 layout (owner's UI polish pass, items 4-7): the workflow rail is a fixed 64 px toolbar on the
// left instead of a dock, the page tab row is gone (the rail navigates), dock tabs sit on top, and
// each page has its own docks: Start none, Import the Inspector, Explore the chart properties,
// Quality Suggestions + Problems. The bottom panels start collapsed.
// ---- exported CSV files (docs/TEST_PLAN.md S1): Excel runs a cell that starts with = + - @ TAB or CR

namespace {

std::vector<std::string> csvCells(const std::string& text) {
    std::vector<std::string> out(1);
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c != '"') out.back() += c;
            else if (i + 1 < text.size() && text[i + 1] == '"') out.back() += text[++i];
            else quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',' || c == '\n') {
            out.emplace_back();
        } else if (c != '\r' || i + 1 == text.size() || text[i + 1] != '\n') {
            out.back() += c;
        }
    }
    return out;
}

// Cells that a spreadsheet would run. Real numbers such as -1.5 or -1e-05 are fine.
std::string formulaCells(std::string text) {
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    std::string out;
    for (const auto& cell : csvCells(text)) {
        if (cell.empty() || std::string("=+-@\t\r\n").find(cell[0]) == std::string::npos) continue;
        char* end = nullptr;
        (void)std::strtod(cell.c_str(), &end);
        if (end == cell.c_str() + cell.size() && cell[0] == '-') continue;
        out += "[" + cell.substr(0, 60) + "]";
    }
    return out;
}

}  // namespace

TEST_F(UiFixture, ExportedCsvFilesCannotRunFormulas) {
    EXPECT_EQ(formulaCells("a,-1.5\n\"=1+1\",b\r\n-x,2\n"), "[=1+1][-x]") << "the check itself";
    test::TempDir dir("csv-formulas");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto file = dir / "evil.csv";
    std::string text = "when,=cmd|' /C calc'!A1,@SUM(1;2),+size,-level,\"-a,\"\"b\"\"\"\n";
    const char* groups[] = {"=1+1", "+2", "-x", "@y", "=HYPERLINK(1)"};
    for (int i = 0; i < 200; ++i)
        text += "2021-01-" + std::string(i / 20 < 9 ? "0" : "") + std::to_string(1 + i / 20) + " 0" + std::to_string(i % 10) + ":00:00," +
                std::string(groups[i % 5]) + "," + std::to_string(i % 17) + "." + std::to_string(i % 7) + "," + std::to_string((i * 7) % 31) + ".5," +
                std::to_string(i % 13) + ".25," + std::to_string((i * 3) % 11) + ".75\n";
    test::writeText(file, text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdWString(file.wstring())}, StorageMode::Imported);
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset() && services.profiles->count(ex->dataset()->id); }, 60000));
    w.showStage(WorkflowRail::Stage::Explore);
    int charts = 0;
    for (ChartKind k : allChartKinds()) {
        if (!ex->canAdd(k)) continue;
        ChartView* v = ex->addChart(k);
        ASSERT_NE(v, nullptr) << toString(k);
        ASSERT_TRUE(waitFor([&] { return v->lastRenderMs() > 0; }, 30000)) << toString(k);
        const QString path = QString::fromStdWString((dir / (std::to_string(charts++) + ".csv")).wstring());
        ASSERT_TRUE(v->exportData(path)) << toString(k);
        EXPECT_EQ(formulaCells(test::readBinary(path.toStdWString())), "") << toString(k);
        EXPECT_EQ(formulaCells(v->csvText().toStdString()), "") << toString(k) << " (report)";
    }
    EXPECT_GE(charts, 8);

    PcaDialog pca(services, *ex->dataset());
    pca.show();
    ASSERT_TRUE(waitFor([&] { return pca.okButton()->isEnabled(); }, 30000)) << pca.problem().toStdString();
    EXPECT_EQ(formulaCells(pca.csv().toStdString()), "");

    StatisticsPage page(services);
    page.setSavedResults(QJsonArray{QJsonObject{{"time", "2021-01-01T00:00:00Z"}, {"dataset", "=evil"}, {"test", "-t"}, {"columns", "@a by +b"},
                                                {"data", "\tall rows"}, {"n", 10}, {"statistic_name", "=t"}, {"statistic", -1.5}, {"ci_of", "+d"},
                                                {"effect_name", "@e"}, {"effect", -0.25}, {"effect_size", "-small"}, {"sentence", "=1+1, \"quoted\""}}});
    QSignalSpy exported(&page, &StatisticsPage::exportFinished);
    const auto stats = dir / "statistics.csv";
    page.exportCsv(QString::fromStdWString(stats.wstring()));
    ASSERT_TRUE(exported.wait(20000));
    const std::string saved = test::readBinary(stats);
    EXPECT_EQ(formulaCells(saved), "");
    EXPECT_NE(saved.find(",-1.5,"), std::string::npos) << "numbers stay numbers";
}

// docs/TEST_PLAN.md T4: a second window does not open a project that is open.
TEST_F(UiFixture, AProjectOpensInOneWindowAtATime) {
    test::TempDir dir("two-windows");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Shared.edaproj";
    MainWindow first(services);
    ASSERT_TRUE(first.newProject(proj, "Shared"));
    EXPECT_TRUE(first.openProject(proj)) << "its own project again";
    MainWindow second(services);
    EXPECT_FALSE(second.openProject(proj));
    EXPECT_EQ(second.project(), nullptr);
    bool told = false;
    for (const QTreeWidget* t : second.findChildren<QTreeWidget*>())
        told = told || !t->findItems(QStringLiteral("already open in another EDA Workbench window"), Qt::MatchContains | Qt::MatchRecursive, 2).isEmpty() ||
               !t->findItems(QStringLiteral("already open in another EDA Workbench window"), Qt::MatchContains | Qt::MatchRecursive, 3).isEmpty();
    for (const QTableWidget* t : second.findChildren<QTableWidget*>())
        told = told || !t->findItems(QStringLiteral("already open in another EDA Workbench window"), Qt::MatchContains).isEmpty();
    EXPECT_TRUE(told) << "the message is in Problems";
    ASSERT_TRUE(second.newProject(dir / "Other.edaproj", "Other"));
    EXPECT_FALSE(second.openProject(proj));
    EXPECT_EQ(second.project()->info().name, "Other") << "the open project stays open";
    first.closeProject();
    EXPECT_TRUE(second.openProject(proj));
}

// docs/TEST_PLAN.md T2: a full disk during a report or an export.
TEST_F(UiFixture, AFullDiskLeavesNoCutOffReportOrExport) {
    test::TempDir dir("ui-disk-full");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    w.resize(1200, 800);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "Full.edaproj", "Full"));
    w.openSample();
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset() && services.profiles->count(ex->dataset()->id) && controller->activeCount() == 0; }, 60000));
    auto* hist = qobject_cast<HistogramView*>(ex->addChart(ChartKind::Histogram, "pressure_bar"));
    auto* bars = ex->addChart(ChartKind::Bars);
    ASSERT_TRUE(hist && bars);
    ASSERT_TRUE(waitFor([&] { return !hist->isBusy() && !hist->data().counts.empty() && bars->lastRenderMs() > 0; }, 30000));
    const auto reports = dir / "Full.edaproj" / "reports";
    const auto count = [&](const std::filesystem::path& p) {
        int n = 0;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(p, ec)) n += e.is_regular_file();
        return n;
    };
    const auto waitJobs = [&] { return waitFor([&] { return controller->activeCount() == 0; }, 60000); };
    const std::filesystem::path good = w.exportReport().toStdU16String();
    ASSERT_TRUE(waitJobs());
    auto pdf = good;
    pdf.replace_extension(".pdf");
    ASSERT_EQ(count(reports), 2);
    const auto htmlSize = std::int64_t(std::filesystem::file_size(good)), pdfSize = std::int64_t(std::filesystem::file_size(pdf));

    // no space at all; the end of the HTML does not fit; the PDF does not fit; the end of the PDF does not fit
    for (std::int64_t space : {std::int64_t(0), htmlSize - 10, htmlSize + 100, htmlSize + pdfSize - 1000}) {  // the PDF contains the time: its size varies a little
        QThread::msleep(1100);  // the file name has the time in seconds
        QSignalSpy finished(controller.get(), &JobController::jobUpdated);
        {
            test::DiskFull full(L"\\reports\\", space);
            (void)w.exportReport();
            ASSERT_TRUE(waitJobs());
            QCoreApplication::processEvents();
            EXPECT_GT(test::DiskFull::refused(), 0) << space;
        }
        const auto failed = [&] {
            for (const auto& s : finished)
                if (s[0].value<JobSnapshot>().state == JobState::Failed) return true;
            return false;
        };
        EXPECT_TRUE(waitFor(failed, 5000)) << space << ": reported as saved";
        EXPECT_EQ(count(reports), 2) << space << ": a cut-off report is left";
    }

    // exports over an existing file: an error, and the old file stays
    for (ChartView* v : {static_cast<ChartView*>(hist), bars}) {
        for (const char* ext : {"png", "svg", "csv"}) {
            const auto file = dir / (std::string("export.") + ext);
            const QString path = QString::fromStdWString(file.wstring());
            test::writeText(file, "the old file");
            {
                test::DiskFull full(L"export.", 20);
                EXPECT_FALSE(std::string(ext) == "csv" ? v->exportData(path) : v->exportImage(path)) << ext << " reported as saved";
                EXPECT_GT(test::DiskFull::refused(), 0) << ext;
            }
            EXPECT_EQ(test::readBinary(file), "the old file") << ext;
        }
    }
    StatisticsPage page(services);
    page.setSavedResults(QJsonArray{QJsonObject{{"test", "t"}, {"sentence", QString(5000, QLatin1Char('x'))}}});
    const auto stats = dir / "export.statistics.csv";
    test::writeText(stats, "the old file");
    QSignalSpy exported(&page, &StatisticsPage::exportFinished);
    {
        test::DiskFull full(L"export.", 20);
        page.exportCsv(QString::fromStdWString(stats.wstring()));
        ASSERT_TRUE(exported.wait(20000));
        EXPECT_GT(test::DiskFull::refused(), 0);
    }
    EXPECT_FALSE(exported[0][0].toBool());
    EXPECT_EQ(test::readBinary(stats), "the old file");
}

// A project can name files on another computer; opening them makes Windows sign in there, so the app asks first.
TEST_F(UiFixture, AProjectWithFilesOnAnotherServerAsksFirst) {
    test::TempDir dir("servers");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Net.edaproj";
    {
        auto s = project::ProjectSession::create(proj, "Net", "1");
        ASSERT_TRUE(s.isOk()) << s.status().toString();
        project::SourceRecord r;
        r.id = "src_00000000000000000000000000000000";
        r.path = L"\\\\eda-test.invalid\\share\\a.csv";
        ASSERT_TRUE((*s)->registerSource(r).isOk());
    }
    QStringList asked;
    bool answer = false;
    services.confirmServers = [&](const QStringList& servers) {
        asked << servers;
        return answer;
    };
    MainWindow w(services);
    EXPECT_FALSE(w.openProject(proj));
    EXPECT_EQ(asked, QStringList{"eda-test.invalid"});
    EXPECT_EQ(w.project(), nullptr);
    answer = true;
    EXPECT_TRUE(w.openProject(proj));
    EXPECT_EQ(asked.size(), 2);
}

// A crash report goes into the open project's logs folder (core/CrashHandler.h).
TEST_F(UiFixture, ACrashReportGoesIntoTheOpenProject) {
    test::TempDir dir("crash-dir");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "Study.edaproj", "Study"));
    EXPECT_EQ(crashReportDirectory(), dir / "Study.edaproj" / "logs");
    w.closeProject();
    EXPECT_NE(crashReportDirectory(), dir / "Study.edaproj" / "logs");
}

// docs/TEST_PLAN.md S9: the log holds no values from the data, even when something fails.
TEST_F(UiFixture, TheLogHasNoValuesFromTheData) {
    test::TempDir dir("log-values");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto log = dir / "log.jsonl";
    Logger::instance().setMinLevel(LogLevel::Debug);
    ASSERT_TRUE(Logger::instance().openFile(log));
    const auto file = dir / "data.csv";
    std::string text = "id,customer,amount,note\n";
    for (int i = 0; i < 300; ++i)
        text += std::to_string(i) + ",MARKERNAME" + std::to_string(i % 3) + "," + (i == 250 ? "MARKERBAD" : "47119" + std::to_string(i)) + ",MARKERTEXT " + std::to_string(i) + "\n";
    test::writeText(file, text);
    {
        MainWindow w(services);
        w.resize(1200, 800);
        w.show();
        w.dataPage()->importFiles({QString::fromStdWString(file.wstring())}, StorageMode::Imported);
        ExplorePage* ex = w.explorePage();
        ASSERT_TRUE(waitFor([&] { return ex->dataset() && services.profiles->count(ex->dataset()->id); }, 60000));
        w.showStage(WorkflowRail::Stage::Explore);
        ChartView* v = ex->addChart(ChartKind::Bars);
        if (v) EXPECT_TRUE(waitFor([&] { return v->lastRenderMs() > 0; }, 30000));
        // a page fetch that fails while a value is converted: DuckDB's message repeats the value
        ASSERT_TRUE(executeStatement(*conn, "CREATE VIEW broken AS SELECT r AS rowid, CAST(x AS INTEGER) AS x FROM (VALUES (0, 'MARKERBAD'), (1, '4711947119471')) v(r, x)").isOk());
        QueryTableModel model(services);
        QSignalSpy failed(&model, &QueryTableModel::fetchFailed);
        model.setDataset(info("broken", 2, {{"x", "INTEGER"}}));
        (void)model.data(model.index(0, 0), Qt::DisplayRole);
        ASSERT_TRUE(failed.wait(20000));
        EXPECT_TRUE(failed[0][0].toString().contains("MARKERBAD") || failed[0][0].toString().contains("4711947119471"))
            << "the user still sees the full message: " << failed[0][0].toString().toStdString();
        // job names such as "Explain: <card title>" can name a group of the data
        controller->submit(QStringLiteral("Explain: value is stuck on MARKERNAME1"), JobLane::Background,
                           [](JobContext&) { return Status(ErrorCode::Internal, "MARKERTEXT 7 is odd"); });
        EXPECT_TRUE(waitFor([&] { return controller->activeCount() == 0; }, 60000));
    }
    Logger::instance().closeFile();
    Logger::instance().setMinLevel(LogLevel::Info);
    const std::string written = test::readBinary(log);
    EXPECT_NE(written.find("Dataset registered"), std::string::npos) << "the log was written";
    EXPECT_NE(written.find("Preview page fetch failed"), std::string::npos);
    for (const char* bad : {"MARKERNAME", "MARKERBAD", "MARKERTEXT", "47119"})
        if (const auto at = written.find(bad); at != std::string::npos) ADD_FAILURE() << bad << " in: " << written.substr(written.rfind(char(10), at) + 1, 400);
}

// Numbers the user types are read in the notation of the region, and never dropped silently.
TEST_F(UiFixture, TypedLimitsAreReadInEveryRegion) {
    struct Restore {
        QLocale before;
        ~Restore() { QLocale::setDefault(before); }
    } restore;
    const DatasetInfo ds = info("t", 20000, {{"k", "BIGINT"}, {"s", "VARCHAR"}, {"x", "DOUBLE"}});
    struct Case {
        const char* region;
        const char* typed;
        double value;
    };
    for (const Case& c : {Case{"en_US", "12.5", 12.5}, Case{"en_US", "1,234.5", 1234.5}, Case{"de_DE", "12,5", 12.5}, Case{"de_DE", "1.234,5", 1234.5},
                          Case{"hi_IN", "12.5", 12.5}, Case{"hi_IN", "-30.5", -30.5}, Case{"hi_IN", "1,23,456.5", 123456.5}}) {
        QLocale::setDefault(regionLocale(QLocale(QString::fromLatin1(c.region))));
        ProjectSettingsDialog dlg(AnalysisSettings{}, ds, nullptr);
        QLineEdit* edit = dlg.minEdit("x");
        ASSERT_NE(edit, nullptr);
        edit->setText(QString::fromUtf8(c.typed));
        const AnalysisSettings s = dlg.settings();
        ASSERT_TRUE(s.limits.count("x")) << c.region << ": '" << c.typed << "' was dropped";
        EXPECT_DOUBLE_EQ(s.limits.at("x").first, c.value) << c.region << ": " << c.typed;
    }
}

// The app is in English: its digits stay 0 to 9 in every region.
TEST(Region, DigitsStayLatinAndTheNotationFollowsTheRegion) {
    EXPECT_EQ(regionLocale(QLocale("de_DE")).toString(1234.5, 'f', 1), "1.234,5");
    EXPECT_EQ(regionLocale(QLocale("hi_IN")).toString(qulonglong(1234567)), "12,34,567");
    EXPECT_EQ(regionLocale(QLocale("ar_EG")).toString(qulonglong(42)), "42");
    for (const char* r : {"en_US", "de_DE", "hi_IN", "ar_EG", "fa_IR", "ne_NP"}) EXPECT_EQ(regionLocale(QLocale(r)).zeroDigit(), "0") << r;
}

// tests/CMakeLists.txt runs a part of these tests again as German and Hindi (Qt reads LANG).
TEST(Region, TheRequestedRegionIsActive) {
    const QString want = qEnvironmentVariable("EDA_TEST_REGION");
    if (want.isEmpty()) GTEST_SKIP() << "only for the runs in another region";
    EXPECT_EQ(QLocale::system().name(), want);
    EXPECT_EQ(QLocale().decimalPoint(), regionLocale(QLocale(want)).decimalPoint());
}

TEST_F(UiFixture, SystemCheckDialogShowsTheReport) {
    Services s = services;
    s.assistantLockedReason = "turned off for this test.";
    auto* dlg = new SelfCheckDialog(s);
    QSignalSpy spy(dlg, &SelfCheckDialog::finished);
    dlg->show();
    ASSERT_TRUE(spy.wait(60000));
    const QString report = dlg->reportText();
    EXPECT_TRUE(report.contains("Result: ")) << report.toStdString();
    EXPECT_TRUE(report.contains("locked     Explain and Recommend (Assistant): turned off for this test.")) << report.toStdString();
    EXPECT_TRUE(dlg->findChild<QPushButton*>("selfCheckSave")->isEnabled());
    dlg->close();
}

TEST(SelfCheck, TheReportHidesTheUserFolder) {
    EXPECT_EQ(hideHomeFolder("a C:\\Users\\Max M\\x b c:/users/max m/y", "C:/Users/Max M"), "a %USERPROFILE%\\x b %USERPROFILE%/y");
    EXPECT_EQ(hideHomeFolder("C:/x", "C:/"), "C:/x");
}

TEST_F(UiFixture, MainWindowHasTheDocksOfTheLayoutSpec) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    const char* all[] = {MainWindow::kInspectorDock, MainWindow::kSuggestionsDock, MainWindow::kChartDock, MainWindow::kStepsDock,
                         MainWindow::kProblemsDock,  MainWindow::kJobsDock,        MainWindow::kLogDock};
    for (const char* name : all) ASSERT_NE(w.dock(name), nullptr) << name;
    for (const char* name : {MainWindow::kInspectorDock, MainWindow::kSuggestionsDock, MainWindow::kChartDock})
        EXPECT_EQ(w.dockWidgetArea(w.dock(name)), Qt::RightDockWidgetArea) << name;
    for (const char* name : {MainWindow::kStepsDock, MainWindow::kProblemsDock, MainWindow::kJobsDock, MainWindow::kLogDock})
        EXPECT_EQ(w.dockWidgetArea(w.dock(name)), Qt::BottomDockWidgetArea) << name;
    EXPECT_EQ(w.tabPosition(Qt::BottomDockWidgetArea), QTabWidget::North);
    EXPECT_EQ(w.tabPosition(Qt::RightDockWidgetArea), QTabWidget::North);

    auto* railBar = w.findChild<QToolBar*>("railBar");
    ASSERT_NE(railBar, nullptr);
    EXPECT_EQ(w.toolBarArea(railBar), Qt::LeftToolBarArea);
    EXPECT_FALSE(railBar->isMovable());
    EXPECT_EQ(w.workflow()->minimumWidth(), WorkflowRail::kWidth);
    EXPECT_EQ(w.workflow()->maximumWidth(), WorkflowRail::kWidth);
    EXPECT_TRUE(w.workspace()->tabBar()->isHidden());
    EXPECT_GE(w.workspace()->indexOf(w.dataPage()), 0);

    // per-page dock layouts
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Start);
    for (const char* name : all) EXPECT_TRUE(w.dock(name)->isHidden()) << "Start page shows no docks: " << name;
    w.showStage(WorkflowRail::Stage::Import);
    EXPECT_EQ(w.workspace()->currentWidget(), w.dataPage());
    EXPECT_FALSE(w.dock(MainWindow::kInspectorDock)->isHidden());
    EXPECT_TRUE(w.dock(MainWindow::kProblemsDock)->isHidden());
    w.showStage(WorkflowRail::Stage::Explore);
    EXPECT_EQ(w.workspace()->currentWidget(), w.explorePage());
    EXPECT_FALSE(w.dock(MainWindow::kChartDock)->isHidden());
    EXPECT_TRUE(w.dock(MainWindow::kInspectorDock)->isHidden());
    w.showStage(WorkflowRail::Stage::Quality);
    EXPECT_EQ(w.workspace()->currentWidget(), w.dataPage());
    EXPECT_FALSE(w.dock(MainWindow::kSuggestionsDock)->isHidden());
    EXPECT_FALSE(w.dock(MainWindow::kProblemsDock)->isHidden());
    EXPECT_TRUE(w.dock(MainWindow::kJobsDock)->isHidden());
    // the thin bar: one toggle per bottom panel; a click opens or closes it
    QToolButton* jobsToggle = w.panelToggle(MainWindow::kJobsDock);
    ASSERT_NE(jobsToggle, nullptr);
    jobsToggle->click();
    EXPECT_FALSE(w.dock(MainWindow::kJobsDock)->isHidden());
    jobsToggle->click();
    EXPECT_TRUE(w.dock(MainWindow::kJobsDock)->isHidden());
    // no empty dock tab bar is left on screen when every dock of a tabbed group is hidden (seen in
    // the v0.1.1 gallery: a bare "Steps Problems Jobs Log" bar over the page)
    w.show();
    for (const auto stage : {WorkflowRail::Stage::Overview, WorkflowRail::Stage::Import, WorkflowRail::Stage::Explore}) {
        w.showStage(stage);
        QCoreApplication::processEvents();
        for (QTabBar* bar : w.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
            if (bar->isHidden()) continue;
            int visibleDocks = 0;
            for (int i = 0; i < bar->count(); ++i)
                for (QDockWidget* d : w.findChildren<QDockWidget*>())
                    if (!d->isHidden() && d->windowTitle() == bar->tabText(i)) ++visibleDocks;
            EXPECT_GE(visibleDocks, 2) << "stale tab bar on " << WorkflowRail::stageName(stage).toStdString();
        }
    }
    // opened together, the bottom panels are one tab group
    for (const char* name : {MainWindow::kStepsDock, MainWindow::kProblemsDock, MainWindow::kJobsDock, MainWindow::kLogDock})
        w.dock(name)->show();
    QCoreApplication::processEvents();
    EXPECT_EQ(w.tabifiedDockWidgets(w.dock(MainWindow::kStepsDock)).size(), 3);
}

// v0.1.1: each page's dock layout is saved separately (owner's item 6); Reset layout restores the
// current page's default only. (Was one layout for the whole window.)
TEST_F(UiFixture, DockLayoutIsSavedAndRestoredAndCanBeReset) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    {
        MainWindow w(services);
        EXPECT_FALSE(std::filesystem::exists(services.layoutFile)) << "no layout file before the first save";
        w.showStage(WorkflowRail::Stage::Import);
        w.addDockWidget(Qt::LeftDockWidgetArea, w.dock(MainWindow::kInspectorDock));  // moved on the Data page
        w.showStage(WorkflowRail::Stage::Quality);
        w.dock(MainWindow::kProblemsDock)->hide();  // closed on the Quality page
        w.saveLayout();
    }
    ASSERT_TRUE(std::filesystem::exists(services.layoutFile));
    {
        MainWindow w(services);  // restores in the constructor
        w.showStage(WorkflowRail::Stage::Import);
        EXPECT_EQ(w.dockWidgetArea(w.dock(MainWindow::kInspectorDock)), Qt::LeftDockWidgetArea);
        w.showStage(WorkflowRail::Stage::Quality);
        EXPECT_TRUE(w.dock(MainWindow::kProblemsDock)->isHidden());
        EXPECT_FALSE(w.dock(MainWindow::kSuggestionsDock)->isHidden());
        w.showStage(WorkflowRail::Stage::Explore);  // a page never changed: its default
        EXPECT_FALSE(w.dock(MainWindow::kChartDock)->isHidden());
        w.showStage(WorkflowRail::Stage::Import);
        w.resetLayout();
        EXPECT_EQ(w.dockWidgetArea(w.dock(MainWindow::kInspectorDock)), Qt::RightDockWidgetArea);
        EXPECT_FALSE(w.dock(MainWindow::kInspectorDock)->isHidden());
        w.showStage(WorkflowRail::Stage::Quality);
        EXPECT_TRUE(w.dock(MainWindow::kProblemsDock)->isHidden()) << "reset changes only the current page";
    }
    // A layout from another layout version is ignored rather than misapplied.
    {
        QSettings st(QString::fromStdWString(services.layoutFile.wstring()), QSettings::IniFormat);
        st.setValue("layout/version", 999);
    }
    MainWindow w(services);
    EXPECT_FALSE(w.restoreLayout());
    w.showStage(WorkflowRail::Stage::Import);
    EXPECT_EQ(w.dockWidgetArea(w.dock(MainWindow::kInspectorDock)), Qt::RightDockWidgetArea);
}

TEST_F(UiFixture, FailedJobsAppearInProblemsAndImportsInSteps) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    QSignalSpy spy(w.problems(), &ProblemsPanel::countChanged);
    const JobId id = services.jobs->submit("failing job", JobLane::Background,
                                           [](JobContext&) { return Status(ErrorCode::IoError, "disk gone"); });
    ASSERT_TRUE(test::waitUntil([&] {
        QCoreApplication::processEvents();
        return w.problems()->count() == 1;
    }, std::chrono::seconds(5)));
    (void)id;
    // The same failure is reported once, even if more updates arrive for it.
    QCoreApplication::processEvents();
    EXPECT_EQ(w.problems()->count(), 1);
    EXPECT_EQ(w.dock(MainWindow::kProblemsDock)->windowTitle(), QStringLiteral("Problems (1)"));
    w.dataPage()->addDataset(info("t", 20000, {{"k", "BIGINT"}}));
    EXPECT_EQ(w.steps()->count(), 1);
}

// ---------------------------------------------------------------- workflow rail (Phase 0.6)
// v0.1.1 rail (owner's item 4): the stages match what exists - Start, Import, Overview, Explore and
// Quality work; Label (v0.2) and Model are locked: one muted lock icon (no amber badge), a tooltip
// saying when they arrive, and no action. (Was: Import..Report as a numbered list with 🔒 text.)
TEST_F(UiFixture, WorkflowRailShowsItsStagesAndLocksUnfinishedOnes) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    WorkflowRail* rail = w.workflow();
    ASSERT_NE(rail, nullptr);
    ASSERT_EQ(rail->count(), WorkflowRail::kStageCount);
    const QStringList names{"Start", "Import", "Overview", "Explore", "Discover", "Stats", "Quality", "Label", "Model"};
    QSignalSpy activated(rail, &WorkflowRail::stageActivated);
    int open = 0;
    for (int i = 0; i < WorkflowRail::kStageCount; ++i) {
        const auto stage = static_cast<WorkflowRail::Stage>(i);
        QToolButton* b = rail->button(stage);
        ASSERT_NE(b, nullptr);
        EXPECT_EQ(WorkflowRail::stageName(stage), names[i]);
        EXPECT_EQ(b->text(), names[i]) << "label under the icon, nothing else";
        EXPECT_EQ(b->toolButtonStyle(), Qt::ToolButtonTextUnderIcon);
        EXPECT_FALSE(b->toolTip().isEmpty()) << i;
        EXPECT_FALSE(b->icon().isNull()) << i;
        EXPECT_LE(b->maximumWidth(), WorkflowRail::kWidth);
        const bool locked = stage == WorkflowRail::Stage::Label || stage == WorkflowRail::Stage::Model;
        if (locked) {
            EXPECT_EQ(rail->state(stage), WorkflowRail::State::Locked) << i;
            EXPECT_TRUE(b->toolTip().contains(QStringLiteral("Not available yet"))) << i;
            EXPECT_FALSE(b->toolTip().contains(QStringLiteral("Phase"))) << "no developer wording";
            const WorkflowRail::Stage before = w.stage();
            rail->activate(stage);
            b->click();
            EXPECT_EQ(w.stage(), before) << "a locked stage does nothing";
            EXPECT_FALSE(b->isChecked());
            EXPECT_FALSE(rail->setState(stage, WorkflowRail::State::Done)) << i;  // no badge without a feature
        } else {
            ++open;
            EXPECT_NE(rail->state(stage), WorkflowRail::State::Locked) << i;
            rail->activate(stage);
            EXPECT_EQ(w.stage(), stage);
            EXPECT_EQ(w.workspace()->currentWidget(), w.pageFor(stage));
            EXPECT_TRUE(b->isChecked()) << "the active stage is marked (violet tint)";
        }
    }
    EXPECT_EQ(activated.count(), open);
    EXPECT_EQ(open, 7);  // Start, Import, Overview, Explore, Discover, Stats, Quality
}

TEST_F(UiFixture, WorkflowRailImportStageTracksDatasetsAndOpensTheDataTab) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    WorkflowRail* rail = w.workflow();
    rail->activate(WorkflowRail::Stage::Import);
    EXPECT_EQ(w.workspace()->currentWidget(), w.dataPage());

    w.dataPage()->addDataset(info("t", 20000, {{"k", "BIGINT"}}));
    EXPECT_EQ(rail->state(WorkflowRail::Stage::Import), WorkflowRail::State::Done);
    EXPECT_EQ(WorkflowRail::badge(rail->state(WorkflowRail::Stage::Import)), QStringLiteral("✓"));
    // a page opened from elsewhere (a chart command, Show rows) moves the rail with it
    w.workspace()->setCurrentWidget(w.explorePage());
    EXPECT_EQ(rail->current(), WorkflowRail::Stage::Explore);
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Explore);
}

TEST_F(UiFixture, WorkflowRailIssuesBadgeOpensProblems) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.show();
    WorkflowRail* rail = w.workflow();
    w.dock(MainWindow::kProblemsDock)->hide();
    ASSERT_TRUE(rail->setState(WorkflowRail::Stage::Import, WorkflowRail::State::Issues));
    EXPECT_EQ(WorkflowRail::badge(rail->state(WorkflowRail::Stage::Import)), QStringLiteral("⚠"));
    QSignalSpy problems(rail, &WorkflowRail::problemsRequested);
    rail->activate(WorkflowRail::Stage::Import);
    EXPECT_EQ(problems.count(), 1);
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Quality);  // Quality hosts Suggestions and Problems
    EXPECT_FALSE(w.dock(MainWindow::kProblemsDock)->isHidden());
    // A later release unlocks a stage when its feature lands.
    rail->unlock(WorkflowRail::Stage::Label);
    EXPECT_EQ(rail->state(WorkflowRail::Stage::Label), WorkflowRail::State::NotStarted);
    EXPECT_TRUE(rail->button(WorkflowRail::Stage::Label)->isCheckable());
}

// ---------------------------------------------------------------- command palette (Phase 0.6)
namespace {
QAction* paletteAction(MainWindow& w) {
    return w.findChild<QAction*>(QString::fromLatin1(CommandPalette::kExcludeName));
}
}  // namespace

TEST_F(UiFixture, CommandPaletteListsEveryAction) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    QSet<QAction*> listed;
    QStringList paths;
    for (const auto& c : CommandPalette::collect(&w)) {
        listed.insert(c.action.data());
        paths << c.path;
    }
    // Independent sweep: every command-bearing action in any menu or toolbar of the window.
    int checked = 0;
    auto expectListed = [&](QAction* a, const QString& where) {
        if (a->isSeparator() || a->menu() || qobject_cast<QWidgetAction*>(a) || a->text().isEmpty()) return;
        if (a->objectName() == QLatin1String(CommandPalette::kExcludeName)) return;
        ++checked;
        EXPECT_TRUE(listed.contains(a)) << where.toStdString() << ": " << a->text().toStdString();
    };
    for (QMenu* m : w.findChildren<QMenu*>())
        for (QAction* a : m->actions()) expectListed(a, m->title());
    for (QToolBar* t : w.findChildren<QToolBar*>())
        for (QAction* a : t->actions()) expectListed(a, t->windowTitle());
    EXPECT_GE(checked, 15);
    EXPECT_EQ(listed.size(), paths.size());  // no duplicates
    // v0.1.1 names (owner's item 8): "Copy into project" / "Read original file (no copy)"
    for (const char* expected : {"File › Import data › Copy into project…", "File › Generate synthetic dataset…",
                                 "Data › Import data › Read original file (no copy)", "File › Project settings…",
                                 "Help › Diagnostics › Export selected dataset to Arrow IPC…", "Help › Diagnostics › Show diagnostics…", "View › Reset layout", "View › Log",
                                 "Jobs › Cancel all running jobs", "Help › About"})
        EXPECT_TRUE(paths.contains(QString::fromUtf8(expected))) << expected;
    // The palette's own action has Ctrl+Shift+P (v1.1 A2, QUESTIONS #77: Ctrl+K asks the Assistant) and is not listed in itself.
    QAction* open = paletteAction(w);
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    QAction* askAssistant = w.findChild<QAction*>("action.assistant.ask");
    ASSERT_NE(askAssistant, nullptr);
    EXPECT_EQ(askAssistant->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_K));
    EXPECT_TRUE(listed.contains(askAssistant));
    EXPECT_FALSE(listed.contains(open));
}

TEST_F(UiFixture, CommandPaletteFiltersAndRunsTheSelectedCommand) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.show();
    paletteAction(w)->trigger();
    CommandPalette* p = w.commandPalette();
    ASSERT_NE(p, nullptr);
    EXPECT_TRUE(p->isVisible());
    EXPECT_GE(p->visiblePaths().size(), 15);

    p->setFilter("reset LAY");  // all words, any case
    EXPECT_EQ(p->visiblePaths(), QStringList{QString::fromUtf8("View › Reset layout")});
    p->setFilter("no such command");
    EXPECT_TRUE(p->visiblePaths().isEmpty());
    EXPECT_FALSE(p->triggerCurrent());

    // v0.1.1: the bottom panels start collapsed, so the command opens the Log (was: closed it)
    ASSERT_TRUE(w.dock(MainWindow::kLogDock)->isHidden());
    p->setFilter("view log");
    ASSERT_EQ(p->visiblePaths(), QStringList{QString::fromUtf8("View › Log")});
    EXPECT_TRUE(p->triggerCurrent());
    EXPECT_FALSE(p->isVisible());
    QCoreApplication::processEvents();
    EXPECT_FALSE(w.dock(MainWindow::kLogDock)->isHidden());
}

TEST_F(UiFixture, CommandPaletteDoesNotRunDisabledCommands) {
    test::TempDir dir("layout");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    bool ran = false;
    QAction* a = w.menuBar()->actions().last()->menu()->addAction("Disabled probe", [&] { ran = true; });
    a->setEnabled(false);
    w.showCommandPalette();
    CommandPalette* p = w.commandPalette();
    p->setFilter("disabled probe");
    ASSERT_EQ(p->visiblePaths().size(), 1);
    EXPECT_FALSE(p->triggerCurrent());
    QCoreApplication::processEvents();
    EXPECT_FALSE(ran);
}

// ---------------------------------------------------------------- drag and drop (Phase 0.6)
TEST_F(UiFixture, DroppedDataFilesAreImportedAndOthersReportedInProblems) {
    test::TempDir dir("drop");
    services.layoutFile = dir / "layout.ini";
    const auto csv = dir / "drop_me.csv";
    {
        std::ofstream out(csv);
        out << "a,b\n1,2\n3,4\n5,6\n";
    }
    const QString csvPath = QDir::fromNativeSeparators(QString::fromStdWString(csv.wstring()));  // as QUrl::toLocalFile gives it
    const QString folder = QDir::fromNativeSeparators(QString::fromStdWString(dir.path().wstring()));
    MainWindow w(services);

    QMimeData mixed;
    // .xlsx and .parquet are importable since v0.1 (owner, 2026-11-26); the unsupported example is an .exe
    // (G3: .docx, .json and other sources are importable through an options dialog)
    mixed.setUrls({QUrl::fromLocalFile(csvPath), QUrl::fromLocalFile(folder + "/notes.exe"),
                   QUrl::fromLocalFile(folder), QUrl("https://example.invalid/remote.csv")});
    const auto split = MainWindow::splitDrop(&mixed);
    EXPECT_EQ(split.importable, QStringList{csvPath});
    // v1.0 item 2: a dropped folder is imported as one dataset (union), no longer rejected
    EXPECT_EQ(split.folders, QStringList{folder});
    EXPECT_EQ(split.rejected.size(), 2);
    QMimeData office;
    office.setUrls({QUrl::fromLocalFile(folder + "/book.xlsx"), QUrl::fromLocalFile(folder + "/table.parquet")});
    EXPECT_EQ(MainWindow::splitDrop(&office).importable.size(), 2);
    QMimeData sources;
    sources.setUrls({QUrl::fromLocalFile(folder + "/notes.docx"), QUrl::fromLocalFile(folder + "/rows.json")});
    EXPECT_EQ(MainWindow::splitDrop(&sources).sources.size(), 2);

    // Only drags carrying at least one supported file are accepted (no-drop cursor otherwise).
    QMimeData unsupported;
    unsupported.setUrls({QUrl::fromLocalFile(folder + "/notes.exe")});
    QDragEnterEvent badEnter(QPoint(10, 10), Qt::CopyAction, &unsupported, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&w, &badEnter);
    EXPECT_FALSE(badEnter.isAccepted());
    QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mixed, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&w, &enter);
    EXPECT_TRUE(enter.isAccepted());

    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mixed, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&w, &drop);
    EXPECT_TRUE(drop.isAccepted());
    EXPECT_EQ(w.problems()->count(), 2);
    // the CSV, and the folder (it holds drop_me.csv) as a one-file union
    ASSERT_TRUE(test::waitUntil([&] {
        QCoreApplication::processEvents();
        return w.dataPage()->datasetCount() == 2;
    }, std::chrono::seconds(20)));
    EXPECT_EQ(w.workflow()->state(WorkflowRail::Stage::Import), WorkflowRail::State::Done);
    EXPECT_EQ(w.steps()->count(), 2);  // the CSV and the folder import
}

// ---------------------------------------------------------------- start page (Phase 0.6)
// v0.1.1 Start page (owner's sketch, item 8): hero, three action cards - Import data (the page's
// only primary button), Try sample dataset, Open project - and the import options renamed to
// "Copy into project" / "Read original file (no copy)". (Was five plain buttons.)
TEST_F(UiFixture, StartPageOpensFirstAndItsButtonsRunTheMenuActions) {
    test::TempDir dir("start");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    ASSERT_NE(w.startPage(), nullptr);
    EXPECT_EQ(w.workspace()->indexOf(w.startPage()), 0);
    EXPECT_EQ(w.workspace()->currentWidget(), w.startPage());
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Start);
    ASSERT_NE(w.startPage()->findChild<QLabel*>("heroTitle"), nullptr);
    EXPECT_EQ(w.startPage()->findChild<QLabel*>("heroTitle")->text(), QStringLiteral("Explore your data"));

    int primary = 0;
    for (QPushButton* b : w.startPage()->findChildren<QPushButton*>())
        if (b->property("primary").toBool() || b->isDefault()) ++primary;
    EXPECT_EQ(primary, 1);
    auto* importBtn = w.startPage()->findChild<QPushButton*>("start.import");
    ASSERT_NE(importBtn, nullptr);
    EXPECT_TRUE(importBtn->property("primary").toBool());
    EXPECT_EQ(importBtn->text(), QStringLiteral("Import data"));
    auto* copy = w.startPage()->findChild<QRadioButton*>("start.mode.copy");
    auto* link = w.startPage()->findChild<QRadioButton*>("start.mode.link");
    ASSERT_TRUE(copy && link);
    EXPECT_EQ(copy->text(), QStringLiteral("Copy into project"));
    EXPECT_EQ(link->text(), QStringLiteral("Read original file (no copy)"));
    EXPECT_TRUE(w.startPage()->importCopiesFiles());
    link->setChecked(true);
    EXPECT_FALSE(w.startPage()->importCopiesFiles());
    copy->setChecked(true);
    // the same names in the menu
    EXPECT_EQ(w.findChild<QAction*>("action.import")->text().remove('&'), QStringLiteral("Copy into project…"));
    EXPECT_EQ(w.findChild<QAction*>("action.link")->text().remove('&'), QStringLiteral("Read original file (no copy)…"));

    // The other card buttons mirror a menu action (same text, enabled state follows it).
    for (const char* name : {"action.sample", "action.project.open", "action.project.new"}) {
        QAction* a = w.findChild<QAction*>(name);
        ASSERT_NE(a, nullptr) << name;
        auto* b = w.startPage()->findChild<QPushButton*>(QStringLiteral("start.") + name);
        ASSERT_NE(b, nullptr) << name;
        EXPECT_EQ(b->text(), a->text().remove('&').remove(QStringLiteral("…"))) << name;
        a->setEnabled(false);
        EXPECT_FALSE(b->isEnabled()) << name;
        a->setEnabled(true);
    }
    EXPECT_EQ(w.startPage()->findChild<QPushButton*>("start.action.sample")->text(), QStringLiteral("Try sample dataset"));
    for (auto s : data::samples::allSamples()) {
        EXPECT_GE(data::samples::rowCount(s), 400u);
        EXPECT_LE(data::samples::rowCount(s), 100000u);  // small enough for the 4-core / 8 GB minimum PC
    }

    // "Try sample dataset": generated in a job, written under the workspace, then imported.
    auto* samples = w.findChild<QMenu*>("menu.samples");
    ASSERT_NE(samples, nullptr);
    EXPECT_EQ(samples->actions().size(), 3);
    w.startPage()->findChild<QPushButton*>("start.action.sample")->click();
    EXPECT_TRUE(samples->isVisible()) << "the button offers the three samples";
    samples->close();
    w.findChild<QAction*>("action.sample.sensors")->trigger();
    ASSERT_TRUE(test::waitUntil([&] {
        QCoreApplication::processEvents();
        return w.dataPage()->datasetCount() == 1;
    }, std::chrono::seconds(120)));
    EXPECT_TRUE(std::filesystem::exists(dir / "samples" / "sample_sensors.parquet"));
    EXPECT_EQ(w.workspace()->currentWidget(), w.dataPage());
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Import);
    EXPECT_EQ(w.workflow()->state(WorkflowRail::Stage::Import), WorkflowRail::State::Done);
    EXPECT_EQ(w.steps()->count(), 2);  // generate + import
    EXPECT_EQ(w.problems()->count(), 0);
}

// v1.4 S6: ten Start tiles, each opening its feature with a sample loaded; the Help menu lists the same tiles,
// so the command palette finds every feature, also by another word; empty states lead to their tile.
TEST_F(UiFixture, StartTilesOpenEachFeatureWithASampleAndThePaletteFindsThem) {
    test::TempDir dir("tiles");
    services.workspaceDir = dir.path();
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.resize(1366, 768);
    w.show();
    const auto tiles = StartPage::featureTiles();
    ASSERT_EQ(tiles.size(), 10);
    QStringList ids;
    for (const auto& t : tiles) {
        ids << t.id;
        QPushButton* b = w.startPage()->featureTileButton(t.id);
        ASSERT_NE(b, nullptr) << t.id.toStdString();
        EXPECT_FALSE(b->accessibleName().isEmpty());
        EXPECT_NE(w.findChild<QAction*>("action.tile." + t.id), nullptr) << "the Help menu reaches it too";
    }
    EXPECT_EQ(ids, QStringList({"import", "quality", "explore", "trends", "groups", "unusual", "texthealth", "statistics", "advisor", "assistant"}));
    EXPECT_FALSE(w.openFeatureTile("nothing"));

    // the palette: every tile by its name, and features by other words
    paletteAction(w)->trigger();
    CommandPalette* p = w.commandPalette();
    for (const auto& t : tiles) {
        p->setFilter(t.title);
        EXPECT_FALSE(p->visiblePaths().isEmpty()) << t.title.toStdString();
    }
    for (const char* word : {"trend", "DBSCAN", "cluster", "theme", "outlier", "mojibake", "hypothesis"}) {
        p->setFilter(word);
        EXPECT_FALSE(p->visiblePaths().isEmpty()) << word;
    }
    p->setFilter("DBSCAN");
    EXPECT_TRUE(p->visiblePaths().join("\n").contains("Find groups")) << p->visiblePaths().join("\n").toStdString();
    p->setFilter("theme");
    EXPECT_TRUE(p->visiblePaths().join("\n").contains("Appearance", Qt::CaseInsensitive)) << p->visiblePaths().join("\n").toStdString();
    p->close();

    // a tile: the sample comes in, then its feature opens
    const auto openTile = [&](const QString& id, int datasets) {
        w.startPage()->featureTileButton(id)->click();
        return test::waitUntil([&] {
            QCoreApplication::processEvents();
            return w.dataPage()->datasetCount() == datasets;
        }, std::chrono::seconds(120));
    };
    ASSERT_TRUE(openTile("quality", 1));
    QCoreApplication::processEvents();
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Quality);
    ASSERT_TRUE(openTile("trends", 2));
    ASSERT_TRUE(test::waitUntil([&] {
        QCoreApplication::processEvents();
        return w.explorePage()->chartCount() > 0;
    }, std::chrono::seconds(30)));
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Explore);
    const ChartFormat& f = w.explorePage()->currentChart()->format();
    EXPECT_EQ(f.trend, ChartFormat::Trend::Linear);
    EXPECT_EQ(f.movingAverage, 7);
    ASSERT_TRUE(openTile("texthealth", 3));
    QCoreApplication::processEvents();
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Discover);
    EXPECT_EQ(w.discoverPage()->tabs()->currentWidget(), w.discoverPage()->textHealth());

    // an empty state's link goes to its tile (the Data page: Import)
    EmptyState* empty = w.dataPage()->findChild<EmptyState*>("dataEmpty");
    ASSERT_NE(empty, nullptr);
    EXPECT_EQ(empty->tile(), "import");
    empty->tileLink()->click();
    ASSERT_TRUE(test::waitUntil([&] {
        QCoreApplication::processEvents();
        return w.dataPage()->datasetCount() == 4;
    }, std::chrono::seconds(120)));
    QCoreApplication::processEvents();
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Import);
}

// ---------------------------------------------------------------- projects (Phase 1)
TEST_F(UiFixture, ProjectsAreCreatedReopenedFromRecentAndMissingOnesAreFlagged) {
    test::TempDir dir("projects");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path proj = dir / "Wind farm.edaproj";
    {
        MainWindow w(services);
        EXPECT_FALSE(w.windowTitle().contains("Wind farm"));
        EXPECT_FALSE(w.findChild<QAction*>("action.project.close")->isEnabled());
        EXPECT_FALSE(w.recentMenu()->menuAction()->isEnabled());  // nothing recent yet
        ASSERT_TRUE(w.newProject(proj, "Wind farm"));
        EXPECT_TRUE(w.windowTitle().startsWith("Wind farm"));
        EXPECT_TRUE(w.findChild<QAction*>("action.project.close")->isEnabled());
        ASSERT_NE(w.project(), nullptr);
        // autosave: the step is on disk without any save command
        ASSERT_TRUE(w.project()->appendStep("import.parquet", {}, {"src_a"}, "tester").isOk());
        QAction* r1 = w.findChild<QAction*>("action.recent.1");
        ASSERT_NE(r1, nullptr);
        EXPECT_TRUE(r1->isEnabled());
        w.closeProject();
        EXPECT_EQ(w.project(), nullptr);
        EXPECT_FALSE(w.windowTitle().contains("Wind farm"));
    }
    {
        // a new window (next start) lists the project as a card (v0.1.1: cards with the dataset count
        // and when it was opened; was a list); activating the card reopens it with its recipe
        MainWindow w(services);
        eda::ui::StartPage* start = w.startPage();
        ASSERT_EQ(start->recentCount(), 1);
        EXPECT_EQ(start->recentName(0), QStringLiteral("Wind farm"));
        EXPECT_TRUE(start->recentEnabled(0));
        ASSERT_TRUE(test::waitUntil([&] {  // the dataset count is read in the background
            QCoreApplication::processEvents();
            return start->recentDetail(0).contains(QStringLiteral("1 dataset"));
        }, std::chrono::seconds(10))) << start->recentDetail(0).toStdString();
        EXPECT_TRUE(start->recentDetail(0).contains(QStringLiteral("opened today")));
        start->activateRecent(0);
        ASSERT_NE(w.project(), nullptr);
        EXPECT_EQ(w.project()->info().name, "Wind farm");
        ASSERT_EQ(w.project()->recipe().steps.size(), 1u);
        EXPECT_EQ(w.project()->recipe().steps[0].op, "import.parquet");

        // a folder that is not a project: refused, reported in Problems, current project kept
        // (the recipe's import.parquet step names a source that was never registered: replaying it is
        // reported too, since test week T1.1 replays Parquet imports)
        ASSERT_TRUE(std::filesystem::create_directories(dir / "not-a-project"));
        const int problemsBefore = w.problems()->count();
        EXPECT_FALSE(w.openProject(dir / "not-a-project"));
        EXPECT_EQ(w.problems()->count(), problemsBefore + 1);
        ASSERT_NE(w.project(), nullptr);
        EXPECT_EQ(w.project()->info().name, "Wind farm");

        // the folder disappears: the entry is shown disabled until removed from the list
        w.closeProject();
        std::filesystem::remove_all(proj);
        w.refreshRecent();
        ASSERT_EQ(start->recentCount(), 1);
        EXPECT_TRUE(start->recentDetail(0).contains("Not found"));
        EXPECT_FALSE(start->recentEnabled(0));
        EXPECT_FALSE(w.findChild<QAction*>("action.recent.1")->isEnabled());
        QAction* prune = w.findChild<QAction*>("action.recent.prune");
        ASSERT_NE(prune, nullptr);
        prune->trigger();
        EXPECT_FALSE(w.recentMenu()->menuAction()->isEnabled());
        EXPECT_EQ(start->recentCount(), 0);  // the empty state instead of cards

        // right-click "Remove from list" on a card
        ASSERT_TRUE(w.newProject(dir / "Second.edaproj", "Second"));
        ASSERT_EQ(start->recentCount(), 1);
        emit start->removeRecentRequested(QString::fromStdU16String((dir / "Second.edaproj").u16string()));
        EXPECT_EQ(start->recentCount(), 0);
        EXPECT_TRUE(std::filesystem::exists(dir / "Second.edaproj")) << "only the list entry is removed";
    }
}

// ---------------------------------------------------------------- import wizard (Phase 1)
TEST_F(UiFixture, ImportWizardRecordsTheStepAndReopeningReplaysIt) {
    test::TempDir dir("wizard");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "turbine.csv";
    std::string text = "# exported by Greenbyte\n#\n# Date and time,Power (kW),Status\n";
    for (int i = 0; i < 60; ++i) {
        text += "2020-01-01 0" + std::to_string(i / 6) + ":" + std::to_string(i % 6) + "0:00," +
                (i == 5 ? std::string("NaN") : i % 10 == 3 ? std::string("\"1,250.5\"") : std::to_string(300 + i)) + ",ok\n";
    }
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "Wizard.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Wizard"));
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy() && wiz->previewTable()->rowCount() > 0; }));
        EXPECT_EQ(wiz->skipBox()->value(), 2);
        EXPECT_TRUE(wiz->headerBox()->isChecked());
        ASSERT_EQ(wiz->columnTable()->rowCount(), 3);
        EXPECT_EQ(wiz->columnTable()->item(0, 0)->text(), "Date and time");
        EXPECT_EQ(wiz->previewTable()->rowCount(), 60);
        EXPECT_GE(wiz->warningList()->count(), 2);  // preamble, thousands separator, NaN
        // the typed preview: thousands removed, NaN empty
        bool sawThousand = false;
        for (int r = 0; r < wiz->previewTable()->rowCount(); ++r) sawThousand |= wiz->previewTable()->item(r, 1)->text() == "1250.5";
        EXPECT_TRUE(sawThousand);
        EXPECT_TRUE(wiz->previewTable()->item(5, 1)->text().isEmpty());

        // the user changes "Status" to boolean: "ok" does not convert; the preview follows
        wiz->setColumnKind(2, data::ColumnKind::Boolean);
        ASSERT_TRUE(waitFor([&] { return !wiz->isBusy() && wiz->previewTable()->item(0, 2) && wiz->previewTable()->item(0, 2)->text().isEmpty(); }));
        wiz->setColumnKind(2, data::ColumnKind::Text);
        ASSERT_TRUE(waitFor([&] { return !wiz->isBusy() && wiz->previewTable()->item(0, 2) && wiz->previewTable()->item(0, 2)->text() == "ok"; }));

        const int problemsBefore = w.problems()->count();
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 20000));
        ASSERT_TRUE(waitFor([&] { return w.project()->recipe().steps.size() == 1; }));
        const auto& step = w.project()->recipe().steps[0];
        EXPECT_EQ(step.op, "import.csv");
        EXPECT_EQ(step.params.value("skip_rows").toInt(), 2);
        EXPECT_EQ(step.params.value("name").toString(), "turbine");
        ASSERT_EQ(w.project()->sources().size(), 1u);
        EXPECT_EQ(step.inputs[0], w.project()->sources()[0].id);
        EXPECT_GT(w.problems()->count(), problemsBefore);  // the thousands-separator warning
        w.closeProject();
    }
    {
        // reopen in a new window: the import step is replayed, the source is byte-identical
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 20000));
        auto src = w.project()->sources()[0];
        EXPECT_EQ(project::checkSource(src), project::SourceState::Unchanged);
        EXPECT_TRUE(*project::sourceIsByteIdentical(src));
        const auto ds = catalog.list().back();
        EXPECT_EQ(ds.rowCount, 60u);
        EXPECT_EQ(ds.columns[0].type, "TIMESTAMP");
        EXPECT_EQ(ds.columns[1].type, "DOUBLE");
        w.closeProject();
    }
    {
        // the source disappears: reopening reports it in Problems and loads nothing
        std::filesystem::remove(csv);
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.problems()->count() >= 1; }, 20000));
        EXPECT_EQ(w.dataPage()->datasetCount(), 0);
    }
}

// Test week T1.1: every way of adding data is recorded in the project and replayed, in the app on reopen and
// headless (--run), with the same content. Before, drag and drop (CSV, Parquet), the samples and the
// generator went through DataPage::importFiles, which recorded nothing.
TEST_F(UiFixture, EveryWayOfAddingDataIsSavedWithTheProject) {
    test::TempDir dir("every-import");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::string csv = "when,machine,value,note\n";
    for (int i = 0; i < 40; ++i)
        csv += "2024-01-0" + std::to_string(1 + i % 9) + " 10:00:00,m" + std::to_string(i % 3) + "," + std::to_string(i * 1.5) + ",n" + std::to_string(i) + "\n";
    test::writeText(dir / "dropped.csv", csv);
    std::filesystem::create_directories(dir / "folder");
    test::writeText(dir / "folder" / "a.csv", "k,v\n1,2\n3,4\n");
    test::writeText(dir / "folder" / "b.csv", "k,v\n5,6\n");
    test::writeText(dir / "people.json", R"([{"id": 1, "home": {"city": "Oslo"}}, {"id": 2, "home": {"city": "Rome"}}])");
    test::writeXlsxFixture(dir / "book.xlsx");
    {
        auto c = data::Connection::connect(services.database);
        ASSERT_TRUE(c.isOk());
        ASSERT_TRUE(executeStatement(*c, "COPY (SELECT range AS id, range * 0.25 AS x, 'g' || (range % 4) AS g FROM range(500)) TO " +
                                             data::sqlPath(dir / "table.parquet") + " (FORMAT parquet)").isOk());
    }
    const std::filesystem::path proj = dir / "Every.edaproj";
    const auto url = [&](const std::filesystem::path& f) { return QUrl::fromLocalFile(QString::fromStdWString(f.wstring())); };
    // name -> content checksum of every dataset in the list
    const auto checksums = [&] {
        std::map<std::string, std::string> out;
        auto c = data::Connection::connect(services.database);
        EXPECT_TRUE(c.isOk());
        for (const auto& ds : catalog.list()) {
            auto sum = project::datasetChecksum(*c, ds.relation);
            EXPECT_TRUE(sum.isOk()) << ds.name;
            if (sum) out[ds.name] = *sum;
        }
        return out;
    };
    constexpr int kDatasets = 6;  // CSV, Parquet, folder, sample, JSON, Excel sheet
    std::map<std::string, std::string> before;
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Every"));
        QMimeData drop;  // drag and drop of a CSV, a Parquet file and a folder
        drop.setUrls({url(dir / "dropped.csv"), url(dir / "table.parquet"), url(dir / "folder")});
        w.importDropped(&drop);
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        w.openSample();  // the samples and the generator (Parquet written, then imported)
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4; }, 60000));
        QMimeData json;
        json.setUrls({url(dir / "people.json")});
        w.importDropped(&json);
        SourceImportDialog* dlg = nullptr;
        ASSERT_TRUE(waitFor([&] {
            for (auto* d : w.findChildren<SourceImportDialog*>())
                if (d->isVisible()) dlg = d;
            return dlg != nullptr;
        }));
        dlg->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 5; }, 30000));
        ImportWizard* wiz = nullptr;
        QObject::connect(w.dataPage(), &DataPage::excelWizardOpened, [&](ImportWizard* x) { wiz = x; });
        w.dataPage()->openExcelImport(QString::fromStdWString((dir / "book.xlsx").wstring()), StorageMode::Imported, "Data");
        ASSERT_TRUE(waitFor([&] { return wiz && wiz->isReady() && !wiz->isBusy(); }, 20000));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == kDatasets && w.project()->recipe().steps.size() == std::size_t(kDatasets); }, 30000));
        std::multiset<std::string> ops;
        for (const auto& st : w.project()->recipe().steps) ops.insert(st.op);
        EXPECT_EQ(ops, (std::multiset<std::string>{"import.csv", "import.parquet", "import.parquet", "import.union", "import.source", "import.xlsx"}));
        before = checksums();
        ASSERT_EQ(before.size(), std::size_t(kDatasets));
        w.closeProject();
    }
    for (const auto& ds : catalog.list()) ASSERT_TRUE(catalog.get(ds.id).has_value());
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == kDatasets; }, 60000));
        QApplication::processEvents();
        EXPECT_EQ(checksums(), before) << "reopening gives the same datasets with the same content";
        w.closeProject();
    }
    // headless (--run): the same datasets, the same checksums
    auto mem = test::openMemoryDb();
    project::ReplayOptions o;
    o.recipe = proj;
    o.out = dir / "run";
    o.workDir = dir / "run-work";
    o.appVersion = "test";
    auto run = project::replayRecipe(mem.db, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    std::map<std::string, std::string> headless;
    for (const auto& v : run->value("datasets").toArray())
        headless[v.toObject().value("name").toString().toStdString()] = v.toObject().value("checksum").toString().toStdString();
    EXPECT_EQ(headless, before);
}

// v0.1.1 (owner's item 12): report layouts (Excel exports) write Wind Farm / Device only on the
// first row. The wizard detects such columns, offers "Fill down" (on by default), previews the
// filled values, and the import (and its replay) fills them in row order.
TEST_F(UiFixture, ImportWizardFillsDownReportColumnsWhenDetected) {
    test::TempDir dir("wizard-fill");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::string text = "Wind Farm,Device,Time,Power\n";
    for (int i = 0; i < 24; ++i)
        text += std::string(i == 0 ? "Kelmarsh" : "") + "," + (i == 0 ? "T01" : i == 12 ? "T02" : "") + ",2021-01-01 " +
                (i < 10 ? "0" : "") + std::to_string(i) + ":00:00," + std::to_string(100 + i) + "\n";
    const auto csv = dir / "report.csv";
    test::writeText(csv, text);
    MainWindow w(services);
    {
        ImportWizard* linked = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Linked);
        ASSERT_TRUE(waitFor([&] { return linked->isReady() && !linked->isBusy() && !linked->fillDownBox()->isHidden(); }));
        EXPECT_FALSE(linked->fillDownBox()->isEnabled()) << "reading the original file has no row order to fill along";
        EXPECT_FALSE(linked->fillDownBox()->isChecked());
        EXPECT_FALSE(hasFillDown(linked->spec()));
        linked->reject();
    }
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy() && !wiz->fillDownBox()->isHidden(); }));
    EXPECT_EQ(wiz->fillDownColumns(), (QStringList{"Wind Farm", "Device"}));
    EXPECT_TRUE(wiz->fillDownBox()->isChecked()) << "on by default when detected";
    const auto cell = [&](int r, int c) { return wiz->previewTable()->item(r, c) ? wiz->previewTable()->item(r, c)->text() : QString(); };
    ASSERT_TRUE(waitFor([&] { return !wiz->isBusy() && cell(5, 0) == "Kelmarsh"; })) << cell(5, 0).toStdString();
    EXPECT_EQ(cell(20, 1), QStringLiteral("T02"));
    auto spec = wiz->spec();
    EXPECT_TRUE(spec.columns[0].fillDown);
    EXPECT_TRUE(spec.columns[1].fillDown);
    EXPECT_FALSE(spec.columns[2].fillDown);
    wiz->fillDownBox()->setChecked(false);  // the preview follows the option
    ASSERT_TRUE(waitFor([&] { return !wiz->isBusy() && cell(5, 0).isEmpty(); }));
    EXPECT_FALSE(hasFillDown(wiz->spec()));
    wiz->fillDownBox()->setChecked(true);
    ASSERT_TRUE(waitFor([&] { return !wiz->isBusy() && cell(5, 0) == "Kelmarsh"; }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 20000));
    const auto ds = catalog.list().back();
    EXPECT_EQ(ds.rowCount, 24u);
    auto c2 = data::Connection::connect(services.database);
    ASSERT_TRUE(c2.isOk());
    EXPECT_EQ(*queryInt64(*c2, "SELECT count(*) FROM " + ds.relation + " WHERE \"Wind Farm\" = 'Kelmarsh'"), 24);
    EXPECT_EQ(*queryInt64(*c2, "SELECT count(*) FROM " + ds.relation + " WHERE \"Device\" = 'T02'"), 12);
}

TEST_F(UiFixture, ExcelSheetsImportThroughTheWizardAndReplayFromTheRecipe) {
    test::TempDir dir("wizard-xlsx");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path book = dir / "book.xlsx";
    test::writeXlsxFixture(book);
    const std::filesystem::path proj = dir / "Excel.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Excel"));
        ImportWizard* wiz = nullptr;
        QObject::connect(w.dataPage(), &DataPage::excelWizardOpened, [&](ImportWizard* x) { wiz = x; });
        w.dataPage()->openExcelImport(QString::fromStdWString(book.wstring()), StorageMode::Imported, "Data");
        ASSERT_TRUE(waitFor([&] { return wiz && wiz->isReady() && !wiz->isBusy() && wiz->previewTable()->rowCount() > 0; }));
        EXPECT_EQ(wiz->datasetName(), "book - Data");
        ASSERT_EQ(wiz->columnTable()->rowCount(), 5);
        EXPECT_EQ(wiz->columnTable()->item(1, 0)->text(), "Power (kW)");  // the cell's line break joined
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.project()->recipe().steps.size() == 1; }, 20000));
        const auto& step = w.project()->recipe().steps[0];
        EXPECT_EQ(step.op, "import.xlsx");
        EXPECT_EQ(step.params.value("sheet").toString(), "Data");
        ASSERT_EQ(w.project()->sources().size(), 1u);
        EXPECT_EQ(w.project()->sources()[0].path.filename(), "book.xlsx");  // the workbook is the source
        w.closeProject();
    }
    std::filesystem::remove_all(dir / "xlsx-cache");  // replay must re-convert the sheet
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 20000));
        const auto ds = catalog.list().back();
        EXPECT_EQ(ds.name, "book - Data");
        EXPECT_EQ(ds.rowCount, 2u);  // the two data rows; the sheet's missing row 3 is a blank line, which DuckDB skips
        EXPECT_EQ(ds.columns[0].type, "TIMESTAMP");
        EXPECT_EQ(ds.columns[1].type, "DOUBLE");
    }
}

// ---------------------------------------------------------------- diagnostics under Help (Phase 0.6)
TEST_F(UiFixture, DiagnosticsLiveUnderHelpAndDataToolbarShowsOnlyUserTasks) {
    test::TempDir dir("diag");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);

    // Data toolbar: Import (tool button), Remove, Go to row. No interchange proofs.
    auto* bar = w.dataPage()->findChild<QToolBar*>();
    ASSERT_NE(bar, nullptr);
    QStringList texts;
    for (QAction* a : bar->actions())
        if (!a->isSeparator() && !a->text().isEmpty()) texts << a->text();
    EXPECT_EQ(texts, (QStringList{"Remove", "Go"}));
    for (const QString& t : texts) {
        EXPECT_FALSE(t.contains("Arrow")) << t.toStdString();
        EXPECT_FALSE(t.contains("Summarize")) << t.toStdString();
    }

    // Jobs dock: jobs only (no environment block, no worker button).
    for (QPushButton* b : w.jobsPage()->findChildren<QPushButton*>())
        EXPECT_FALSE(b->text().contains("worker", Qt::CaseInsensitive)) << b->text().toStdString();
    for (QLabel* l : w.jobsPage()->findChildren<QLabel*>())
        EXPECT_FALSE(l->text().contains("Environment")) << l->text().toStdString();

    // Help → Diagnostics: one action each; the dialog mirrors them as buttons.
    for (const char* name : {"action.diag.show", "action.diag.worker", "action.diag.exportArrow", "action.diag.summarize"})
        ASSERT_NE(w.findChild<QAction*>(name), nullptr) << name;
    ASSERT_NE(w.diagnostics(), nullptr);
    EXPECT_FALSE(w.diagnostics()->isVisible());
    w.findChild<QAction*>("action.diag.show")->trigger();
    EXPECT_TRUE(w.diagnostics()->isVisible());
    EXPECT_TRUE(w.diagnostics()->environmentText().contains("DuckDB"));
    EXPECT_TRUE(w.diagnostics()->environmentText().contains("Arrow"));
    for (const char* name : {"action.diag.worker", "action.diag.exportArrow", "action.diag.summarize"}) {
        auto* b = w.diagnostics()->findChild<QPushButton*>(QStringLiteral("diag.") + name);
        ASSERT_NE(b, nullptr) << name;
        EXPECT_EQ(b->isEnabled(), w.findChild<QAction*>(name)->isEnabled()) << name;
    }
    // The worker action is enabled only when the worker can start; the fixture configures none.
    QAction* worker = w.findChild<QAction*>("action.diag.worker");
    EXPECT_EQ(worker->isEnabled(), w.diagnostics()->workerAvailable());
    if (!worker->isEnabled()) EXPECT_FALSE(worker->toolTip().isEmpty());

    // The proofs still work from their new place: no dataset selected → a status message, no job.
    QSignalSpy status(w.dataPage(), &DataPage::statusMessage);
    w.findChild<QAction*>("action.diag.exportArrow")->trigger();
    ASSERT_EQ(status.count(), 1);
    EXPECT_TRUE(status.at(0).at(0).toString().contains("Select a dataset"));
}

// ---------------------------------------------------------------- theme + icon set (Phase 0.6)
namespace {
// Average colour of the opaque pixels of an icon rendered at 24 px.
QColor inkOf(const QIcon& icon) {
    const QImage img = icon.pixmap(24, 24).toImage().convertToFormat(QImage::Format_ARGB32);
    long r = 0, g = 0, b = 0, n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() < 200) continue;
            r += c.red(); g += c.green(); b += c.blue(); ++n;
        }
    return n ? QColor(int(r / n), int(g / n), int(b / n)) : QColor();
}
}  // namespace

// Owner decision 2026-12-01: a violet frame around a light workspace by default; both are saved per user.
TEST_F(UiFixture, WorkspaceAndFrameAreSeparateAndRemembered) {
    test::TempDir dir("theme");
    services.layoutFile = dir / "layout.ini";
    {
        QSettings old(QString::fromStdWString((dir / "layout.ini").wstring()), QSettings::IniFormat);
        old.setValue("ui/theme", "dark");  // older versions: dark was the default, not a choice
    }
    {
        MainWindow w(services);
        EXPECT_EQ(currentAppearance(), theme::Appearance{});
        EXPECT_EQ(currentAppearance().frame, theme::FrameTheme::VioletSky);
        EXPECT_FALSE(isDarkTheme());
        EXPECT_TRUE(w.findChild<QAction*>("action.theme.light")->isChecked());
        EXPECT_EQ(QApplication::palette().color(QPalette::Window), QColor("#F5F3FF"));

        w.findChild<QAction*>("action.theme.dark")->trigger();
        EXPECT_TRUE(isDarkTheme());
        EXPECT_EQ(currentThemeMode(), ThemeMode::Dark);
        EXPECT_EQ(currentAppearance().frame, theme::FrameTheme::VioletSky) << "the frame stays";
        EXPECT_LT(QApplication::palette().color(QPalette::Window).lightness(), 80);
        EXPECT_GT(QApplication::palette().color(QPalette::WindowText).lightness(), 180);
        // Icons re-tint to the light text colour of the dark workspace.
        QAction* imp = w.findChild<QAction*>("action.import");
        EXPECT_GT(inkOf(imp->icon()).lightness(), 160);
        w.findChild<QAction*>("action.theme.light")->trigger();
        EXPECT_FALSE(isDarkTheme());
        EXPECT_LT(inkOf(imp->icon()).lightness(), 90);

        theme::Appearance a;
        a.frame = theme::FrameTheme::Dark;
        a.workspaceDark = true;
        w.setAppearance(a);
        EXPECT_TRUE(w.findChild<QAction*>("action.theme.dark")->isChecked());
    }
    {
        MainWindow w(services);  // the saved choice is restored
        EXPECT_EQ(currentAppearance().frame, theme::FrameTheme::Dark);
        EXPECT_TRUE(isDarkTheme());
        EXPECT_TRUE(w.findChild<QAction*>("action.theme.dark")->isChecked());
        w.setAppearance({});  // leave the process in the default appearance for later tests
    }
    {
        QSettings s(QString::fromStdWString((dir / "layout.ini").wstring()), QSettings::IniFormat);
        s.setValue("appearance/frame", "nonsense");
        s.setValue("appearance/workspace", 5);
        EXPECT_EQ(loadAppearance(s), theme::Appearance{}) << "unknown values give the default";
    }
}

// The test display knows the bundled fonts only: Segoe UI has to be loaded from Windows.
void loadSegoeUi() {
    for (const char* file : {"segoeui.ttf", "seguisb.ttf", "segoeuib.ttf"})
        QFontDatabase::addApplicationFont(qEnvironmentVariable("SystemRoot", "C:/Windows") + "/Fonts/" + file);
}

// Settings > Appearance: every change shows at once; Cancel brings the old appearance back, OK saves it.
TEST_F(UiFixture, AppearanceDialogPreviewsCancelsAndSaves) {
    test::TempDir dir("appearance");
    services.layoutFile = dir / "layout.ini";
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    const auto saved = [&] {
        QSettings s(QString::fromStdWString((dir / "layout.ini").wstring()), QSettings::IniFormat);
        return loadAppearance(s);
    };
    {
        MainWindow w(services);
        w.show();
        ASSERT_NE(w.findChild<QAction*>("action.settings.appearance"), nullptr);
        const auto pick = [](AppearanceDialog* dlg, const char* name, const char* text) {
            auto* box = dlg->findChild<QComboBox*>(name);
            ASSERT_NE(box, nullptr) << name;
            const int i = box->findText(QString::fromUtf8(text));
            ASSERT_GE(i, 0) << text;
            box->setCurrentIndex(i);
        };
        QPointer<AppearanceDialog> dlg = w.showAppearance();
        EXPECT_EQ(dlg->appearance(), theme::Appearance{});
        EXPECT_EQ(dlg->findChild<QComboBox*>("appearance.size")->count(), 6);
        EXPECT_EQ(dlg->findChild<QComboBox*>("appearance.font")->count(), 4);
        pick(dlg, "appearance.frame", "Dark");
        EXPECT_EQ(currentAppearance().frame, theme::FrameTheme::Dark) << "shown at once";
        pick(dlg, "appearance.workspace", "Dark");
        EXPECT_EQ(QApplication::palette().color(QPalette::Window), theme::colors(true).bg);
        pick(dlg, "appearance.font", "Roboto");
        EXPECT_EQ(QApplication::font().family(), "Roboto");
        pick(dlg, "appearance.size", "16 pt");
        EXPECT_EQ(QApplication::font().pixelSize(), 21);
        pick(dlg, "appearance.numbers", "Same as the app");
        QTableView grid;
        grid.ensurePolished();
        EXPECT_EQ(grid.font().family(), "Roboto");
        const int rowBefore = w.dataPage()->findChild<QTableView*>()->verticalHeader()->defaultSectionSize();
        pick(dlg, "appearance.density", "Compact");
        EXPECT_LT(w.dataPage()->findChild<QTableView*>()->verticalHeader()->defaultSectionSize(), rowBefore);
        EXPECT_EQ(saved(), theme::Appearance{}) << "nothing is saved before OK";
        dlg->reject();
        EXPECT_EQ(currentAppearance(), theme::Appearance{}) << "Cancel brings the old appearance back";
        EXPECT_EQ(QApplication::font().family(), "Inter");
        EXPECT_EQ(saved(), theme::Appearance{});

        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        dlg = w.showAppearance();
        pick(dlg, "appearance.frame", "Light");
        pick(dlg, "appearance.workspace", "Dark");
        pick(dlg, "appearance.font", "Source Sans 3");
        pick(dlg, "appearance.size", "13 pt");
        pick(dlg, "appearance.numbers", "Same as the app");
        pick(dlg, "appearance.density", "Compact");
        const theme::Appearance chosen = dlg->appearance();
        EXPECT_EQ(chosen, (theme::Appearance{theme::FrameTheme::Light, true, theme::UiFont::SourceSans3, 13, false, theme::Density::Compact}));
        dlg->accept();
        EXPECT_EQ(saved(), chosen);
        EXPECT_EQ(currentAppearance(), chosen);
    }
    applyAppearance(*app, {});
    {
        MainWindow w(services);  // the next start
        EXPECT_EQ(currentAppearance(), (theme::Appearance{theme::FrameTheme::Light, true, theme::UiFont::SourceSans3, 13, false, theme::Density::Compact}));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QPointer<AppearanceDialog> dlg = w.showAppearance();
        dlg->findChild<QPushButton*>("appearance.reset")->click();
        EXPECT_EQ(currentAppearance(), theme::Appearance{}) << "the defaults show at once, too";
        dlg->accept();
        EXPECT_EQ(saved(), theme::Appearance{});
        w.setTheme(ThemeMode::Dark);  // the quick switch in the View menu keeps the rest
        EXPECT_TRUE(saved().workspaceDark);
        EXPECT_EQ(saved().font, theme::UiFont::Inter);
    }
    QSettings s(QString::fromStdWString((dir / "layout.ini").wstring()), QSettings::IniFormat);
    for (const QVariant& bad : {QVariant(10), QVariant(17), QVariant(-5), QVariant("x"), QVariant()}) {
        s.setValue("appearance/size_pt", bad);
        s.setValue("appearance/font", "Comic Sans");
        s.setValue("appearance/density", 7);
        s.setValue("appearance/numbers", "nonsense");
        theme::Appearance dark;
        dark.workspaceDark = true;
        EXPECT_EQ(loadAppearance(s), dark) << bad.toString().toStdString();
    }
    applyAppearance(*app, {});
}

// Digits line up in every font (tables, tiles, test results), also when tables use the font of the app.
TEST_F(UiFixture, DigitsHaveOneWidthInEveryFont) {
    loadSegoeUi();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    for (theme::UiFont font : theme::allUiFonts()) {
        for (bool mono : {true, false}) {
            theme::Appearance a;
            a.font = font;
            a.monoNumbers = mono;
            applyAppearance(*app, a);
            SCOPED_TRACE(theme::familyOf(font).toStdString() + (mono ? ", mono numbers" : ""));
            if (!QFontDatabase::hasFamily(theme::familyOf(font))) {
                EXPECT_EQ(font, theme::UiFont::SegoeUi) << "a bundled font is missing";
                continue;
            }
            QTableView grid;
            QTableWidget table;
            QLabel label, big;
            big.setObjectName("bigNumber");
            for (QWidget* widget : std::initializer_list<QWidget*>{&grid, &table, &label, &big}) {
                widget->ensurePolished();
                const QFontMetricsF fm(widget->font());
                for (char d = '0'; d <= '9'; ++d)
                    EXPECT_NEAR(fm.horizontalAdvance(QString(8, QLatin1Char(d))), fm.horizontalAdvance(QString(8, QLatin1Char('0'))), 0.01)
                        << widget->metaObject()->className() << " " << widget->objectName().toStdString() << " digit " << d;
            }
            EXPECT_EQ(QFontInfo(label.font()).family(), theme::familyOf(font)) << "the font is really used";
            EXPECT_EQ(QFontInfo(grid.font()).family(), mono ? QStringLiteral("JetBrains Mono") : theme::familyOf(font));
        }
    }
    applyAppearance(*app, {});
}

// Every font, size and density: the window still fits a 1366 x 768 screen, the labels of the rail fit their
// buttons, and no suggestion card is cut off.
TEST_F(UiFixture, NothingIsCutOffAtAnySize) {
    loadSegoeUi();
    test::TempDir dir("sizes");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    MainWindow w(services);
    w.resize(1366, 768);
    w.show();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && controller->activeCount() == 0 && w.suggestions()->findChild<QFrame*>("suggestionCard"); }, 60000));
    for (ChartKind kind : {ChartKind::TimeSeries, ChartKind::Histogram}) {  // charts need more space than the empty page
        ChartView* chart = w.explorePage()->addChart(kind, "pressure_bar");
        ASSERT_NE(chart, nullptr);
        ASSERT_TRUE(waitFor([&] { return !chart->isBusy() && chart->lastRenderMs() > 0; }, 20000));
    }
    for (theme::UiFont font : theme::allUiFonts()) {
        for (int pt : {theme::kMinPt, 13, theme::kMaxPt}) {
            for (theme::Density density : {theme::Density::Comfortable, theme::Density::Compact}) {
                theme::Appearance a;
                a.font = font;
                a.basePt = pt;
                a.density = density;
                applyAppearance(*app, a);
                SCOPED_TRACE(theme::familyOf(font).toStdString() + ", " + std::to_string(pt) + " pt, density " + std::to_string(int(density)));
                const QPushButton* command = w.findChild<QPushButton*>("commandField");
                const QLabel* shortcut = command->findChild<QLabel*>();
                QCoreApplication::processEvents();
                EXPECT_LE(40 + QFontMetrics(command->font()).horizontalAdvance(command->text()), shortcut->x()) << "Ctrl Shift P covers the text";
                EXPECT_GE(shortcut->width(), shortcut->sizeHint().width());
                // the title of a dock is drawn in the chosen size: the height of its text in the picture
                {
                    QDockWidget* d = w.dock(MainWindow::kSuggestionsDock);
                    w.showStage(WorkflowRail::Stage::Quality);
                    QCoreApplication::processEvents();
                    const QImage img = d->grab(QRect(0, 0, 100, d->widget()->y())).toImage();
                    const QColor bg = theme::frameColors(a.frame).rail;
                    int top = img.height(), bottom = -1;
                    for (int y = 0; y < img.height(); ++y)
                        for (int x = 0; x < img.width(); ++x)
                            if (theme::contrastRatio(img.pixelColor(x, y), bg) > 3) top = std::min(top, y), bottom = std::max(bottom, y);
                    EXPECT_GE(bottom - top + 1, theme::sizes(a).small * 3 / 4) << "dock title";
                    EXPECT_LT(bottom, img.height() - 1) << "dock title cut off";
                }
                for (int i = 0; i < WorkflowRail::kStageCount; ++i) {
                    const auto stage = static_cast<WorkflowRail::Stage>(i);
                    QToolButton* b = w.workflow()->button(stage);
                    QFont f = b->font();
                    f.setWeight(QFont::DemiBold);  // as the active item
                    EXPECT_LE(QFontMetrics(f).horizontalAdvance(b->text()), b->width() - 6) << b->text().toStdString();
                    if (!w.pageFor(stage)) continue;
                    w.showStage(stage);
                    QCoreApplication::processEvents();
                    EXPECT_LE(w.minimumSizeHint().width(), 1366) << WorkflowRail::stageName(stage).toStdString();
                    EXPECT_LE(w.minimumSizeHint().height(), 768) << WorkflowRail::stageName(stage).toStdString();
                    EXPECT_EQ(w.size(), QSize(1366, 768)) << WorkflowRail::stageName(stage).toStdString();
                    EXPECT_LE(w.statusBar()->geometry().bottom(), w.height()) << WorkflowRail::stageName(stage).toStdString();
                }
                w.showStage(WorkflowRail::Stage::Quality);
                QCoreApplication::processEvents();
                auto* scroll = w.suggestions()->findChild<QScrollArea*>();
                ASSERT_NE(scroll, nullptr);
                int cards = 0;
                for (QFrame* card : scroll->widget()->findChildren<QFrame*>("suggestionCard")) {
                    if (!card->isVisible()) continue;
                    ++cards;
                    EXPECT_LE(card->mapTo(scroll->viewport(), QPoint(card->width(), 0)).x(), scroll->viewport()->width());
                    for (QPushButton* b : card->findChildren<QPushButton*>()) {
                        if (!b->isVisible()) continue;
                        EXPECT_LE(b->mapTo(card, QPoint(b->width(), 0)).x(), card->width()) << b->text().toStdString();
                        EXPECT_LE(b->mapTo(card, QPoint(0, b->height())).y(), card->height()) << b->text().toStdString();
                        EXPECT_GE(b->width(), b->minimumSizeHint().width()) << b->text().toStdString();
                    }
                }
                EXPECT_GT(cards, 0);
            }
        }
    }
    applyAppearance(*app, {});
}

// What the user really sees, for every frame and workspace: the colours of the parts and of their icons.
TEST_F(UiFixture, EveryFrameAndWorkspaceIsPaintedWithItsOwnColours) {
    test::TempDir dir("frames");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    w.showStage(WorkflowRail::Stage::Quality);  // with docks
    QCoreApplication::processEvents();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    for (theme::FrameTheme frame : {theme::FrameTheme::VioletSky, theme::FrameTheme::Light, theme::FrameTheme::Dark}) {
        for (bool dark : {false, true}) {
            SCOPED_TRACE(testing::Message() << "frame " << int(frame) << (dark ? ", dark workspace" : ", light workspace"));
            theme::Appearance a;
            a.frame = frame;
            a.workspaceDark = dark;
            applyAppearance(*app, a);
            QCoreApplication::processEvents();
            const theme::FrameTokens& f = theme::frameColors(frame);
            const QImage shot = w.grab().toImage();
            const auto at = [&](const QWidget* part, QPoint p) { return shot.pixelColor(part->mapTo(&w, p) * shot.devicePixelRatio()); };
            EXPECT_EQ(at(w.menuBar(), {w.menuBar()->width() / 2, 3}), f.header);
            EXPECT_EQ(at(w.statusBar(), {w.statusBar()->width() / 2, w.statusBar()->height() - 3}), f.header);
            EXPECT_EQ(at(w.workflow(), {w.workflow()->width() / 2, w.workflow()->height() - 5}), f.rail);
            int docks = 0;
            for (QDockWidget* d : w.findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
                if (!d->isVisible() || d->visibleRegion().isEmpty()) continue;
                auto* close = d->findChild<QAbstractButton*>("qt_dockwidget_closebutton");
                ASSERT_NE(close, nullptr);
                if (!close->isVisible()) continue;
                ++docks;
                EXPECT_EQ(at(d, {d->width() / 2, close->geometry().center().y()}), f.rail) << d->windowTitle().toStdString();
                for (const char* name : {"qt_dockwidget_closebutton", "qt_dockwidget_floatbutton"})
                    EXPECT_GE(theme::contrastRatio(inkOf(d->findChild<QAbstractButton*>(name)->icon()), f.rail), 4.5) << name;
            }
            EXPECT_GT(docks, 0);
            QToolButton* active = w.workflow()->button(WorkflowRail::Stage::Quality);
            EXPECT_TRUE(active->isChecked());
            EXPECT_EQ(at(active, {active->width() / 2, 6}), f.active);
            EXPECT_GE(theme::contrastRatio(inkOf(active->icon()), f.active), 4.5);
            for (auto stage : {WorkflowRail::Stage::Start, WorkflowRail::Stage::Explore, WorkflowRail::Stage::Model})
                EXPECT_GE(theme::contrastRatio(inkOf(w.workflow()->button(stage)->icon()), f.rail), 4.5) << int(stage);
            EXPECT_GE(theme::contrastRatio(inkOf(w.commandField()->icon()), f.rail), 4.5);
            // another page: the old item gets its normal icon back
            w.showStage(WorkflowRail::Stage::Start);
            EXPECT_GE(theme::contrastRatio(inkOf(active->icon()), f.rail), 4.5);
            w.showStage(WorkflowRail::Stage::Quality);
            QCoreApplication::processEvents();
            // the workspace keeps its own colours whatever the frame is
            EXPECT_EQ(QApplication::palette().color(QPalette::Window), theme::colors(dark).bg);
            EXPECT_EQ(QApplication::palette().color(QPalette::Text), theme::colors(dark).text);
        }
    }
    applyAppearance(*app, {});
}

// ---------------------------------------------------------------- design system (docs/DESIGN_SYSTEM.md)
TEST_F(UiFixture, DesignTokensMeetContrastAndAreTheOnlyColourSource) {
    for (bool dark : {true, false}) {
        for (const auto& pair : theme::textPairs(dark)) {
            const double r = theme::contrastRatio(pair.fgColor, pair.bgColor);
            EXPECT_GE(r, 4.5) << (dark ? "dark " : "light ") << pair.fg << " on " << pair.bg << " = " << r;
        }
        for (theme::FrameTheme frame : {theme::FrameTheme::VioletSky, theme::FrameTheme::Light, theme::FrameTheme::Dark}) {
            for (const auto& pair : theme::frameTextPairs(frame)) {
                const double r = theme::contrastRatio(pair.fgColor, pair.bgColor);
                EXPECT_GE(r, 4.5) << "frame " << int(frame) << ": " << pair.fg << " on " << pair.bg << " = " << r;
            }
            for (const auto& pair : theme::frameMarkPairs(frame)) {
                const double r = theme::contrastRatio(pair.fgColor, pair.bgColor);
                EXPECT_GE(r, 3.0) << "frame " << int(frame) << ": " << pair.fg << " on " << pair.bg << " = " << r;
            }
            theme::Appearance a;
            a.frame = frame;
            a.workspaceDark = dark;
            const QString qss = theme::styleSheet(a);
            EXPECT_FALSE(qss.contains(QRegularExpression("%[A-Z_]+"))) << "unfilled token in the style sheet";
            EXPECT_FALSE(qss.contains("blur", Qt::CaseInsensitive));
        }
        const auto& chart = theme::chartPalette(dark);
        QSet<QRgb> distinct;
        for (const QColor& c : chart) distinct.insert(c.rgb());
        EXPECT_EQ(distinct.size(), 7);
    }
    EXPECT_EQ(theme::colors(true).bg, QColor("#0E0B1A"));
    EXPECT_EQ(theme::colors(false).primary, QColor("#6D28D9"));
    // the owner's values (2026-12-01)
    const auto& violet = theme::frameColors(theme::FrameTheme::VioletSky);
    EXPECT_EQ(violet.header, QColor("#2E1065"));
    EXPECT_EQ(violet.rail, QColor("#3B1A80"));
    for (const QColor& c : {violet.active, violet.focus}) EXPECT_EQ(c, QColor("#0EA5E9"));
    const auto& light = theme::colors(false);
    EXPECT_EQ(light.bg, QColor("#F5F3FF"));
    for (const QColor& c : {light.surface, light.elevated}) EXPECT_EQ(c, QColor("#FFFFFF"));
    EXPECT_EQ(light.border, QColor("#E4E2F0"));
    EXPECT_EQ(light.text, QColor("#1E1B2E"));
    EXPECT_EQ(light.muted, QColor("#625E78"));
    // Sky 500 is a fill only: never the light accent text colour, never text on it in white.
    EXPECT_NE(theme::colors(false).accentText, QColor("#0EA5E9"));

    // No colour literals in src/ui outside the token module (and no blur effect anywhere).
    const std::filesystem::path src = std::filesystem::path(EDA_SCHEMAS_DIR_DEFAULT).parent_path() / "src" / "ui";
    const QRegularExpression literal(R"(#[0-9A-Fa-f]{6}\b|color:\s*#[0-9A-Fa-f]{3}\b|QColor\(\s*\d|Qt::(red|green|blue|yellow|gray|darkGray)\b)");
    int files = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(src)) {
        const auto ext = e.path().extension().string();
        if (ext != ".cpp" && ext != ".h") continue;
        ++files;
        QFile f(QString::fromStdWString(e.path().wstring()));
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(f.readAll());
        EXPECT_FALSE(text.contains("QGraphicsBlurEffect")) << e.path().string();
        if (e.path().parent_path().filename() == "theme") continue;
        EXPECT_FALSE(text.contains(literal)) << "colour literal in " << e.path().string();
    }
    EXPECT_GT(files, 20);
}

TEST_F(UiFixture, BundledFontsAreRegisteredWithTabularNumerals) {
    const QStringList fams = theme::loadFonts();
    for (const char* f : {"Inter", "JetBrains Mono", "Space Grotesk", "Roboto", "Source Sans 3"}) EXPECT_TRUE(fams.contains(f)) << f << " in " << fams.join(", ").toStdString();
    const QFont ui = theme::uiFont();
    EXPECT_EQ(ui.family(), "Inter");
    EXPECT_EQ(ui.featureValue(QFont::Tag("tnum")), 1u);
    EXPECT_EQ(theme::monoFont().family(), "JetBrains Mono");
    EXPECT_TRUE(QFile::exists(":/fonts/LICENSE-Inter.txt"));
    EXPECT_TRUE(QFile::exists(":/fonts/OFL-JetBrainsMono.txt"));
    EXPECT_TRUE(QFile::exists(":/fonts/OFL-SpaceGrotesk.txt"));
    EXPECT_TRUE(QFile::exists(":/fonts/OFL-SourceSans3.txt"));
    QFile roboto(":/fonts/LICENSE-Roboto.txt");
    ASSERT_TRUE(roboto.open(QIODevice::ReadOnly));
    EXPECT_TRUE(roboto.readAll().contains("Apache License"));
    // v0.1.1 (owner's item 1): the families must really be in the font database, not just registered
    EXPECT_TRUE(theme::missingFonts().isEmpty()) << "missing: " << theme::missingFonts().join(", ").toStdString();
    for (const char* f : {"Inter", "JetBrains Mono", "Space Grotesk"}) EXPECT_TRUE(QFontDatabase::families().contains(f)) << f;
    // Space Grotesk only for the app name and page titles (24 px, through the app style sheet)
    applyTheme(*qobject_cast<QApplication*>(QCoreApplication::instance()), ThemeMode::Dark);
    EXPECT_EQ(theme::sizes({}).title, 24);
    EXPECT_EQ(theme::sizes({}).body, 15) << "11 pt";
    QLabel title("Overview");
    title.setObjectName("pageTitle");
    title.ensurePolished();
    EXPECT_EQ(title.font().family(), "Space Grotesk");
    EXPECT_EQ(title.font().pixelSize(), 24);
    QLabel app("EDA Workbench");
    app.setObjectName("appName");
    app.ensurePolished();
    EXPECT_EQ(app.font().family(), "Space Grotesk");
    QLabel big("12,345");
    big.setObjectName("bigNumber");
    big.ensurePolished();
    EXPECT_EQ(big.font().family(), "Inter");
}

// v0.1.1 (owner's items 2, 3, 5, 10): one primary (violet) button per view, links in sky, the header
// (app name, project chip, Ctrl Shift P field) and a friendly status bar; technical numbers live in
// Help > Diagnostics.
TEST_F(UiFixture, OnePrimaryButtonPerViewHeaderAndFriendlyStatusBar) {
    test::TempDir dir("polish");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    services.resourceProfile = "low-spec";
    MainWindow w(services);
    w.show();
    QCoreApplication::processEvents();
    const auto primaries = [&] {
        int n = 0;
        for (QPushButton* b : w.findChildren<QPushButton*>())
            if (b->isVisibleTo(&w) && (b->property("primary").toBool() || b->isDefault())) ++n;
        return n;
    };
    for (int i = 0; i < WorkflowRail::kStageCount; ++i) {
        const auto stage = static_cast<WorkflowRail::Stage>(i);
        if (!w.pageFor(stage)) continue;
        w.showStage(stage);
        QCoreApplication::processEvents();
        EXPECT_LE(primaries(), 1) << WorkflowRail::stageName(stage).toStdString();
    }
    w.showStage(WorkflowRail::Stage::Start);
    EXPECT_EQ(primaries(), 1);
    // colour roles: links are sky (accent text), primary is violet
    const auto& t = theme::colors(isDarkTheme());
    EXPECT_EQ(QApplication::palette().color(QPalette::Link), t.accentText);

    // header
    ASSERT_NE(w.menuBar()->cornerWidget(Qt::TopLeftCorner), nullptr);
    EXPECT_EQ(w.menuBar()->cornerWidget(Qt::TopLeftCorner)->objectName(), "appName");
    ASSERT_NE(w.projectChip(), nullptr);
    EXPECT_EQ(w.projectChip()->text(), QStringLiteral("No project"));
    ASSERT_NE(w.commandField(), nullptr);
    EXPECT_TRUE(w.commandField()->findChild<QLabel*>()->text().contains(QStringLiteral("Ctrl Shift P")));
    w.commandField()->click();
    ASSERT_NE(w.commandPalette(), nullptr);
    EXPECT_TRUE(w.commandPalette()->isVisible());
    w.commandPalette()->hide();
    ASSERT_TRUE(w.newProject(dir / "Farm.edaproj", "Farm"));
    EXPECT_EQ(w.projectChip()->text(), QStringLiteral("Farm"));

    // status bar: friendly words only
    const QString status = w.statusText();
    for (const char* word : {"Ready", "Offline", "Farm", "theme", "Low-spec mode"})
        EXPECT_TRUE(status.contains(QString::fromUtf8(word))) << word << " in " << status.toStdString();
    for (const char* dev : {"RSS", "DuckDB", "p95", "workspace", "\\"})
        EXPECT_FALSE(status.contains(QString::fromUtf8(dev))) << dev << " in " << status.toStdString();
    for (QLabel* l : w.statusBar()->findChildren<QLabel*>())
        EXPECT_FALSE(l->text().contains("RSS") || l->text().contains("DuckDB")) << l->text().toStdString();
    EXPECT_FALSE(w.statusBar()->isSizeGripEnabled());
    // ... and the numbers in Diagnostics
    QSignalSpy sampled(w.metrics(), &MetricsMonitor::sampled);
    ASSERT_TRUE(sampled.wait(5000));
    EXPECT_TRUE(w.diagnostics()->metricsText().contains("RSS"));
    EXPECT_TRUE(w.diagnostics()->metricsText().contains("low-spec"));
}

// Project settings: time zone (turns the DST check on), a role and optional limits for every column,
// and the Energy pack, off by default (ADR-015). Saved in the project, used by the checks and charts.
TEST_F(UiFixture, ProjectSettingsAreSavedAndUsedByTheChecksAndCharts) {
    using data::rules::ColumnRole;
    test::TempDir dir("settings");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Farm.edaproj";
    const data::DatasetInfo ds = info("scada", 1000, {{"ts", "TIMESTAMP"}, {"wtg", "VARCHAR"}, {"note", "VARCHAR"}, {"temp", "DOUBLE"},
                                                      {"ws_avg", "DOUBLE"}, {"grid_kw", "DOUBLE"}, {"nacelle_dir", "DOUBLE"}});
    const auto choose = [](QComboBox* box, const char* data) {
        ASSERT_NE(box, nullptr);
        const int i = box->findData(QString::fromLatin1(data));
        ASSERT_GE(i, 0) << data;
        box->setCurrentIndex(i);
    };
    const auto xy = [](ChartView* v) {
        return std::pair{v->findChild<QComboBox*>("densX")->currentText(), v->findChild<QComboBox*>("densY")->currentText()};
    };
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Farm"));
        // every column starts as "Automatic (detected role)" and can be changed to a role its type allows
        ProjectSettingsDialog dlg(w.analysisSettings(), ds, nullptr, &w);
        EXPECT_EQ(dlg.columnTable()->rowCount(), 7);
        EXPECT_EQ(dlg.roleBox("ts")->currentText(), QStringLiteral("Automatic (Timestamp)"));
        EXPECT_EQ(dlg.roleBox("wtg")->currentText(), QStringLiteral("Automatic (Group / entity)"));
        EXPECT_EQ(dlg.roleBox("temp")->currentText(), QStringLiteral("Automatic (Measure)"));
        EXPECT_EQ(dlg.roleBox("temp")->findData("timestamp"), -1);
        EXPECT_EQ(dlg.roleBox("wtg")->findData("measure"), -1);
        EXPECT_EQ(dlg.minEdit("wtg"), nullptr) << "limits are for numbers";
        // nothing is chosen yet: saving changes nothing
        EXPECT_TRUE(dlg.settings().roles.empty() && dlg.settings().limits.empty() && dlg.settings().textColumns.empty());
        choose(dlg.roleBox("grid_kw"), "target");
        choose(dlg.roleBox("note"), "text");
        dlg.minEdit("temp")->setText(QLocale().toString(-30.5));
        // the Energy pack is off and shows no options until it is switched on
        EnergyPackSettings* pack = dlg.energyPack();
        EXPECT_FALSE(pack->enabledBox()->isChecked());
        EXPECT_TRUE(pack->ratedBox()->parentWidget()->isHidden());
        const int zi = dlg.timeZoneBox()->findData("Europe/London");
        ASSERT_GE(zi, 0);
        dlg.timeZoneBox()->setCurrentIndex(zi);
        w.applyAnalysisSettings(dlg.settings());
        EXPECT_EQ(w.analysisSettings().roles, (data::rules::RoleOverrides{{"grid_kw", ColumnRole::Target}}));
        EXPECT_TRUE(w.dataPage()->headerCards()->isTextColumn("note")) << "the same list as the header menu";
        // the checks get the roles, the limits and the DST transitions of the zone
        auto o = w.suggestions()->effectiveOptions();
        EXPECT_EQ(o.roles.at("grid_kw"), ColumnRole::Target);
        EXPECT_EQ(o.roles.at("note"), ColumnRole::Text);
        EXPECT_EQ(o.limits.at("temp").first, -30.5);
        EXPECT_TRUE(std::isinf(o.limits.at("temp").second));
        EXPECT_FALSE(o.energy.enabled);
        EXPECT_GE(o.dstSpring.size(), 40u);  // one spring and one autumn change a year, 1990-2040
        EXPECT_GE(o.dstAutumn.size(), 40u);
        for (const auto& [a, b] : o.dstSpring) EXPECT_EQ(b - a, 3600.0);
        // 2021-03-28 01:00 local (UTC+0) jumps to 02:00: the hour 01:00-02:00 does not exist
        const double spring2021 = 1616893200.0;  // 2021-03-28T01:00:00 as a naive local reading
        EXPECT_TRUE(std::any_of(o.dstSpring.begin(), o.dstSpring.end(), [&](const auto& p) { return p.first == spring2021; }));
        // without the pack a scatter chart starts with the first two measures
        w.explorePage()->setDataset(ds);
        ChartView* v = w.explorePage()->addChart(ChartKind::Density);
        ASSERT_NE(v, nullptr);
        EXPECT_EQ(xy(v), std::pair(QStringLiteral("temp"), QStringLiteral("ws_avg")));
        EXPECT_EQ(w.chartPanel()->chart(), v) << "the chart dock follows the current chart";

        // with the pack on, its columns are used
        ProjectSettingsDialog again(w.analysisSettings(), ds, nullptr, &w);
        EXPECT_EQ(again.roleBox("grid_kw")->currentData().toString(), QStringLiteral("target"));
        EXPECT_EQ(again.roleBox("note")->currentData().toString(), QStringLiteral("text"));
        EXPECT_EQ(QLocale().toDouble(again.minEdit("temp")->text()), -30.5);
        pack = again.energyPack();
        EXPECT_EQ(pack->ratedBox()->text(), QStringLiteral("Estimate from the data"));
        pack->enabledBox()->setChecked(true);
        EXPECT_FALSE(pack->ratedBox()->parentWidget()->isHidden());
        choose(pack->columnBox(EnergyPackSettings::WindSpeed), "ws_avg");
        choose(pack->columnBox(EnergyPackSettings::Power), "grid_kw");
        choose(pack->columnBox(EnergyPackSettings::Direction), "nacelle_dir");
        pack->ratedBox()->setValue(2050);
        w.applyAnalysisSettings(again.settings());
        o = w.suggestions()->effectiveOptions();
        EXPECT_TRUE(o.energy.enabled);
        EXPECT_EQ(o.energy.wind, "ws_avg");
        EXPECT_EQ(o.energy.ratedKw, 2050.0);
        v = w.explorePage()->addChart(ChartKind::Density);
        ASSERT_NE(v, nullptr);
        EXPECT_EQ(xy(v), std::pair(QStringLiteral("ws_avg"), QStringLiteral("grid_kw")));
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        const AnalysisSettings& a = w.analysisSettings();
        EXPECT_EQ(a.roles, (data::rules::RoleOverrides{{"grid_kw", ColumnRole::Target}}));
        EXPECT_EQ(a.limits.at("temp").first, -30.5);
        EXPECT_TRUE(std::isinf(a.limits.at("temp").second));
        EXPECT_EQ(a.textColumns, (std::set<std::string>{"note"}));
        EXPECT_TRUE(a.energy.enabled);
        EXPECT_EQ(a.energy.direction, "nacelle_dir");
        EXPECT_EQ(a.energy.ratedKw, 2050.0);
        EXPECT_EQ(a.timeZone, QStringLiteral("Europe/London"));
        EXPECT_EQ(w.project()->info().settings.at("time_zone"), "Europe/London");
        w.closeProject();
        EXPECT_TRUE(w.analysisSettings().timeZone.isEmpty()) << "settings belong to the project";
        EXPECT_FALSE(w.analysisSettings().energy.enabled);
    }
    {  // a v0.1.1 project: time and group carry over; its domain columns are kept but the pack stays off
        const auto old = dir / "Old.edaproj";
        {
            auto s = project::ProjectSession::create(old, "Old", "0.1.1");
            ASSERT_TRUE(s.isOk()) << s.status().toString();
            for (const auto& [k, v] : std::map<std::string, std::string>{
                     {"role.timestamp", "ts"}, {"role.turbine", "note"}, {"role.power", "grid_kw"}, {"rated_power_kw", "2050"}})
                ASSERT_TRUE((*s)->setSetting(k, v).isOk());
        }
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(old));
        EXPECT_EQ(w.analysisSettings().roles, (data::rules::RoleOverrides{{"note", ColumnRole::Group}, {"ts", ColumnRole::Timestamp}}));
        EXPECT_FALSE(w.analysisSettings().energy.enabled);
        EXPECT_EQ(w.analysisSettings().energy.power, "grid_kw");
    }
    EXPECT_TRUE(dstWindows(QStringLiteral("UTC")).first.empty());
    EXPECT_TRUE(dstWindows(QString()).first.empty());
}

TEST_F(UiFixture, MotionFollowsTheWindowsAnimationSetting) {
    theme::setMotionOverride(0);  // "Show animations" off
    {
        motion::Skeleton sk;
        EXPECT_FALSE(sk.isAnimating());
        QWidget card;
        motion::fadeIn(&card);
        EXPECT_EQ(card.graphicsEffect(), nullptr);  // end state at once
        QWidget panel;
        panel.setVisible(true);
        motion::slide(&panel, false);
        EXPECT_FALSE(panel.isVisible());
    }
    theme::setMotionOverride(1);
    {
        motion::Skeleton sk;
        EXPECT_TRUE(sk.isAnimating());
        QWidget card;
        motion::fadeIn(&card, 120);
        EXPECT_NE(card.graphicsEffect(), nullptr);
        ASSERT_TRUE(waitFor([&] { return card.graphicsEffect() == nullptr; }, 2000));  // removed when done
    }
    theme::setMotionOverride(-1);
}

// v1.5 L9: applyAppearance takes the old style sheet away before it sets the new one (half the time). The window must
// look exactly as after Qt's own replacement of one sheet by another, which restyles everything again.
TEST_F(UiFixture, AThemeSwitchLooksLikeAFullRestyle) {
    test::TempDir dir("ds-same");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    QCoreApplication::processEvents();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    ASSERT_NE(app, nullptr);
    const std::vector<theme::Appearance> looks = {
        theme::Appearance{theme::FrameTheme::Dark, true, theme::UiFont::Roboto, 16, false, theme::Density::Compact},
        theme::Appearance{theme::FrameTheme::Light, false, theme::UiFont::SourceSans3, 11, true, theme::Density::Comfortable},
        theme::Appearance{theme::FrameTheme::VioletSky, false, theme::UiFont::SegoeUi, 13, true, theme::Density::Compact},
        theme::glassPreset({}, false),
        theme::glassPreset({}, true),
        theme::Appearance{},
    };
    for (int page = 0; page < w.workspace()->count(); ++page) {
        w.workspace()->setCurrentIndex(page);
        QCoreApplication::processEvents();
        QImage previous;
        for (std::size_t i = 0; i < looks.size(); ++i) {
            SCOPED_TRACE(w.workspace()->tabText(page).toStdString() + ", look " + std::to_string(i));
            applyAppearance(*app, looks[i]);
            QCoreApplication::processEvents();
            const QImage switched = w.grab().toImage();
            app->setStyleSheet(app->styleSheet() + " ");
            QCoreApplication::processEvents();
            EXPECT_TRUE(switched == w.grab().toImage());
            EXPECT_TRUE(switched != previous) << "the look changed nothing";
            previous = switched;
        }
    }
}

// Budgets from the design system: theme switch < 150 ms, no frame > 16 ms while animating.
// Measured here on the development PC (informational); the low-spec run is the user's perf run.
TEST_F(UiFixture, ThemeSwitchAndAnimationFramesStayWithinBudget) {
    test::TempDir dir("ds-perf");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    QCoreApplication::processEvents();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    ASSERT_NE(app, nullptr);
    // Test week T1.3: one switch alone was flaky on a busy machine (152.4 ms once). The budget stays 150 ms;
    // the measurement is a warm-up pass (fonts, style sheet caches), then 5 rounds of every switch, and
    // each switch's median must be within budget. The p95 and the worst single switch are reported.
    const std::vector<std::function<void()>> switches = {
        [&] { applyTheme(*app, ThemeMode::Light); },
        [&] { applyTheme(*app, ThemeMode::Dark); },
        [&] { applyAppearance(*app, theme::Appearance{theme::FrameTheme::Dark, true, theme::UiFont::Roboto, 16, false, theme::Density::Compact}); },
        [&] { applyAppearance(*app, theme::Appearance{theme::FrameTheme::Light, false, theme::UiFont::SourceSans3, 11, true, theme::Density::Comfortable}); },
        [&] { applyAppearance(*app, theme::Appearance{theme::FrameTheme::VioletSky, false, theme::UiFont::SegoeUi, 13, true, theme::Density::Compact}); },
        [&] { applyAppearance(*app, theme::glassPreset({}, false)); },  // v1.4 S4: Glass Light and Dark
        [&] { applyAppearance(*app, theme::glassPreset({}, true)); },
    };
    const auto timed = [&](const std::function<void()>& apply) {
        QElapsedTimer t;
        t.start();
        apply();
        w.repaint();  // the switch is done when the window has repainted
        return t.nsecsElapsed() / 1e6;
    };
    for (const auto& s : switches) timed(s);  // warm-up
    constexpr int kRounds = 5;
    std::vector<std::vector<double>> perSwitch(switches.size());
    std::vector<double> all;
    for (int r = 0; r < kRounds; ++r)
        for (std::size_t i = 0; i < switches.size(); ++i) {
            perSwitch[i].push_back(timed(switches[i]));
            all.push_back(perSwitch[i].back());
        }
    double worstMedian = 0;
    for (auto& v : perSwitch) {
        std::sort(v.begin(), v.end());
        worstMedian = std::max(worstMedian, v[v.size() / 2]);
    }
    std::sort(all.begin(), all.end());
    const double p95 = all[std::min(all.size() - 1, std::size_t(std::ceil(0.95 * double(all.size()))) - 1)];
    std::printf("[design] theme switch: worst median %.1f ms, p95 %.1f ms, worst single %.1f ms (%d rounds of %zu switches)\n", worstMedian, p95,
                all.back(), kRounds, switches.size());
    EXPECT_LT(worstMedian, 150.0);

    theme::setMotionOverride(1);
    auto* sk = new motion::Skeleton(4, &w);
    sk->setGeometry(40, 120, 400, 80);
    sk->show();
    motion::fadeIn(w.startPage(), 200);
    double worstFrame = 0;
    QElapsedTimer total;
    total.start();
    while (total.elapsed() < 400) {
        QElapsedTimer f;
        f.start();
        w.repaint();
        worstFrame = std::max(worstFrame, f.nsecsElapsed() / 1e6);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    std::printf("[design] worst animated frame %.1f ms\n", worstFrame);
    EXPECT_LT(worstFrame, 16.0);
    theme::setMotionOverride(-1);
    applyAppearance(*app, {});
}

// v1.4 S4: Glass Light and Dark, the gradient and the user's own theme keep every text >= 4.5:1 (glass with
// black and with white behind it); the editor turns Save off below that, exports and imports .edatheme
// files strictly, Style picks the presets, a slow PC falls back to the gradient once, and the linked
// chart theme becomes the user's chart style.
TEST_F(UiFixture, GlassThemesKeepContrastAndTheEditorChecksSavesAndShares) {
    test::TempDir dir("glass");
    services.layoutFile = dir / "layout.ini";
    for (const bool dark : {false, true}) {
        theme::Appearance glass = theme::glassPreset({}, dark);
        const auto w = theme::worstPair(glass);
        EXPECT_GE(theme::contrastRatio(w.fgColor, w.bgColor), 4.5) << (dark ? "dark " : "light ") << w.fg << " on " << w.bg;
        const double tint = theme::glassTint(glass);
        EXPECT_GE(tint, 0.5);
        EXPECT_LE(tint, 1.0);
        EXPECT_EQ(theme::surfacesFor(glass).page.size(), 2u) << "black and white behind";
        EXPECT_TRUE(theme::styleSheet(glass).contains("rgba(")) << "translucent window and cards";
        EXPECT_FALSE(theme::styleSheet(glass).contains("%CARD"));
        theme::Appearance gradient = glass;
        gradient.look.backdrop = theme::Backdrop::Gradient;
        EXPECT_TRUE(theme::styleSheet(gradient).contains("qlineargradient"));
        const auto wg = theme::worstPair(gradient);
        EXPECT_GE(theme::contrastRatio(wg.fgColor, wg.bgColor), 4.5) << wg.fg << " on " << wg.bg;
    }
    EXPECT_EQ(theme::styleSheet(theme::Appearance{}).contains("rgba("), false) << "Standard stays solid";

    // the editor: a pale accent is refused live, a readable one passes; export and import round trip
    const QColor windowBefore = QApplication::palette().color(QPalette::Window);
    ThemeEditorDialog editor(theme::Appearance{});
    editor.setAccent(QColor(255, 230, 102));
    EXPECT_LT(editor.worstContrast(), 4.5);
    EXPECT_FALSE(editor.saveButton()->isEnabled());
    EXPECT_TRUE(editor.contrastText().contains("below 4.5:1")) << editor.contrastText().toStdString();
    editor.setAccent(QColor(15, 118, 110));
    editor.setSecond(QColor(194, 65, 12));
    editor.findChild<QComboBox*>("theme.backdrop")->setCurrentIndex(1);  // gradient
    editor.findChild<QSlider*>("theme.opacity")->setValue(85);
    editor.findChild<QSpinBox*>("theme.radius")->setValue(8);
    EXPECT_GE(editor.worstContrast(), 4.5) << editor.contrastText().toStdString();
    EXPECT_TRUE(editor.saveButton()->isEnabled());
    EXPECT_EQ(QApplication::palette().color(QPalette::Window), windowBefore) << "the dialog alone changes nothing";
    const QString file = QString::fromStdWString((dir / "mine.edatheme").wstring());
    ASSERT_TRUE(editor.exportFile(file));
    ThemeEditorDialog other(theme::Appearance{});
    ASSERT_TRUE(other.importFile(file)) << other.contrastText().toStdString();
    EXPECT_EQ(other.appearance().look, editor.appearance().look);
    EXPECT_EQ(other.appearance().look.accent, QColor(15, 118, 110));
    // strict: unknown keys, wrong types, out-of-range values, other versions and non-JSON are refused
    QString why;
    for (const char* bad : {R"({"eda_theme": 1, "colour": "#112233"})", R"({"eda_theme": 1, "accent": "red"})",
                            R"({"eda_theme": 1, "card_opacity": 30})", R"({"eda_theme": 1, "card_radius": 8.5})",
                            R"({"eda_theme": 2})", R"({"eda_theme": 1, "size_pt": "12"})", R"([1, 2])", "not json"}) {
        why.clear();
        EXPECT_FALSE(theme::fromThemeFile(QByteArray(bad), {}, &why).has_value()) << bad;
        EXPECT_FALSE(why.isEmpty()) << bad;
    }
    EXPECT_FALSE(theme::fromThemeFile(QByteArray(70 * 1024, ' '), {}, &why).has_value());
    test::writeText(dir / "bad.edatheme", R"({"eda_theme": 1, "backdrop": "plasma"})");
    EXPECT_FALSE(other.importFile(QString::fromStdWString((dir / "bad.edatheme").wstring())));
    EXPECT_TRUE(other.contrastText().startsWith("Not imported")) << other.contrastText().toStdString();

    // Style in Settings > Appearance picks the presets
    MainWindow w(services);
    w.resize(1280, 800);
    w.show();
    QPointer<AppearanceDialog> dlg = w.showAppearance();
    ASSERT_NE(dlg->customizeButton(), nullptr);
    dlg->styleBox()->setCurrentIndex(2);  // Glass Dark
    EXPECT_EQ(dlg->appearance().look.backdrop, theme::Backdrop::Glass);
    EXPECT_TRUE(dlg->appearance().workspaceDark);
    EXPECT_EQ(currentAppearance().look.backdrop, theme::Backdrop::Glass) << "shown at once";
    dlg->accept();
    QSettings saved(QString::fromStdWString((dir / "layout.ini").wstring()), QSettings::IniFormat);
    EXPECT_EQ(loadAppearance(saved).look.backdrop, theme::Backdrop::Glass);
    EXPECT_FALSE(glassWindow()) << "translucent only from the next start";
    const auto message = [&] { return w.findChild<QLabel*>("statusMessage")->text(); };
    EXPECT_TRUE(message().contains(glassAvailable() ? "next start" : "gradient")) << message().toStdString();

    // a PC that misses the frame budget: Glass off, the gradient saved, said once
    EXPECT_TRUE(w.checkGlassBudget(0.0));
    EXPECT_GT(w.lastFrameMs(), 0.0);
    EXPECT_EQ(currentAppearance().look.backdrop, theme::Backdrop::Gradient);
    saved.sync();
    EXPECT_EQ(loadAppearance(saved).look.backdrop, theme::Backdrop::Gradient);
    EXPECT_TRUE(saved.value("appearance/glass_off_said").toBool());
    EXPECT_TRUE(message().contains("Glass was switched off")) << message().toStdString();
    EXPECT_FALSE(w.checkGlassBudget(0.0)) << "not Glass any more";

    // the linked chart theme becomes the user's chart style
    theme::Appearance linked = currentAppearance();
    linked.look.chartPreset = int(plotstyle::Preset::Ocean);
    w.setAppearance(linked);
    EXPECT_EQ(plotstyle::Styles::instance().user().preset, plotstyle::Preset::Ocean);
    w.setAppearance({});
    plotstyle::Styles::instance().setUser({});
    applyAppearance(*qobject_cast<QApplication*>(QCoreApplication::instance()), {});
}

TEST_F(UiFixture, OverviewShowsATilePerDatasetWithItsNumbers) {
    test::TempDir dir("overview");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    OverviewPage* ov = w.overviewPage();
    ASSERT_NE(ov, nullptr);
    EXPECT_GE(w.workspace()->indexOf(ov), 0);
    EXPECT_EQ(ov->tileCount(), 0);
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return ov->tileCount() == 1 && !ov->isBusy(); }, 60000));
    const int id = w.dataPage()->previewModel()->dataset()->id;
    QFrame* tile = ov->tile(id);
    ASSERT_NE(tile, nullptr);
    ASSERT_TRUE(waitFor([&] { return tile->findChild<CompletenessStrip*>() != nullptr; }));
    QString rows, cols;
    for (auto* l : tile->findChildren<QLabel*>()) {
        if (l->property("metric") == "rows") rows = l->text();
        if (l->property("metric") == "columns") cols = l->text();
    }
    EXPECT_EQ(rows, QLocale().toString(36261));
    EXPECT_EQ(cols, "8");
    EXPECT_EQ(tile->findChild<CompletenessStrip*>()->cellCount(), 8);  // the sensors sample: 8 columns with table_angle_deg (QUESTIONS #85)
    EXPECT_TRUE(tile->findChild<QLabel*>("overviewSpan")->text().contains("ts"));
    // "Open in Data" selects the dataset and switches to the Data tab
    w.workspace()->setCurrentWidget(ov);
    tile->findChild<QPushButton*>("overviewOpen")->click();
    EXPECT_EQ(w.workspace()->currentWidget(), w.dataPage());
}

TEST_F(UiFixture, DataGridHeadersShowTypeMissingShareAndHistogram) {
    test::TempDir dir("cards");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    HeaderCards* cards = w.dataPage()->headerCards();
    ASSERT_NE(cards, nullptr);
    EXPECT_FALSE(cards->hasProfiles());
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return cards->hasProfiles(); }, 60000));
    const auto* ts = cards->profile(0);
    ASSERT_NE(ts, nullptr);
    EXPECT_EQ(ts->name, "ts");
    EXPECT_EQ(ts->type, "TIMESTAMP");
    EXPECT_EQ(ts->histogram.size(), 16u);
    int withNulls = 0;
    for (int i = 0; i < 7; ++i) {
        ASSERT_NE(cards->profile(i), nullptr);
        withNulls += cards->profile(i)->nulls > 0;
    }
    EXPECT_GT(withNulls, 0);  // the sample has missing values
    EXPECT_GE(cards->sectionSizeHint(0), 0);
    EXPECT_GE(cards->height(), 60);  // tall enough for the card
}

// G4: charts are suggested from the column roles.
TEST(ChartAdvice, FollowsTheColumnRoles) {
    using data::rules::detectRoles;
    const auto kinds = [](const std::vector<ChartAdvice>& list) {
        std::vector<ChartKind> out;
        for (const auto& a : list) out.push_back(a.kind);
        return out;
    };
    data::DatasetInfo series;
    series.columns = {{"ts", "TIMESTAMP"}, {"machine", "VARCHAR"}, {"pressure", "DOUBLE"}, {"flow", "DOUBLE"}};
    const auto s = adviseCharts(detectRoles(series));
    ASSERT_GE(s.size(), 2u);
    EXPECT_EQ(s[0].kind, ChartKind::TimeSeries);
    EXPECT_EQ(s[1].kind, ChartKind::SmallMultiples);
    EXPECT_EQ(s[1].x, "machine");
    EXPECT_EQ(s[1].y, "pressure");
    EXPECT_LE(s.size(), 6u);

    data::DatasetInfo table;  // no time, a class target
    table.columns = {{"customer_id", "BIGINT"}, {"region", "VARCHAR"}, {"income", "DOUBLE"}, {"age", "DOUBLE"}, {"outcome", "VARCHAR"}};
    const auto t = adviseCharts(detectRoles(table));
    ASSERT_GE(t.size(), 3u);
    EXPECT_EQ(t[0].kind, ChartKind::Bars);
    EXPECT_EQ(t[0].x, "outcome");
    EXPECT_EQ(t[1].kind, ChartKind::Box);
    EXPECT_EQ(t[1].y, "income");
    EXPECT_EQ(t.back().kind, ChartKind::Missing);
    const auto k = kinds(t);
    EXPECT_EQ(std::count(k.begin(), k.end(), ChartKind::TimeSeries), 0);
    EXPECT_EQ(std::set<ChartKind>(k.begin(), k.end()).size(), k.size()) << "one per kind";

    data::DatasetInfo numeric;  // a numeric target
    numeric.columns = {{"area", "DOUBLE"}, {"target", "DOUBLE"}};
    const auto n = adviseCharts(detectRoles(numeric));
    ASSERT_FALSE(n.empty());
    EXPECT_EQ(n[0].kind, ChartKind::Density);
    EXPECT_EQ(n[0].x, "area");
    EXPECT_EQ(n[0].y, "target");

    data::DatasetInfo docs;
    docs.columns = {{"document", "VARCHAR"}, {"text", "VARCHAR"}};
    for (const auto& a : adviseCharts(detectRoles(docs))) EXPECT_TRUE(chartPossible(a.kind, detectRoles(docs)));
    for (ChartKind c : allChartKinds()) EXPECT_EQ(chartPossible(c, {}), c == ChartKind::Missing) << toString(c);
}

TEST_F(UiFixture, ChartsAreOfferedFromTheRolesAndTimeSeriesNeedsATimestamp) {
    test::TempDir dir("chart-roles");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset() && services.profiles->count(ex->dataset()->id); }, 60000));
    w.showStage(WorkflowRail::Stage::Explore);
    auto* button = ex->findChild<QPushButton*>("explore.add.0");
    QAction* action = w.findChild<QAction*>("action.chart.0");
    EXPECT_FALSE(button->isHidden());
    EXPECT_TRUE(action->isVisible());
    ASSERT_FALSE(ex->advice().empty());
    EXPECT_EQ(ex->advice()[0].kind, ChartKind::TimeSeries);
    // a suggestion opens its chart; the suggestions make room
    auto* first = ex->findChild<QPushButton*>("explore.advice.0");
    ASSERT_NE(first, nullptr);
    EXPECT_TRUE(first->isVisible());
    first->click();
    ASSERT_TRUE(waitFor([&] { return ex->chartCount() == 1; }));
    EXPECT_FALSE(ex->findChild<QWidget*>("exploreAdvice")->isVisible());
    ASSERT_NE(ex->addChart(ChartKind::Missing), nullptr);
    // the timestamp column gets another role: no time series anywhere, open ones close
    AnalysisSettings a = w.analysisSettings();
    a.roles[rolesOf(services, *ex->dataset()).time] = data::rules::ColumnRole::None;
    w.applyAnalysisSettings(a);
    EXPECT_TRUE(button->isHidden());
    EXPECT_FALSE(action->isVisible());
    EXPECT_EQ(ex->addChart(ChartKind::TimeSeries), nullptr);
    EXPECT_EQ(ex->chartCount(), 1);
    EXPECT_TRUE(std::none_of(ex->advice().begin(), ex->advice().end(), [](const ChartAdvice& c) { return c.kind == ChartKind::TimeSeries; }));
    // the scatter matrix opens a scatter chart
    auto* matrix = qobject_cast<ScatterMatrixView*>(ex->addChart(ChartKind::ScatterMatrix));
    ASSERT_NE(matrix, nullptr);
    ASSERT_TRUE(waitFor([&] { return matrix->data().columns.size() >= 2 && !matrix->isBusy(); }, 30000));
    const int before = ex->chartCount();
    emit matrix->openScatter("pressure_bar", "flow_l_min");
    EXPECT_EQ(ex->chartCount(), before + 1);
    // marks have tooltips
    auto* bars = qobject_cast<BarView*>(ex->addChart(ChartKind::Bars));
    ASSERT_NE(bars, nullptr);
    ASSERT_TRUE(waitFor([&] { return bars->renders() > 0 && !bars->isBusy(); }, 30000));
    QWidget* canvas = bars->findChild<QWidget*>("chartCanvas");
    canvas->grab();
    EXPECT_TRUE(bars->tooltipAt(QPointF(canvas->width() / 2.0, 14)).contains("rows")) << bars->tooltipAt(QPointF(canvas->width() / 2.0, 14)).toStdString();
    EXPECT_TRUE(bars->title().startsWith("Rows per "));
}

// ---------------------------------------------------------------- Phase V charts
TEST_F(UiFixture, ChartsRenderAggregatesAndShareOneSelectionWithTheGrid) {
    test::TempDir dir("charts");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    ExplorePage* ex = w.explorePage();
    ASSERT_NE(ex, nullptr);
    ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
    const int dsId = ex->dataset()->id;

    // a) time series: stacked plots, envelope badge, zoom re-aggregates
    auto* ts = qobject_cast<TimeSeriesExplorer*>(ex->addChart(ChartKind::TimeSeries));
    ASSERT_NE(ts, nullptr);
    ASSERT_TRUE(waitFor([&] { return ts->hasData() && !ts->isBusy(); }, 20000));
    EXPECT_EQ(ts->plotCount(), int(ts->series().size()));
    EXPECT_GE(ts->plotCount(), 1);
    EXPECT_NE(ts->badgeText().indexOf("envelope"), -1) << ts->badgeText().toStdString();
    const auto full = ts->data().info.rowsIn;
    const auto [f0, f1] = ts->fullRange();
    const int before = ts->renders();
    ts->setRange(f0, f0 + (f1 - f0) / 50);
    ASSERT_TRUE(waitFor([&] { return ts->renders() > before && !ts->isBusy(); }, 20000));
    EXPECT_LT(ts->data().info.rowsIn, full);  // zoomed: fewer rows aggregated
    EXPECT_GE(ts->lastRenderMs(), 0.0);

    // b) histogram brush -> one shared selection -> highlighted in the density chart
    auto* hist = qobject_cast<HistogramView*>(ex->addChart(ChartKind::Histogram, "pressure_bar"));
    ASSERT_NE(hist, nullptr);
    ASSERT_TRUE(waitFor([&] { return !hist->isBusy() && !hist->data().counts.empty(); }, 20000));
    auto* dens = qobject_cast<DensityView*>(ex->addChart(ChartKind::Density));
    ASSERT_NE(dens, nullptr);
    ASSERT_TRUE(waitFor([&] { return !dens->isBusy() && !dens->data().bins.empty(); }, 20000));
    EXPECT_EQ(dens->axes().first, "pressure_bar");
    EXPECT_EQ(dens->axes().second, "flow_l_min");
    hist->brush(6.0, 9.0);
    EXPECT_FALSE(w.selection()->isEmpty());
    EXPECT_EQ(w.selection()->datasetId(), dsId);
    ASSERT_TRUE(waitFor([&] { return !hist->isBusy() && !hist->data().selected.empty() && !dens->isBusy(); }, 20000));
    std::uint64_t selInHist = 0;
    for (auto c : hist->data().selected) selInHist += c;
    EXPECT_GT(selInHist, 0u);
    ASSERT_TRUE(waitFor([&] {
        return std::any_of(dens->data().bins.begin(), dens->data().bins.end(), [](const auto& b) { return b.selected > 0; });
    }, 20000));
    EXPECT_FALSE(ex->selectionLabel()->text().isEmpty());

    // e) the grid lists only the selected rows
    ex->findChild<QPushButton*>("selectionShow")->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->isShowingSelection(); }, 20000));
    EXPECT_EQ(std::uint64_t(w.dataPage()->previewModel()->rowCount()), selInHist);
    // c) click a density bin: replaces the selection with its x and y ranges; the grid follows
    const auto& bin = dens->data().bins.front();
    dens->selectBin(bin.ix, bin.iy);
    EXPECT_EQ(w.selection()->filter().ranges.size(), 2u);
    ASSERT_TRUE(waitFor([&] { return std::uint64_t(w.dataPage()->previewModel()->rowCount()) == bin.count; }, 20000));

    // d) correlation: click a cell -> its scatter opens
    auto* corr = qobject_cast<CorrelationView*>(ex->addChart(ChartKind::Correlation));
    ASSERT_NE(corr, nullptr);
    ASSERT_TRUE(waitFor([&] { return !corr->isBusy() && !corr->data().columns.empty(); }, 20000));
    const int tabsBefore = ex->chartCount();
    corr->activateCell(0, 1);
    EXPECT_EQ(ex->chartCount(), tabsBefore + 1);
    EXPECT_NE(qobject_cast<DensityView*>(ex->chart(ex->chartCount() - 1)), nullptr);

    // f) export image + data
    for (ChartView* v : {static_cast<ChartView*>(ts), static_cast<ChartView*>(hist), static_cast<ChartView*>(dens), static_cast<ChartView*>(corr)}) {
        const QString base = QString::fromStdWString((dir.path() / v->objectName().toStdWString()).wstring());
        EXPECT_TRUE(v->exportImage(base + ".png")) << v->objectName().toStdString();
        EXPECT_TRUE(v->exportImage(base + ".svg")) << v->objectName().toStdString();
        EXPECT_TRUE(v->exportData(base + ".csv")) << v->objectName().toStdString();
        EXPECT_GT(QFileInfo(base + ".png").size(), 1000) << v->objectName().toStdString();
        EXPECT_GT(QFileInfo(base + ".svg").size(), 500) << v->objectName().toStdString();
        EXPECT_GT(QFileInfo(base + ".csv").size(), 20) << v->objectName().toStdString();
    }

    // clearing the selection restores the whole dataset in the grid
    w.selection()->clear();
    ASSERT_TRUE(waitFor([&] { return !w.dataPage()->isShowingSelection(); }, 20000));
    EXPECT_EQ(w.dataPage()->previewModel()->rowCount(), 36261);
    // every chart action is a command (Ctrl+K)
    for (int k = 0; k < int(allChartKinds().size()); ++k) EXPECT_NE(w.findChild<QAction*>(QStringLiteral("action.chart.%1").arg(k)), nullptr) << k;
}

// ---------------------------------------------------------------- Phase S suggestions
TEST_F(UiFixture, SuggestionsAppearApplyAsNewVersionsAndDecisionsReplay) {
    test::TempDir dir("suggestions");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "farm.csv";
    std::string text = "ts,turbine,wind_speed,power_kw,temp_c\n";
    for (int i = 0; i < 400; ++i) {
        const int k = i / 2;
        char ts[32];
        std::snprintf(ts, sizeof ts, "2021-03-%02d %02d:%02d:00", 1 + k / 144, (k % 144) / 6, (k % 6) * 10);
        const double wind = i == 101 || i == 151 ? 75.0 : 6.0 + (k % 17) * 0.3;
        const double temp = i == 40 || i == 41 || i == 42 ? -9999.0 : 20.0 + (k % 9) * 0.5;
        text += std::string(ts) + "," + std::to_string(i % 2) + "," + std::to_string(wind) + "," + std::to_string(100 + (k % 23) * 40) + "," + std::to_string(temp) + "\n";
    }
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "Checks.edaproj";
    std::string sentinelId, rangeId;
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Checks"));
        AnalysisSettings limits = w.analysisSettings();
        limits.limits["wind_speed"] = {0.0, 60.0};  // the user's limits, saved in the project
        w.applyAnalysisSettings(limits);
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        SuggestionsPanel* panel = w.suggestions();
        ASSERT_NE(panel, nullptr);
        // the checks run by themselves when the dataset is loaded
        ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy(); }, 30000));
        const data::rules::Suggestion* sentinel = nullptr;
        const data::rules::Suggestion* range = nullptr;
        for (const auto& sg : panel->suggestions()) {
            if (sg.kind == "sentinel_values" && sg.column == "temp_c") sentinel = &sg;
            if (sg.kind == "out_of_range" && sg.column == "wind_speed") range = &sg;
        }
        ASSERT_NE(sentinel, nullptr);
        ASSERT_NE(range, nullptr);
        EXPECT_EQ(sentinel->rowsAffected, 3u);
        EXPECT_EQ(range->rowsAffected, 2u);
        sentinelId = sentinel->id;
        rangeId = range->id;
        EXPECT_GE(panel->visibleCards(), 2);
        EXPECT_GT(w.problems()->count(), 0);  // warnings are listed in Problems too

        // Show rows: the grid lists the affected rows only
        QWidget* rangeCard = panel->card(rangeId);
        ASSERT_NE(rangeCard, nullptr);
        rangeCard->findChild<QPushButton*>("suggestionShow")->click();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->isShowingSelection() && w.dataPage()->previewModel()->rowCount() == 2; }));
        w.dataPage()->showSelection(std::nullopt);

        // Apply the sentinel card: a new dataset version with the values set to empty; recorded
        ASSERT_NE(panel->card(sentinelId), nullptr) << "sentinel card missing; cards: " << panel->visibleCards();
        panel->card(sentinelId)->findChild<QPushButton*>("suggestionApply")->click();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto derived = catalog.list().back();
        EXPECT_EQ(derived.rowCount, 400u);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + derived.relation + " WHERE temp_c IS NULL"), 3);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + catalog.list().front().relation + " WHERE temp_c = -9999"), 3);  // base unchanged
        // the new version became the current dataset; go back to the base to dismiss its card
        EXPECT_EQ(w.dataPage()->previewModel()->dataset()->id, derived.id);
        ASSERT_TRUE(w.dataPage()->selectDataset(catalog.list().front().id));
        ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy(); }, 30000));
        // Dismiss the range card: hidden and recorded
        ASSERT_NE(panel->card(rangeId), nullptr);
        panel->card(rangeId)->findChild<QPushButton*>("suggestionDismiss")->click();
        QCoreApplication::processEvents();
        EXPECT_EQ(panel->card(rangeId), nullptr);
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 3u);
        EXPECT_EQ(steps[1].op, "suggestion.apply");
        EXPECT_EQ(steps[1].inputs[0], steps[0].output);
        EXPECT_EQ(steps[2].op, "suggestion.dismiss");
        EXPECT_EQ(steps[2].params.value("suggestion_id").toString().toStdString(), rangeId);
        ASSERT_TRUE(waitFor([&] { return w.findChild<QAction*>("action.suggestions.run") != nullptr; }));
        w.closeProject();
    }
    {
        // reopen: the import and the applied suggestion replay; the dismissed card stays hidden
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto derived = catalog.list().back();
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + derived.relation + " WHERE temp_c IS NULL"), 3);
        ASSERT_TRUE(w.dataPage()->selectDataset(catalog.list()[catalog.list().size() - 2].id));
        SuggestionsPanel* panel = w.suggestions();
        ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy(); }, 30000));
        EXPECT_EQ(panel->card(rangeId), nullptr);
        EXPECT_NE(panel->card(sentinelId), nullptr);
    }
}

TEST_F(UiFixture, IconSetIsCompleteAndLicensed) {
    test::TempDir dir("icons");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    const QStringList available = icons::available();
    EXPECT_GE(available.size(), 20);
    // One set, licence shipped with it.
    QFile lic(":/icons/LICENSE-lucide.txt");
    ASSERT_TRUE(lic.open(QIODevice::ReadOnly));
    const QByteArray text = lic.readAll();
    EXPECT_TRUE(text.contains("ISC License"));
    EXPECT_TRUE(text.contains("Lucide"));
    for (const QString& name : available) EXPECT_FALSE(icons::get(name).isNull()) << name.toStdString();
    EXPECT_TRUE(icons::get("no-such-icon").isNull());

    // Every action or button that declares an icon has a real one from the set.
    int declared = 0;
    auto check = [&](QObject* o, const QIcon& icon) {
        const QString name = o->property(icons::kProperty).toString();
        if (name.isEmpty()) return;
        ++declared;
        EXPECT_TRUE(available.contains(name)) << name.toStdString();
        EXPECT_FALSE(icon.isNull()) << name.toStdString();
    };
    for (QAction* a : w.findChildren<QAction*>()) check(a, a->icon());
    for (QAbstractButton* b : w.findChildren<QAbstractButton*>()) check(b, b->icon());
    EXPECT_GE(declared, 20);
    for (const char* name : {"action.import", "action.sample", "action.diag.show", "action.theme.dark"})
        EXPECT_FALSE(w.findChild<QAction*>(name)->icon().isNull()) << name;

    // Rail: a stage icon while usable, the lock icon while locked.
    WorkflowRail* rail = w.workflow();
    for (int i = 0; i < WorkflowRail::kStageCount; ++i)
        EXPECT_FALSE(rail->button(static_cast<WorkflowRail::Stage>(i))->icon().isNull()) << i;
    EXPECT_TRUE(available.contains(WorkflowRail::stageIconName(WorkflowRail::Stage::Explore)));
}

// ---------------------------------------------------------------- Phase 0.6 gate
// UPGRADE_PLAN §6, Phase 0.6 exit gate: no visible control without a working action.
namespace {
// QObject::isSignalConnected is protected; a member pointer taken through a derived class is the
// standard, well-defined way to call it from a test.
struct SignalProbe : QObject {
    static bool connected(const QObject* o, const QMetaMethod& m) {
        auto fn = &SignalProbe::isSignalConnected;  // bool (QObject::*)(const QMetaMethod&) const
        return (o->*fn)(m);
    }
};
}  // namespace

TEST_F(UiFixture, Phase06GateNoVisibleControlWithoutAWorkingAction) {
    test::TempDir dir("gate");
    services.layoutFile = dir / "layout.ini";
    MainWindow w(services);
    w.show();

    const QMetaMethod triggered = QMetaMethod::fromSignal(&QAction::triggered);
    const QMetaMethod toggled = QMetaMethod::fromSignal(&QAction::toggled);
    const QMetaMethod clicked = QMetaMethod::fromSignal(&QAbstractButton::clicked);

    // Every command (menus, toolbars, tool-button menus) is connected to something.
    const auto commands = CommandPalette::collect(&w);
    ASSERT_GE(commands.size(), 20);
    for (const auto& c : commands) {
        QAction* a = c.action.data();
        const bool wired = SignalProbe::connected(a, triggered) || SignalProbe::connected(a, toggled) ||
                           a->actionGroup() != nullptr;
        EXPECT_TRUE(wired) << c.path.toStdString();
    }
    // The palette's own action too.
    EXPECT_TRUE(SignalProbe::connected(w.findChild<QAction*>(QString::fromLatin1(CommandPalette::kExcludeName)), triggered));

    // Our own buttons: Start page, Diagnostics, Jobs dock, Data toolbar's Import button.
    QList<QAbstractButton*> buttons;
    buttons << w.startPage()->findChildren<QAbstractButton*>() << w.diagnostics()->findChildren<QAbstractButton*>()
            << w.jobsPage()->findChildren<QAbstractButton*>();
    for (QToolBar* bar : w.dataPage()->findChildren<QToolBar*>())
        for (QAbstractButton* b : bar->findChildren<QAbstractButton*>())
            if (!b->text().isEmpty() && b->objectName() != QLatin1String("qt_toolbar_ext_button")) buttons << b;
    ASSERT_GE(buttons.size(), 8);
    // checkable controls (the Start page's import options) work through toggled
    const QMetaMethod buttonToggled = QMetaMethod::fromSignal(&QAbstractButton::toggled);
    for (QAbstractButton* b : buttons)
        EXPECT_TRUE(SignalProbe::connected(b, clicked) || (b->isCheckable() && SignalProbe::connected(b, buttonToggled)) ||
                    (qobject_cast<QToolButton*>(b) && qobject_cast<QToolButton*>(b)->defaultAction())) << b->text().toStdString();

    // Rail: usable stages do something; locked ones do nothing and say why.
    WorkflowRail* rail = w.workflow();
    QSignalSpy activated(rail, &WorkflowRail::stageActivated);
    for (int i = 0; i < rail->count(); ++i) {
        const auto stage = static_cast<WorkflowRail::Stage>(i);
        QToolButton* b = rail->button(stage);
        const int before = activated.count();
        b->click();
        if (rail->state(stage) != WorkflowRail::State::Locked) {
            EXPECT_EQ(activated.count(), before + 1) << i;
        } else {
            EXPECT_EQ(activated.count(), before) << i;
            EXPECT_TRUE(b->toolTip().contains("Not available yet")) << i;
        }
    }
    EXPECT_GE(activated.count(), 5);
}

namespace {
// Answers like the local assistant would, from the facts in the prompt (rows_affected of the card).
class FakeAssistant : public eda::assistant::IChatBackend {
public:
    std::atomic<int> calls{0};
    Result<eda::assistant::ChatReply> chat(const eda::assistant::ChatRequest& r, const CancellationToken*) override {
        ++calls;
        eda::assistant::ChatReply reply;
        if (!r.grammar.empty() && r.user.rfind("Fields:\n", 0) == 0) {  // v1.2 U4f: the order number and the amount of the text
            const QString text = QString::fromStdString(r.user.substr(r.user.find("\nText:\n") + 7));
            const auto order = QRegularExpression(QStringLiteral("#(\\d+)")).match(text);
            const auto amount = QRegularExpression(QStringLiteral("(\\d+) EUR")).match(text);
            reply.text = "{\"order_no\": " + (order.hasMatch() ? "\"" + order.captured(1).toStdString() + "\"" : std::string("null")) +
                         ", \"amount\": " + (amount.hasMatch() ? amount.captured(1).toStdString() : std::string("null")) + "}";
        } else if (!r.grammar.empty() && r.system.find("chart spec (JSON)") != std::string::npos) {  // v1.1 A5: Make chart
            reply.text = R"({"kind": "column", "x": "turbine", "agg": "avg", "measures": ["power_kw"], "split": "", "bucket": "auto"})";
        } else if (!r.grammar.empty()) {  // v1.1 R2: Ask, one query over the table of the card
            const QRegularExpression rx(QStringLiteral("## Your table\\nTable: ([a-z0-9_]+) \\("));
            const auto m = rx.match(QString::fromStdString(r.system));
            reply.text = "SELECT turbine, count(*) AS n FROM " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("x")) +
                         " GROUP BY turbine ORDER BY turbine";
        } else if (r.user.find("Text group (JSON)") != std::string::npos) {  // v1.2 U4c: name a text group by its first term
            const QRegularExpression rx(QStringLiteral("\"terms\":\\[\"([^\"]+)\""));
            const auto m = rx.match(QString::fromStdString(r.user));
            const std::string term = m.hasMatch() ? m.captured(1).toStdString() : std::string();
            reply.text = "{\"name\": \"About " + term + "\", \"terms\": [\"" + term + "\"]}";
        } else if (r.user.find("Text health (JSON)") != std::string::npos) {  // v1.4 S2: the plan cites a card and the score
            const QRegularExpression rx(QStringLiteral("\"score\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = "Mask the personal data first [personal]; the score is " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("?")) + " [score].";
        } else if (r.user.find("Problem (JSON)") != std::string::npos) {  // v1.4 S2: a pattern rule
            reply.text = R"({"regex": "[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[a-z]+", "meaning": "email addresses"})";
        } else if (!r.jsonSchema.empty()) {
            reply.text = R"({"steps":[{"step":"Look at the power curve","chart":"density","columns":["wind_speed","power_kw"],)"
                         R"("reason":"Power against wind shows the turbine's behaviour"}]})";
        } else if (r.user.find("Chart (JSON)") != std::string::npos) {  // v1.1 A4: Explain this chart / What next?
            const QRegularExpression rx(QStringLiteral("\"points\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            const std::string n = m.hasMatch() ? m.captured(1).toStdString() : std::string("0");
            reply.text = r.system.find("check next") != std::string::npos ? "Look at the rows behind the highest of the " + n + " [points] bars."
                                                                        : "The chart shows " + n + " [points] bars.";
        } else if (r.user.find("Cluster profile (JSON)") != std::string::npos) {  // v1.2 U1: Explain clusters
            const QRegularExpression rx(QStringLiteral("\"rows\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = "The clusters cover " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("0")) + " [rows] rows.";
        } else if (r.user.find("Model advisor facts (JSON)") != std::string::npos) {  // the model advisor
            const QRegularExpression rx(QStringLiteral("\"inputs_chosen\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = "The advisor compared " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("0")) + " [inputs_chosen] inputs.";
        } else if (r.user.find("Test result (JSON)") != std::string::npos) {  // a Statistics result card
            const QRegularExpression rx(QStringLiteral("\"p_text\":\"([^\"]+)\""));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = "The groups differ, " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("p")) + " [p_text].";
        } else if (r.user.find("Dataset comparison (JSON)") != std::string::npos) {  // next track N2: Compare datasets
            const QRegularExpression rx(QStringLiteral("\"drift\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = (m.hasMatch() ? m.captured(1).toStdString() : std::string("?")) + " [drift] columns drifted.";
        } else if (r.user.find("Help sections (JSON)") != std::string::npos) {  // W5: Help
            reply.text = "Import both files, then use Data > Join datasets… and choose the key columns [H1].";
        } else if (r.user.find("Data audit (JSON)") != std::string::npos) {  // W4d: Summarise / What next?
            const QRegularExpression rx(QStringLiteral("\"health_score\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = "[F1] The health score is " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("0")) + " [health_score].";
        } else if (r.user.find("Pipeline card (JSON)") != std::string::npos) {  // W4d: Why this model? / Explain step
            const QRegularExpression rx(QStringLiteral("\"chosen\":\"([a-z_]+)\""));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = m.hasMatch() ? "The " + m.captured(1).toStdString() + " [chosen] model was chosen." : std::string("This step [step] prepares the inputs.");
        } else if (r.user.find("\"category\":") != std::string::npos) {  // W4d: an audit finding
            const QRegularExpression rx(QStringLiteral("\"severity\":\"([a-z]+)\""));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = "A " + (m.hasMatch() ? m.captured(1).toStdString() : std::string("?")) + " [severity] finding.";
        } else {
            const QRegularExpression rx(QStringLiteral("\"rows_affected\":(\\d+)"));
            const auto m = rx.match(QString::fromStdString(r.user));
            reply.text = (m.hasMatch() ? m.captured(1).toStdString() : std::string("0")) + " [rows_affected] rows are affected.";
        }
        return reply;
    }
};

std::string checkCsv(const std::filesystem::path& csv) {
    std::string text = "ts,turbine,wind_speed,power_kw,temp_c\n";
    for (int i = 0; i < 400; ++i) {
        const int k = i / 2;
        char ts[32];
        std::snprintf(ts, sizeof ts, "2021-03-%02d %02d:%02d:00", 1 + k / 144, (k % 144) / 6, (k % 6) * 10);
        const double temp = i == 40 || i == 41 || i == 42 ? -9999.0 : 20.0 + (k % 9) * 0.5;
        text += std::string(ts) + "," + std::to_string(i % 2) + "," + std::to_string(6.0 + (k % 17) * 0.3) + "," +
                std::to_string(100 + (k % 23) * 40) + "," + std::to_string(temp) + "\n";
    }
    test::writeText(csv, text);
    return csv.string();
}
}  // namespace

TEST_F(UiFixture, AssistantActionsAreLockedWithAReasonWhenNotInstalled) {
    test::TempDir dir("assistant-locked");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.assistantLockedReason = "the Assistant model is not installed (test).";
    MainWindow w(services);
    w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm.csv"))}, StorageMode::Imported);
    SuggestionsPanel* panel = w.suggestions();
    ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy() && panel->visibleCards() > 0; }, 30000));
    QPushButton* explain = panel->card(panel->suggestions().front().id)->findChild<QPushButton*>("suggestionExplain");
    ASSERT_NE(explain, nullptr);
    EXPECT_FALSE(explain->isEnabled());
    EXPECT_TRUE(explain->toolTip().contains("not installed (test)"));
    EXPECT_FALSE(panel->recommendButton()->isEnabled());
    EXPECT_TRUE(panel->recommendButton()->toolTip().startsWith("Locked"));
    // v1.1 R2 (QUESTIONS #71): Ask is unlocked only with the assistant; without it, the same lock as Recommend
    EXPECT_FALSE(panel->askButton()->isEnabled());
    EXPECT_TRUE(panel->askButton()->toolTip().startsWith("Locked")) << panel->askButton()->toolTip().toStdString();
    EXPECT_TRUE(panel->askButton()->toolTip().contains("not installed (test)"));
}

// v1.0 item 5c: Help > Install local assistant… only when the app offers a download folder.
TEST_F(UiFixture, InstallAssistantIsOfferedOnlyWhenItCanBeInstalled) {
    test::TempDir dir("assistant-install");
    services.layoutFile = dir / "cfg" / "layout.ini";
    {
        MainWindow w(services);
        EXPECT_EQ(w.findChild<QAction*>("action.assistant.install"), nullptr) << "installed, turned off or too little RAM";
    }
    services.assistantInstallRoot = dir / "assistant";
    MainWindow w(services);
    QAction* install = w.findChild<QAction*>("action.assistant.install");
    ASSERT_NE(install, nullptr);
    EXPECT_TRUE(install->isEnabled());
    EXPECT_TRUE(install->toolTip().contains("GB")) << install->toolTip().toStdString();
}

// v1.3 K2/K7 (ADR-017): Off is the default. The header and the panel say so and nothing is sent; Settings > AI
// shows each preset's dated note and "Get a key" link, masks the key and never writes it to the settings file.
TEST_F(UiFixture, AiIsOffByDefaultAndSettingsShowThePresetsWithoutStoringAKey) {
    test::TempDir dir("ai-off");
    services.layoutFile = dir / "cfg" / "layout.ini";
    const QString ini = QString::fromStdWString(services.layoutFile.wstring());
    EXPECT_FALSE(aiModeChosen(ini));
    const auto before = assistant::AiClient::requestCount();
    auto router = std::make_shared<assistant::AiRouter>(nullptr);
    router->setSettings(loadAiSettings(ini));
    services.ai = router;
    EXPECT_EQ(router->settings().mode, assistant::AiMode::Off);
    MainWindow w(services);
    auto* ask = w.findChild<QPushButton*>("askAssistantButton");
    ASSERT_NE(ask, nullptr);
    EXPECT_EQ(ask->text(), QStringLiteral("Assistant · Off"));
    EXPECT_TRUE(ask->toolTip().contains("Ctrl+K"));
    AssistantPanel* panel = w.assistantPanel();
    EXPECT_EQ(panel->modeChip()->text(), QStringLiteral("Off"));
    EXPECT_FALSE(panel->sharingChip()->isVisibleTo(panel)) << "the sharing level matters only in Cloud mode";
    EXPECT_TRUE(panel->installButton()->text().contains("AI settings"));
    QAction* settingsAction = w.findChild<QAction*>("action.settings.ai");
    ASSERT_TRUE(settingsAction && settingsAction->isEnabled());

    AiSettingsDialog dlg(services, ini, QStringLiteral("not installed yet."));
    EXPECT_TRUE(dlg.modeButton(assistant::AiMode::Off)->isChecked());
    dlg.modeButton(assistant::AiMode::Cloud)->setChecked(true);
    QComboBox* preset = dlg.presetBox();
    ASSERT_GE(preset->count(), 7);
    auto* note = dlg.findChild<QLabel*>("ai.presetNote");
    auto* link = dlg.findChild<QLabel*>("ai.keyLink");
    auto* baseUrl = dlg.findChild<QLineEdit*>("ai.baseUrl");
    ASSERT_TRUE(note && link && baseUrl);
    for (int i = 0; i < preset->count(); ++i) {
        preset->setCurrentIndex(i);
        const std::string id = preset->currentData().toString().toStdString();
        const assistant::AiPreset* pr = assistant::findPreset(id);
        ASSERT_NE(pr, nullptr) << id;
        EXPECT_FALSE(note->text().isEmpty()) << id;
        if (!pr->keyUrl.empty()) EXPECT_TRUE(link->text().contains(QString::fromStdString(pr->keyUrl))) << id;
        EXPECT_EQ(baseUrl->isVisibleTo(&dlg), id == "compatible") << "the presets' own addresses are fixed: " << id;
        // v1.5 L3: tiers only where the preset has them; a cost estimate (or why there is none) for every preset
        EXPECT_EQ(dlg.tierBox()->isVisibleTo(&dlg), pr->tiers.size() == 3) << id;
        EXPECT_FALSE(dlg.estimateLabel()->text().isEmpty()) << id;
        if (pr->tiers.size() == 3) {
            EXPECT_EQ(dlg.modelBox()->currentText().toStdString(), pr->tierModel(assistant::ModelTier::Balanced)) << "Balanced is the default: " << id;
            EXPECT_TRUE(dlg.estimateLabel()->text().startsWith("About USD")) << id;
            EXPECT_TRUE(note->text().contains("Analyst questions")) << id;
        }
    }
    // Best on Anthropic: the model follows the tier and the settings keep both
    preset->setCurrentIndex(preset->findData(QStringLiteral("anthropic")));
    dlg.tierBox()->setCurrentIndex(dlg.tierBox()->findData(QStringLiteral("best")));
    EXPECT_EQ(dlg.modelBox()->currentText(), QStringLiteral("claude-opus-5-6"));
    EXPECT_EQ(dlg.settings().tier, assistant::ModelTier::Best);
    EXPECT_EQ(dlg.settings().cloud.model, "claude-opus-5-6");
    // v1.5 L2: the local model's analyst result, with the warning of a missed bar
    auto* localEval = dlg.findChild<QLabel*>("ai.localEval");
    ASSERT_NE(localEval, nullptr);
    EXPECT_TRUE(localEval->text().contains("Analyst questions"));
    EXPECT_EQ(localEval->property("severity").toString(), assistant::kLocalAnalystBelowBar ? QStringLiteral("warning") : QString());
    preset->setCurrentIndex(preset->count() - 1);  // as the loop left it
    EXPECT_EQ(dlg.keyEdit()->echoMode(), QLineEdit::Password);
    dlg.keyEdit()->setText(QStringLiteral("sk-ant-TESTKEY-DO-NOT-LEAK-0000"));  // typed, never saved (no Save key click)
    const assistant::AiSettings chosen = dlg.settings();
    EXPECT_EQ(chosen.mode, assistant::AiMode::Cloud);
    saveAiSettings(ini, chosen);
    EXPECT_TRUE(aiModeChosen(ini));
    EXPECT_EQ(loadAiSettings(ini).mode, assistant::AiMode::Cloud);
    QFile f(ini);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_FALSE(f.readAll().contains("TESTKEY")) << "a key never goes into the settings file";
    EXPECT_EQ(assistant::AiClient::requestCount(), before) << "Off and the settings dialog send nothing";
}

// v1.3 K2: the router's confirmations run on the GUI thread while a job waits: the payload preview before the
// project's first cloud call (Don't send stops it; Send sends exactly the previewed text), then no more previews.
// The panel shows the sharing level and the session's calls. Against the local mock server only.
TEST_F(UiFixture, CloudPreviewIsConfirmedOnTheGuiThreadAndThePanelShowsTheCall) {
    test::TempDir dir("ai-cloud");
    services.layoutFile = dir / "cfg" / "layout.ini";
    test::MockHttpServer mock;
    qputenv("EDA_AI_KEY_UITEST", "sk-ant-TESTKEY-DO-NOT-LEAK-0000");
    auto router = std::make_shared<assistant::AiRouter>(nullptr);
    assistant::AiSettings s;
    s.mode = assistant::AiMode::Cloud;
    s.cloud.kind = assistant::ProviderKind::Compatible;
    s.cloud.preset = "compatible";
    s.cloud.label = "Test provider";
    s.cloud.baseUrl = mock.baseUrl() + "/v1";
    s.cloud.model = "test-model";
    s.cloud.keyName = "uitest";
    router->setSettings(s);
    services.ai = router;
    services.assistant = router;
    MainWindow w(services);
    AssistantPanel* panel = w.assistantPanel();
    EXPECT_TRUE(panel->modeChip()->text().startsWith("Cloud")) << panel->modeChip()->text().toStdString();
    EXPECT_TRUE(panel->sharingChip()->isVisibleTo(panel));
    EXPECT_TRUE(panel->sharingChip()->text().contains("1"));
    EXPECT_FALSE(panel->costMeter()->isVisibleTo(panel));

    // The router waits on a job thread while its dialog runs a modal loop on the GUI thread, so a timer (which
    // fires inside that loop) answers it: the dialog named `want` gets the button whose text starts with `label`.
    QString want, label;
    int answered = 0;
    QTimer clicker;
    clicker.setInterval(20);
    QObject::connect(&clicker, &QTimer::timeout, [&] {
        QWidget* m = QApplication::activeModalWidget();
        if (!m || m->objectName() != want) return;
        for (QAbstractButton* b : m->findChildren<QAbstractButton*>())
            if (b->text().startsWith(label)) {
                ++answered;
                b->click();
                return;
            }
    });
    clicker.start();
    auto run = [&](const assistant::ChatRequest& rq) {
        std::atomic<bool> done{false};
        std::optional<Result<assistant::ChatReply>> out;
        std::thread t([&] {
            out = router->chat(rq, nullptr);
            done = true;
        });
        const bool finished = waitFor([&] { return done.load(); }, 30000);
        t.join();  // the router's own timeout ends the call
        EXPECT_TRUE(finished);
        return out;
    };
    assistant::ChatRequest rq;
    rq.system = "s";
    rq.user = "How many rows?";
    want = "ai.previewDialog";
    label = "Don't send";
    auto refused = run(rq);
    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(answered, 1);
    EXPECT_FALSE(refused->isOk()) << "Don't send stops the call";
    EXPECT_TRUE(mock.requests().empty());

    mock.push({200, {}, test::openAiMessage("12 rows")});
    label = "Send";
    auto sent = run(rq);
    ASSERT_TRUE(sent.has_value() && sent->isOk()) << (sent && !sent->isOk() ? sent->status().message() : "");
    EXPECT_EQ(answered, 2);
    EXPECT_EQ((*sent)->text, "12 rows");
    ASSERT_EQ(mock.requests().size(), 1u);
    EXPECT_NE(mock.requests().front().body.find("How many rows?"), std::string::npos);

    mock.push({200, {}, test::openAiMessage("again")});
    auto again = run(rq);
    ASSERT_TRUE(again.has_value() && again->isOk());
    EXPECT_EQ(answered, 2) << "no second preview in the same project";
    EXPECT_EQ(mock.requests().size(), 2u);
    ASSERT_TRUE(waitFor([&] { return panel->costMeter()->isVisibleTo(panel); }));
    EXPECT_TRUE(panel->costMeter()->text().contains("2 calls")) << panel->costMeter()->text().toStdString();
    EXPECT_TRUE(panel->costMeter()->text().contains("Test provider"));
    EXPECT_FALSE(panel->costMeter()->text().contains("TESTKEY"));
    // v1.3 K7: the call log opens from the panel, next to the meter
    auto* logBtn = panel->findChild<QPushButton*>("aiCallLog");
    ASSERT_NE(logBtn, nullptr);
    EXPECT_TRUE(logBtn->isVisibleTo(panel));
    want = "ai.callLogDialog";
    label = "Close";
    const int before = answered;
    logBtn->click();  // modal: the timer closes it
    EXPECT_EQ(answered, before + 1) << "the call log dialog opened";
    qunsetenv("EDA_AI_KEY_UITEST");
}

// v1.3 K4: the cloud extras each sit behind their own switch. A tools answer shows its text, the tool calls on
// request and its proposals (nothing changed); the data story action is locked with the reason until Cloud and its
// switch are on; Review the pipeline exists only with its switch.
TEST_F(UiFixture, CloudExtrasSitBehindTheirSwitchesAndToolsAnswersShowTheirTrace) {
    test::TempDir dir("ai-extras");
    services.layoutFile = dir / "cfg" / "layout.ini";
    auto router = std::make_shared<assistant::AiRouter>(nullptr);
    assistant::AiSettings s;
    s.mode = assistant::AiMode::Cloud;
    s.cloud = assistant::findPreset("anthropic")->spec;
    router->setSettings(s);
    services.ai = router;
    services.assistant = router;
    {
        MainWindow w(services);
        QAction* story = w.findChild<QAction*>("action.report.story");
        ASSERT_NE(story, nullptr);
        EXPECT_FALSE(story->isEnabled());
        EXPECT_TRUE(story->toolTip().contains("Data story in Settings > AI")) << story->toolTip().toStdString();
    }
    s.dataStory = true;
    s.pipelineReview = true;
    router->setSettings(s);
    MainWindow w(services);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "Extras.edaproj", "Extras"));
    QAction* story = w.findChild<QAction*>("action.report.story");
    ASSERT_TRUE(story && story->isEnabled()) << story->toolTip().toStdString();

    AssistantPanel* panel = w.assistantPanel();
    const QJsonObject entry{{"question", "Which region has the most orders?"}, {"dataset", "Shop"}, {"time", "2026-12-17T10:00:00"},
                            {"sql", ""}, {"table", ""}, {"problem", ""}, {"answered", true}, {"repaired", false}, {"truncated", false},
                            {"columns", QJsonArray{}}, {"header", QJsonArray{}}, {"rows", QJsonArray{}}, {"numeric", QJsonArray{}},
                            {"answer", "North has 4 orders [run_sql 1]."},
                            {"trace", QJsonArray{"run_sql {\"sql\":\"SELECT region, count(*) FROM shop GROUP BY 1\"} → region\tn\nnorth\t4"}},
                            {"step", "fill the missing spend_eur with the median"}};
    EXPECT_EQ(panel->setHistory(QJsonArray{entry}), 0);
    auto* answer = panel->findChild<QLabel*>("assistantToolsAnswer");
    ASSERT_NE(answer, nullptr);
    EXPECT_EQ(answer->text(), QStringLiteral("North has 4 orders [run_sql 1]."));
    auto* trace = panel->findChild<QLabel*>("assistantTrace");
    auto* show = panel->findChild<QPushButton*>("assistantShowTrace");
    ASSERT_TRUE(trace && show);
    EXPECT_FALSE(trace->isVisibleTo(panel));
    show->click();
    EXPECT_TRUE(trace->isVisibleTo(panel));
    EXPECT_TRUE(trace->text().contains("SELECT region"));
    bool stepShown = false;
    for (QLabel* l : panel->findChildren<QLabel*>("assistantNote")) stepShown |= l->text().contains("Nothing was changed");
    EXPECT_TRUE(stepShown);
    QJsonArray saved = panel->history();
    ASSERT_EQ(saved.size(), 1);
    EXPECT_EQ(saved[0].toObject().value("answer").toString(), QStringLiteral("North has 4 orders [run_sql 1]."));
    QJsonObject bad = entry;
    bad["trace"] = "not a list";
    EXPECT_EQ(panel->setHistory(QJsonArray{bad}), 1) << "read strictly";
}

// v1.3 K6: with the dummy key in Cloud mode against the local mock (Ask, chart from a sentence, a refused key whose
// error echoes it, the call log, the project, the report, the recipe code, Copy SQL), the key appears nowhere: no
// file under the session folder, not the settings file, not the clipboard, not a visible text.
TEST_F(UiFixture, CloudModeKeepsTheKeyOutOfEveryFileTheClipboardAndTheWindow) {
    const QByteArray key = "sk-ant-TESTKEY-DO-NOT-LEAK-0000";
    test::TempDir dir("ai-leak");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    test::writeText(dir / "shop.csv", "region,spend\nnorth,10\nsouth,20\nnorth,30\nwest,40\n");
    test::MockHttpServer mock;
    mock.setResponder([key](const test::MockRequest& rq) {
        const std::string body = rq.body;
        if (body.find("LEAKPROBE") != std::string::npos)  // a provider that echoes the key in its error
            return test::MockResponse{401, {}, R"({"error":{"message":"Incorrect API key provided: )" + key.toStdString() + "\"}}"};
        if (body.find("You turn a request for a chart") != std::string::npos)
            return test::MockResponse{200, {}, test::openAiMessage(R"({"kind":"column","x":"region","measures":["spend"],"agg":"avg","split":"","bucket":"auto"})")};
        std::smatch m;
        const std::string table = std::regex_search(body, m, std::regex(R"(## Your table\\nTable: ([a-z_0-9]+) \()")) ? m[1].str() : "shop_csv";
        return test::MockResponse{200, {}, test::openAiMessage("SELECT region, sum(spend) AS total FROM " + table + " GROUP BY region ORDER BY region")};
    });
    qputenv("EDA_AI_KEY_LEAKTEST", key);
    auto router = std::make_shared<assistant::AiRouter>(nullptr);
    assistant::AiSettings s;
    s.mode = assistant::AiMode::Cloud;
    s.cloud.kind = assistant::ProviderKind::Compatible;
    s.cloud.preset = "compatible";
    s.cloud.label = "Mock";
    s.cloud.baseUrl = mock.baseUrl() + "/v1";
    s.cloud.model = "mock-model";
    s.cloud.keyName = "leaktest";
    s.contentLogging = false;
    router->setSettings(s);
    const QString ini = QString::fromStdWString(services.layoutFile.wstring());
    saveAiSettings(ini, s);
    router->setCallLog(callLogPath(ini).toStdWString());
    services.ai = router;
    services.assistant = router;
    QTimer sender;  // answers the payload preview (the first cloud call of the project)
    sender.setInterval(20);
    QObject::connect(&sender, &QTimer::timeout, [] {
        QWidget* m = QApplication::activeModalWidget();
        if (!m || m->objectName() != QLatin1String("ai.previewDialog")) return;
        for (QAbstractButton* b : m->findChildren<QAbstractButton*>())
            if (b->text() == QLatin1String("Send")) return b->click();
    });
    sender.start();
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(dir / "Leak.edaproj", "Leak"));
        w.dataPage()->importFiles({QString::fromStdWString((dir / "shop.csv").wstring())}, StorageMode::Imported);
        AssistantPanel* panel = w.assistantPanel();
        ASSERT_TRUE(waitFor([&] { return panel->questionEdit()->isEnabled() && w.dataPage()->currentBaseDataset().has_value(); }, 30000));
        w.showAssistant();
        panel->questionEdit()->setText("Total spend per region?");
        panel->ask();
        ASSERT_TRUE(waitFor([&] { return !panel->busy() && !panel->entries().empty(); }, 30000));
        EXPECT_TRUE(panel->entries().back().answered) << panel->entries().back().problem.toStdString();
        panel->questionEdit()->setText("Average spend per region as columns");
        panel->makeChart();
        ASSERT_TRUE(waitFor([&] { return !panel->busy() && panel->entries().size() == 2; }, 30000));
        panel->questionEdit()->setText("LEAKPROBE how many rows?");
        panel->ask();
        ASSERT_TRUE(waitFor([&] { return !panel->busy(); }, 30000));
        if (auto* copy = panel->findChild<QPushButton*>("assistantCopySql")) copy->click();
        const QString report = w.exportReport();
        ASSERT_FALSE(report.isEmpty());
        const QString code = w.exportRecipeCode();
        ASSERT_FALSE(code.isEmpty());
        ASSERT_TRUE(waitFor([&] { return services.jobs->activeCount() == 0; }, 60000));
        QStringList visible;
        for (QWidget* x : w.findChildren<QWidget*>()) {
            if (auto* l = qobject_cast<QLabel*>(x)) visible << l->text();
            if (auto* e = qobject_cast<QLineEdit*>(x)) visible << e->text();
        }
        visible << w.statusBar()->currentMessage();
        EXPECT_FALSE(visible.join('\n').contains(QString::fromLatin1(key)));
        EXPECT_TRUE(visible.join('\n').contains("did not accept the key")) << "the refused key is reported, without the key";
    }
    sender.stop();
    EXPECT_GE(mock.requests().size(), 3u);
    EXPECT_EQ(mock.requests().front().headers.at("authorization"), "Bearer " + key.toStdString()) << "sent only as the header";
    EXPECT_FALSE(QApplication::clipboard()->text().contains(QString::fromLatin1(key)));
    int files = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir.path())) {
        if (!e.is_regular_file()) continue;
        ++files;
        std::ifstream f(e.path(), std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        EXPECT_EQ(bytes.find(key.toStdString()), std::string::npos) << e.path().string();
        EXPECT_EQ(bytes.find("TESTKEY"), std::string::npos) << e.path().string();
    }
    EXPECT_GE(files, 5) << "the project, the report, the code, the settings and the call log were searched";
    EXPECT_TRUE(std::filesystem::exists(callLogPath(ini).toStdWString()));
    qunsetenv("EDA_AI_KEY_LEAKTEST");
}

TEST_F(UiFixture, AssistantExplainsACardAndARecommendationOpensItsChart) {
    test::TempDir dir("assistant-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm.csv"))}, StorageMode::Imported);
    SuggestionsPanel* panel = w.suggestions();
    ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy() && panel->visibleCards() > 0; }, 30000));
    const auto s = panel->suggestions().front();
    QPushButton* explain = panel->card(s.id)->findChild<QPushButton*>("suggestionExplain");
    ASSERT_TRUE(explain && explain->isEnabled());
    EXPECT_TRUE(panel->askButton()->isEnabled()) << "v1.1 R2: Ask is unlocked with the assistant";
    explain->click();
    ASSERT_TRUE(waitFor([&] {
        QWidget* c = panel->card(s.id);
        return !panel->isExplaining() && c && c->findChild<QLabel*>("suggestionExplanation");
    }, 15000));
    QWidget* card = panel->card(s.id);
    const QString text = card->findChild<QLabel*>("suggestionExplanation")->text();
    EXPECT_TRUE(text.startsWith(QString::number(s.rowsAffected))) << text.toStdString();
    QLabel* cited = card->findChild<QLabel*>("assistantCited");
    ASSERT_NE(cited, nullptr);
    EXPECT_TRUE(cited->text().contains(QStringLiteral("rows_affected = %1").arg(s.rowsAffected))) << cited->text().toStdString();
    // The explanation survives a rebuild of the cards (another dataset change, Project settings).
    panel->setDismissed({});
    ASSERT_NE(panel->card(s.id)->findChild<QLabel*>("suggestionExplanation"), nullptr);

    const int charts = w.explorePage()->chartCount();
    ASSERT_TRUE(panel->recommendButton()->isEnabled());
    panel->recommendButton()->click();
    ASSERT_TRUE(waitFor([&] { return !panel->isRecommending() && panel->recommendationsBox()->findChild<QPushButton*>("recommendationOpen"); }, 15000));
    panel->recommendationsBox()->findChild<QPushButton*>("recommendationOpen")->click();
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->chartCount() == charts + 1; }));
    EXPECT_NE(qobject_cast<DensityView*>(w.explorePage()->chart(w.explorePage()->chartCount() - 1)), nullptr) << "a power-curve density";
    EXPECT_EQ(fake->calls.load(), 2);
}

// v1.1 A1-A3: "Ask Assistant" (header button, Ctrl+K, the Suggestions button) opens the Assistant panel. The answer
// shows its query, the columns it reads and the result; the history is saved with the project and read back
// strictly; "Chart this" draws the answer's rows in Explore.
TEST_F(UiFixture, AssistantPanelAnswersKeepsItsHistoryAndChartsIt) {
    test::TempDir dir("assistant-ask");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "Ask.edaproj", "Ask"));
    w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm.csv"))}, StorageMode::Imported);
    SuggestionsPanel* panel = w.suggestions();
    ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy(); }, 30000));
    AssistantPanel* a = w.assistantPanel();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(w.askAssistantButton(), nullptr);
    EXPECT_TRUE(w.askAssistantButton()->toolTip().contains("Ctrl+K"));
    // the Suggestions button opens the same panel
    ASSERT_TRUE(panel->askButton()->isEnabled());
    EXPECT_EQ(panel->askButton()->text(), "Ask Assistant");
    panel->askButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dock(MainWindow::kAssistantDock)->isVisible(); }));
    EXPECT_FALSE(a->installCard()->isVisible()) << "installed: no install card";
    EXPECT_NE(a->findChild<QLabel*>("betaBadge"), nullptr);
    QLabel* note = a->findChild<QLabel*>("askNote");
    ASSERT_NE(note, nullptr);
    EXPECT_EQ(note->text(), "Check the SQL before you rely on the answer.");
    EXPECT_FALSE(a->askButton()->isEnabled()) << "nothing to ask yet";
    a->questionEdit()->setText("How many rows per turbine?");
    ASSERT_TRUE(a->askButton()->isEnabled());
    a->askButton()->click();
    ASSERT_TRUE(waitFor([&] { return !a->busy(); }, 30000));
    ASSERT_EQ(a->entries().size(), 1u);
    const AssistantEntry& e = a->entries().front();
    EXPECT_TRUE(e.answered) << e.problem.toStdString();
    EXPECT_TRUE(e.sql.startsWith("SELECT turbine, count(*) AS n FROM ")) << e.sql.toStdString();
    EXPECT_TRUE(e.columns.contains("turbine"));
    QPlainTextEdit* sql = a->findChild<QPlainTextEdit*>("askSql");
    ASSERT_NE(sql, nullptr);
    EXPECT_EQ(sql->toPlainText(), e.sql);
    QLabel* reads = a->findChild<QLabel*>("assistantCited");
    ASSERT_NE(reads, nullptr);
    EXPECT_TRUE(reads->text().contains("columns: turbine")) << reads->text().toStdString();
    QTableWidget* t = a->findChild<QTableWidget*>("assistantResult");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->rowCount(), 2);
    ASSERT_EQ(t->columnCount(), 2);
    EXPECT_EQ(t->horizontalHeaderItem(1)->text(), "n");
    EXPECT_EQ(t->item(0, 1)->text(), "200");

    // Chart this: the answer's rows as a chart in Explore (no query of its own)
    const int charts = w.explorePage()->chartCount();
    QPushButton* chartThis = a->findChild<QPushButton*>("assistantChartThis");
    ASSERT_NE(chartThis, nullptr);
    ASSERT_TRUE(chartThis->isEnabled()) << chartThis->toolTip().toStdString();
    chartThis->click();
    ASSERT_EQ(w.explorePage()->chartCount(), charts + 1);
    auto* g = qobject_cast<GalleryChart*>(w.explorePage()->chart(charts));
    ASSERT_NE(g, nullptr);
    EXPECT_TRUE(g->isFixed());
    EXPECT_EQ(g->table().categories.size(), 2u);
    ASSERT_EQ(g->table().series.size(), 1u);
    EXPECT_EQ(g->table().series[0], "n");
    EXPECT_DOUBLE_EQ(g->table().values[0][0], 200.0);

    // the history is in the project: closed, it is gone; reopened, it is back
    const std::filesystem::path proj = dir / "Ask.edaproj";
    EXPECT_TRUE(std::filesystem::exists(proj / project::kAssistantFile));
    w.closeProject();
    EXPECT_TRUE(a->entries().empty());
    ASSERT_TRUE(w.openProject(proj));
    ASSERT_EQ(a->entries().size(), 1u);
    EXPECT_EQ(a->entries().front().sql, e.sql);
    EXPECT_EQ(a->entries().front().rows, e.rows);
}

// v1.1 A4: every chart has Explain (header and right-click menu) and "What should I check next?", answered from
// the values the chart draws and checked against them; without the Assistant the button is locked with the reason.
TEST_F(UiFixture, ExplainThisChartAnswersFromTheValuesItDraws) {
    test::TempDir dir("assistant-chart");
    services.layoutFile = dir / "cfg" / "layout.ini";
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    {
        MainWindow w(services);
        w.show();
        w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm.csv"))}, StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
        ChartView* chart = w.explorePage()->addChart(ChartKind::Histogram, "power_kw");
        ASSERT_NE(chart, nullptr);
        ASSERT_TRUE(waitFor([&] { return !chart->isBusy() && chart->renders() > 0; }, 20000));
        ASSERT_TRUE(chart->explainButton()->isEnabled());
        EXPECT_FALSE(chart->explainCard()->isVisible());
        chart->explainButton()->click();
        ASSERT_TRUE(waitFor([&] { return !chart->isExplaining(); }, 15000));
        const QString text = chart->explanationText();
        EXPECT_TRUE(text.startsWith("The chart shows ")) << text.toStdString();
        QLabel* cited = chart->explainCard()->findChild<QLabel*>("assistantCited");
        ASSERT_NE(cited, nullptr);
        EXPECT_TRUE(cited->text().startsWith("From the chart: points = ")) << cited->text().toStdString();
        chart->explainCard()->findChild<QPushButton*>("chartNextChecks")->click();
        ASSERT_TRUE(waitFor([&] { return !chart->isExplaining(); }, 15000));
        EXPECT_TRUE(chart->explanationText().startsWith("Look at the rows behind")) << chart->explanationText().toStdString();
        EXPECT_EQ(fake->calls.load(), 2);
    }
    services.assistant = nullptr;
    services.assistantLockedReason = "not installed (test).";
    MainWindow w(services);
    w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm2.csv"))}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ChartView* chart = w.explorePage()->addChart(ChartKind::Histogram, "power_kw");
    ASSERT_NE(chart, nullptr);
    EXPECT_FALSE(chart->explainButton()->isEnabled());
    EXPECT_TRUE(chart->explainButton()->toolTip().startsWith("Locked: not installed (test).")) << chart->explainButton()->toolTip().toStdString();
}

// v1.1 A6: the first-start tour shows once; skipping it (or Esc) counts as done; Help shows it again.
// v1.4 S6: eight steps (Start tiles, rail, chart gallery, Customize, Discover, Text health, Suggestions, Ask Assistant).
TEST_F(UiFixture, TheFirstStartTourShowsTheThreeEntryPointsOnce) {
    test::TempDir dir("tour");
    services.layoutFile = dir / "cfg" / "layout.ini";
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.startTourOnFirstStart());
        Tour* t = w.tour();
        ASSERT_NE(t, nullptr);
        EXPECT_EQ(t->stepCount(), 8);
        EXPECT_EQ(t->findChild<QLabel*>("cardTitle")->text(), "Start with a sample");
        t->nextButton()->click();
        EXPECT_EQ(t->step(), 1);
        EXPECT_EQ(t->findChild<QLabel*>("cardTitle")->text(), "The workflow rail");
        QStringList titles;
        for (int i = 2; i < 8; ++i) {
            t->nextButton()->click();
            titles << t->findChild<QLabel*>("cardTitle")->text();
        }
        EXPECT_EQ(titles, QStringList({"The chart gallery", "Customize every chart", "Discover", "Text health", "Suggestions", "Ask Assistant"}));
        const QRect button(w.askAssistantButton()->mapTo(&w, QPoint(0, 0)), w.askAssistantButton()->size());
        EXPECT_GE(t->y(), button.bottom()) << "next to the button it names";
        EXPECT_EQ(t->nextButton()->text(), "Done");
        QTest::keyClick(t, Qt::Key_Escape);
        QCoreApplication::processEvents();
        EXPECT_EQ(w.tour(), nullptr);
    }
    MainWindow again(services);
    again.show();
    EXPECT_FALSE(again.startTourOnFirstStart()) << "skipped once: not shown again";
    QAction* tour = again.findChild<QAction*>("action.help.tour");
    ASSERT_NE(tour, nullptr);
    tour->trigger();
    ASSERT_NE(again.tour(), nullptr);
    again.tour()->skipButton()->click();
}

// v1.4 S0: the title names the version; after an upgrade (an earlier version, or a finished tour from before the
// version was stored) What's new comes once, offers the tour, and Help shows it again.
TEST_F(UiFixture, WhatsNewComesOnceAfterAnUpgradeAndTheTitleNamesTheVersion) {
    test::TempDir dir("whatsnew");
    const QString savedVersion = QCoreApplication::applicationVersion();
    QCoreApplication::setApplicationVersion("1.4.0-test");
    struct Restore { QString v; ~Restore() { QCoreApplication::setApplicationVersion(v); } } restore{savedVersion};
    services.layoutFile = dir / "cfg" / "layout.ini";
    const QString ini = QString::fromStdWString(services.layoutFile.wstring());
    EXPECT_FALSE(isFirstStartOfNewVersion(ini, "9.9", "tour/x")) << "a first start gets the tour, not What's new";
    EXPECT_FALSE(isFirstStartOfNewVersion(ini, "9.9", "tour/x")) << "same version again";
    EXPECT_TRUE(isFirstStartOfNewVersion(ini, "10.0", "tour/x")) << "upgrade";
    {
        QSettings st(ini, QSettings::IniFormat);
        st.remove("app/lastVersion");
        st.setValue(MainWindow::kTourDoneKey, true);  // used before v1.4, when no version was stored
    }
    int shown = 0;
    QTimer clicker;
    clicker.setInterval(20);
    QObject::connect(&clicker, &QTimer::timeout, [&] {
        QWidget* m = QApplication::activeModalWidget();
        if (!m || m->objectName() != "whatsNew") return;
        ++shown;
        EXPECT_TRUE(m->findChild<QLabel*>("cardTitle")->text().contains(QCoreApplication::applicationVersion()));
        m->findChild<QPushButton*>("whatsNew.close")->click();
    });
    clicker.start();
    MainWindow w(services);
    w.show();
    EXPECT_TRUE(w.windowTitle().endsWith(QCoreApplication::applicationVersion())) << w.windowTitle().toStdString();
    EXPECT_FALSE(w.startTourOnFirstStart());
    EXPECT_EQ(shown, 1);
    EXPECT_FALSE(w.startTourOnFirstStart()) << "once per version";
    EXPECT_EQ(shown, 1);
    QAction* again = w.findChild<QAction*>("action.help.whatsNew");
    ASSERT_NE(again, nullptr);
    again->trigger();
    EXPECT_EQ(shown, 2);
}

// v1.1 C: Explore > + Chart shows every chart in six groups; a tile adds the chart with columns from the roles,
// a chart the data cannot draw is locked with the reason. Every gallery kind draws, exports and has a CSV.
TEST_F(UiFixture, ChartGalleryAddsEveryKindItCanDraw) {
    test::TempDir dir("gallery");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "day,shop,region,sales,cost,visits,heading\n";
    for (int i = 0; i < 240; ++i) {
        char day[16];
        std::snprintf(day, sizeof day, "2026-%02d-%02d", 1 + i / 28, 1 + i % 28);
        text += std::string(day) + ",s" + std::to_string(i % 5) + "," + (i % 3 ? "north" : "south") + "," + std::to_string(10 + i % 7) + "," +
                std::to_string(5 + i % 4) + "," + std::to_string(100 + i) + "," + std::to_string((i * 37) % 360) + "\n";
    }
    test::writeText(dir / "shops.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(ex->galleryButton()->isEnabled());
    const auto roles = rolesOf(services, *ex->dataset());
    {
        ChartGalleryDialog dlg(roles, &w);
        std::size_t tiles = 0;
        for (const auto& g : galleryGroups()) tiles += g.tiles.size();
        EXPECT_EQ(galleryGroups().size(), 6u);
        EXPECT_EQ(dlg.findChildren<QToolButton*>().size(), static_cast<qsizetype>(tiles));
        for (data::charts::GalleryKind k : data::charts::galleryKinds()) {
            auto* b = dlg.findChild<QToolButton*>(QStringLiteral("gallery.%1").arg(QString::fromLatin1(data::charts::galleryKindId(k))));
            ASSERT_NE(b, nullptr) << data::charts::galleryKindId(k);
            EXPECT_TRUE(b->isEnabled()) << data::charts::galleryKindId(k) << ": " << b->toolTip().toStdString();
        }
        dlg.findChild<QToolButton*>("gallery.rose")->click();
        EXPECT_EQ(dlg.result(), QDialog::Accepted);
        ASSERT_TRUE(dlg.spec().has_value());
        EXPECT_EQ(dlg.spec()->x, "heading");
    }
    for (data::charts::GalleryKind k : data::charts::galleryKinds()) {
        SCOPED_TRACE(data::charts::galleryKindId(k));
        const auto spec = defaultGallerySpec(k, roles);
        ASSERT_TRUE(spec.has_value());
        ChartView* v = ex->addGallery(*spec);
        ASSERT_NE(v, nullptr);
        ASSERT_TRUE(waitFor([&] { return !v->isBusy() && v->renders() > 0; }, 20000)) << v->badgeText().toStdString();
        EXPECT_GE(v->csvText().count('\n'), 2) << v->csvText().toStdString();
        EXPECT_FALSE(v->pngBytes().isEmpty());
        EXPECT_FALSE(v->badgeText().isEmpty());
    }
    // the Options menu: display options repaint, sort / top N / sectors query again
    auto option = [&](ChartView* v, const char* name) {
        auto* b = v->findChild<QToolButton*>("galleryOptions");
        ASSERT_NE(b, nullptr);
        QAction* a = b->menu()->findChild<QAction*>(QString::fromLatin1(name));
        ASSERT_NE(a, nullptr) << name;
        a->trigger();
        ASSERT_TRUE(waitFor([&] { return !v->isBusy(); }, 20000));
    };
    auto* column = qobject_cast<GalleryChart*>(ex->addGallery(*defaultGallerySpec(data::charts::GalleryKind::Column, roles)));
    ASSERT_TRUE(waitFor([&] { return !column->isBusy() && column->renders() > 0; }, 20000));
    EXPECT_EQ(column->table().categories.size(), 5u) << "s0..s4";
    EXPECT_TRUE(column->findChild<QToolButton*>("galleryOptions")->menu()->findChild<QAction*>("galleryTop.5") != nullptr);
    option(column, "galleryHorizontal");
    EXPECT_TRUE(column->display().horizontal);
    option(column, "galleryStack.1");
    EXPECT_EQ(column->display().stack, GalleryDisplay::Stack::Stacked);
    option(column, "gallerySort.1");
    EXPECT_EQ(column->spec().sort, "name");
    EXPECT_EQ(column->table().categories.front(), "s0");
    auto* rose = qobject_cast<GalleryChart*>(ex->addGallery(*defaultGallerySpec(data::charts::GalleryKind::Rose, roles)));
    ASSERT_TRUE(waitFor([&] { return !rose->isBusy() && rose->renders() > 0; }, 20000));
    option(rose, "gallerySectors.8");
    EXPECT_EQ(rose->table().categories.size(), 8u);
    option(rose, "galleryRoseValue.1");
    EXPECT_TRUE(rose->display().percent);
    EXPECT_FALSE(rose->pngBytes().isEmpty());
    // no direction column: the rose chart is locked with the reason
    data::rules::Roles noAngle = roles;
    std::erase(noAngle.values, std::string("heading"));
    ChartGalleryDialog locked(noAngle, &w);
    auto* roseTile = locked.findChild<QToolButton*>("gallery.rose");
    EXPECT_FALSE(roseTile->isEnabled());
    EXPECT_TRUE(roseTile->toolTip().startsWith("Locked: Needs a direction")) << roseTile->toolTip().toStdString();
}

// v1.1 A5: Make chart turns the sentence into a chart spec (grammar + validation), opens it in Explore with
// "Assistant made: …", keeps it in the history and opens it again from there.
TEST_F(UiFixture, MakeChartOpensTheChartTheAssistantMade) {
    test::TempDir dir("assistant-chart-spec");
    services.layoutFile = dir / "cfg" / "layout.ini";
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    w.show();
    w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm.csv"))}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    AssistantPanel* a = w.assistantPanel();
    w.showAssistant();
    EXPECT_FALSE(a->chartButton()->isEnabled()) << "nothing to chart yet";
    a->questionEdit()->setText("average power per turbine");
    ASSERT_TRUE(a->chartButton()->isEnabled());
    const int charts = w.explorePage()->chartCount();
    a->chartButton()->click();
    ASSERT_TRUE(waitFor([&] { return !a->busy(); }, 30000));
    ASSERT_EQ(a->entries().size(), 1u);
    const AssistantEntry e = a->entries().front();
    EXPECT_TRUE(e.answered) << e.problem.toStdString();
    EXPECT_EQ(e.made, "Column chart: average of power_kw by turbine");
    ASSERT_EQ(w.explorePage()->chartCount(), charts + 1);
    auto* g = qobject_cast<GalleryChart*>(w.explorePage()->chart(charts));
    ASSERT_NE(g, nullptr);
    EXPECT_EQ(g->assistantNote(), "Assistant made: Column chart: average of power_kw by turbine");
    EXPECT_EQ(g->spec().measures, std::vector<std::string>{"power_kw"});
    ASSERT_TRUE(waitFor([&] { return !g->isBusy() && g->renders() > 0; }, 20000));
    EXPECT_EQ(g->table().categories.size(), 2u);
    QLabel* made = a->findChild<QLabel*>("assistantMade");
    ASSERT_NE(made, nullptr);
    EXPECT_EQ(made->text(), "Assistant made: Column chart: average of power_kw by turbine");
    // from the history: the same chart again
    a->findChild<QPushButton*>("assistantOpenChart")->click();
    EXPECT_EQ(w.explorePage()->chartCount(), charts + 2);
    // saved and read back; a tampered spec is left out
    const auto back = assistantEntryFromJson(toJson(e));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->made, e.made);
    QJsonObject bad = toJson(e);
    QJsonObject chart = bad["chart"].toObject();
    chart["kind"] = "treemap";
    bad["chart"] = chart;
    EXPECT_FALSE(assistantEntryFromJson(bad).has_value());
}

// v1.1 A2: the history file is read strictly: a tampered entry is left out (and counted), never shown.
TEST(AssistantHistory, ReadsStrictly) {
    AssistantEntry e;
    e.question = "How many?";
    e.dataset = "d";
    e.time = "2026-12-10T10:00:00";
    e.sql = "SELECT 1 AS n";
    e.table = "d";
    e.answered = true;
    e.header = {"n"};
    e.rows = {{"1"}};
    e.numeric = {true};
    const QJsonObject good = toJson(e);
    const auto back = assistantEntryFromJson(good);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->sql, e.sql);
    EXPECT_EQ(back->rows, e.rows);
    EXPECT_EQ(back->numeric, e.numeric);
    auto broken = [&](auto change) {
        QJsonObject o = good;
        change(o);
        return assistantEntryFromJson(o).has_value();
    };
    EXPECT_FALSE(broken([](QJsonObject& o) { o["sql"] = 3; }));
    EXPECT_FALSE(broken([](QJsonObject& o) { o.remove("question"); }));
    EXPECT_FALSE(broken([](QJsonObject& o) { o["rows"] = QJsonArray{QJsonArray{"1", "2"}}; })) << "a row wider than the header";
    EXPECT_FALSE(broken([](QJsonObject& o) { o["numeric"] = QJsonArray{true, false}; }));
    EXPECT_FALSE(broken([](QJsonObject& o) {
        QJsonArray rows;
        for (int i = 0; i < 201; ++i) rows.append(QJsonArray{"1"});
        o["rows"] = rows;
    })) << "more rows than an answer keeps";
}

// v1.1 A3: without the model the panel is an install card (size, offline, Install) naming the AI pack features.
TEST_F(UiFixture, AssistantPanelOffersTheInstallWhenTheModelIsMissing) {
    test::TempDir dir("assistant-install");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.assistant = nullptr;
    services.assistantInstallRoot = dir / "assistant";
    MainWindow w(services);
    w.show();
    w.showAssistant();
    AssistantPanel* a = w.assistantPanel();
    QCoreApplication::processEvents();
    ASSERT_TRUE(a->installCard()->isVisible());
    const QString text = a->findChild<QLabel*>("assistantInstallText")->text();
    EXPECT_TRUE(text.contains(" GB")) << text.toStdString();
    EXPECT_TRUE(text.contains("offline")) << text.toStdString();
    ASSERT_TRUE(a->installButton()->isVisible());
    EXPECT_FALSE(a->questionEdit()->isVisible());
    bool requested = false;
    QObject::connect(a, &AssistantPanel::installRequested, [&] { requested = true; });
    a->disconnect(&w);  // no download in a test
    a->installButton()->click();
    EXPECT_TRUE(requested);
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QLocale::setDefault(regionLocale(QLocale::system()));  // as main.cpp does
    ::testing::InitGoogleTest(&argc, argv);
    eda::installCrashHandler(std::filesystem::current_path() / "crash", "ui-test");  // a rare silent exit leaves its stack here
    return RUN_ALL_TESTS();
}

// Phase U: Data > Make time windows… creates a window dataset (window.fixed step), recorded in the
// recipe and replayed on reopen; the dialog refuses an invalid spec with a reason.
TEST_F(UiFixture, TimeWindowsBecomeANewDatasetRecordedAndReplayed) {
    test::TempDir dir("windows");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "farm.csv";
    std::string text = "ts,turbine,wind_speed,power_kw\n";
    for (int i = 0; i < 60; ++i) {
        const int k = i / 2;
        char ts[32];
        std::snprintf(ts, sizeof ts, "2021-03-01 %02d:%02d:00", k / 6, (k % 6) * 10);
        text += std::string(ts) + "," + std::to_string(i % 2) + "," + std::to_string(5 + k % 7) + "," + std::to_string(100 * (k % 7)) + "\n";
    }
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "Windows.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Windows"));
        EXPECT_EQ(w.createWindowDialog(), nullptr);  // no dataset yet
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
        ASSERT_NE(w.findChild<QAction*>("action.data.windows"), nullptr);

        WindowDialog* dlg = w.createWindowDialog();
        ASSERT_NE(dlg, nullptr);
        // defaults come from the detected roles
        const auto spec = dlg->spec();
        EXPECT_EQ(spec.entity, "turbine");
        EXPECT_EQ(spec.time, "ts");
        EXPECT_EQ(spec.signalColumns, (std::vector<std::string>{"wind_speed", "power_kw"}));
        EXPECT_TRUE(dlg->okButton()->isEnabled());
        // no signal -> refused with the reason
        auto* list = dlg->findChild<QListWidget*>("windowSignals");
        ASSERT_NE(list, nullptr);
        std::vector<QListWidgetItem*> checked;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked) checked.push_back(list->item(i));
        for (auto* it : checked) it->setCheckState(Qt::Unchecked);
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        EXPECT_TRUE(dlg->problem().contains("signal")) << dlg->problem().toStdString();
        for (auto* it : checked) it->setCheckState(Qt::Checked);
        EXPECT_TRUE(dlg->okButton()->isEnabled());
        w.acceptWindowDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto win = catalog.list().back();
        EXPECT_EQ(win.rowCount, 10u);  // 2 turbines x 30 rows, windows of 6 every 6
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(DISTINCT turbine) FROM " + win.relation), 2);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + win.relation + " WHERE n_rows = 6"), 10);
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[1].op, "window.fixed");
        EXPECT_EQ(steps[1].inputs[0], steps[0].output);
        EXPECT_EQ(steps[1].params.value("length").toInt(), 6);
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto win = catalog.list().back();
        EXPECT_EQ(win.rowCount, 10u);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + win.relation + " WHERE power_kw_max >= power_kw_mean"), 10);
    }
}

// v1.0 item 4: Data > Group similar texts runs the worker in a job (here a fake run with the same
// file contract), adds a dataset version with text_group / text_map_x / text_map_y, records a
// text.groups step, opens the map and the group list; a group selects its rows and the grid
// lists them. Reopening replays the step from the cached run without starting the worker again.
TEST_F(UiFixture, TextGroupsBecomeADatasetVersionWithAMapLinkedToTheGrid) {
    test::TempDir dir("textgroups-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::atomic<int> runs{0};
    services.textGroupRunner = [this, &runs](const workers::TextGroupJob& job, const CancellationToken*) -> Result<workers::TextGroupSummary> {
        ++runs;
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        // group = first word: gear -> 0, pitch -> 1, anything else -> -1 (noise)
        const std::string in = "read_parquet(" + quoteLiteral(job.dataPath.generic_string()) + ")";
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CAST(id AS FLOAT) AS x, 0::FLOAT AS y, CASE split_part(text, ' ', 1) "
                                                "WHEN 'gear' THEN 0 WHEN 'pitch' THEN 1 ELSE -1 END::INTEGER AS cluster, 0::FLOAT AS outlier FROM " +
                                                    in + ") TO " + quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        const std::string json = R"({"status":"ok","rows":9,"distinct_texts":9,"noise_rows":1,"cache_hits":0,"clusters":[)"
                                 R"({"cluster":0,"rows":5,"keywords":["gear","oil"]},{"cluster":1,"rows":3,"keywords":["pitch"]}]})";
        test::writeText(workers::textGroupResultPath(job.jobDir), json);
        return workers::parseTextGroupResult(json);
    };
    const std::filesystem::path csv = dir / "log.csv";
    std::string text = "n,note\n";
    for (int i = 0; i < 5; ++i) text += std::to_string(i) + ",gear oil leak " + std::to_string(i) + "\n";
    for (int i = 5; i < 8; ++i) text += std::to_string(i) + ",pitch motor fault " + std::to_string(i) + "\n";
    text += "8,\n9,yaw stop\n";  // one empty text (no group, NULL) and one noise text
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "Texts.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Texts"));
        QAction* act = w.findChild<QAction*>("action.data.textgroups");
        ASSERT_NE(act, nullptr);
        EXPECT_TRUE(act->isEnabled());
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));

        w.groupTexts("note");
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && w.findChild<TextGroupsView*>("textGroupsView"); }, 30000));
        EXPECT_EQ(runs.load(), 1);
        const auto g = catalog.list().back();
        EXPECT_EQ(g.rowCount, 10u);
        EXPECT_EQ(*queryString(*conn, "SELECT string_agg(coalesce(text_group::VARCHAR, 'null'), ',' ORDER BY n) FROM " + g.relation),
                  "0,0,0,0,0,1,1,1,null,-1");
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[1].op, "text.groups");
        EXPECT_EQ(steps[1].params.value("column").toString(), "note");
        EXPECT_EQ(steps[1].inputs[0], steps[0].output);

        // the map (density of text_map_x / text_map_y) and the group list are open in Explore
        ExplorePage* ex = w.explorePage();
        ASSERT_EQ(ex->chartCount(), 2);
        EXPECT_NE(ex->chart(0), nullptr);
        auto* groups = w.findChild<TextGroupsView*>("textGroupsView");
        ASSERT_EQ(groups->table()->rowCount(), 3);  // two groups + "no group"
        EXPECT_EQ(groups->table()->item(0, 3)->text(), "gear, oil");
        // a group selects its rows; the grid lists them
        groups->selectGroup(1);
        EXPECT_EQ(w.selection()->datasetId(), g.id);
        EXPECT_TRUE(w.selection()->describe().contains("text_group")) << w.selection()->describe().toStdString();
        ex->findChild<QPushButton*>("selectionShow")->click();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->isShowingSelection() && w.dataPage()->previewModel()->rowCount() == 3; }, 20000));
        w.dataPage()->showSelection(std::nullopt);
        // 4c: label whole groups -> label.cluster steps, new versions with text_label; the map and the
        // list reopen on each version with the labels so far; export CSV and Label Studio JSON
        groups->requestLabel(0, "gearbox");
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        const auto l1 = catalog.list().back();
        EXPECT_EQ(*queryString(*conn, "SELECT string_agg(coalesce(text_label, '-'), ',' ORDER BY n) FROM " + l1.relation),
                  "gearbox,gearbox,gearbox,gearbox,gearbox,-,-,-,-,-");
        groups = w.findChild<TextGroupsView*>("textGroupsView");
        ASSERT_NE(groups, nullptr);
        EXPECT_EQ(groups->datasetId(), l1.id);
        EXPECT_EQ(groups->table()->item(0, 2)->text(), "gearbox");
        EXPECT_EQ(ex->chartCount(), 2);  // map + list again
        groups->requestLabel(1, "pitch");
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4; }, 30000));
        const auto l2 = catalog.list().back();
        EXPECT_EQ(l2.name, l1.name);  // one "· labelled" suffix
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(text_label) FROM " + l2.relation), 8);
        groups = w.findChild<TextGroupsView*>("textGroupsView");
        ASSERT_NE(groups, nullptr);
        EXPECT_EQ(groups->datasetId(), l2.id);
        EXPECT_EQ(groups->table()->item(0, 2)->text(), "gearbox");
        EXPECT_EQ(groups->table()->item(1, 2)->text(), "pitch");
        {
            const auto& st = w.project()->recipe().steps;
            ASSERT_EQ(st.size(), 4u);
            EXPECT_EQ(st[2].op, "label.cluster");
            EXPECT_EQ(st[2].inputs[0], st[1].output);
            EXPECT_EQ(st[3].inputs[0], st[2].output);
            EXPECT_EQ(st[3].params.value("label").toString(), "pitch");
        }
        const std::filesystem::path labelsCsv = dir / "labels.csv", labelsJson = dir / "tasks.json";
        w.exportTextLabels(groups->datasetId(), groups->textColumn(), QString::fromStdWString(labelsCsv.wstring()));
        ASSERT_TRUE(waitFor([&] {
            auto r = queryInt64(*conn, "SELECT count(*) FROM read_csv(" + quoteLiteral(labelsCsv.generic_string()) + ", header = true) WHERE label_set = 'text_label'");
            return r.isOk() && *r == 8;
        }, 20000));
        w.exportTextLabels(groups->datasetId(), groups->textColumn(), QString::fromStdWString(labelsJson.wstring()));
        ASSERT_TRUE(waitFor([&] {
            auto r = queryInt64(*conn, "SELECT count(*) FILTER (WHERE len(annotations) = 1) * 100 + count(*) FROM read_json(" +
                                           quoteLiteral(labelsJson.generic_string()) + ")");
            return r.isOk() && *r == 809;  // 9 texts (the empty one is no task), 8 labelled
        }, 20000));
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4; }, 30000));  // base, groups, two label steps
        EXPECT_EQ(runs.load(), 1);  // replayed from the cached run
        const auto g = catalog.list().back();
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + g.relation + " WHERE text_group = 0"), 5);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(text_label) FROM " + g.relation), 8);  // the labels replay too
    }
}

// v1.2 U4c: Suggest names asks the Assistant per group (its terms and its most common texts); the names
// are shown, cite their terms, are editable and are what Label group offers. Locked without the Assistant.
TEST_F(UiFixture, TextGroupNamesAreSuggestedByTheAssistant) {
    test::TempDir dir("textgroup-names");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    services.textGroupRunner = [this](const workers::TextGroupJob& job, const CancellationToken*) -> Result<workers::TextGroupSummary> {
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        const std::string in = "read_parquet(" + quoteLiteral(job.dataPath.generic_string()) + ")";
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CAST(id AS FLOAT) AS x, 0::FLOAT AS y, CASE split_part(text, ' ', 1) "
                                                "WHEN 'gear' THEN 0 WHEN 'pitch' THEN 1 ELSE -1 END::INTEGER AS cluster, 0::FLOAT AS outlier FROM " +
                                                    in + ") TO " + quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        const std::string json = R"({"status":"ok","rows":9,"distinct_texts":9,"noise_rows":1,"cache_hits":0,"clusters":[)"
                                 R"({"cluster":0,"rows":5,"keywords":["gear","oil"]},{"cluster":1,"rows":3,"keywords":["pitch"]}]})";
        test::writeText(workers::textGroupResultPath(job.jobDir), json);
        return workers::parseTextGroupResult(json);
    };
    const std::filesystem::path csv = dir / "log.csv";
    std::string text = "n,note\n";
    for (int i = 0; i < 5; ++i) text += std::to_string(i) + ",gear oil leak" + (i < 3 ? "" : " again") + "\n";
    for (int i = 5; i < 8; ++i) text += std::to_string(i) + ",pitch motor fault\n";
    text += "8,yaw stop\n";
    test::writeText(csv, text);
    const auto grouped = [&](MainWindow& w) {
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        EXPECT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        EXPECT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
        w.groupTexts("note");
        EXPECT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && w.findChild<TextGroupsView*>("textGroupsView"); }, 30000));
        return w.findChild<TextGroupsView*>("textGroupsView");
    };
    {
        MainWindow w(services);  // no Assistant: locked, with the reason
        ASSERT_TRUE(w.newProject(dir / "A.edaproj", "A"));
        TextGroupsView* groups = grouped(w);
        ASSERT_NE(groups, nullptr);
        EXPECT_FALSE(groups->suggestButton()->isEnabled());
        EXPECT_TRUE(groups->table()->isColumnHidden(TextGroupsView::kNameColumn)) << "no empty name column";
        EXPECT_TRUE(groups->suggestButton()->toolTip().startsWith("Locked: ")) << groups->suggestButton()->toolTip().toStdString();
    }
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "B.edaproj", "B"));
    TextGroupsView* groups = grouped(w);
    ASSERT_NE(groups, nullptr);
    ASSERT_TRUE(groups->suggestButton()->isEnabled());
    EXPECT_FALSE(groups->table()->isColumnHidden(TextGroupsView::kNameColumn));
    groups->suggestButton()->click();
    ASSERT_TRUE(waitFor([&] { return groups->suggestButton()->isEnabled(); }, 30000));
    EXPECT_EQ(fake->calls.load(), 2) << "one call per group, none for the texts that fit no group";
    EXPECT_EQ(groups->suggestedName(0), "About gear");
    EXPECT_EQ(groups->suggestedName(1), "About pitch");
    EXPECT_TRUE(groups->table()->item(0, TextGroupsView::kNameColumn)->toolTip().contains("gear")) << "cites its terms";
    EXPECT_TRUE(groups->table()->item(0, TextGroupsView::kNameColumn)->flags() & Qt::ItemIsEditable);
    EXPECT_FALSE(groups->table()->item(0, 2)->flags() & Qt::ItemIsEditable) << "only the name is editable";
    EXPECT_TRUE(groups->findChild<QLabel*>("muted") != nullptr);
    // the names come back on the next version (after a label)
    groups->requestLabel(0, groups->suggestedName(0));
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
    groups = w.findChild<TextGroupsView*>("textGroupsView");
    ASSERT_NE(groups, nullptr);
    EXPECT_EQ(groups->table()->item(0, 2)->text(), "About gear");
    EXPECT_EQ(groups->suggestedName(1), "About pitch");
}

// QUESTIONS #69: Settings > Exact outlier score for text groups is kept in the settings file, sends
// outlier_score=exact to the worker, is recorded in the step (so a replay and the report keep it),
// and the group list says which score was computed.
TEST_F(UiFixture, ExactOutlierScoreSettingReachesTheWorkerTheStepAndTheView) {
    test::TempDir dir("textgroups-exact");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::vector<bool> exactRuns;
    std::vector<std::string> methods;
    services.textGroupRunner = [this, &exactRuns, &methods](const workers::TextGroupJob& job, const CancellationToken*) -> Result<workers::TextGroupSummary> {
        exactRuns.push_back(job.exactOutlierScore);
        methods.push_back(job.clusterMethod);
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        const std::string in = "read_parquet(" + quoteLiteral(job.dataPath.generic_string()) + ")";
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, 0::FLOAT AS x, 0::FLOAT AS y, 0::INTEGER AS cluster, 0::FLOAT AS outlier FROM " + in +
                                                    ") TO " + quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        const std::string json = std::string(R"({"status":"ok","rows":4,"distinct_texts":4,"noise_rows":0,"cache_hits":0,"outlier_score":")") +
                                 (job.exactOutlierScore ? "exact" : "approximate") + R"(","clusters":[{"cluster":0,"rows":4,"keywords":["gear"]}]})";
        test::writeText(workers::textGroupResultPath(job.jobDir), json);
        return workers::parseTextGroupResult(json);
    };
    const std::filesystem::path csv = dir / "log.csv";
    test::writeText(csv, "n,note\n1,gear a\n2,gear b\n3,gear c\n4,gear d\n");
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "Exact.edaproj", "Exact"));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    const auto base = *w.dataPage()->currentDataset();

    // default: approximate (from 4,096 texts on), nothing recorded in the step
    QAction* setting = w.findChild<QAction*>("action.settings.exactOutlierScore");
    ASSERT_NE(setting, nullptr);
    EXPECT_TRUE(setting->isCheckable());
    EXPECT_FALSE(setting->isChecked());
    w.groupTexts("note");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && w.findChild<TextGroupsView*>("textGroupsView"); }, 30000));
    EXPECT_FALSE(w.project()->recipe().steps.back().params.contains("outlier_score"));
    auto* intro = w.findChild<TextGroupsView*>("textGroupsView")->findChild<QLabel*>("textGroupsIntro");
    ASSERT_NE(intro, nullptr);
    EXPECT_TRUE(intro->text().contains("Outlier score: approximate")) << intro->text().toStdString();

    // switched on: saved, sent to the worker, recorded in the step, shown in the list
    setting->setChecked(true);
    EXPECT_TRUE(QSettings(QString::fromStdWString(services.layoutFile.wstring()), QSettings::IniFormat).value("analysis/exact_outlier_score").toBool());
    w.dataPage()->selectDataset(base.id);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset() && w.dataPage()->currentDataset()->id == base.id; }, 10000));
    w.groupTexts("note");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
    ASSERT_TRUE(waitFor([&] {
        auto* v = w.findChild<TextGroupsView*>("textGroupsView");
        auto* l = v ? v->findChild<QLabel*>("textGroupsIntro") : nullptr;
        return l && l->text().contains("Outlier score: exact.");
    }, 10000));
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("outlier_score").toString(), "exact");
    EXPECT_EQ(exactRuns, (std::vector<bool>{false, true}));
    EXPECT_EQ(methods, (std::vector<std::string>{"hdbscan", "hdbscan"}));
    EXPECT_FALSE(w.project()->recipe().steps.back().params.contains("cluster_method"));

    // v1.4 S3: DBSCAN is the other way to group texts; it reaches the worker and the step
    w.dataPage()->selectDataset(base.id);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset() && w.dataPage()->currentDataset()->id == base.id; }, 10000));
    w.groupTexts("note", "dbscan");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4; }, 30000));
    EXPECT_EQ(methods.back(), "dbscan");
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("cluster_method").toString(), "dbscan");
}

// Phase U: a text column is marked from its header menu, the card says "free text", and the mark
// is a project setting that comes back on reopen. Numeric columns have no such menu.
TEST_F(UiFixture, TextColumnsAreMarkedInTheHeaderAndKeptInTheProject) {
    test::TempDir dir("textcols");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "events.csv";
    const char* msgs[] = {"Pitch system fault on blade A", "Yaw misalignment detected and restart", "Grid loss turbine stopped",
                          "Gearbox oil temperature high warning", "Manual stop by service team"};
    std::string text = "ts,turbine,message,power_kw\n";
    for (int i = 0; i < 120; ++i) {
        char ts[32];
        std::snprintf(ts, sizeof ts, "2021-03-01 %02d:%02d:00", i / 6, (i % 6) * 10);
        text += std::string(ts) + "," + std::to_string(i % 3) + ",\"" + msgs[i % 5] + " #" + std::to_string(i % 17) + "\"," + std::to_string(i * 10) + "\n";
    }
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "Text.edaproj";
    auto column = [](MainWindow& w, const QString& name) {
        auto* m = w.dataPage()->previewModel();
        for (int c = 0; c < m->columnCount(); ++c)
            if (m->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString() == name) return c;
        return -1;
    };
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Text"));
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        HeaderCards* cards = w.dataPage()->headerCards();
        ASSERT_TRUE(waitFor([&] { return cards->hasProfiles(); }, 30000));
        const int msg = column(w, "message"), power = column(w, "power_kw");
        ASSERT_GE(msg, 0);
        ASSERT_GE(power, 0);
        ASSERT_TRUE(cards->profile(msg)->looksLikeText);
        EXPECT_TRUE(cards->typeLine(msg).startsWith("text")) << cards->typeLine(msg).toStdString();
        EXPECT_EQ(w.dataPage()->headerMenu(power), nullptr);  // numbers cannot be free text

        std::unique_ptr<QMenu> menu(w.dataPage()->headerMenu(msg));
        ASSERT_NE(menu, nullptr);
        QAction* mark = menu->findChild<QAction*>("action.header.text");
        ASSERT_NE(mark, nullptr);
        EXPECT_TRUE(mark->text().contains("looks like text"));
        EXPECT_FALSE(mark->isChecked());
        mark->trigger();
        EXPECT_TRUE(cards->isTextColumn("message"));
        EXPECT_TRUE(cards->typeLine(msg).startsWith("free text")) << cards->typeLine(msg).toStdString();
        EXPECT_EQ(w.analysisSettings().textColumns, (std::set<std::string>{"message"}));
        EXPECT_EQ(w.project()->info().settings.at("text_columns"), "[\"message\"]");
        w.closeProject();
        EXPECT_FALSE(cards->isTextColumn("message"));  // the mark belongs to the project
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->headerCards()->hasProfiles(); }, 30000));
        HeaderCards* cards = w.dataPage()->headerCards();
        EXPECT_TRUE(cards->isTextColumn("message"));
        const int msg = column(w, "message");
        EXPECT_TRUE(cards->typeLine(msg).startsWith("free text"));
        // unmark
        std::unique_ptr<QMenu> menu(w.dataPage()->headerMenu(msg));
        QAction* mark = menu->findChild<QAction*>("action.header.text");
        EXPECT_TRUE(mark->isChecked());
        mark->trigger();
        EXPECT_FALSE(cards->isTextColumn("message"));
        EXPECT_TRUE(w.analysisSettings().textColumns.empty());
    }
}

// v1.0 item 2: a folder of per-turbine CSVs becomes one dataset with a source column; schema
// differences are listed in Problems; the import.union step replays on reopen.
// G3: JSON and documents through the options dialog, recorded and replayed; and a table without a
// time column works on every page (Overview, checks, statistics, charts, report).
TEST_F(UiFixture, JsonAndDocumentsImportAndATableWithoutTimeWorksEverywhere) {
    test::TempDir dir("sources");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir / "ws";
    services.textGroups = {};  // no AI pack
    std::string people = "[";
    for (int i = 0; i < 300; ++i)
        people += std::string(i ? "," : "") + "{\"id\": " + std::to_string(1000 + i) + ", \"home\": {\"city\": \"" + (i % 3 ? "Oslo" : i % 2 ? "oslo " : "Rome") +
                  "\"}, \"income\": " + std::to_string(200 + (i * 37) % 91 + (i % 3 ? 0 : 60)) + ", \"age\": " + std::to_string(20 + (i * 13) % 50) + "}";
    test::writeText(dir / "people.json", people + "]");
    test::writeText(dir / "a.txt", "One.\n\nTwo.");
    test::writeText(dir / "b.md", "Three.");
    const std::filesystem::path proj = dir / "Sources.edaproj";
    const auto path = [&](const char* name) { return QString::fromStdWString((dir / name).wstring()); };
    const auto dialog = [](MainWindow& w) {
        SourceImportDialog* open = nullptr;
        for (auto* d : w.findChildren<SourceImportDialog*>())
            if (d->isVisible()) open = d;
        return open;
    };
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Sources"));
        ASSERT_NE(w.findChild<QAction*>("action.import.documents"), nullptr);
        QMimeData drop;
        drop.setUrls({QUrl::fromLocalFile(path("people.json")), QUrl::fromLocalFile(path("x.exe"))});
        EXPECT_EQ(w.importDropped(&drop), 1);
        SourceImportDialog* dlg = dialog(w);
        ASSERT_NE(dlg, nullptr);
        EXPECT_TRUE(dlg->flattenBox()->isChecked());
        dlg->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 30000));
        const auto ds = *w.dataPage()->currentDataset();
        EXPECT_EQ(ds.rowCount, 300u);
        EXPECT_EQ(ds.columns[1].name, "home.city");

        // checks, without a time column
        ASSERT_TRUE(waitFor([&] { return w.suggestions()->hasResults() && !w.suggestions()->isBusy(); }, 30000));
        std::set<std::string> kinds;
        for (const auto& s : w.suggestions()->suggestions()) {
            kinds.insert(s.kind);
            EXPECT_TRUE(s.timeFrom.empty()) << s.kind;
        }
        EXPECT_TRUE(kinds.count("inconsistent_categories"));
        EXPECT_TRUE(kinds.count("id_or_leakage")) << "the id column";
        // overview, charts and statistics
        EXPECT_EQ(w.overviewPage()->tileCount(), 1);
        w.explorePage()->setDataset(ds);
        for (ChartKind k : allChartKinds()) {
            ChartView* v = w.explorePage()->addChart(k);
            if (k == ChartKind::TimeSeries || k == ChartKind::Crosstab || k == ChartKind::Calendar || k == ChartKind::Polar) {  // no time column, one category only, no angle
                EXPECT_EQ(v, nullptr) << toString(k);
                continue;
            }
            ASSERT_NE(v, nullptr) << toString(k);
            ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000)) << toString(k);
            EXPECT_FALSE(v->csvText().isEmpty()) << toString(k);
        }
        EXPECT_TRUE(w.explorePage()->findChild<QPushButton*>("explore.add.0")->isHidden()) << "no time column, no time series";
        EXPECT_FALSE(w.findChild<QAction*>("action.chart.0")->isVisible());
        analytics::stats::TestSpec spec;
        spec.relation = ds.relation;
        spec.test = "welch_anova";
        spec.value = "income";
        spec.group = "home.city";
        auto result = analytics::stats::runTest(*conn, spec);
        ASSERT_TRUE(result.isOk()) << result.status().toString();
        // report
        const QString html = w.exportReport();
        ASSERT_FALSE(html.isEmpty());
        ASSERT_TRUE(waitFor([&] { return QFileInfo::exists(html.chopped(5) + ".pdf"); }, 60000));
        QFile f(html);
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        EXPECT_TRUE(f.readAll().contains("home.city"));

        // documents: a PDF is locked without the AI pack; the others become one dataset
        w.openSources({path("a.txt"), path("c.pdf")});
        dlg = dialog(w);
        ASSERT_NE(dlg, nullptr);
        EXPECT_FALSE(dlg->importButton()->isEnabled());
        EXPECT_TRUE(dlg->findChild<QLabel*>("source.locked")->text().contains("AI pack"));
        dlg->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        w.openSources({path("a.txt"), path("b.md")});
        dlg = dialog(w);
        ASSERT_NE(dlg, nullptr);
        EXPECT_TRUE(dlg->importButton()->isEnabled());
        dlg->paragraphsButton()->setChecked(true);
        dlg->nameEdit()->setText("My texts");
        dlg->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        EXPECT_EQ(w.dataPage()->currentDataset()->rowCount, 3u);
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[0].op, "import.source");
        EXPECT_EQ(steps[0].params.value("kind").toString(), QStringLiteral("json"));
        EXPECT_TRUE(steps[0].params.value("flatten").toBool());
        EXPECT_EQ(steps[1].inputs.size(), 2u);
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        std::map<std::string, std::uint64_t> rows;
        for (const auto& d : catalog.list()) rows[d.name] = d.rowCount;
        EXPECT_EQ(rows["people"], 300u);
        EXPECT_EQ(rows["My texts"], 3u);
        EXPECT_EQ(w.project()->recipe().steps.size(), 2u) << "replaying adds no steps";
    }
}

TEST_F(UiFixture, FolderOfFilesImportsAsOneDatasetWithASourceColumn) {
    test::TempDir dir("union");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const auto data = dir / "farm";
    std::filesystem::create_directories(data);
    for (int t = 1; t <= 3; ++t) {
        std::string text = t == 3 ? "ts,power_kw\n" : "ts,power_kw,wind_speed\n";
        for (int i = 0; i < 10; ++i) {
            char ts[32];
            std::snprintf(ts, sizeof ts, "2021-03-01 %02d:%02d:00", i / 6, (i % 6) * 10);
            text += std::string(ts) + "," + std::to_string(100 * t + i) + (t == 3 ? "" : "," + std::to_string(5 + i)) + "\n";
        }
        test::writeText(data / ("T0" + std::to_string(t) + ".csv"), text);
    }
    const std::filesystem::path proj = dir / "Union.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Union"));
        ASSERT_NE(w.findChild<QAction*>("action.import.folder"), nullptr);
        ASSERT_NE(w.findChild<QAction*>("action.import.union"), nullptr);
        w.importUnion({}, data, "farm");
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 30000));
        const auto ds = catalog.list().back();
        EXPECT_EQ(ds.name, "farm");
        EXPECT_EQ(ds.rowCount, 30u);
        EXPECT_EQ(ds.columns.front().name, "source");
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + ds.relation + " WHERE source = 'T03' AND wind_speed IS NULL"), 10);
        EXPECT_EQ(w.problems()->count(), 1);  // wind_speed missing in T03.csv
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 1u);
        EXPECT_EQ(steps[0].op, "import.union");
        EXPECT_EQ(steps[0].inputs.size(), 3u);
        EXPECT_EQ(steps[0].params.value("source_column").toString(), "source");
        // the source column works as the entity: windows per file
        WindowDialog* dlg = w.createWindowDialog();
        ASSERT_NE(dlg, nullptr);
        delete dlg;
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 30000));
        const auto ds = catalog.list().back();
        EXPECT_EQ(ds.rowCount, 30u);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(DISTINCT source) FROM " + ds.relation), 3);
    }
    // a folder without data files is reported, nothing imported
    {
        MainWindow w(services);
        std::filesystem::create_directories(dir / "empty");
        w.importUnion({}, dir / "empty", "empty");
        ASSERT_TRUE(waitFor([&] { return w.problems()->count() == 1; }, 30000)) << "problems: " << w.problems()->count();
        EXPECT_EQ(w.dataPage()->datasetCount(), 0);
    }
}

// v1.0 Statistics: the advisor recommends a test from the column kinds, runs it in a job and
// shows a card with the numbers, a sentence and the SCADA warnings; Describe fills a table.
TEST_F(UiFixture, StatisticsAdvisorRunsATestAndShowsTheCard) {
    test::TempDir dir("stats");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    StatisticsPage* page = w.statisticsPage();
    ASSERT_NE(page, nullptr);
    EXPECT_TRUE(page->findChild<EmptyState*>("statsEmpty")->isVisibleTo(page));
    w.openSample();
    EXPECT_EQ(page->tabs(), nullptr) << "built on the first dataset";
    ASSERT_TRUE(waitFor([&] { return page->tabs() && page->tabs()->isVisibleTo(page); }, 60000));
    w.workflow()->activate(WorkflowRail::Stage::Statistics);
    EXPECT_EQ(w.workspace()->currentWidget(), page);
    page->tabs()->setCurrentIndex(1);  // Test

    auto* column = page->findChild<QComboBox*>("stats.column");
    auto* other = page->findChild<QComboBox*>("stats.other");
    auto* test = page->findChild<QComboBox*>("stats.test");
    auto* run = page->findChild<QPushButton*>("stats.run");
    column->setCurrentIndex(column->findData("flow_l_min"));
    other->setCurrentIndex(other->findData("machine"));
    ASSERT_TRUE(waitFor([&] { return test->count() > 0; }, 30000)) << "levels of machine are read in a job";
    EXPECT_EQ(test->currentData().toString(), "welch_anova") << "6 groups, numeric values";
    EXPECT_TRUE(test->currentText().contains("recommended"));
    ASSERT_TRUE(run->isEnabled());
    QSignalSpy ready(page, &StatisticsPage::resultReady);
    run->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 60000));
    ASSERT_TRUE(page->lastResult().has_value());
    EXPECT_EQ(page->lastResult()->test, "welch_anova");
    EXPECT_FALSE(page->findChild<QLabel*>("stats.sentence")->text().isEmpty());
    QStringList warnings;
    for (auto* l : page->findChildren<QLabel*>("stats.check.warn")) warnings << l->text();
    EXPECT_TRUE(warnings.join("\n").contains("Large sample")) << warnings.join("\n").toStdString();
    EXPECT_TRUE(warnings.join("\n").contains("autocorrelation")) << warnings.join("\n").toStdString();
    auto* explain = page->findChild<QPushButton*>("stats.explain");
    ASSERT_NE(explain, nullptr);
    EXPECT_FALSE(explain->isEnabled()) << "no assistant installed in this fixture";
    EXPECT_TRUE(explain->toolTip().startsWith("Locked"));

    // a two-sample test on 6 groups asks which two
    test->setCurrentIndex(test->findData("welch_t"));
    auto* levelA = page->findChild<QComboBox*>("stats.levelA");
    EXPECT_TRUE(levelA->isVisibleTo(page));
    EXPECT_EQ(levelA->count(), 6);
    run->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 2; }, 60000));
    EXPECT_EQ(page->lastResult()->groups.size(), 2u);

    // z for a mean needs a known sigma
    other->setCurrentIndex(0);
    ASSERT_TRUE(waitFor([&] { return test->findData("z_mean") >= 0; }));
    test->setCurrentIndex(test->findData("z_mean"));
    EXPECT_FALSE(run->isEnabled());
    page->findChild<QDoubleSpinBox*>("stats.sigma")->setValue(100);
    EXPECT_TRUE(run->isEnabled());

    // Describe: one row per numeric column
    page->tabs()->setCurrentIndex(0);
    page->findChild<QPushButton*>("stats.describe.run")->click();
    auto* table = page->findChild<QTableWidget*>("stats.describe.table");
    ASSERT_TRUE(waitFor([&] { return table->rowCount() > 0; }, 60000));
    int numeric = 0;
    for (const auto& c : w.dataPage()->previewModel()->dataset()->columns)
        numeric += analytics::stats::kindOf(c.type) == analytics::stats::ColumnKind::Numeric;
    EXPECT_EQ(table->rowCount(), numeric);
}

// v1.0 Statistics: one click re-runs a test on hourly means per entity; every result is kept in
// the project (statistics.json) and exported as CSV; closing the project clears the list and
// reopening it brings the results back.
TEST_F(UiFixture, StatisticsResultsAreKeptInTheProjectAndExported) {
    test::TempDir dir("stats-project");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Stats.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Stats"));
        w.openSample();
        StatisticsPage* page = w.statisticsPage();
        ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, 60000));
        page->tabs()->setCurrentIndex(1);
        auto* column = page->findChild<QComboBox*>("stats.column");
        auto* test = page->findChild<QComboBox*>("stats.test");
        column->setCurrentIndex(column->findData("flow_l_min"));
        ASSERT_TRUE(waitFor([&] { return test->currentData().toString() == "normality"; }));
        QSignalSpy ready(page, &StatisticsPage::resultReady);
        page->findChild<QPushButton*>("stats.run")->click();
        ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 60000));
        EXPECT_EQ(page->lastResult()->dataNote, "rows");
        auto* hourly = page->findChild<QPushButton*>("stats.means.hour");
        ASSERT_NE(hourly, nullptr) << "the sample has a time column";
        hourly->click();
        ASSERT_TRUE(waitFor([&] { return ready.count() == 2; }, 60000));
        EXPECT_TRUE(QString::fromStdString(page->lastResult()->dataNote).startsWith("hourly means per ")) << page->lastResult()->dataNote;
        EXPECT_LT(page->lastResult()->n, 36261) << "fewer hourly means than rows";
        ASSERT_EQ(page->savedResults().size(), 2);
        EXPECT_EQ(page->findChild<QTableWidget*>("stats.results")->rowCount(), 2);
        EXPECT_TRUE(std::filesystem::exists(proj / "statistics.json"));

        const auto csv = dir / "results.csv";
        QSignalSpy exported(page, &StatisticsPage::exportFinished);
        page->exportCsv(QString::fromStdU16String(csv.u16string()));
        ASSERT_TRUE(waitFor([&] { return exported.count() == 1; }, 30000));
        EXPECT_TRUE(exported.at(0).at(0).toBool()) << exported.at(0).at(1).toString().toStdString();
        const std::string text = test::readBinary(csv);
        EXPECT_EQ(text.rfind("\xEF\xBB\xBFtime,dataset,test,", 0), 0u) << "UTF-8 BOM + header";
        EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 3) << "header + 2 results";
        EXPECT_NE(text.find("hourly means per"), std::string::npos);

        w.closeProject();
        EXPECT_TRUE(page->savedResults().isEmpty());
        ASSERT_TRUE(w.openProject(proj));
        EXPECT_EQ(page->savedResults().size(), 2);
    }
}

// QUESTIONS #23 (owner): charts in reports are always light, and the app keeps its theme.
TEST_F(UiFixture, ReportChartsAreLightInTheDarkTheme) {
    test::TempDir dir("lightcharts");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    {
        MainWindow w(services);
        applyTheme(*app, ThemeMode::Dark);  // after the window, which applies the saved appearance
        w.resize(1400, 900);
        w.show();
        w.openSample();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
        for (ChartKind kind : allChartKinds()) {
            if (kind == ChartKind::Polar) continue;  // the sample has no angle column (see PolarChartShowsAnAngleColumnAsARose)
            ChartView* v = w.explorePage()->addChart(kind);
            ASSERT_NE(v, nullptr) << toString(kind);
            ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000)) << toString(kind);
            const QImage img = QImage::fromData(v->pngBytes(), "PNG");
            ASSERT_FALSE(img.isNull()) << toString(kind);
            qint64 light = 0, dark = 0;
            for (int y = 0; y < img.height(); y += 4)
                for (int x = 0; x < img.width(); x += 4) {
                    const int l = img.pixelColor(x, y).lightness();
                    light += l > 200;
                    dark += l < 50;
                }
            EXPECT_GT(light, 5 * dark) << toString(kind) << ": light " << light << ", dark " << dark;
            EXPECT_EQ(currentThemeMode(), ThemeMode::Dark) << toString(kind);
            EXPECT_TRUE(isDarkTheme()) << toString(kind);
        }
    }
    applyTheme(*app, ThemeMode::Light);  // later tests expect the light theme
}

// C1: File > Export recipe as code… writes recipe.py and recipe.ipynb into the project's code folder,
// with the app's checksum of each dataset; the open datasets are not touched.
TEST_F(UiFixture, RecipeExportsAsPythonCodeIntoTheProject) {
    test::TempDir dir("recipe-code");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Code.edaproj";
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    QAction* act = w.findChild<QAction*>("action.recipe.code");
    ASSERT_NE(act, nullptr);
    EXPECT_FALSE(act->isEnabled());
    EXPECT_TRUE(w.exportRecipeCode().isEmpty()) << "no project, no code";
    ASSERT_TRUE(w.newProject(proj, "Code"));
    EXPECT_TRUE(act->isEnabled());
    EXPECT_TRUE(w.exportRecipeCode().isEmpty()) << "no steps, no code";
    EXPECT_TRUE(w.findChild<QLabel*>("statusMessage")->text().contains("no steps")) << w.findChild<QLabel*>("statusMessage")->text().toStdString();
    const auto csv = dir / "orders.csv";
    test::writeText(csv, "id,amount,note\n1,2.5,first\n2,,\"with, comma\"\n3,7.25,third\n");
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz && wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.project()->recipe().steps.size() == 1 && controller->activeCount() == 0; }, 20000));

    const std::filesystem::path out = w.exportRecipeCode().toStdU16String();
    EXPECT_EQ(out.parent_path(), proj / "code");
    const QLabel* status = w.findChild<QLabel*>("statusMessage");
    ASSERT_TRUE(waitFor([&] { return controller->activeCount() == 0 && status->text().startsWith("Recipe code saved to"); }, 60000))
        << status->text().toStdString();
    EXPECT_TRUE(std::filesystem::exists(out / "recipe.ipynb"));
    const std::string script = test::readBinary(out / "recipe.py");
    EXPECT_NE(script.find("run_step(\"step_1\""), std::string::npos) << script.substr(0, 2000);
    EXPECT_NE(script.find("APP_CHECKSUMS = {\n    \"step_1\": \""), std::string::npos);
    EXPECT_EQ(w.dataPage()->datasetCount(), 1);
    // the replay's own files are gone
    for (const auto& e : std::filesystem::directory_iterator(dir.path()))
        EXPECT_EQ(e.path().filename().string().rfind("recipe-code-", 0), std::string::npos) << e.path();
}

// v1.0 item 6b: File > Export report… writes one offline HTML file (row counts from DuckDB, the
// statistics result, the current chart as an embedded PNG with its CSV) and the same as a PDF.
TEST_F(UiFixture, ReportExportsHtmlAndPdfIntoTheProject) {
    test::TempDir dir("report");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Farm report.edaproj";
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    EXPECT_TRUE(w.exportReport().isEmpty()) << "no project, no report";
    EXPECT_FALSE(w.findChild<QAction*>("action.report.export")->isEnabled());
    ASSERT_TRUE(w.newProject(proj, "Farm <report>"));
    EXPECT_TRUE(w.findChild<QAction*>("action.report.export")->isEnabled());
    w.openSample();
    StatisticsPage* page = w.statisticsPage();
    ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, 60000));
    page->tabs()->setCurrentIndex(1);
    auto* column = page->findChild<QComboBox*>("stats.column");
    column->setCurrentIndex(column->findData("flow_l_min"));
    ASSERT_TRUE(waitFor([&] { return page->findChild<QComboBox*>("stats.test")->currentData().toString() == "normality"; }));
    QSignalSpy ready(page, &StatisticsPage::resultReady);
    page->findChild<QPushButton*>("stats.run")->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 60000));
    ExplorePage* ex = w.explorePage();
    auto* hist = qobject_cast<HistogramView*>(ex->addChart(ChartKind::Histogram, "pressure_bar"));
    ASSERT_NE(hist, nullptr);
    ASSERT_TRUE(waitFor([&] { return !hist->isBusy() && !hist->data().counts.empty(); }, 20000));

    const std::filesystem::path html = w.exportReport().toStdU16String();
    EXPECT_EQ(html.parent_path(), proj / "reports");
    auto pdf = html;
    pdf.replace_extension(".pdf");
    ASSERT_TRUE(waitFor([&] { return std::filesystem::exists(pdf) && std::filesystem::file_size(pdf) > 1000; }, 60000));
    const std::string text = test::readBinary(html);
    EXPECT_NE(text.find("Farm &lt;report&gt;"), std::string::npos) << "escaped project name";
    EXPECT_NE(text.find("36,261"), std::string::npos) << "row count of the sample from DuckDB";
    EXPECT_NE(text.find("<h2>Statistics results</h2>"), std::string::npos);
    EXPECT_NE(text.find("Histogram: pressure_bar"), std::string::npos) << "the chart says which column it shows";
    EXPECT_NE(text.find("data:image/png;base64,iVBOR"), std::string::npos) << "the histogram as PNG";
    EXPECT_NE(text.find("data:text/csv;base64,"), std::string::npos) << "its values as CSV";
    EXPECT_EQ(text.find("src=\"http"), std::string::npos) << "offline: nothing external";
    EXPECT_EQ(test::readBinary(pdf).rfind("%PDF", 0), 0u);
}

// v1.1 F: every format setting goes through JSON and back; damaged values fall back to the default.
TEST(ChartFormatJson, RoundTripsEverySetting) {
    ChartFormat f;
    f.title = "Sales", f.subtitle = "per week", f.titleFamily = "Inter", f.titlePt = 14, f.titleAlign = ChartFormat::Align::Center;
    f.xTitle = "week", f.yTitle = "sales", f.y2Title = "cost", f.yMin = -5.5, f.yMax = 250, f.yLog = true;
    f.number = ChartFormat::Number::SI, f.decimals = 3, f.dateFormat = "MMM yyyy", f.xLabelAngle = 45, f.secondAxis = false;
    f.gridXMajor = true, f.gridYMajor = false, f.gridXMinor = true, f.gridYMinor = true, f.gridColor = QColor(10, 20, 30, 200);
    f.gridWidth = 2, f.gridDash = ChartFormat::Dash::Dash, f.gridOpacity = 0.4;
    f.legend = false, f.legendAt = ChartFormat::LegendAt::Inside, f.hidden = {"north", "south"};
    f.labelAt = ChartFormat::LabelAt::Center, f.labelTop = 3;
    f.fillOpacity = 0.35, f.gradient = true, f.band = ChartFormat::Band::P10P90, f.trendBand = true;
    f.thresholds = {{100, true, QColor(200, 0, 0)}, {10, false, {}}};
    f.xRanges = {{"2026-01-05", "2026-02-02", "promotion"}};
    f.refLines = {{ChartFormat::RefLine::Kind::Mean, 0, {}}, {ChartFormat::RefLine::Kind::Target, 120, "goal"}};
    f.trend = ChartFormat::Trend::Loess;
    f.series[0] = {QColor(1, 2, 3), 2.5, ChartFormat::Dash::Dot, ChartFormat::Series::Marker::Diamond, 5};
    f.series[3] = {{}, 0, ChartFormat::Dash::Solid, ChartFormat::Series::Marker::None, 0};
    f.barRadius = 6, f.plotBackground = QColor(250, 250, 240), f.border = true, f.cornerRadius = 8;
    const QJsonObject j = toJson(f);
    EXPECT_EQ(chartFormatFromJson(QJsonDocument::fromJson(QJsonDocument(j).toJson()).object()), f) << QJsonDocument(j).toJson().toStdString();
    // every field differs from the default, so none of them may be lost on the way
    EXPECT_EQ(j.size(), 42) << "one key per field: every field was set, none is missing";
    EXPECT_TRUE(toJson(ChartFormat{}).isEmpty());
    EXPECT_TRUE(chartFormatFromJson({}).isDefault());
    // damaged values: the default, never an exception or a broken chart
    const QJsonObject bad{{"title_pt", "huge"}, {"y_min", 5}, {"y_max", 1}, {"grid_width", 99}, {"number", "roman"},
                          {"x_label_angle", 30}, {"band", 7}, {"fill_opacity", 3}, {"series", QJsonObject{{"x", QJsonObject{}}, {"2", QJsonObject{{"width", -4}}}}},
                          {"grid_color", "not a colour"}, {"thresholds", QJsonArray{QJsonObject{{"value", "high"}}}}};
    const ChartFormat d = chartFormatFromJson(bad);
    EXPECT_EQ(d.titlePt, 0);
    EXPECT_FALSE(d.yMin.has_value()) << "an empty range is automatic";
    EXPECT_DOUBLE_EQ(d.gridWidth, 4.0);
    EXPECT_EQ(d.number, ChartFormat::Number::Auto);
    EXPECT_EQ(d.xLabelAngle, 45);
    EXPECT_EQ(d.band, ChartFormat::Band::None);
    EXPECT_DOUBLE_EQ(d.fillOpacity, 1.0);
    EXPECT_TRUE(d.series.empty());
    EXPECT_FALSE(d.gridColor.isValid());
    EXPECT_TRUE(d.thresholds.empty());
    // number formats
    ChartFormat n;
    n.number = ChartFormat::Number::SI, n.decimals = 1;
    EXPECT_EQ(formatNumber(n, 2500000), QLocale().toString(2.5, 'f', 1) + "M");
    n.number = ChartFormat::Number::Percent;
    EXPECT_EQ(formatNumber(n, 0.25), QLocale().toString(25.0, 'f', 1) + " %");
    n.number = ChartFormat::Number::Fixed, n.decimals = 2;
    EXPECT_FALSE(formatNumber(n, 12345.678).contains(QLocale().groupSeparator()));
    n.number = ChartFormat::Number::Thousands, n.decimals = 0;
    EXPECT_EQ(formatNumber(n, 12345.0), QLocale().toString(12345.0, 'f', 0));
    // the display options of a chart
    GalleryDisplay g;
    g.stack = GalleryDisplay::Stack::Percent, g.horizontal = true, g.markers = false, g.curve = GalleryDisplay::Curve::Smooth;
    g.labels = true, g.percent = true, g.rings = 5, g.pieTop = 12;
    EXPECT_EQ(galleryDisplayFromJson(toJson(g)), g);
}

// v1.1 F: the Format pane changes the gallery chart at once; the format is saved with the project and
// comes back with the chart; Copy / Paste format and Reset to theme; other charts have no Format pane.
// v1.4 S1: the Trends menu, the chart type switcher (keeps the format), My styles, every chart has Customize
TEST_F(UiFixture, TrendToolsTypeSwitchAndMyStylesWorkOnALineChart) {
    test::TempDir dir("trends");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    std::string text = "day,region,sales\n";
    for (int i = 0; i < 120; ++i) {  // a weekly pattern and a step in the level at day 70
        char day[16];
        std::snprintf(day, sizeof day, "2026-%02d-%02d", 1 + i / 28, 1 + i % 28);
        const int v = 100 + (i % 7 == 5 || i % 7 == 6 ? 30 : 0) + (i >= 70 ? 80 : 0);
        text += std::string(day) + "," + (i % 2 ? "north" : "south") + "," + std::to_string(v) + "\n";
    }
    test::writeText(dir / "daily.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "Daily.edaproj", "Daily"));
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "daily.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    auto spec = defaultGallerySpec(data::charts::GalleryKind::Line, rolesOf(services, *ex->dataset()));
    ASSERT_TRUE(spec.has_value());
    spec->x = "day", spec->measures = {"sales"}, spec->agg = "sum", spec->timeBucket = "day", spec->split.clear();
    auto* line = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
    ASSERT_TRUE(waitFor([&] { return !line->isBusy() && line->renders() > 0; }, 20000));
    const QByteArray plain = line->pngBytes();

    auto* trends = line->findChild<QToolButton*>("galleryTrends");
    ASSERT_NE(trends, nullptr);
    QMenu* menu = trends->menu();
    emit menu->aboutToShow();
    auto act = [&](const char* name) {
        QAction* a = menu->findChild<QAction*>(QString::fromLatin1(name));
        EXPECT_NE(a, nullptr) << name;
        if (!a) return;
        EXPECT_TRUE(a->isEnabled()) << name;
        a->trigger();
    };
    act("trendAverage.7");
    EXPECT_EQ(line->format().movingAverage, 7);
    EXPECT_TRUE(line->legendNames().join('|').contains("moving average")) << line->legendNames().join('|').toStdString();
    act("trendLine.1");
    EXPECT_EQ(line->format().trend, ChartFormat::Trend::Linear);
    EXPECT_TRUE(line->legendNames().join('|').contains("per day")) << "the slope per unit time";
    act("trendRange");
    EXPECT_TRUE(line->format().expectedRange);
    act("trendChangePoints");
    EXPECT_TRUE(line->format().changePoints);
    EXPECT_TRUE(line->legendNames().join('|').contains("change point")) << line->legendNames().join('|').toStdString();
    act("trendCompare.1");
    EXPECT_EQ(line->format().compare, ChartFormat::Compare::Previous);
    act("trendValues.2");
    EXPECT_EQ(line->format().values, ChartFormat::Values::Cumulative);
    EXPECT_NE(line->pngBytes(), plain);
    act("trendValues.0");
    act("trendDecompose");
    auto* dec = line->findChild<DecompositionDialog*>();
    ASSERT_NE(dec, nullptr) << "a daily series of 120 days has a weekly season";
    dec->close();

    // the type switcher draws the same columns as an area chart and keeps the format
    auto* type = line->findChild<QComboBox*>("galleryType");
    ASSERT_NE(type, nullptr);
    const int areaIndex = type->findData(int(data::charts::GalleryKind::Area));
    ASSERT_GE(areaIndex, 0);
    const int tabs = ex->findChild<QTabWidget*>()->count();
    type->setCurrentIndex(areaIndex);
    GalleryChart* area = nullptr;
    ASSERT_TRUE(waitFor([&] {
        area = qobject_cast<GalleryChart*>(ex->currentChart());
        return area && area != line && area->spec().kind == data::charts::GalleryKind::Area && !area->isBusy() && area->renders() > 0;
    }, 20000));
    EXPECT_EQ(area->format().movingAverage, 7);
    EXPECT_TRUE(area->format().changePoints);
    EXPECT_EQ(ex->findChild<QTabWidget*>()->count(), tabs) << "the chart is replaced in its tab";

    // My styles: save, apply to another chart, default per kind, strict import
    ChartFormat look = area->format();
    look.title = "Not part of a style";
    ChartStyles::instance().save("Trend look", look);
    ASSERT_TRUE(ChartStyles::instance().style("Trend look").has_value());
    EXPECT_TRUE(ChartStyles::instance().style("Trend look")->title.isEmpty()) << "a style keeps the look only";
    EXPECT_TRUE(QFile::exists(QString::fromStdWString((dir / "chart_styles.json").wstring())));
    auto colSpec = defaultGallerySpec(data::charts::GalleryKind::Column, rolesOf(services, *ex->dataset()));
    ASSERT_TRUE(colSpec.has_value());
    auto* column = qobject_cast<GalleryChart*>(ex->addGallery(*colSpec));
    ASSERT_TRUE(waitFor([&] { return !column->isBusy() && column->renders() > 0; }, 20000));
    w.chartPanel()->setChart(column);
    FormatPane* pane = w.chartPanel()->formatPane();
    pane->openSection("My styles");
    auto* styles = pane->findChild<QComboBox*>("format.styles");
    ASSERT_NE(styles, nullptr);
    EXPECT_EQ(styles->currentText(), "Trend look");
    pane->findChild<QPushButton*>("format.styleApply")->click();
    EXPECT_EQ(column->format().movingAverage, 7);
    pane->findChild<QCheckBox*>("format.styleDefault")->setChecked(true);
    EXPECT_EQ(ChartStyles::instance().defaultName("gallery:column"), "Trend look");
    auto* column2 = qobject_cast<GalleryChart*>(ex->addGallery(*colSpec));
    ASSERT_NE(column2, nullptr);
    EXPECT_EQ(column2->format().movingAverage, 7) << "a new chart of the kind starts with its default style";
    const QString out = QString::fromStdWString((dir / "styles-out.json").wstring());
    QString error;
    ASSERT_TRUE(ChartStyles::instance().exportFile(out, {}, &error)) << error.toStdString();
    std::vector<ChartStyles::Style> back;
    QFile f(out);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    ASSERT_TRUE(ChartStyles::parse(f.readAll(), &back, &error)) << error.toStdString();
    ASSERT_EQ(back.size(), 1u);
    EXPECT_EQ(back[0].format, ChartStyles::lookOnly(look));
    EXPECT_FALSE(ChartStyles::parse(R"({"eda_chart_styles":1,"styles":[{"name":"x","format":{"moving_average":7,"glow":true}}]})", &back, &error));
    EXPECT_FALSE(ChartStyles::parse(R"({"eda_chart_styles":1,"styles":[],"script":"x"})", &back, &error));
    EXPECT_FALSE(ChartStyles::parse(R"({"eda_chart_styles":2,"styles":[]})", &back, &error));
    EXPECT_TRUE(ChartStyles::parse(R"({"eda_chart_styles":1,"styles":[{"name":"ok","format":{"moving_average":7}}]})", &back, &error)) << error.toStdString();
    ChartStyles::instance().setDefault("gallery:column", {});
    // Trends… on a time series opens its first series as a line chart with the trend tools
    ChartView* ts = ex->addChart(ChartKind::TimeSeries);
    ASSERT_NE(ts, nullptr);
    ASSERT_TRUE(waitFor([&] { return !ts->isBusy() && ts->renders() > 0; }, 20000));
    auto* tsTrends = ts->findChild<QPushButton*>("tsTrends");
    ASSERT_NE(tsTrends, nullptr);
    tsTrends->click();
    auto* fromTs = qobject_cast<GalleryChart*>(ex->currentChart());
    ASSERT_NE(fromTs, nullptr);
    EXPECT_EQ(fromTs->spec().kind, data::charts::GalleryKind::Line);
    EXPECT_NE(fromTs->findChild<QToolButton*>("galleryTrends"), nullptr);
    w.closeProject();
}

TEST_F(UiFixture, FormatPaneChangesTheChartAndIsSavedWithTheProject) {
    test::TempDir dir("format");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Shops.edaproj";
    std::string text = "day,region,sales\n";
    for (int i = 0; i < 300; ++i) {
        char day[16];
        std::snprintf(day, sizeof day, "2026-%02d-%02d", 1 + (i / 28) % 10, 1 + i % 28);
        text += std::string(day) + "," + (i % 2 ? "north" : "south") + "," + std::to_string(10 + (i * 7) % 23 + i / 10) + "\n";
    }
    test::writeText(dir / "shops.csv", text);
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Shops"));
        w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
        ExplorePage* ex = w.explorePage();
        auto spec = defaultGallerySpec(data::charts::GalleryKind::Line, rolesOf(services, *ex->dataset()));
        ASSERT_TRUE(spec.has_value());
        spec->x = "day", spec->measures = {"sales"}, spec->agg = "avg", spec->timeBucket = "week";
        auto* line = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
        ASSERT_TRUE(waitFor([&] { return !line->isBusy() && line->renders() > 0; }, 20000));
        auto* formatButton = line->findChild<QToolButton*>("chartStyle");
        ASSERT_NE(formatButton, nullptr);
        EXPECT_EQ(formatButton->text(), "Customize");
        formatButton->click();
        FormatPane* pane = w.chartPanel()->formatPane();
        ASSERT_TRUE(waitFor([&] { return pane->isVisible() && pane->chart() == line; }));
        EXPECT_EQ(pane->findChild<QLineEdit*>("format.yMin"), nullptr) << "a section's controls are made when it first opens";
        for (const char* name : {"Axes", "Gridlines", "Legend", "Data labels", "Shading", "Reference lines", "Trend line", "Series", "Background and border", "Title"})
            pane->openSection(QString::fromLatin1(name));
        ASSERT_NE(pane->findChild<QLineEdit*>("format.yMin"), nullptr);
        EXPECT_FALSE(pane->findChild<QLineEdit*>("format.yMin")->isVisible()) << "one section open at a time";
        const QByteArray plain = line->pngBytes();
        auto* y2 = pane->findChild<QLineEdit*>("format.y2Title");
        EXPECT_FALSE(y2->isEnabled()) << "a line chart has no right axis";
        EXPECT_TRUE(y2->toolTip().contains("Not used by a line chart")) << y2->toolTip().toStdString();

        // edits in the pane go to the chart at once
        auto* title = pane->findChild<QLineEdit*>("format.title");
        title->setText("Weekly sales");
        emit title->textEdited(title->text());
        EXPECT_EQ(line->format().title, "Weekly sales");
        auto* number = pane->findChild<QComboBox*>("format.number");
        number->setCurrentIndex(number->findData(int(ChartFormat::Number::Thousands)));
        EXPECT_EQ(line->format().number, ChartFormat::Number::Thousands);
        pane->findChild<QCheckBox*>("format.gridX")->setChecked(true);
        pane->findChild<QCheckBox*>("format.mean")->setChecked(true);
        auto* trend = pane->findChild<QComboBox*>("format.trend");
        trend->setCurrentIndex(trend->findData(int(ChartFormat::Trend::Linear)));
        EXPECT_TRUE(std::isfinite(line->trend().r2)) << "R² of the trend";
        EXPECT_FALSE(line->trend().lo.empty()) << "a linear trend has its confidence band";
        auto* legendAt = pane->findChild<QComboBox*>("format.legendAt");
        legendAt->setCurrentIndex(legendAt->findData(int(ChartFormat::LegendAt::Right)));
        auto* band = pane->findChild<QComboBox*>("format.band");
        band->setCurrentIndex(band->findData(int(ChartFormat::Band::MinMax)));
        ASSERT_TRUE(waitFor([&] { return !line->isBusy() && !line->table().bandLo.empty(); }, 20000)) << "the band is computed with the chart";
        for (std::size_t c = 0; c < line->table().categories.size(); ++c)
            EXPECT_LE(line->table().bandLo[c], line->table().values[0][c]) << "a mean lies inside min-max";
        auto* yMin = pane->findChild<QLineEdit*>("format.yMin");
        yMin->setText("0");
        emit yMin->textEdited("0");
        EXPECT_EQ(line->format().yMin, 0.0);
        auto* seriesWidth = pane->findChild<QDoubleSpinBox*>("format.seriesWidth");
        seriesWidth->setValue(3);
        EXPECT_DOUBLE_EQ(line->format().series.at(0).width, 3.0);
        pane->findChild<QCheckBox*>("format.labels")->setChecked(true);
        EXPECT_TRUE(line->display().labels);
        const QByteArray formatted = line->pngBytes();
        EXPECT_NE(formatted, plain) << "the export draws the format";
        // the legend: right of the plot, a click hides the series it names
        auto* split = qobject_cast<GalleryChart*>(ex->addGallery([&] {
            auto s2 = *spec;
            s2.split = "region";
            return s2;
        }()));
        ASSERT_TRUE(waitFor([&] { return !split->isBusy() && split->renders() > 0; }, 20000));
        ASSERT_EQ(split->table().series.size(), 2u);
        ChartFormat hide = split->format();
        hide.hidden = {QString::fromStdString(split->table().series[0])};
        split->setFormat(hide);
        EXPECT_EQ(split->seriesNames().size(), 2) << "hiding draws less, the data stays";

        // copy the line's format, paste it onto the split chart: not its title or its hidden series
        w.chartPanel()->setChart(line);
        pane->findChild<QPushButton*>("format.copy")->click();
        w.chartPanel()->setChart(split);
        pane->findChild<QPushButton*>("format.paste")->click();
        EXPECT_EQ(split->format().number, ChartFormat::Number::Thousands);
        EXPECT_EQ(split->format().trend, ChartFormat::Trend::Linear);
        EXPECT_TRUE(split->format().title.isEmpty());
        EXPECT_EQ(split->format().hidden.size(), 1u);
        pane->findChild<QPushButton*>("format.reset")->click();
        EXPECT_TRUE(split->format().isDefault()) << "Reset to theme";
        // v1.4 S1: every chart has Customize; a Qwt chart gets Title, Axes, Gridlines and Reference lines
        ChartView* hist = ex->addChart(ChartKind::Histogram, "sales");
        ASSERT_NE(hist, nullptr);
        w.chartPanel()->setChart(hist);
        EXPECT_TRUE(pane->isVisible());
        EXPECT_EQ(hist->findChild<QToolButton*>("chartStyle")->text(), "Customize");
        EXPECT_EQ(hist->formatScope(), ChartView::FormatScope::Plot);
        ChartFormat hf;
        hf.title = "Sales spread";
        hf.subtitle = "all rows";
        hist->setFormat(hf);
        EXPECT_EQ(hist->findChild<QLabel*>("sectionHeader")->text(), "Sales spread");
        EXPECT_EQ(hist->findChild<QLabel*>("chartSubtitle")->text(), "all rows");
        EXPECT_EQ(hist->format().title, "Sales spread") << "the format is kept for the chart";
        w.closeProject();
    }
    // reopen: the same chart comes back with its format
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
        ExplorePage* ex = w.explorePage();
        auto spec = defaultGallerySpec(data::charts::GalleryKind::Line, rolesOf(services, *ex->dataset()));
        spec->x = "day", spec->measures = {"sales"}, spec->agg = "avg", spec->timeBucket = "week";
        auto* line = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
        ASSERT_TRUE(waitFor([&] { return !line->isBusy() && line->renders() > 0; }, 20000));
        EXPECT_EQ(line->format().title, "Weekly sales");
        EXPECT_EQ(line->format().band, ChartFormat::Band::MinMax);
        EXPECT_EQ(line->format().legendAt, ChartFormat::LegendAt::Right);
        EXPECT_EQ(line->format().refLines.size(), 1u);
        EXPECT_TRUE(line->display().labels);
        EXPECT_FALSE(line->table().bandLo.empty()) << "the saved band is queried with the chart";
    }
}

// v1.1 C: a gallery chart is the report's chart like any other (its title, PNG and values as CSV).
TEST_F(UiFixture, ReportTakesTheGalleryChart) {
    test::TempDir dir("report-gallery");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Shops.edaproj";
    std::string text = "shop,sales\n";
    for (int i = 0; i < 60; ++i) text += "s" + std::to_string(i % 4) + "," + std::to_string(10 + i % 7) + "\n";
    test::writeText(dir / "shops.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    ASSERT_TRUE(w.newProject(proj, "Shops"));
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    const auto spec = defaultGallerySpec(data::charts::GalleryKind::Donut, rolesOf(services, *ex->dataset()));
    ASSERT_TRUE(spec.has_value());
    ChartView* donut = ex->addGallery(*spec);
    ASSERT_TRUE(waitFor([&] { return !donut->isBusy() && donut->renders() > 0; }, 20000));
    ASSERT_EQ(ex->currentChart(), donut);
    const std::filesystem::path html = w.exportReport().toStdU16String();
    ASSERT_FALSE(html.empty());
    auto pdf = html;
    pdf.replace_extension(".pdf");
    ASSERT_TRUE(waitFor([&] { return std::filesystem::exists(pdf) && std::filesystem::file_size(pdf) > 1000; }, 60000));
    const std::string report = test::readBinary(html);
    EXPECT_NE(report.find(donut->title().toHtmlEscaped().toStdString()), std::string::npos) << donut->title().toStdString();
    EXPECT_NE(report.find("data:image/png;base64,iVBOR"), std::string::npos) << "the donut as PNG";
    EXPECT_NE(report.find("data:text/csv;base64,"), std::string::npos) << "its values as CSV";
    // a second export in the same second gets its own file (it used to overwrite the first one)
    const std::filesystem::path again = w.exportReport().toStdU16String();
    EXPECT_NE(again, html);
    auto againPdf = again;
    againPdf.replace_extension(".pdf");
    ASSERT_TRUE(waitFor([&] { return std::filesystem::exists(againPdf) && std::filesystem::file_size(againPdf) > 1000; }, 60000));
    EXPECT_EQ(test::readBinary(html), report) << "the first report is unchanged";
}

// v1.0 item 5b: the Statistics result card explains itself with the local assistant (citations
// from the card) and offers rule-based next steps that run in one click.
TEST_F(UiFixture, StatisticsCardExplainsAndRunsANextStep) {
    test::TempDir dir("stats-explain");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    StatisticsPage* page = w.statisticsPage();
    w.openSample();
    ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, 60000));
    page->tabs()->setCurrentIndex(1);
    auto* column = page->findChild<QComboBox*>("stats.column");
    auto* other = page->findChild<QComboBox*>("stats.other");
    auto* test = page->findChild<QComboBox*>("stats.test");
    column->setCurrentIndex(column->findData("flow_l_min"));
    other->setCurrentIndex(other->findData("machine"));
    ASSERT_TRUE(waitFor([&] { return test->currentData().toString() == "welch_anova"; }, 30000));
    QSignalSpy ready(page, &StatisticsPage::resultReady);
    page->findChild<QPushButton*>("stats.run")->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 60000));
    ASSERT_LT(page->lastResult()->p, 0.05) << "the sample machines differ";

    auto* explain = page->findChild<QPushButton*>("stats.explain");
    ASSERT_TRUE(explain && explain->isEnabled());
    explain->click();
    ASSERT_TRUE(waitFor([&] { return page->findChild<QLabel*>("stats.explanation") != nullptr; }, 15000));
    const QString text = page->findChild<QLabel*>("stats.explanation")->text();
    EXPECT_TRUE(text.startsWith("The groups differ")) << text.toStdString();
    QLabel* cited = page->findChild<QLabel*>("stats.cited");
    ASSERT_NE(cited, nullptr);
    EXPECT_TRUE(cited->text().contains("p_text = ")) << cited->text().toStdString();
    EXPECT_EQ(fake->calls.load(), 1);

    QPushButton* tukey = nullptr;
    for (auto* b : page->findChildren<QPushButton*>("stats.next"))
        if (b->property("test").toString() == "tukey_hsd") tukey = b;
    ASSERT_NE(tukey, nullptr) << "a significant ANOVA suggests Tukey HSD";
    for (auto* b : page->findChildren<QPushButton*>("stats.next"))
        EXPECT_NE(b->property("test").toString(), "welch_anova") << "hourly means are offered by the safeguard buttons already";
    tukey->click();
    ASSERT_TRUE(waitFor([&] { return ready.count() == 2; }, 60000));
    EXPECT_EQ(page->lastResult()->test, "tukey_hsd");
    EXPECT_EQ(page->savedResults().size(), 2);
}

// 1.1a: the calendar heatmap needs a timestamp, the polar chart an angle column (found by its name).
TEST_F(UiFixture, CalendarHeatmapAndPolarChartShowTimeAndAngleColumns) {
    test::TempDir dir("calendar-polar");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    std::string csv = "timestamp,wind_direction,load_kw\n";
    for (int i = 0; i < 24 * 400; ++i) {  // 400 days from 2023-03-01, hourly; the wind blows from 90 to 180 degrees only
        char line[96];
        std::snprintf(line, sizeof line, "%s,%d.5,%d.0\n", QDateTime(QDate(2023, 3, 1), QTime(0, 0), QTimeZone::UTC).addSecs(i * 3600LL).toString("yyyy-MM-dd HH:mm:ss").toUtf8().constData(),
                      90 + (i * 7) % 90, 10 + i % 24);
        csv += line;
    }
    test::writeText(dir / "wind.csv", csv);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    QMimeData drop;
    drop.setUrls({QUrl::fromLocalFile(QString::fromStdWString((dir / "wind.csv").wstring()))});
    ASSERT_EQ(w.importDropped(&drop), 1);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 30000));
    ExplorePage* ex = w.explorePage();
    ex->setDataset(*w.dataPage()->currentDataset());
    ASSERT_TRUE(ex->canAdd(ChartKind::Calendar));
    ASSERT_TRUE(ex->canAdd(ChartKind::Polar));

    auto* cal = qobject_cast<CalendarView*>(ex->addChart(ChartKind::Calendar));
    ASSERT_NE(cal, nullptr);
    ASSERT_TRUE(waitFor([&] { return cal->renders() > 0 && !cal->isBusy(); }, 30000));
    EXPECT_EQ(cal->data().value.size(), 400u);
    EXPECT_TRUE(cal->data().counts);
    EXPECT_EQ(cal->data().hi, 24.0);
    QWidget* canvas = cal->findChild<QWidget*>("chartCanvas");
    canvas->grab();
    EXPECT_NE(cal->csvText().indexOf("2023-03-01,24,24"), -1) << cal->csvText().left(120).toStdString();
    bool tip = false;
    for (int x = 0; x < canvas->width() && !tip; x += 3)
        for (int y = 0; y < canvas->height() && !tip; y += 3) tip = cal->tooltipAt(QPointF(x, y)).contains("24 rows");
    EXPECT_TRUE(tip) << "a day has a tooltip with its rows";

    auto* polar = qobject_cast<PolarView*>(ex->addChart(ChartKind::Polar));
    ASSERT_NE(polar, nullptr);
    ASSERT_TRUE(waitFor([&] { return polar->renders() > 0 && !polar->isBusy(); }, 30000));
    EXPECT_EQ(polar->findChild<QComboBox*>("polarAngle")->currentText(), "wind_direction") << "the angle column is preselected";
    EXPECT_EQ(polar->data().used, 24u * 400u);
    EXPECT_EQ(polar->data().counts[0], 0u) << "no values to the north";
    QWidget* pc = polar->findChild<QWidget*>("chartCanvas");
    pc->grab();
    const QPointF c = QRectF(pc->rect()).center();
    EXPECT_TRUE(polar->tooltipAt(c + QPointF(8, 3)).contains("rows")) << "just south of east is inside a wedge";
    EXPECT_TRUE(polar->tooltipAt(c + QPointF(0, -20)).isEmpty()) << "north is empty";
}

// v1.1c: Events… on the time series: any table with a time column, matched to the rows (as-of join).
TEST_F(UiFixture, TimeSeriesShowsEventsFromAnotherTable) {
    test::TempDir dir("events");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.openSample();
    ExplorePage* ex = w.explorePage();
    ASSERT_TRUE(waitFor([&] { return ex->dataset().has_value(); }, 60000));
    auto* ts = qobject_cast<TimeSeriesExplorer*>(ex->addChart(ChartKind::TimeSeries));
    ASSERT_NE(ts, nullptr);
    ASSERT_TRUE(waitFor([&] { return ts->hasData() && !ts->isBusy(); }, 30000));
    auto* group = ts->findChild<QComboBox*>("tsEntity");
    ASSERT_NE(group, nullptr);
    ASSERT_GE(group->count(), 3);
    const QString g1 = group->itemText(1), g2 = group->itemText(2);
    const auto [f0, f1] = ts->fullRange();
    const auto at = [a = f0, b = f1](double share) {
        return QDateTime::fromSecsSinceEpoch(qint64(a + (b - a) * share), QTimeZone::UTC).toString("yyyy-MM-dd HH:mm:ss").toStdString();
    };
    // a period on group 1, a moment on group 2 (with markup in its text), one long after the data
    test::writeText(dir / "log.csv", "started,ended,machine,note\n" + at(0.3) + "," + at(0.4) + "," + g1.toStdString() + ",Filter changed\n" + at(0.6) + ",," +
                                         g2.toStdString() + ",<b>Belt</b> replaced\n" + at(1.1) + ",," + g1.toStdString() + ",Long after\n");
    auto connection = data::Connection::connect(services.database);
    ASSERT_TRUE(connection.isOk());
    auto log = services.catalog->importFile(*connection, dir / "log.csv", {});
    ASSERT_TRUE(log.isOk()) << log.status().toString();

    // the dialog proposes the columns
    QTimer::singleShot(0, ts, [&] {
        auto* d = qobject_cast<EventDialog*>(QApplication::activeModalWidget());
        ASSERT_NE(d, nullptr);
        EXPECT_TRUE(d->spec().relation.empty()) << "no events until a table is chosen";
        auto* table = d->findChild<QComboBox*>("eventTable");
        table->setCurrentIndex(table->findData(log->id));
        EXPECT_EQ(d->spec().time, "started");
        EXPECT_EQ(d->spec().end, "ended");
        EXPECT_EQ(d->spec().entity, "machine") << "the column with the same name as the group column";
        auto* text = d->findChild<QComboBox*>("eventLabel");
        text->setCurrentIndex(text->findData("note"));
        d->accept();
    });
    ts->findChild<QPushButton*>("tsEvents")->click();
    const auto done = [&] { return !ts->isBusy() && ts->eventCaption().contains("in view"); };
    ASSERT_TRUE(waitFor(done, 30000)) << ts->eventCaption().toStdString();
    EXPECT_EQ(ts->events().events, 2u) << "the late event is outside the range shown";
    EXPECT_TRUE(ts->eventCaption().startsWith("Events from log: 2 in view")) << ts->eventCaption().toStdString();
    const QString tip = ts->eventTooltip(f0 + (f1 - f0) * 0.35, 1);
    EXPECT_TRUE(tip.contains("Filter changed")) << tip.toStdString();
    EXPECT_TRUE(tip.contains(QString::fromStdString(ts->series().front()))) << "the values of the matched row: " << tip.toStdString();
    EXPECT_TRUE(ts->eventTooltip(f0 + (f1 - f0) * 0.6, 60).contains("&lt;b&gt;Belt")) << "text from the data is never markup";
    EXPECT_TRUE(ts->eventTooltip(f0 + (f1 - f0) * 0.8, 60).isEmpty());
    EXPECT_TRUE(ts->csvText().contains("\"Filter changed\"")) << ts->csvText().right(300).toStdString();

    // zooming shows the events of the window; one group shows only its own events
    ts->setRange(f0 + (f1 - f0) * 0.5, f0 + (f1 - f0) * 0.7);
    ASSERT_TRUE(waitFor([&] { return done() && ts->events().events == 1; }, 30000)) << ts->eventCaption().toStdString();
    ts->setRange(f0, f1);
    group->setCurrentIndex(1);
    ASSERT_TRUE(waitFor([&] { return done() && ts->events().events == 1; }, 30000)) << ts->eventCaption().toStdString();
    EXPECT_EQ(ts->events().markers.front().label, "Filter changed");
    // beyond the end of the data: the event is there, without a row
    ts->setRange(f1 + 1, f1 + (f1 - f0) * 0.2);
    ASSERT_TRUE(waitFor([&] { return done() && ts->eventTooltip(f1 + (f1 - f0) * 0.1, 2).contains("No row close enough"); }, 30000))
        << ts->eventCaption().toStdString();

    ts->restyle();  // a theme switch rebuilds the plots; the events stay
    EXPECT_FALSE(ts->eventCaption().isEmpty());
    ts->setEvents({}, {});
    EXPECT_TRUE(ts->events().markers.empty());
    EXPECT_TRUE(ts->eventCaption().isEmpty());
    // a table that no longer exists is reported, not shown as "no events"
    data::charts::EventSpec gone;
    gone.relation = "no_such_table";
    gone.time = "t";
    ts->setEvents(gone, "gone");
    ASSERT_TRUE(waitFor([&] { return ts->eventCaption().contains("could not be shown"); }, 30000)) << ts->eventCaption().toStdString();
}

// v1.1b: Data > Clean a column… makes a new dataset version (clean.column step) with the counts
// shown first; the step is recorded and replayed on reopen.
TEST_F(UiFixture, CleanColumnShowsCountsFirstAndIsRecordedAndReplayed) {
    test::TempDir dir("clean");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "machine,temp,city\n";
    for (int i = 0; i < 60; ++i) text += "m" + std::to_string(i % 3) + "," + (i % 10 == 0 ? std::string("-999") : std::to_string(20 + i % 7)) + "," + (i % 2 ? "Oslo" : "oslo ") + "\n";
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "Clean.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Clean"));
        EXPECT_EQ(w.createCleanDialog(), nullptr) << "no dataset yet";
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
        ASSERT_NE(w.findChild<QAction*>("action.data.clean"), nullptr);

        CleanDialog* dlg = w.createCleanDialog("temp");
        ASSERT_NE(dlg, nullptr);
        EXPECT_EQ(dlg->spec().action, "sentinel");
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "no value listed yet";
        EXPECT_TRUE(dlg->problem().contains("value")) << dlg->problem().toStdString();
        dlg->findChild<QPushButton*>("cleanFindCodes")->click();  // finds -999
        ASSERT_TRUE(waitFor([&] { return dlg->findChild<QLineEdit*>("cleanValues")->text().contains("-999") && dlg->okButton()->isEnabled(); }, 15000));
        ASSERT_TRUE(waitFor([&] { return dlg->summary().contains("6 values change") && dlg->summary().contains("0 missing") && dlg->summary().contains("6 missing"); }, 15000))
            << dlg->summary().toStdString();
        w.acceptCleanDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        auto cleaned = catalog.list().back();
        EXPECT_EQ(cleaned.rowCount, 60u);
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + cleaned.relation + " WHERE temp IS NULL"), 6);

        // spellings: the button finds "oslo " -> "Oslo"
        CleanDialog* sp = w.createCleanDialog("city");
        ASSERT_NE(sp, nullptr);
        EXPECT_EQ(sp->spec().action, "spelling");
        sp->findChild<QPushButton*>("cleanFindSpellings")->click();
        ASSERT_TRUE(waitFor([&] { return sp->okButton()->isEnabled(); }, 15000));
        ASSERT_EQ(sp->spec().mapping.size(), 1u);
        EXPECT_EQ(sp->spec().mapping[0].second, "Oslo");
        ASSERT_TRUE(waitFor([&] { return sp->summary().contains("30 values change"); }, 15000)) << sp->summary().toStdString();
        w.acceptCleanDialog(sp);
        delete sp;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 3u);
        EXPECT_EQ(steps[1].op, "clean.column");
        EXPECT_EQ(steps[1].params.value("action").toString(), "sentinel");
        EXPECT_EQ(steps[2].op, "clean.column");
        EXPECT_EQ(steps[2].inputs[0], steps[1].output) << "the new version is the current one, so the next step builds on it";
        w.closeProject();
    }
    {
        // Test week T2: the replay does not check every version it passes through (at 5M rows each check
        // held the next step back for a minute); the checks run once, for the last version, at the end.
        // Job ids only grow: a check with an id below this marker is the first window's (its updates can
        // still arrive here), not one of this window's.
        const JobId marker = controller->submit("marker", JobLane::Background, [](JobContext&) { return Status::ok(); });
        std::map<JobId, JobSnapshot> checked;  // each check this window starts, its last state
        auto conn2 = QObject::connect(controller.get(), &JobController::jobUpdated, [&](const JobSnapshot& j) {
            if (j.id > marker && j.name.rfind("Check data", 0) == 0) checked[j.id] = j;
        });
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        const auto list = catalog.list();
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + list.back().relation + " WHERE temp IS NULL"), 6) << "both steps are in the last version";
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(DISTINCT city) FROM " + list.back().relation), 1);
        ASSERT_TRUE(waitFor([&] { return w.suggestions()->hasResults() && controller->activeCount() == 0; }, 30000)) << "the checks still come by themselves";
        QObject::disconnect(conn2);
        std::string names;
        std::vector<std::string> completed;
        for (const auto& [id, c] : checked) {
            names += c.name + " (" + toString(c.state) + "); ";
            if (c.state == JobState::Completed) completed.push_back(c.name);
            else EXPECT_EQ(c.state, JobState::Cancelled) << c.name;
        }
        ASSERT_EQ(completed.size(), 1u) << "one check, not one per replayed version: " << names;
        // v1.5 Z1: the job's name also states its plan ("· exact in memory · about 1 s")
        EXPECT_EQ(completed[0].rfind("Check data: " + w.dataPage()->currentDataset()->name + " · exact in memory", 0), 0u) << completed[0];
    }
}

// v1.2c: rules are counted before they can be applied; the review shows the conflict first and its
// decisions are one step; both come back on reopen, and the dialog knows the rules again.
TEST_F(UiFixture, LabelRulesAndReviewAreRecordedAndReplayed) {
    test::TempDir dir("labelrules");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    test::writeText(dir / "notes.csv", "id,note\n1,late parcel\n2,wrong invoice\n3,invoice for a parcel\n4,hello there\n");
    const std::filesystem::path proj = dir / "Labels.edaproj";
    auto link = Connection::connect(services.database);
    ASSERT_TRUE(link.isOk());
    const auto labels = [&] {
        auto r = queryString(*link, "SELECT string_agg(coalesce(final_label, '-'), ' ' ORDER BY id) FROM " + catalog.list().back().relation);
        return r ? *r : r.status().toString();
    };
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Labels"));
        ASSERT_NE(w.findChild<QAction*>("action.data.labelrules"), nullptr);
        ASSERT_NE(w.findChild<QAction*>("action.data.review"), nullptr);
        EXPECT_EQ(w.createLabelRulesDialog(), nullptr) << "no dataset yet";
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString((dir / "notes.csv").wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 30000));
        EXPECT_EQ(w.createReviewDialog(), nullptr) << "not labelled yet";

        LabelRulesDialog* dlg = w.createLabelRulesDialog();
        ASSERT_NE(dlg, nullptr);
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        EXPECT_TRUE(dlg->problem().contains("enter the label")) << dlg->problem().toStdString();
        dlg->table()->item(0, 4)->setText("delivery");
        EXPECT_TRUE(dlg->problem().contains("pattern")) << dlg->problem().toStdString();
        dlg->setRules({{"bad", "sql", {}, {}, {}, "id IN (SELECT 1)", "x"}});
        ASSERT_TRUE(waitFor([&] { return dlg->problem().contains("not allowed"); }, 15000)) << dlg->problem().toStdString();
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        dlg->setRules({{"parcel", "pattern", "note", {}, "parcel", {}, "delivery"}, {"invoice", "sql", {}, {}, {}, "note LIKE '%invoice%'", "billing"}});
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "the counts come first";
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000)) << dlg->problem().toStdString();
        EXPECT_TRUE(dlg->summary().startsWith("2 of 4 rows get a label")) << dlg->summary().toStdString();
        EXPECT_TRUE(dlg->table()->item(0, 5)->text().startsWith("2 (")) << dlg->table()->item(0, 5)->text().toStdString();
        EXPECT_EQ(dlg->matrix()->item(0, 1)->text(), "1 of 1");
        dlg->findChild<QPushButton*>("labelRuleAdd")->click();
        EXPECT_EQ(dlg->table()->rowCount(), 3);
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        dlg->findChild<QPushButton*>("labelRuleRemove")->click();
        ASSERT_EQ(dlg->table()->rowCount(), 2);
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000));
        w.acceptLabelRulesDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        EXPECT_EQ(labels(), "delivery billing - -");

        ReviewDialog* review = w.createReviewDialog();
        ASSERT_NE(review, nullptr);
        ASSERT_TRUE(waitFor([&] { return review->ready(); }, 15000)) << review->status().toStdString();
        ASSERT_EQ(review->queue().items.size(), 4u);
        EXPECT_TRUE(review->reason().contains("tie")) << review->reason().toStdString();
        EXPECT_FALSE(review->saveButton()->isEnabled());
        auto* confirm = review->findChild<QPushButton*>("reviewConfirm");
        auto* label = review->findChild<QComboBox*>("reviewLabel");
        EXPECT_FALSE(confirm->isEnabled()) << "a tie proposes no label";
        label->setEditText("billing");
        confirm->click();
        EXPECT_EQ(review->position(), 1);
        EXPECT_TRUE(review->reason().contains("No rule")) << review->reason().toStdString();
        label->setEditText("greeting");
        confirm->click();
        review->findChild<QPushButton*>("reviewBack")->click();
        EXPECT_EQ(label->currentText(), "greeting") << "an earlier decision is shown again";
        review->findChild<QPushButton*>("reviewSkip")->click();
        EXPECT_EQ(review->decisions().size(), 1u) << "skipping removes it";
        review->findChild<QPushButton*>("reviewBack")->click();
        label->setEditText("greeting");
        confirm->click();
        ASSERT_EQ(review->decisions().size(), 2u);
        EXPECT_TRUE(review->saveButton()->isEnabled());
        review->reject();
        EXPECT_TRUE(review->findChild<QLabel*>("reviewProblem")->text().contains("not saved")) << "the first Cancel only warns";
        w.acceptReviewDialog(review);
        delete review;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        EXPECT_EQ(labels(), "delivery billing billing greeting");

        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 3u);
        EXPECT_EQ(steps[1].op, "label.functions");
        EXPECT_EQ(steps[2].op, "label.rows");
        EXPECT_EQ(steps[2].params.value("rows").toArray().size(), 2);
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3 && controller->activeCount() == 0; }, 30000)) << w.dataPage()->datasetCount();
        EXPECT_EQ(labels(), "delivery billing billing greeting");
        EXPECT_EQ(w.project()->recipe().steps.size(), 3u) << "replaying records nothing";
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset() && w.dataPage()->currentDataset()->id == catalog.list().back().id; }, 5000));
        LabelRulesDialog* dlg = w.createLabelRulesDialog();
        ASSERT_NE(dlg, nullptr);
        ASSERT_EQ(dlg->rules().size(), 2u) << "the rules can be changed and used again";
        EXPECT_EQ(dlg->rules()[1].condition, "note LIKE '%invoice%'");
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000)) << dlg->problem().toStdString();
        EXPECT_EQ(dlg->table()->item(1, 8)->text(), "1 of 1");
        delete dlg;
    }
}

// v1.2a: Data > Join datasets… counts the rows first and waits for a tick before a many-to-many
// join; the step has two inputs and comes back on reopen when both of them are there.
// v1.1 C2: Data > Compare datasets… compares two imported datasets column by column (most drift
// first, with the small histograms), saves the comparison in the project (comparisons.json) for
// the report, exports it as CSV, and the project brings it back after reopening.
TEST_F(UiFixture, CompareDatasetsIsSavedInTheProjectAndExported) {
    test::TempDir dir("compare");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::string before = "id,temp,site\n", after = "id,temp,site,extra\n";
    for (int i = 0; i < 300; ++i) before += std::to_string(i) + "," + std::to_string(20 + i % 10) + ",s" + std::to_string(i % 3) + "\n";
    for (int i = 0; i < 300; ++i) after += std::to_string(i) + "," + std::to_string(26 + i % 10) + ",s" + std::to_string(i % 3) + ",1\n";
    test::writeText(dir / "before.csv", before);
    test::writeText(dir / "after.csv", after);
    const std::filesystem::path proj = dir / "Compare.edaproj";
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Compare"));
        EXPECT_EQ(w.createCompareDialog(), nullptr) << "no dataset yet";
        ASSERT_NE(w.findChild<QAction*>("action.data.compare"), nullptr);
        int n = 0;
        for (const char* file : {"before.csv", "after.csv"}) {
            ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString((dir / file).wstring()), StorageMode::Imported);
            ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
            wiz->accept();
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 30000));
        }
        const auto list = services.catalog->list();
        ASSERT_EQ(list.size(), 2u);
        CompareDialog* dlg = w.createCompareDialog();
        ASSERT_NE(dlg, nullptr);
        dlg->setDatasets(list[0].id, list[1].id);
        auto* table = dlg->findChild<QTableWidget*>("compare.table");
        auto* save = dlg->findChild<QPushButton*>("compare.save");
        EXPECT_FALSE(save->isEnabled()) << "nothing to save before a comparison";
        QSignalSpy done(dlg, &CompareDialog::compared);
        dlg->findChild<QPushButton*>("compare.run")->click();
        ASSERT_TRUE(waitFor([&] { return done.count() == 1; }, 60000));
        ASSERT_TRUE(done.at(0).at(0).toBool()) << dlg->findChild<QLabel*>("compare.status")->text().toStdString();
        ASSERT_EQ(table->rowCount(), 4);
        EXPECT_EQ(table->item(0, 0)->text(), "extra");  // only in the second dataset: first
        EXPECT_EQ(table->item(1, 0)->text(), "temp");   // then the most drift
        EXPECT_TRUE(table->item(1, 7)->text().endsWith("(large)")) << table->item(1, 7)->text().toStdString();
        EXPECT_FALSE(table->item(1, 2)->data(Qt::UserRole + 1).toList().isEmpty()) << "small histogram";
        EXPECT_EQ(table->item(0, 1)->text(), "Changed");
        EXPECT_EQ(table->item(0, 3)->text(), "only after");
        EXPECT_TRUE(dlg->verdictCardText().contains("only in the compared data (after)")) << dlg->verdictCardText().toStdString();
        EXPECT_EQ(table->item(1, 1)->text(), "Drift");
        EXPECT_TRUE(dlg->verdictCardText().startsWith("extra: Changed")) << dlg->verdictCardText().toStdString();
        EXPECT_TRUE(save->isEnabled());
        save->click();
        ASSERT_EQ(w.savedComparisons().size(), 1);
        EXPECT_TRUE(std::filesystem::exists(proj / "comparisons.json"));
        EXPECT_EQ(w.savedComparisons()[0].toObject().value("columns").toArray().size(), 4);
        EXPECT_FALSE(w.savedComparisons()[0].toObject().value("app_version").toString().isEmpty());

        const auto csv = dir / "comparison.csv";
        QSignalSpy exported(dlg, &CompareDialog::exportFinished);
        dlg->exportCsv(QString::fromStdU16String(csv.u16string()));
        ASSERT_TRUE(waitFor([&] { return exported.count() == 1; }, 30000));
        EXPECT_TRUE(exported.at(0).at(0).toBool()) << exported.at(0).at(1).toString().toStdString();
        const std::string text = test::readBinary(csv);
        EXPECT_EQ(text.rfind("\xEF\xBB\xBF" "dataset_a,dataset_b,column,", 0), 0u) << "UTF-8 BOM + header";
        EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 5) << "header + 4 columns";
        dlg->close();

        w.closeProject();
        EXPECT_TRUE(w.savedComparisons().isEmpty());
        ASSERT_TRUE(w.openProject(proj));
        EXPECT_EQ(w.savedComparisons().size(), 1);
    }
}

// Next track N2: one dataset is enough: two slices of it (before / from a time, or two values of a
// column). Each column gets a verdict and a card; "Can a model tell them apart?" exports both slices
// without the slice column and identifiers and reports the AUC; Explain is checked against the
// comparison; Export JSON keeps all of it. Without the Assistant, Explain says why under itself.
TEST_F(UiFixture, CompareSlicesVerdictCardModelTestAndExplanation) {
    test::TempDir dir("compare-slices");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    std::vector<workers::CompareJob> advJobs;
    std::int64_t exported = 0;
    services.modelCompareRunner = [&](const workers::CompareJob& job, const CancellationToken*) -> Result<analytics::ModelComparison> {
        advJobs.push_back(job);
        exported = *queryInt64(*conn, "SELECT count(*) FROM read_parquet(" + sqlPath(job.dataPath) + ")");
        analytics::ModelComparison c;
        c.task = job.plan.task;
        c.metric = "balanced_accuracy";
        c.higherIsBetter = true;
        c.rows = std::uint64_t(exported);
        c.folds.resize(2);
        c.models = {{"baseline", {0.5, 0.5}, {0.5, 0.5}, {0.5, 0.5}},
                    {"linear", {0.8, 0.8}, {0.8, 0.8}, {0.90, 0.92}},
                    {"random_forest", {0.8, 0.8}, {0.8, 0.8}, {0.88, 0.9}},
                    {"gradient_boosting", {0.8, 0.8}, {0.8, 0.8}, {0.85, 0.86}}};
        for (const auto& i : job.inputs) c.aloneAuc.emplace_back(i.column, i.column == "pressure" ? 0.9 : 0.51);
        return c;
    };
    std::string text = "id,ts,machine,pressure,state\n";
    for (int i = 0; i < 480; ++i) {
        char when[32];
        std::snprintf(when, sizeof when, "2024-01-%02d %02d:00:00", 1 + i / 24, i % 24);
        const bool late = i >= 240;  // from 2024-01-11
        text += std::to_string(1000 + i) + "," + when + ",M" + std::to_string(i % 2 + 1) + "," + std::to_string((late ? 7.0 : 5.0) + (i % 10) * 0.1) +
                "," + (late && i % 4 == 0 ? "fault" : "running") + "\n";
    }
    test::writeText(dir / "readings.csv", text);
    MainWindow w(services);
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString((dir / "readings.csv").wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    CompareDialog* dlg = w.createCompareDialog();
    ASSERT_NE(dlg, nullptr) << "one dataset: its slices";
    const int id = w.dataPage()->currentDataset()->id;
    EXPECT_EQ(dlg->findChild<QComboBox*>("compare.mode")->currentIndex(), 1);
    dlg->setSlices(id, "ts");
    ASSERT_TRUE(waitFor([&] { return dlg->sliceReady(); }, 30000));
    QDateTime at(QDate(2024, 1, 11), QTime(0, 0), QTimeZone::UTC);
    dlg->setSplitTime(at);
    QSignalSpy done(dlg, &CompareDialog::compared);
    ASSERT_TRUE(dlg->findChild<QPushButton*>("compare.run")->isEnabled());
    dlg->run();
    ASSERT_TRUE(waitFor([&] { return done.count() == 1; }, 60000));
    ASSERT_TRUE(done.at(0).at(0).toBool()) << dlg->findChild<QLabel*>("compare.status")->text().toStdString();
    ASSERT_TRUE(dlg->result().has_value());
    EXPECT_EQ(dlg->result()->rowsA, 240);
    EXPECT_EQ(dlg->result()->rowsB, 240);
    std::map<std::string, analytics::drift::ColumnDrift> by;
    for (const auto& c : dlg->result()->columns) by[c.column] = c;
    EXPECT_EQ(by.count("ts"), 0u) << "the slice column is left out";
    EXPECT_EQ(by["pressure"].verdict, "drift");
    EXPECT_EQ(by["state"].newLevels, std::vector<std::string>{"fault"});
    auto* table = dlg->findChild<QTableWidget*>("compare.table");
    int stateRow = -1;
    for (int r = 0; r < table->rowCount(); ++r)
        if (table->item(r, 0)->text() == "state") stateRow = r;
    ASSERT_GE(stateRow, 0);
    table->setCurrentCell(stateRow, 0);
    EXPECT_TRUE(dlg->verdictCardText().contains("New categories (1, 25.0% of the rows after): fault")) << dlg->verdictCardText().toStdString();
    table->setCurrentCell(0, 0);
    EXPECT_FALSE(dlg->verdictCardText().contains("p = p")) << dlg->verdictCardText().toStdString();
    dlg->show();
    QCoreApplication::processEvents();
    EXPECT_GE(table->height(), 4 * table->verticalHeader()->defaultSectionSize()) << "the table keeps room for several rows";
    EXPECT_TRUE(waitFor([&] { return table->horizontalScrollBar()->maximum() == 0; }, 2000))
        << "the ten columns fit the default 1000 px (N5 P3): " << table->horizontalScrollBar()->maximum();

    QSignalSpy adv(dlg, &CompareDialog::adversarialFinished);
    auto* advButton = dlg->findChild<QPushButton*>("compare.adversarial");
    // next track N5: both actions are in view without scrolling (the card's column is beside them)
    for (const char* name : {"compare.adversarial", "compare.explain"}) {
        auto* b = dlg->findChild<QPushButton*>(name);
        auto* scroll = qobject_cast<QScrollArea*>(b->parentWidget()->parentWidget()->parentWidget());
        ASSERT_NE(scroll, nullptr) << name;
        const QRect inView = QRect(b->mapTo(scroll->viewport(), QPoint(0, 0)), b->size());
        EXPECT_TRUE(scroll->viewport()->rect().contains(inView)) << name;
    }
    EXPECT_FALSE(table->horizontalHeaderItem(7)->toolTip().isEmpty()) << "the PSI thresholds";
    ASSERT_TRUE(advButton->isEnabled());
    advButton->click();
    ASSERT_TRUE(waitFor([&] { return adv.count() == 1; }, 60000));
    ASSERT_TRUE(adv.at(0).at(0).toBool()) << dlg->findChild<QLabel*>("compare.adversarialResult")->text().toStdString();
    ASSERT_EQ(advJobs.size(), 1u);
    std::vector<std::string> inputs;
    for (const auto& i : advJobs[0].inputs) inputs.push_back(i.column);
    std::sort(inputs.begin(), inputs.end());
    EXPECT_EQ(inputs, (std::vector<std::string>{"machine", "pressure", "state"})) << "no slice column, no identifier";
    EXPECT_EQ(exported, 480);
    EXPECT_EQ(advJobs[0].plan.task, analytics::ModelTask::Classification);
    EXPECT_NEAR(dlg->adversarial()->auc, 0.91, 1e-12);
    EXPECT_TRUE(dlg->findChild<QLabel*>("compare.adversarialResult")->text().contains("pressure")) << "the column that separates them most";

    QSignalSpy explained(dlg, &CompareDialog::explained);
    dlg->findChild<QPushButton*>("compare.explain")->click();
    ASSERT_TRUE(waitFor([&] { return explained.count() == 1; }, 30000));
    EXPECT_TRUE(explained.at(0).at(0).toBool());
    EXPECT_TRUE(dlg->findChild<QLabel*>("compare.explanation")->text().contains("[drift] columns drifted"));

    const auto json = dir / "comparison.json";
    QSignalSpy exportedJson(dlg, &CompareDialog::exportFinished);
    dlg->exportJson(QString::fromStdU16String(json.u16string()));
    ASSERT_TRUE(waitFor([&] { return exportedJson.count() == 1; }, 30000));
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(test::readBinary(json))).object();
    EXPECT_EQ(o["dataset_b"].toString(), "readings from 2024-01-11 00:00:00");
    EXPECT_NEAR(o["adversarial"].toObject()["auc"].toDouble(), 0.91, 1e-12);
    EXPECT_TRUE(o["explanation"].toString().contains("[drift]"));
    EXPECT_FALSE(o["columns"].toArray()[0].toObject()["verdict"].toString().isEmpty());

    // Two values of a column.
    dlg->setSlices(id, "machine");
    ASSERT_TRUE(waitFor([&] { return dlg->sliceReady(); }, 30000));
    dlg->setSliceValues("M1", "M2");
    dlg->run();
    ASSERT_TRUE(waitFor([&] { return done.count() == 2; }, 60000));
    ASSERT_TRUE(done.at(1).at(0).toBool());
    EXPECT_EQ(dlg->result()->rowsA, 240);
    dlg->close();

    // Without the Assistant, Explain is locked and says why directly under itself.
    Services plain = services;
    plain.assistant = nullptr;
    plain.assistantLockedReason = "the Assistant is not installed.";
    CompareDialog locked(plain, std::nullopt);
    EXPECT_FALSE(locked.findChild<QPushButton*>("compare.explain")->isEnabled());
    bool said = false;
    for (auto* l : locked.findChildren<QLabel*>("muted"))
        said = said || (l->text() == "Explain is locked: the Assistant is not installed." && !l->isHidden());
    EXPECT_TRUE(said);
}

TEST_F(UiFixture, JoinShowsCountsFirstAndIsRecordedAndReplayed) {
    test::TempDir dir("join");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::string customers = "customer_id,city\n", orders = "order_no,customer_id,amount\n";
    for (int i = 0; i < 40; ++i) customers += std::to_string(100 + i) + ",c" + std::to_string(i % 4) + "\n";
    for (int i = 0; i < 90; ++i) orders += std::to_string(i) + "," + std::to_string(100 + i % 45) + "," + std::to_string(i % 7) + ".5\n";
    test::writeText(dir / "customers.csv", customers);
    test::writeText(dir / "orders.csv", orders);
    const std::filesystem::path proj = dir / "Join.edaproj";
    const auto combo = [](JoinDialog* d, const char* name, const char* column) {
        auto* box = d->findChild<QComboBox*>(name);
        ASSERT_NE(box, nullptr) << name;
        ASSERT_GE(box->findData(column), 0) << column;
        box->setCurrentIndex(box->findData(column));
    };
    const auto currentName = [](MainWindow& w) { return w.dataPage()->currentDataset() ? w.dataPage()->currentDataset()->name : std::string(); };
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "Join"));
        EXPECT_EQ(w.createJoinDialog(), nullptr) << "no dataset yet";
        int n = 0;
        for (const char* file : {"customers.csv", "orders.csv"}) {
            ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString((dir / file).wstring()), StorageMode::Imported);
            ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
            wiz->accept();
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 30000));
            if (n == 1) EXPECT_EQ(w.createJoinDialog(), nullptr) << "nothing to join with";
        }
        ASSERT_NE(w.findChild<QAction*>("action.data.join"), nullptr);
        const auto ordersInfo = w.dataPage()->currentDataset();
        ASSERT_TRUE(ordersInfo.has_value());

        JoinDialog* dlg = w.createJoinDialog();
        ASSERT_NE(dlg, nullptr);
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "nothing is counted yet";
        EXPECT_EQ(dlg->left().id, ordersInfo->id);
        for (int i = 0; i < 4; ++i) {  // start from no key, whatever was proposed
            combo(dlg, ("joinLeftKey" + std::to_string(i)).c_str(), "");
            combo(dlg, ("joinRightKey" + std::to_string(i)).c_str(), "");
        }
        EXPECT_TRUE(dlg->problem().contains("at least one pair")) << dlg->problem().toStdString();
        combo(dlg, "joinLeftKey0", "customer_id");
        EXPECT_TRUE(dlg->problem().contains("both columns")) << dlg->problem().toStdString();
        combo(dlg, "joinRightKey0", "city");
        EXPECT_TRUE(dlg->problem().contains("is a number")) << dlg->problem().toStdString();
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        combo(dlg, "joinRightKey0", "customer_id");
        EXPECT_TRUE(dlg->problem().isEmpty()) << dlg->problem().toStdString();
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "the counts come first";
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000)) << dlg->summary().toStdString();
        EXPECT_TRUE(dlg->summary().contains("The result has 90 rows. Many-to-one")) << dlg->summary().toStdString();
        EXPECT_TRUE(dlg->warnings().contains("10 rows (11.1%) of orders without a match")) << dlg->warnings().toStdString();
        combo(dlg, "joinType", "inner");
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "the old counts do not hold any more";
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000));
        EXPECT_TRUE(dlg->summary().contains("The result has 80 rows")) << dlg->summary().toStdString();
        dlg->findChild<QLineEdit*>("joinName")->setText("orders with city");
        w.acceptJoinDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        ASSERT_EQ(currentName(w), "orders with city");
        EXPECT_EQ(w.dataPage()->currentDataset()->rowCount, 80u);

        // the joined dataset with the orders again, by customer: many-to-many needs a tick
        JoinDialog* many = w.createJoinDialog();
        ASSERT_NE(many, nullptr);
        auto* right = many->findChild<QComboBox*>("joinRight");
        ASSERT_GE(right->findData(ordersInfo->id), 0);
        right->setCurrentIndex(right->findData(ordersInfo->id));
        EXPECT_EQ(many->right().id, ordersInfo->id);
        for (int i = 0; i < 4; ++i) {
            combo(many, ("joinLeftKey" + std::to_string(i)).c_str(), i == 0 ? "customer_id" : "");
            combo(many, ("joinRightKey" + std::to_string(i)).c_str(), i == 0 ? "customer_id" : "");
        }
        auto* anyway = many->findChild<QCheckBox*>("joinAnyway");
        EXPECT_TRUE(anyway->isHidden());
        ASSERT_TRUE(waitFor([&] { return many->summary().contains("The result has 160 rows"); }, 15000)) << many->summary().toStdString();
        EXPECT_TRUE(many->warnings().contains("Many-to-many")) << many->warnings().toStdString();
        EXPECT_FALSE(anyway->isHidden());
        EXPECT_FALSE(many->okButton()->isEnabled());
        anyway->setChecked(true);
        EXPECT_TRUE(many->okButton()->isEnabled());
        many->findChild<QLineEdit*>("joinName")->setText("pairs");
        w.acceptJoinDialog(many);
        delete many;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4; }, 30000));
        EXPECT_EQ(w.dataPage()->currentDataset()->rowCount, 160u);

        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 4u);
        EXPECT_EQ(steps[2].op, "join.tables");
        EXPECT_EQ(steps[2].inputs, (std::vector<std::string>{steps[1].output, steps[0].output})) << "orders first, then customers";
        EXPECT_EQ(steps[3].inputs, (std::vector<std::string>{steps[2].output, steps[1].output}));
        w.closeProject();
    }
    {
        // twice in one session: each join comes back once, from the datasets of this reopening
        MainWindow w(services);
        for (int round = 1; round <= 2; ++round) {
            ASSERT_TRUE(w.openProject(proj));
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 4 * round && controller->activeCount() == 0; }, 30000))
                << w.dataPage()->datasetCount();
            for (int i = 0; i < 20; ++i) waitFor([] { return false; }, 10);
            EXPECT_EQ(w.dataPage()->datasetCount(), 4 * round);
            EXPECT_EQ(catalog.list().back().name, "pairs");
            EXPECT_EQ(catalog.list().back().rowCount, 160u);
            EXPECT_EQ(w.project()->recipe().steps.size(), 4u) << "replaying records nothing";
        }
    }
}

// v1.2b: Data > Join datasets… by nearest time: the dialog proposes the time columns, counts first,
// the result keeps every reading, and the step comes back on reopen.
TEST_F(UiFixture, JoinByTimeCountsRecordsAndReplays) {
    test::TempDir dir("joinasof");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::string readings = "machine,ts,value\n", events = "machine,ts,what\n";
    for (int i = 0; i < 60; ++i) {  // every 10 minutes
        char b[64];
        std::snprintf(b, sizeof b, "A,2024-01-01 %02d:%02d:00,%d\n", i / 6, (i % 6) * 10, i);
        readings += b;
    }
    for (int i = 0; i < 5; ++i) {  // an event at 01:05, 03:05, ...
        char b[64];
        std::snprintf(b, sizeof b, "A,2024-01-01 %02d:05:00,e%d\n", 1 + 2 * i, i);
        events += b;
    }
    test::writeText(dir / "events.csv", events);
    test::writeText(dir / "readings.csv", readings);
    const std::filesystem::path proj = dir / "JoinAsOf.edaproj";
    const auto combo = [](JoinDialog* d, const char* name, const char* data) {
        auto* box = d->findChild<QComboBox*>(name);
        ASSERT_NE(box, nullptr) << name;
        ASSERT_GE(box->findData(data), 0) << data;
        box->setCurrentIndex(box->findData(data));
    };
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "JoinAsOf"));
        int n = 0;
        for (const char* file : {"events.csv", "readings.csv"}) {
            ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString((dir / file).wstring()), StorageMode::Imported);
            ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
            wiz->accept();
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 30000));
        }
        JoinDialog* dlg = w.createJoinDialog();  // readings (60 rows) is the current dataset
        ASSERT_NE(dlg, nullptr);
        combo(dlg, "joinMode", "time");
        EXPECT_EQ(dlg->findChild<QComboBox*>("joinLeftTime")->currentData().toString(), "ts");
        EXPECT_EQ(dlg->findChild<QComboBox*>("joinRightTime")->currentData().toString(), "ts");
        EXPECT_EQ(dlg->findChild<QComboBox*>("joinType")->count(), 2) << "only left and inner by time";
        combo(dlg, "joinLeftKey0", "machine");
        combo(dlg, "joinRightKey0", "machine");
        auto* tol = dlg->findChild<QDoubleSpinBox*>("joinTolerance");
        tol->setValue(30);  // minutes
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000)) << dlg->summary().toStdString();
        EXPECT_TRUE(dlg->summary().contains("The result has 60 rows")) << dlg->summary().toStdString();
        EXPECT_TRUE(dlg->warnings().contains("without a match")) << dlg->warnings().toStdString();
        dlg->findChild<QLineEdit*>("joinName")->setText("readings with events");
        w.acceptJoinDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
        ASSERT_TRUE(w.dataPage()->currentDataset().has_value());
        EXPECT_EQ(w.dataPage()->currentDataset()->name, "readings with events");
        EXPECT_EQ(w.dataPage()->currentDataset()->rowCount, 60u);
        const auto& step = w.project()->recipe().steps.back();
        EXPECT_EQ(step.op, "join.tables");
        EXPECT_EQ(step.params.value("asof").toObject().value("tolerance_s").toDouble(), 1800.0);
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3 && controller->activeCount() == 0; }, 30000));
        EXPECT_EQ(catalog.list().back().name, "readings with events");
        EXPECT_EQ(catalog.list().back().rowCount, 60u);
    }
}

// v1.2e: Data > Check labels runs the label worker in a job (here a fake run with the same file
// contract), adds a dataset version with label_issue / label_quality / label_suggested, records a
// label.issues step; the review queue lists a doubted row first; no label is changed.
TEST_F(UiFixture, LabelCheckAddsColumnsRecordsAStepAndChangesNoLabel) {
    test::TempDir dir("labelcheck-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::atomic<int> runs{0};
    services.labelIssuesRunner = [this, &runs](const workers::LabelIssuesJob& job, const CancellationToken*) -> Result<workers::LabelIssuesSummary> {
        ++runs;
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        const std::string in = "read_parquet(" + quoteLiteral(job.dataPath.generic_string()) + ")";
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, text LIKE 'late box%' AS issue, CASE WHEN text LIKE 'late box%' THEN 0.1 ELSE 0.9 END::FLOAT AS quality, "
                                                "'delivery' AS suggested FROM " + in + ") TO " + quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        const std::string json = R"({"status":"ok","checked_rows":4,"skipped_rows":0,"issues":2,"labels":["billing","delivery"],"folds_by_group":false})";
        test::writeText(workers::textGroupResultPath(job.jobDir), json);
        return workers::parseLabelIssuesResult(json);
    };
    const std::filesystem::path csv = dir / "t.csv";
    test::writeText(csv, "note,lab\nlate parcel,delivery\nwrong invoice,billing\nlate box 1,billing\nlate box 2,delivery\n");
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "L.edaproj", "L"));
    QAction* act = w.findChild<QAction*>("action.data.checklabels");
    ASSERT_NE(act, nullptr);
    EXPECT_TRUE(act->isEnabled());
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    w.checkLabels("note", "lab", "");
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    EXPECT_EQ(runs.load(), 1);
    const auto g = catalog.list().back();
    EXPECT_EQ(g.rowCount, 4u);
    EXPECT_EQ(*queryString(*conn, "SELECT string_agg(label_issue::VARCHAR, ',' ORDER BY rowid) FROM " + g.relation), "false,false,true,true");
    EXPECT_EQ(*queryString(*conn, "SELECT string_agg(lab, ',' ORDER BY rowid) FROM " + g.relation), "delivery,billing,billing,delivery");
    const auto& steps = w.project()->recipe().steps;
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[1].op, "label.issues");
    EXPECT_EQ(steps[1].params.value("label_column").toString(), "lab");
}

// v1.3b: Data > Model advisor…: every step has to be confirmed, a changed answer takes back its
// confirmation and the later ones, and the comparison gets exactly what was confirmed.
TEST_F(UiFixture, ModelAdvisorNeedsFiveConfirmationsAndShowsTheAudit) {
    test::TempDir dir("advisor-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::vector<workers::CompareJob> compared;
    std::int64_t exported = 0;
    services.modelCompareRunner = [&](const workers::CompareJob& job, const CancellationToken*) -> Result<analytics::ModelComparison> {
        compared.push_back(job);
        exported = *queryInt64(*conn, "SELECT count(*) FROM read_parquet(" + sqlPath(job.dataPath) + ")");
        analytics::ModelComparison c;
        c.task = job.plan.task;
        c.validation = analytics::validationFor(job.plan);
        c.metric = "balanced_accuracy";
        c.higherIsBetter = true;
        c.rows = std::uint64_t(exported);
        c.folds = {{1, 100, 50, 0, 0, 0, 1000000, 2000000, 3000000, 0, 3, 1, 0}, {2, 150, 50, 0, 0, 0, 3000000, 4000000, 5000000, 0, 3, 1, 0}};
        c.models = {{"baseline", {0.5, 0.5}, {0.5, 0.5}}, {"linear", {0.8, 0.82}, {0.9, 0.9}}};
        for (const auto& i : job.inputs) c.alone.emplace_back(i.column, i.column == "leak" ? 1.0 : 0.6);
        return c;
    };
    const std::filesystem::path csv = dir / "runs.csv";
    std::string text = "ts,machine,speed,load,leak,outcome\n";
    for (int i = 0; i < 400; ++i) {
        const bool bad = (i * 7) % 5 == 0;
        char when[32];
        std::snprintf(when, sizeof when, "2024-01-%02d %02d:00:00", 1 + i / 24, i % 24);
        text += std::string(when) + ",M" + std::to_string(i % 4) + "," + std::to_string(10 + 3 * std::sin(i)) + "," + std::to_string(i % 13 + 0.5) + "," +
                (bad ? "yes" : "no") + "," + (bad ? "bad" : "good") + "\n";
    }
    test::writeText(csv, text);

    MainWindow w(services);
    EXPECT_EQ(w.createModelAdvisorDialog(), nullptr) << "no dataset yet";
    ASSERT_NE(w.findChild<QAction*>("action.data.modeladvisor"), nullptr);
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    ModelAdvisorDialog* dlg = w.createModelAdvisorDialog();
    ASSERT_NE(dlg, nullptr);
    const auto confirm = [&](int step) { return dlg->findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step)); };
    const auto choose = [&](const char* box, const char* column) {
        auto* combo = dlg->findChild<QComboBox*>(box);
        combo->setCurrentIndex(std::max(0, combo->findData(QString::fromLatin1(column))));
    };
    choose("advisorTarget", "outcome");
    choose("advisorTime", "ts");
    choose("advisorGroup", "machine");
    for (int step = 1; step <= 5; ++step) {
        ASSERT_EQ(int(dlg->page()), step - 1);
        ASSERT_TRUE(waitFor([&] { return confirm(step)->isEnabled(); }, 15000)) << step << ": " << dlg->problem().toStdString();
        EXPECT_FALSE(dlg->nextButton()->isEnabled()) << "step " << step << " is not confirmed";
        dlg->nextButton()->click();
        EXPECT_EQ(int(dlg->page()), step - 1) << "no way around the confirmation";
        confirm(step)->setChecked(true);
        ASSERT_TRUE(dlg->nextButton()->isEnabled()) << step;
        if (step == 2) {
            EXPECT_TRUE(dlg->findChild<QRadioButton*>("advisorClassification")->isChecked());
            EXPECT_FALSE(dlg->findChild<QRadioButton*>("advisorRegression")->isEnabled()) << "text is not a number";
        }
        dlg->nextButton()->click();
    }
    EXPECT_EQ(dlg->plan().confirmed.size(), 5u);
    ASSERT_EQ(dlg->page(), ModelAdvisorDialog::Inputs);
    ASSERT_TRUE(waitFor([&] { return dlg->nextButton()->isEnabled(); }, 15000)) << dlg->problem().toStdString();
    EXPECT_EQ(dlg->chosenInputs(), (std::vector<std::string>{"speed", "load"})) << "not the leak, the time or the group";
    auto* audit = dlg->findChild<QTextBrowser*>("advisorAudit");
    EXPECT_TRUE(audit->toPlainText().contains("may give away the target")) << audit->toPlainText().toStdString();
    EXPECT_TRUE(audit->toPlainText().contains("Gradient boosting"));
    EXPECT_TRUE(compared.empty()) << "nothing is compared before Compare models";

    // Going back and changing the time answer takes back steps 3 to 5, not 1 and 2.
    for (int i = 0; i < 3; ++i) dlg->findChild<QPushButton*>("advisorBack")->click();
    ASSERT_EQ(dlg->page(), ModelAdvisorDialog::Time);
    choose("advisorTime", "");
    EXPECT_EQ(dlg->plan().confirmed, (std::set<analytics::Confirmation>{analytics::Confirmation::Target, analytics::Confirmation::Task}));
    EXPECT_FALSE(dlg->nextButton()->isEnabled());
    choose("advisorTime", "ts");
    EXPECT_FALSE(dlg->nextButton()->isEnabled()) << "the old answer has to be confirmed again too";
    for (int step = 3; step <= 5; ++step) {
        confirm(step)->setChecked(true);
        dlg->nextButton()->click();
    }
    ASSERT_TRUE(waitFor([&] { return dlg->nextButton()->isEnabled(); }, 15000)) << dlg->problem().toStdString();

    auto* list = dlg->findChild<QListWidget*>("advisorInputs");
    const auto check = [&](const char* column, Qt::CheckState state) {
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toString() == QLatin1String(column)) list->item(i)->setCheckState(state);
    };
    check("speed", Qt::Unchecked);
    check("load", Qt::Unchecked);
    EXPECT_FALSE(dlg->nextButton()->isEnabled());
    EXPECT_TRUE(dlg->problem().contains("at least one input")) << dlg->problem().toStdString();
    check("speed", Qt::Checked);
    check("leak", Qt::Checked);
    EXPECT_TRUE(audit->toPlainText().contains("Warning: 'leak' is an input but looks wrong")) << audit->toPlainText().toStdString();
    ASSERT_TRUE(dlg->nextButton()->isEnabled());
    dlg->nextButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg->hasResult(); }, 30000)) << dlg->problem().toStdString();
    ASSERT_EQ(compared.size(), 1u);
    EXPECT_EQ(compared[0].plan.confirmed.size(), 5u);
    EXPECT_EQ(analytics::validationFor(compared[0].plan), analytics::ModelValidation::ChronologicalGroup);
    EXPECT_EQ(compared[0].inputs.size(), 2u);
    EXPECT_EQ(exported, 400);
    EXPECT_FALSE(std::filesystem::exists(compared[0].dataPath)) << "the exported rows are removed";
    EXPECT_EQ(dlg->findChild<QTableWidget*>("advisorScores")->rowCount(), 2);
    EXPECT_TRUE(dlg->findChild<QLabel*>("advisorRecommendation")->text().startsWith("Logistic regression"));
    const QString measured = dlg->findChild<QTextBrowser*>("advisorMeasured")->toPlainText();
    EXPECT_TRUE(measured.contains("Every test group is new")) << measured.toStdString();
    EXPECT_TRUE(measured.contains("'leak' alone predicts the target almost perfectly")) << measured.toStdString();
    const QString out = dlg->csv();
    for (const char* part : {"confirmed,,,target,outcome", "confirmed,,,validation,chronological_group", "test score,linear,2,balanced_accuracy,0.82",
                             "input,,,leak,", "audit,Warning"})
        EXPECT_TRUE(out.contains(QLatin1String(part))) << part << "\n" << out.toStdString();

    // v1.3c: without the assistant the explain button is locked, with the reason.
    auto* lockedExplain = dlg->findChild<QPushButton*>("advisorExplain");
    ASSERT_NE(lockedExplain, nullptr);
    EXPECT_FALSE(lockedExplain->isEnabled());
    EXPECT_TRUE(lockedExplain->toolTip().startsWith("Locked")) << lockedExplain->toolTip().toStdString();
    // final polish F1: the reason also in one muted line under the buttons, reachable by keyboard and screen reader
    QLabel* why = nullptr;
    for (QLabel* l : dlg->findChildren<QLabel*>("muted"))
        if (l->accessibleName() == "Why Explain the model choice is locked") why = l;
    ASSERT_NE(why, nullptr);
    EXPECT_FALSE(why->isHidden());
    EXPECT_TRUE(why->text().startsWith("Explain the model choice is locked: ")) << why->text().toStdString();
    EXPECT_TRUE(why->text().endsWith(lockedExplain->toolTip().mid(QStringLiteral("Locked: ").size()))) << "the tooltip's reason, kept";
    // next track N5: directly under the Explain button (same left edge, below it, no wider than its column)
    dlg->show();
    QCoreApplication::processEvents();
    const QRect button = lockedExplain->geometry(), line = why->geometry();
    EXPECT_EQ(line.left(), button.left());
    EXPECT_GE(line.top(), button.bottom());
    EXPECT_LE(line.right(), button.right());
    EXPECT_TRUE(why->focusPolicy() & Qt::TabFocus);
    EXPECT_TRUE(why->textInteractionFlags() & Qt::TextSelectableByKeyboard);
    EXPECT_EQ(lockedExplain->accessibleDescription(), lockedExplain->toolTip());
    const theme::ColorTokens& t = theme::colors(isDarkTheme());
    EXPECT_EQ(why->palette().color(QPalette::WindowText), t.muted) << "the muted token";
    EXPECT_GE(theme::contrastRatio(t.muted, t.bg), 4.5);

    // v1.1 C5: "Save in project" keeps the comparison once; without a project it stays for the session.
    auto* save = dlg->findChild<QPushButton*>("advisorSave");
    ASSERT_NE(save, nullptr);
    ASSERT_TRUE(save->isEnabled());
    save->click();
    EXPECT_FALSE(save->isEnabled()) << "saved once";
    ASSERT_EQ(w.savedModelResults().size(), 1);
    const QJsonObject saved = w.savedModelResults()[0].toObject();
    EXPECT_EQ(saved.value("confirmed").toObject().value("target").toString(), "outcome");
    EXPECT_EQ(saved.value("inputs").toArray().size(), 2);
    EXPECT_FALSE(saved.value("app_version").toString().isEmpty());
    const std::filesystem::path proj = dir / "Advisor.edaproj";
    ASSERT_TRUE(w.newProject(proj, "Advisor"));
    EXPECT_TRUE(std::filesystem::exists(proj / "advisor.json")) << "the session's result moved into the project";
    w.closeProject();
    EXPECT_TRUE(w.savedModelResults().isEmpty());
    ASSERT_TRUE(w.openProject(proj));
    ASSERT_EQ(w.savedModelResults().size(), 1);
    EXPECT_EQ(w.savedModelResults()[0].toObject(), saved);

    // Other inputs: the result is gone until the models are compared again.
    dlg->findChild<QPushButton*>("advisorBack")->click();
    check("leak", Qt::Unchecked);
    EXPECT_FALSE(dlg->hasResult());
    delete dlg;

    // v1.3c: the assistant explains the choice from the advisor's own facts, shown with what it cited.
    {
        auto fake = std::make_shared<FakeAssistant>();
        services.assistant = fake;
        ModelAdvisorDialog withAssistant(services, *w.dataPage()->currentDataset());
        const auto box = [&](int step) { return withAssistant.findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step)); };
        auto* targetBox = withAssistant.findChild<QComboBox*>("advisorTarget");
        targetBox->setCurrentIndex(targetBox->findData(QStringLiteral("outcome")));
        for (int step = 1; step <= 5; ++step) {
            ASSERT_TRUE(waitFor([&] { return box(step)->isEnabled(); }, 15000)) << step;
            box(step)->setChecked(true);
            withAssistant.nextButton()->click();
        }
        ASSERT_TRUE(waitFor([&] { return withAssistant.nextButton()->isEnabled(); }, 15000)) << withAssistant.problem().toStdString();
        auto* explainButton = withAssistant.findChild<QPushButton*>("advisorExplain");
        ASSERT_TRUE(waitFor([&] { return explainButton->isEnabled(); }, 15000));
        explainButton->click();
        auto* explanation = withAssistant.findChild<QLabel*>("advisorExplanation");
        ASSERT_TRUE(waitFor([&] { return explanation->text().startsWith("The advisor compared"); }, 15000)) << explanation->text().toStdString();
        const QString cited = withAssistant.findChild<QLabel*>("advisorCited")->text();
        EXPECT_TRUE(cited.contains("inputs_chosen = ")) << cited.toStdString();
        EXPECT_EQ(fake->calls.load(), 1);
        withAssistant.findChild<QPushButton*>("advisorBack")->click();
        EXPECT_TRUE(explanation->isHidden());
        services.assistant = nullptr;
    }

    // Without a worker the audit still works; only the comparison is locked, with the reason.
    services.modelCompareRunner = nullptr;
    services.worker = {};
    ModelAdvisorDialog locked(services, *w.dataPage()->currentDataset());
    auto* target = locked.findChild<QComboBox*>("advisorTarget");
    target->setCurrentIndex(target->findData(QStringLiteral("outcome")));
    for (int step = 1; step <= 5; ++step) {
        auto* box = locked.findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step));
        ASSERT_TRUE(waitFor([&] { return box->isEnabled(); }, 15000)) << step;
        box->setChecked(true);
        locked.nextButton()->click();
    }
    ASSERT_TRUE(waitFor([&] { return locked.problem().contains("needs the AI pack"); }, 15000)) << locked.problem().toStdString();
    EXPECT_FALSE(locked.nextButton()->isEnabled());
    EXPECT_TRUE(locked.findChild<QTextBrowser*>("advisorAudit")->toPlainText().contains("Suggested models"));
}

// v1.1 C3: Data > Train/validation/test split… proposes a split by time for a time series, shows the
// leakage check before OK, adds the split column in a new version (split.assign step), exports one
// file per split, and gives the same split on reopen.
TEST_F(UiFixture, SplitIsCheckedFirstThenRecordedExportedAndReplayed) {
    test::TempDir dir("split-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "machine,ts,flow\n";
    for (int i = 0; i < 200; ++i)
        text += "m" + std::to_string(i % 4) + ",2026-01-01 " + std::to_string(10 + i / 60) + ":" + (i % 60 < 10 ? "0" : "") + std::to_string(i % 60) +
                ":00," + std::to_string(i % 7) + "\n";
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "P.edaproj";
    const auto splits = [&] {
        return *queryString(*conn, "SELECT string_agg(split, ',' ORDER BY rowid) FROM " + catalog.list().back().relation);
    };
    std::string before;
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "P"));
        EXPECT_EQ(w.createSplitDialog(), nullptr) << "no dataset yet";
        ASSERT_NE(w.findChild<QAction*>("action.data.split"), nullptr);
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));

        SplitDialog* dlg = w.createSplitDialog();
        ASSERT_NE(dlg, nullptr);
        EXPECT_EQ(dlg->spec().method, data::transform::SplitMethod::Chronological) << "a time series is split by time";
        EXPECT_EQ(dlg->spec().time, "ts");
        ASSERT_TRUE(waitFor([&] { return dlg->checked(); }, 15000)) << dlg->problem().toStdString();
        EXPECT_TRUE(dlg->checkText().contains("Validation and test come after train")) << dlg->checkText().toStdString();

        // a random split of the same rows: the check warns about time and, with the machine as group, shared groups
        auto* method = dlg->findChild<QComboBox*>("splitMethod");
        method->setCurrentIndex(method->findData(QStringLiteral("random")));
        auto* group = dlg->findChild<QComboBox*>("splitGroup");
        group->setCurrentIndex(group->findData(QStringLiteral("machine")));
        EXPECT_FALSE(dlg->checked());
        ASSERT_TRUE(waitFor([&] { return dlg->checked(); }, 15000)) << dlg->problem().toStdString();
        EXPECT_TRUE(dlg->checkText().contains("before the end of train")) << dlg->checkText().toStdString();
        EXPECT_TRUE(dlg->checkText().contains("4 of 4 values of 'machine'")) << dlg->checkText().toStdString();

        // shares that do not add up: no OK, the reason
        dlg->findChild<QSpinBox*>("splitTrain")->setValue(60);
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        EXPECT_TRUE(dlg->problem().contains("add up to 100")) << dlg->problem().toStdString();
        dlg->findChild<QSpinBox*>("splitTrain")->setValue(80);
        dlg->findChild<QSpinBox*>("splitValidation")->setValue(0);
        dlg->findChild<QSpinBox*>("splitTest")->setValue(20);
        method->setCurrentIndex(method->findData(QStringLiteral("group")));
        ASSERT_TRUE(waitFor([&] { return dlg->checked(); }, 15000)) << dlg->problem().toStdString();
        EXPECT_TRUE(dlg->checkText().contains("No shared groups")) << dlg->checkText().toStdString();
        ASSERT_TRUE(dlg->okButton()->isEnabled());

        // export: train and test only (validation has no share), without the split column
        QSignalSpy exported(dlg, &SplitDialog::exportFinished);
        const std::filesystem::path out = dir / "out";
        std::filesystem::create_directories(out);
        dlg->exportTo(QString::fromStdWString(out.wstring()));
        ASSERT_TRUE(exported.wait(30000));
        EXPECT_TRUE(exported.at(0).at(0).toBool()) << exported.at(0).at(1).toString().toStdString();
        EXPECT_TRUE(std::filesystem::exists(out / "train.parquet"));
        EXPECT_TRUE(std::filesystem::exists(out / "test.parquet"));
        EXPECT_FALSE(std::filesystem::exists(out / "validation.parquet"));
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM read_parquet(" + sqlPath(out / "train.parquet") + ")") +
                      *queryInt64(*conn, "SELECT count(*) FROM read_parquet(" + sqlPath(out / "test.parquet") + ")"),
                  200);

        dlg->findChild<QLineEdit*>("splitName")->setText("plant split");
        w.acceptSplitDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto made = catalog.list().back();
        EXPECT_EQ(made.name, "plant split");
        EXPECT_EQ(made.columns.back().name, "split");
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(DISTINCT machine) FROM " + made.relation + " WHERE split = 'train'"), 3) << "whole machines";
        before = splits();
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[1].op, "split.assign");

        // this version has a split column already
        SplitDialog* again = w.createSplitDialog();
        ASSERT_NE(again, nullptr);
        EXPECT_TRUE(again->problem().contains("already has a column 'split'")) << again->problem().toStdString();
        EXPECT_FALSE(again->okButton()->isEnabled());
        delete again;
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        EXPECT_EQ(catalog.list().back().name, "plant split");
        EXPECT_EQ(splits(), before) << "exactly the same split";
    }
}

// v1.1 C4: Data > Validation rules… starts from the data, refuses a bad limit, checks in a job and
// lists what fails, exports the pandera schema and check script, and keeps the rules in the project
// (validation.json, where --run finds them); they come back when the dialog opens again.
TEST_F(UiFixture, ValidationRulesAreSuggestedCheckedExportedAndSaved) {
    test::TempDir dir("validation-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "orders.csv";
    std::string text = "order_id,amount\n";
    for (int i = 0; i < 50; ++i) text += std::to_string(i) + "," + std::to_string(i % 10) + ".5\n";
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "P.edaproj";
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(proj, "P"));
    EXPECT_EQ(w.createValidationDialog(), nullptr) << "no dataset yet";
    ASSERT_NE(w.findChild<QAction*>("action.data.validation"), nullptr);
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));

    ValidationDialog* dlg = w.createValidationDialog();
    ASSERT_NE(dlg, nullptr);
    ASSERT_TRUE(waitFor([&] { return !dlg->busy(); }, 15000));
    QTableWidget* table = dlg->table();
    ASSERT_EQ(table->rowCount(), 2);
    EXPECT_EQ(table->item(1, 2)->checkState(), Qt::Checked) << "amount has no missing values";
    ASSERT_TRUE(dlg->okButton()->isEnabled()) << dlg->problem().toStdString();

    table->item(1, 3)->setText("abc");
    EXPECT_FALSE(dlg->okButton()->isEnabled());
    EXPECT_TRUE(dlg->problem().contains("not a number")) << dlg->problem().toStdString();
    table->item(1, 3)->setText("0");
    table->item(1, 4)->setText("5");
    ASSERT_TRUE(dlg->okButton()->isEnabled()) << dlg->problem().toStdString();
    dlg->runCheck();
    ASSERT_TRUE(waitFor([&] { return !dlg->busy() && !dlg->resultText().isEmpty(); }, 15000));
    EXPECT_TRUE(dlg->resultText().contains("amount: 25 rows are not from 0 to 5")) << dlg->resultText().toStdString();

    QSignalSpy exported(dlg, &ValidationDialog::exportFinished);
    const std::filesystem::path out = dir / "pandera";
    std::filesystem::create_directories(out);
    dlg->exportTo(QString::fromStdWString(out.wstring()));
    ASSERT_TRUE(exported.wait(30000));
    EXPECT_TRUE(exported.at(0).at(0).toBool()) << exported.at(0).at(1).toString().toStdString();
    EXPECT_TRUE(std::filesystem::exists(out / "schema.py"));
    EXPECT_TRUE(std::filesystem::exists(out / "check.py"));

    w.acceptValidationDialog(dlg);
    delete dlg;
    EXPECT_TRUE(std::filesystem::exists(proj / "validation.json"));
    ASSERT_EQ(w.savedValidationRules().size(), 1);
    w.closeProject();
    EXPECT_TRUE(w.savedValidationRules().isEmpty());
    ASSERT_TRUE(w.openProject(proj));
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    ValidationDialog* again = w.createValidationDialog();
    ASSERT_NE(again, nullptr);
    EXPECT_FALSE(again->busy()) << "saved rules are shown, not suggested again";
    EXPECT_EQ(again->table()->item(1, 4)->text(), "5");
    delete again;
}

// v1.3a: Data > Principal components… computes first (OK waits), adds pc1, pc2, ... in a new version
// (pca.scores step), opens pc1 against pc2, and comes back on reopen without computing again.
TEST_F(UiFixture, PrincipalComponentsAreShownFirstThenRecordedAndReplayed) {
    test::TempDir dir("pca-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "name,flow,pressure,temp,fixed\n";
    for (int i = 0; i < 80; ++i) {
        const double f = 10 * std::sin(i);
        text += "row " + std::to_string(i) + "," + std::to_string(50 + f) + "," +
                (i % 20 == 0 ? std::string() : std::to_string(3 + f / 5 + std::cos(i * 2.0) / 9)) + "," + std::to_string(20.5 + 4 * std::cos(i * 0.7)) +
                ",1.5\n";
    }
    test::writeText(csv, text);
    const std::filesystem::path proj = dir / "P.edaproj";
    const auto scores = [&] {
        return *queryString(*conn, "SELECT string_agg(coalesce(pc1::VARCHAR, 'none') || '/' || coalesce(pc2::VARCHAR, 'none'), ',' ORDER BY rowid) FROM " +
                                       catalog.list().back().relation);
    };
    std::string before;
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "P"));
        EXPECT_EQ(w.createPcaDialog(), nullptr) << "no dataset yet";
        ASSERT_NE(w.findChild<QAction*>("action.data.pca"), nullptr);
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));

        PcaDialog* dlg = w.createPcaDialog();
        ASSERT_NE(dlg, nullptr);
        auto* list = dlg->findChild<QListWidget*>("pcaColumns");
        ASSERT_EQ(list->count(), 4) << "the number columns only";
        const auto checkAll = [&](Qt::CheckState state) {
            for (int i = 0; i < list->count(); ++i) list->item(i)->setCheckState(state);
        };
        checkAll(Qt::Unchecked);
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        EXPECT_TRUE(dlg->problem().startsWith("Choose at least two")) << dlg->problem().toStdString();
        list->item(0)->setCheckState(Qt::Checked);
        list->item(3)->setCheckState(Qt::Checked);  // flow and fixed
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "not computed yet";
        ASSERT_TRUE(waitFor([&] { return dlg->problem().startsWith("At least two columns with different values"); }, 15000))
            << dlg->problem().toStdString();
        EXPECT_FALSE(dlg->okButton()->isEnabled());

        checkAll(Qt::Checked);
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000)) << dlg->problem().toStdString();
        EXPECT_TRUE(dlg->summary().contains("76 of 80 rows")) << dlg->summary().toStdString();
        EXPECT_TRUE(dlg->warnings().contains("'fixed'")) << dlg->warnings().toStdString();
        EXPECT_TRUE(dlg->warnings().contains("'pressure' has the most missing values")) << dlg->warnings().toStdString();
        auto* table = dlg->findChild<QTableWidget*>("pcaTable");
        EXPECT_EQ(table->rowCount(), 3);
        EXPECT_EQ(table->columnCount(), 3);
        auto* components = dlg->findChild<QSpinBox*>("pcaComponents");
        EXPECT_EQ(components->value(), 2);
        EXPECT_EQ(components->maximum(), 3);
        const QStringList lines = dlg->csv().split("\r\n", Qt::SkipEmptyParts);
        ASSERT_EQ(lines.size(), 4);
        EXPECT_EQ(lines[0], "component,variance,share,share_together,correlation with flow,correlation with pressure,correlation with temp");
        EXPECT_NEAR(lines[3].section(',', 3, 3).toDouble(), 1.0, 1e-9);

        // with another scale it is computed again before it can be added
        auto* scale = dlg->findChild<QCheckBox*>("pcaScale");
        scale->setChecked(false);
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000));
        EXPECT_EQ(dlg->spec().scale, (std::vector<double>{1, 1, 1}));
        scale->setChecked(true);
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 15000));
        dlg->findChild<QLineEdit*>("pcaName")->clear();
        EXPECT_FALSE(dlg->okButton()->isEnabled());
        dlg->findChild<QLineEdit*>("pcaName")->setText("plant scores");
        EXPECT_TRUE(dlg->okButton()->isEnabled());
        w.acceptPcaDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto scored = catalog.list().back();
        EXPECT_EQ(scored.name, "plant scores");
        EXPECT_EQ(scored.rowCount, 80u);
        EXPECT_EQ(scored.columns.back().name, "pc2");
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + scored.relation + " WHERE pc1 IS NULL"), 4);
        before = scores();
        auto* map = w.findChild<DensityView*>();
        ASSERT_NE(map, nullptr) << "Explore shows pc1 against pc2";
        EXPECT_TRUE(map->title().contains("pc1") && map->title().contains("pc2")) << map->title().toStdString();
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[1].op, "pca.scores");

        // this version has components already
        PcaDialog* again = w.createPcaDialog();
        ASSERT_NE(again, nullptr);
        auto* columns = again->findChild<QListWidget*>("pcaColumns");
        columns->item(0)->setCheckState(Qt::Checked);
        columns->item(1)->setCheckState(Qt::Checked);
        ASSERT_TRUE(waitFor([&] { return again->problem().contains("already has a column 'pc1'"); }, 15000)) << again->problem().toStdString();
        EXPECT_FALSE(again->okButton()->isEnabled());
        delete again;
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        EXPECT_EQ(catalog.list().back().name, "plant scores");
        EXPECT_EQ(scores(), before) << "exactly the same scores";
        EXPECT_EQ(w.project()->recipe().steps.size(), 2u);
    }
}

// v1.2 U1: Discover > Clusters… proposes the measures (not the id), scans k = 2..12 and proposes the
// blobs' 3, refits on another k, adds cluster and cluster_distance in a new version (cluster.assign
// step), shows the profile card in Discover, and comes back on reopen with the same clusters.
TEST_F(UiFixture, ClustersAreScannedAddedProfiledAndReplayed) {
    test::TempDir dir("clusters-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "id,flow,pressure,temp\n";
    const double cx[3] = {0, 40, 0}, cy[3] = {0, 0, 40};
    for (int i = 0; i < 150; ++i) {
        const int g = i % 3;
        text += std::to_string(1000 + i) + "," + std::to_string(cx[g] + std::sin(i * 1.3)) + "," + std::to_string(cy[g] + std::cos(i * 0.7)) + "," +
                std::to_string(20 + g * 10 + std::sin(i * 2.1)) + "\n";
    }
    test::writeText(csv, text);
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    const std::filesystem::path proj = dir / "P.edaproj";
    const auto labels = [&] {
        return *queryString(*conn, "SELECT string_agg(coalesce(cluster, 'none'), ',' ORDER BY id) FROM " + catalog.list().back().relation);
    };
    std::string before;
    {
        MainWindow w(services);
        ASSERT_TRUE(w.newProject(proj, "P"));
        EXPECT_EQ(w.createClusterDialog(), nullptr) << "no dataset yet";
        ASSERT_NE(w.findChild<QAction*>("action.discover.clusters"), nullptr);
        ASSERT_NE(w.discoverPage(), nullptr);
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
        EXPECT_TRUE(w.discoverPage()->clustersEmpty()->isVisibleTo(w.discoverPage())) << "no clusters yet: the empty state";

        ClusterDialog* dlg = w.createClusterDialog();
        ASSERT_NE(dlg, nullptr);
        QStringList offered;
        for (int i = 0; i < dlg->columnList()->count(); ++i) offered << dlg->columnList()->item(i)->text();
        EXPECT_FALSE(offered.contains("id")) << offered.join(',').toStdString();
        EXPECT_FALSE(dlg->trainBox()->isVisible()) << "no split column";
        for (int i = 0; i < dlg->columnList()->count(); ++i)
            dlg->columnList()->item(i)->setCheckState(dlg->columnList()->item(i)->text() == "temp" ? Qt::Unchecked : Qt::Checked);
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 30000)) << dlg->problem().toStdString();
        EXPECT_EQ(dlg->suggestedK(), 3);
        EXPECT_EQ(dlg->kBox()->value(), 3);
        EXPECT_EQ(dlg->table()->rowCount(), 3);
        EXPECT_TRUE(dlg->summary().contains("150 of 150 rows")) << dlg->summary().toStdString();
        dlg->kBox()->setValue(4);
        EXPECT_FALSE(dlg->okButton()->isEnabled()) << "fitted again first";
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 30000));
        EXPECT_EQ(dlg->table()->rowCount(), 4);
        dlg->kBox()->setValue(3);
        ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled() && dlg->table()->rowCount() == 3; }, 30000));
        dlg->findChild<QLineEdit*>("clusterName")->setText("plant clusters");
        w.acceptClusterDialog(dlg);
        delete dlg;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        const auto made = catalog.list().back();
        EXPECT_EQ(made.name, "plant clusters");
        EXPECT_EQ(made.columns[made.columns.size() - 2].name, "cluster");
        EXPECT_EQ(made.columns.back().name, "cluster_distance");
        EXPECT_EQ(*queryInt64(*conn, "SELECT count(DISTINCT cluster) FROM " + made.relation), 3);
        before = labels();
        const auto& steps = w.project()->recipe().steps;
        ASSERT_EQ(steps.size(), 2u);
        EXPECT_EQ(steps[1].op, "cluster.assign");
        EXPECT_EQ(steps[1].params.value("fit_rows").toString(), "all");
        EXPECT_TRUE(w.trainFittedColumns(made.id).empty()) << "fitted on all rows: the advisor refuses the cluster columns";
        // Discover shows the profile card: three clusters, flow and pressure set them apart
        DiscoverPage* d = w.discoverPage();
        ASSERT_TRUE(waitFor([&] { return d->profileReady(); }, 30000));
        EXPECT_EQ(d->profileTable()->rowCount(), 3);
        EXPECT_EQ(d->profileTable()->columnCount(), 4) << "rows, share, flow, pressure";
        EXPECT_TRUE(d->profileSummary().contains("3 clusters over 150 rows")) << d->profileSummary().toStdString();
        EXPECT_EQ(d->radar(), nullptr) << "a radar needs at least three columns";
        {  // without the Assistant, Explain clusters is locked and says why in words
            Services plain = services;
            plain.assistant = nullptr;
            DiscoverPage page(plain, nullptr);
            EXPECT_EQ(page.explainButton(), nullptr) << "no card before a dataset with clusters";
            page.setDataset(made);
            ASSERT_TRUE(waitFor([&] { return page.profileReady(); }, 30000));
            EXPECT_FALSE(page.explainButton()->isEnabled());
            EXPECT_NE(page.findChild<QLabel*>("muted"), nullptr);
        }
        // Explain clusters: the Assistant gets the profile numbers only, and its answer is shown with its citations
        ASSERT_TRUE(d->explainButton()->isEnabled());
        d->explainButton()->click();
        ASSERT_TRUE(waitFor([&] { return d->explanation()->text().contains("[rows]"); }, 30000)) << d->explanation()->text().toStdString();
        EXPECT_TRUE(d->explanation()->text().contains("150 [rows]")) << d->explanation()->text().toStdString();
        EXPECT_EQ(fake->calls.load(), 1);
        // Add to dashboard: rows per cluster (two columns are too few for a radar), on the Explore dashboard
        EXPECT_EQ(d->tileSpec().kind, data::charts::GalleryKind::Column);
        ASSERT_TRUE(d->tileButton()->isEnabled());
        d->tileButton()->click();
        EXPECT_EQ(w.stage(), WorkflowRail::Stage::Explore);
        EXPECT_TRUE(w.explorePage()->dashboardShown());
        const auto& tiles = w.explorePage()->dashboard()->dashboard().pages[std::size_t(w.explorePage()->dashboard()->currentPage())].tiles;
        ASSERT_EQ(tiles.size(), 1u);
        EXPECT_EQ(tiles[0].spec.x, "cluster");
        EXPECT_EQ(tiles[0].spec.agg, "count");
        w.closeProject();
    }
    {
        MainWindow w(services);
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
        EXPECT_EQ(catalog.list().back().name, "plant clusters");
        EXPECT_EQ(labels(), before) << "the stored fit, not a new one";
    }
}

// v1.2 U1: HDBSCAN and agglomerative are listed locked without the AI pack; with it, HDBSCAN asks for the
// smallest cluster (no k chart), the worker gets the scaled rows with the train flag, its clusters
// (noise included) come back in a cluster.pack step, and the model advisor may use them (train only).
TEST_F(UiFixture, PackClustersAreLockedWithoutThePackAndJoinedFromTheWorker) {
    test::TempDir dir("pack-clusters-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "id,flow,pressure,split\n";
    for (int i = 0; i < 60; ++i)
        text += std::to_string(1000 + i) + "," + std::to_string((i % 2) * 40 + std::sin(i * 1.3)) + "," + std::to_string(std::cos(i * 0.7)) + "," +
                (i % 4 == 3 ? "test" : "train") + "\n";
    test::writeText(csv, text);
    int runs = 0;
    std::string seen;
    double seenEps = 0;
    int seenMinSamples = 0;
    services.packClusterRunner = [&](const workers::PackClusterJob& job, const CancellationToken*) -> Result<workers::PackClusterSummary> {
        ++runs;
        seenEps = job.eps;
        seenMinSamples = job.minSamples;
        EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(services.database));
        const std::string in = "read_parquet(" + data::sqlPath(job.dataPath) + ")";
        seen = job.method + ":" + std::to_string(*queryInt64(c, "SELECT count(*) FROM " + in)) + ":" +
               std::to_string(*queryInt64(c, "SELECT count(*) FROM " + in + " WHERE fit"));
        EDA_RETURN_IF_ERROR(data::executeStatement(
            c, "COPY (SELECT id, CASE WHEN id = 0 THEN 'noise' WHEN x0 > 0 THEN '1' ELSE '2' END AS cluster, 0.9 AS " +
                   std::string(job.method == "hdbscan" ? "cluster_prob" : "cluster_distance") + " FROM " + in + ") TO " +
                   data::sqlPath(job.outputPath) + " (FORMAT parquet)"));
        workers::PackClusterSummary s;
        s.clusters = {{"1", 30}, {"2", 29}};
        s.noiseRows = 1;
        return s;
    };
    MainWindow w2(services);
    ASSERT_TRUE(w2.newProject(dir / "P.edaproj", "P"));
    ImportWizard* wiz = w2.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w2.dataPage()->datasetCount() == 1 && w2.dataPage()->currentDataset().has_value(); }, 30000));
    const auto packItem = [](ClusterDialog* d, int i) { return qobject_cast<QStandardItemModel*>(d->methodBox()->model())->item(i); };
    if (!workers::packClustersUnavailableReason(services.textGroups).empty()) {  // without the pack (and no test runner): locked, with the reason
        Services plain = services;
        plain.packClusterRunner = nullptr;
        ClusterDialog locked(plain, *w2.dataPage()->currentDataset());
        ASSERT_EQ(locked.methodBox()->count(), 5);
        EXPECT_FALSE(packItem(&locked, 2)->isEnabled());
        EXPECT_FALSE(packItem(&locked, 3)->isEnabled());
        EXPECT_FALSE(packItem(&locked, 4)->isEnabled());  // DBSCAN
        EXPECT_TRUE(packItem(&locked, 2)->toolTip().contains("AI pack")) << packItem(&locked, 2)->toolTip().toStdString();
    }
    ClusterDialog* dlg = w2.createClusterDialog();
    ASSERT_NE(dlg, nullptr);
    EXPECT_TRUE(packItem(dlg, 2)->isEnabled());
    EXPECT_TRUE(dlg->trainBox()->isChecked()) << "a split column: fit on the train rows by default";
    dlg->methodBox()->setCurrentIndex(2);  // HDBSCAN
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 30000)) << dlg->problem().toStdString();
    EXPECT_FALSE(dlg->findChild<QwtPlot*>("clusterPlot")->isVisibleTo(dlg)) << "HDBSCAN finds k itself";
    EXPECT_TRUE(dlg->minSizeBox()->isVisibleTo(dlg));
    EXPECT_FALSE(dlg->kBox()->isVisibleTo(dlg));
    EXPECT_FALSE(dlg->table()->isVisibleTo(dlg));
    ASSERT_TRUE(dlg->packSpec().has_value());
    dlg->minSizeBox()->setValue(5);
    w2.acceptClusterDialog(dlg);
    delete dlg;
    ASSERT_TRUE(waitFor([&] { return w2.dataPage()->datasetCount() == 2; }, 30000));
    EXPECT_EQ(runs, 1);
    EXPECT_EQ(seen, "hdbscan:60:45") << "every complete row, 45 of them train rows";
    const auto made = catalog.list().back();
    EXPECT_EQ(made.columns[made.columns.size() - 2].name, "cluster");
    EXPECT_EQ(made.columns.back().name, "cluster_prob");
    EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + made.relation + " WHERE cluster = 'noise'"), 1);
    const auto& steps = w2.project()->recipe().steps;
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[1].op, "cluster.pack");
    EXPECT_EQ(steps[1].params.value("min_cluster_size").toInt(), 5);
    EXPECT_EQ(w2.trainFittedColumns(made.id), (std::set<std::string>{"cluster", "cluster_prob"}));
    EXPECT_EQ(w2.stage(), WorkflowRail::Stage::Discover);
    ASSERT_TRUE(waitFor([&] { return w2.discoverPage()->profileReady(); }, 30000));
    EXPECT_TRUE(w2.discoverPage()->profileSummary().contains("1 rows have no cluster") || w2.discoverPage()->profile().clusters.size() >= 2)
        << w2.discoverPage()->profileSummary().toStdString();

    // v1.4 S3: DBSCAN shows the k-distance curve, proposes eps at its knee and min_samples = 2 x columns,
    // and stores both numbers in the step (a replay finds the same clusters)
    w2.dataPage()->selectDataset(catalog.list().front().id);
    ASSERT_TRUE(waitFor([&] { return w2.dataPage()->currentDataset() && w2.dataPage()->currentDataset()->id == catalog.list().front().id; }, 10000));
    dlg = w2.createClusterDialog();
    ASSERT_NE(dlg, nullptr);
    ASSERT_EQ(dlg->methodBox()->itemText(4), "DBSCAN (AI pack)");
    dlg->methodBox()->setCurrentIndex(4);
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled() && !dlg->kDistance().distances.empty(); }, 30000)) << dlg->problem().toStdString();
    EXPECT_TRUE(dlg->findChild<QwtPlot*>("clusterPlot")->isVisibleTo(dlg)) << "the k-distance curve";
    EXPECT_TRUE(dlg->epsBox()->isVisibleTo(dlg));
    EXPECT_TRUE(dlg->minSamplesBox()->isVisibleTo(dlg));
    EXPECT_FALSE(dlg->kBox()->isVisibleTo(dlg));
    EXPECT_EQ(dlg->kDistance().k, 3) << "2 x 2 columns, less the row itself";
    EXPECT_NEAR(dlg->epsBox()->value(), dlg->kDistance().eps, 1e-3);
    EXPECT_TRUE(dlg->findChild<QLabel*>("clusterKNote")->text().contains("Proposed radius")) << dlg->findChild<QLabel*>("clusterKNote")->text().toStdString();
    dlg->minSamplesBox()->setValue(6);
    ASSERT_TRUE(waitFor([&] { return dlg->kDistance().k == 5 && dlg->okButton()->isEnabled(); }, 30000));
    dlg->epsBox()->setValue(0.75);
    const auto pack = dlg->packSpec();
    ASSERT_TRUE(pack.has_value());
    EXPECT_EQ(pack->method, data::transform::PackClusterMethod::Dbscan);
    EXPECT_EQ(pack->minSamples, 6);
    w2.acceptClusterDialog(dlg);
    delete dlg;
    ASSERT_TRUE(waitFor([&] { return w2.dataPage()->datasetCount() == 3; }, 30000));
    EXPECT_EQ(runs, 2);
    EXPECT_EQ(seen.substr(0, 7), "dbscan:");
    EXPECT_DOUBLE_EQ(seenEps, 0.75);
    EXPECT_EQ(seenMinSamples, 6);
    EXPECT_EQ(catalog.list().back().columns.back().name, "cluster_distance");
    const auto& dbStep = w2.project()->recipe().steps.back();
    EXPECT_EQ(dbStep.params.value("method").toString(), "dbscan");
    EXPECT_DOUBLE_EQ(dbStep.params.value("eps").toDouble(), 0.75);
    EXPECT_EQ(dbStep.params.value("min_samples").toInt(), 6);
}

// v1.2 U2: Discover > Anomalies… proposes the measures, scores the rows (robust z, 1%), adds
// anomaly_score and is_anomaly in an anomaly.assign step, and the Anomalies tab lists the most unusual
// rows with the column that makes them unusual; Show rows filters the grid, Show on charts selects the
// flagged rows, Add to dashboard adds a tile. Isolation Forest and LOF are locked without the AI pack.
TEST_F(UiFixture, AnomaliesAreScoredListedShownAndLockedWithoutThePack) {
    test::TempDir dir("anomalies-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "id,flow,pressure\n";
    for (int i = 0; i < 400; ++i)
        text += std::to_string(1000 + i) + "," + std::to_string(i % 100 == 7 ? 500.0 : 50 + 5 * std::sin(i * 1.3)) + "," +
                std::to_string(4 + 0.5 * std::cos(i * 0.7)) + "\n";
    test::writeText(csv, text);
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    EXPECT_EQ(w.createAnomalyDialog(), nullptr) << "no dataset yet";
    ASSERT_NE(w.findChild<QAction*>("action.discover.anomalies"), nullptr);
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    AnomaliesView* view = w.discoverPage()->anomalies();
    EXPECT_TRUE(view->empty()->isVisibleTo(view));
    EXPECT_TRUE(w.discoverPage()->tabs()->isTabEnabled(1)) << "Anomalies is open";

    AnomalyDialog* dlg = w.createAnomalyDialog();
    ASSERT_NE(dlg, nullptr);
    QStringList offered;
    for (int i = 0; i < dlg->columnList()->count(); ++i) offered << dlg->columnList()->item(i)->text();
    EXPECT_FALSE(offered.contains("id")) << offered.join(',').toStdString();
    EXPECT_DOUBLE_EQ(dlg->shareBox()->value(), 1.0);
    if (!workers::packAnomaliesUnavailableReason(services.textGroups).empty()) {
        auto* model = qobject_cast<QStandardItemModel*>(dlg->methodBox()->model());
        EXPECT_FALSE(model->item(2)->isEnabled());
        EXPECT_FALSE(model->item(3)->isEnabled());
    }
    for (int i = 0; i < dlg->columnList()->count(); ++i) dlg->columnList()->item(i)->setCheckState(Qt::Checked);
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 30000)) << dlg->problem().toStdString();
    EXPECT_FALSE(dlg->packSpec().has_value());
    EXPECT_EQ(dlg->fit().usedRows, 400u);
    EXPECT_TRUE(dlg->summary().contains("400 of 400 rows")) << dlg->summary().toStdString();
    w.acceptAnomalyDialog(dlg);
    delete dlg;
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    const auto made = catalog.list().back();
    EXPECT_EQ(made.columns[made.columns.size() - 2].name, "anomaly_score");
    EXPECT_EQ(made.columns.back().name, "is_anomaly");
    EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + made.relation + " WHERE is_anomaly AND flow = 500"), 4) << "the 4 injected rows are flagged";
    const auto& steps = w.project()->recipe().steps;
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[1].op, "anomaly.assign");
    EXPECT_TRUE(w.trainFittedColumns(made.id).empty());
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Discover);
    EXPECT_EQ(w.discoverPage()->tabs()->currentWidget(), view);
    ASSERT_TRUE(waitFor([&] { return view->ready(); }, 30000));
    EXPECT_TRUE(view->summary().contains("of 400 scored rows")) << view->summary().toStdString();
    ASSERT_GE(view->table()->rowCount(), 4);
    for (int r = 0; r < 4; ++r) EXPECT_TRUE(view->table()->item(r, 3)->text().startsWith("flow = 500")) << view->table()->item(r, 3)->text().toStdString();
    view->showRowsButton()->click();
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Import);
    view->highlightButton()->click();
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Explore);
    EXPECT_EQ(w.selection()->picked("is_anomaly", ""), (std::vector<std::string>{"true"}));
    w.showStage(WorkflowRail::Stage::Discover);
    EXPECT_EQ(view->tileSpec().x, "is_anomaly");
    view->tileButton()->click();
    EXPECT_TRUE(w.explorePage()->dashboardShown());
}

// v1.2 U3: Discover > Map: PCA in the core app (pca.scores, two components) and UMAP / t-SNE in the AI pack
// (map.pack, a stand-in worker here), locked without the pack; the Map tab draws the map, coloured by a
// category, selects rows on it (linked selection) and adds a bubble tile to the dashboard.
TEST_F(UiFixture, MapIsDrawnColouredSelectableAndLockedWithoutThePack) {
    test::TempDir dir("map-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "id,flow,pressure,heat,kind,split\n";
    for (int i = 0; i < 300; ++i) {
        const bool right = i % 2 == 1;
        text += std::to_string(1000 + i) + "," + std::to_string((right ? 80 : 20) + std::sin(i * 1.3)) + "," +
                std::to_string((right ? 9 : 3) + 0.3 * std::cos(i * 0.7)) + "," + std::to_string(5 + std::sin(i * 0.31)) + "," +
                (right ? "right" : "left") + "," + (i % 5 == 0 ? "test" : "train") + "\n";
    }
    test::writeText(csv, text);
    Services plain = services;  // without the pack or a stand-in: UMAP and t-SNE are locked
    services.packMapRunner = [](const workers::PackMapJob& job, const CancellationToken*) -> Result<workers::PackMapSummary> {
        auto db = test::openMemoryDb();
        EDA_RETURN_IF_ERROR(data::executeStatement(db.conn, "COPY (SELECT id, x0 + x1 AS map_x, x0 - x1 AS map_y FROM read_parquet(" +
                                                                data::sqlPath(job.dataPath) + ")) TO " + data::sqlPath(job.outputPath) +
                                                                " (FORMAT parquet)"));
        return workers::PackMapSummary{};
    };
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    EXPECT_EQ(w.createMapDialog(), nullptr) << "no dataset yet";
    ASSERT_NE(w.findChild<QAction*>("action.discover.map"), nullptr);
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    const auto base = *w.dataPage()->currentDataset();
    MapView* view = w.discoverPage()->map();
    EXPECT_TRUE(view->empty()->isVisibleTo(view));
    EXPECT_TRUE(w.discoverPage()->tabs()->isTabEnabled(2)) << "Map is open";
    if (!workers::packMapUnavailableReason(plain.textGroups).empty()) {
        MapDialog locked(plain, base);
        auto* model = qobject_cast<QStandardItemModel*>(locked.methodBox()->model());
        EXPECT_FALSE(model->item(1)->isEnabled());
        EXPECT_FALSE(model->item(2)->isEnabled());
        EXPECT_TRUE(model->item(1)->toolTip().startsWith("Locked: ")) << model->item(1)->toolTip().toStdString();
    }

    // PCA: the pca.scores step with two components, shown on the Map tab
    MapDialog* dlg = w.createMapDialog();
    ASSERT_NE(dlg, nullptr);
    QStringList offered;
    for (int i = 0; i < dlg->columnList()->count(); ++i) offered << dlg->columnList()->item(i)->text();
    EXPECT_FALSE(offered.contains("id")) << offered.join(',').toStdString();
    for (int i = 0; i < dlg->columnList()->count(); ++i) dlg->columnList()->item(i)->setCheckState(Qt::Checked);
    EXPECT_FALSE(dlg->trainBox()->isVisibleTo(dlg)) << "a PCA map has no train option";
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 30000)) << dlg->problem().toStdString();
    EXPECT_TRUE(dlg->summary().contains("keeps")) << dlg->summary().toStdString();
    ASSERT_TRUE(dlg->pcaSpec().has_value());
    EXPECT_EQ(dlg->pcaSpec()->weights.size(), 2u);
    w.acceptMapDialog(dlg);
    delete dlg;
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    const auto pcaMade = catalog.list().back();
    EXPECT_EQ(MapView::mapColumns(pcaMade), (std::pair<std::string, std::string>{"pc1", "pc2"}));
    EXPECT_EQ(w.project()->recipe().steps.back().op, "pca.scores");
    EXPECT_EQ(w.stage(), WorkflowRail::Stage::Discover);
    EXPECT_EQ(w.discoverPage()->tabs()->currentWidget(), view);
    ASSERT_NE(view->chart(), nullptr);
    EXPECT_EQ(view->chart()->axes(), (std::pair<std::string, std::string>{"pc1", "pc2"}));
    EXPECT_FALSE(view->tileButton()->isEnabled()) << "no category to colour by yet";
    view->chart()->setColorColumn("kind");
    EXPECT_TRUE(view->tileButton()->isEnabled());
    ASSERT_TRUE(waitFor([&] { return view->chart()->data().categories.size() == 2; }, 30000));
    EXPECT_EQ(view->chart()->data().categories, (std::vector<std::string>{"left", "right"}));
    // the two kinds are far apart on the map: no bin mixes them
    for (const auto& b : view->chart()->data().bins) EXPECT_GE(b.category, 0);
    const auto& d = view->chart()->data();
    view->chart()->selectBin(d.bins.front().ix, d.bins.front().iy);
    EXPECT_EQ(w.selection()->datasetId(), pcaMade.id) << "a selection on the map is the linked selection";
    const auto spec = view->tileSpec();
    EXPECT_EQ(spec.kind, data::charts::GalleryKind::Bubble);
    EXPECT_EQ(spec.x, "kind");
    EXPECT_EQ(spec.measures, (std::vector<std::string>{"pc1", "pc2"}));
    view->tileButton()->click();
    EXPECT_TRUE(w.explorePage()->dashboardShown());

    // UMAP (stand-in worker) on the train rows: map_x, map_y, joined by row; the advisor may use them
    w.dataPage()->selectDataset(base.id);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset() && w.dataPage()->currentDataset()->id == base.id; }, 30000));
    dlg = w.createMapDialog();
    ASSERT_NE(dlg, nullptr);
    dlg->methodBox()->setCurrentIndex(1);
    EXPECT_TRUE(dlg->trainBox()->isVisibleTo(dlg));
    EXPECT_TRUE(dlg->trainBox()->isChecked()) << "on by default with a split column";
    ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, 30000)) << dlg->problem().toStdString();
    ASSERT_TRUE(dlg->packSpec().has_value());
    EXPECT_TRUE(dlg->packSpec()->trainOnly);
    w.acceptMapDialog(dlg);
    delete dlg;
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
    const auto packMade = catalog.list().back();
    EXPECT_EQ(MapView::mapColumns(packMade), (std::pair<std::string, std::string>{"map_x", "map_y"}));
    EXPECT_EQ(*queryInt64(*conn, "SELECT count(*) FROM " + packMade.relation + " WHERE map_x IS NOT NULL"), 300);
    EXPECT_EQ(w.project()->recipe().steps.back().op, "map.pack");
    EXPECT_EQ(w.trainFittedColumns(packMade.id), (std::set<std::string>{"map_x", "map_y"}));
    ASSERT_NE(view->chart(), nullptr);
    EXPECT_EQ(view->chart()->axes(), (std::pair<std::string, std::string>{"map_x", "map_y"}));
}

// v1.2 U4 a+b: the Text tab adds features and a pattern's match as recipe steps, with a live preview;
// a pattern that cannot be read is refused before anything runs.
TEST_F(UiFixture, TextTabAddsFeaturesAndAPatternWithAPreview) {
    test::TempDir dir("text-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "notes.csv";
    std::string text = "id,amount,note\n";
    for (int i = 0; i < 60; ++i)
        text += std::to_string(i) + "," + std::to_string(i * 2) + "," +
                (i % 3 == 0 ? "\"Order " + std::to_string(700 + i) + " arrived late, see https://example.org\"" : i % 3 == 1 ? std::string("All fine") : std::string()) + "\n";
    test::writeText(csv, text);
    const auto count = [&](const std::string& sql) -> std::int64_t {
        auto r = queryInt64(*conn, sql);
        EXPECT_TRUE(r.isOk()) << r.status().toString();
        return r.isOk() ? *r : -1;
    };
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    TextView* view = w.discoverPage()->text();
    EXPECT_TRUE(view->empty()->isVisibleTo(view)) << "no dataset yet";
    EXPECT_TRUE(w.discoverPage()->tabs()->isTabEnabled(3)) << "Text is open";
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    EXPECT_FALSE(view->empty()->isVisibleTo(view));
    w.show();  // the preview runs only while the tab is shown
    w.showStage(WorkflowRail::Stage::Discover);
    w.discoverPage()->tabs()->setCurrentWidget(view);
    ASSERT_NE(view->columnBox(), nullptr);
    EXPECT_EQ(view->columnBox()->currentText(), "note");

    // features
    ASSERT_NE(view->featureBox("has_url"), nullptr);
    view->featureBox("has_number")->setChecked(true);
    EXPECT_TRUE(view->addFeaturesButton()->isEnabled());
    view->addFeaturesButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    const auto withFeatures = catalog.list().back();
    EXPECT_EQ(w.project()->recipe().steps.back().op, "text.extract");
    EXPECT_EQ(count("SELECT count(*) FROM " + withFeatures.relation + " WHERE note_has_url"), 20);
    EXPECT_EQ(count("SELECT count(*) FROM " + withFeatures.relation + " WHERE note_length IS NULL"), 20);
    EXPECT_EQ(w.discoverPage()->tabs()->currentWidget(), view);

    // a pattern that cannot be read: refused, nothing to add
    view->patternBox()->setCurrentIndex(view->patternBox()->findData("own"));
    EXPECT_TRUE(view->regexEdit()->isVisibleTo(view));
    view->regexEdit()->setText("Order (\\d+");
    ASSERT_TRUE(waitFor([&] { return !view->addPatternButton()->isEnabled() && view->findChild<QLabel*>("textProblem")->isVisibleTo(view); }, 30000));
    EXPECT_FALSE(view->findChild<QLabel*>("textProblem")->text().isEmpty());
    // own pattern with a group, as a number
    view->regexEdit()->setText("Order (\\d+)");
    view->typeBox()->setCurrentIndex(view->typeBox()->findData("number"));
    view->outputEdit()->setText("order_no");
    ASSERT_TRUE(waitFor([&] { return view->previewReady(); }, 30000)) << view->findChild<QLabel*>("textProblem")->text().toStdString();
    EXPECT_EQ(view->previewSummary(), "Found in 20 of 40 texts.");
    EXPECT_EQ(view->previewTable()->rowCount(), 40) << "the first 50 texts: there are 40";
    EXPECT_EQ(view->previewTable()->item(0, 1)->text(), "700") << "a whole number without .0 (v1.5 Z7)";
    ASSERT_TRUE(view->addPatternButton()->isEnabled());
    view->addPatternButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 3; }, 30000));
    const auto withOrder = catalog.list().back();
    EXPECT_EQ(count("SELECT CAST(sum(order_no) AS BIGINT) FROM " + withOrder.relation), 20 * 700 + 3 * (19 * 20 / 2));
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("regex").toString(), "Order (\\d+)");
}

// v1.2 U4d/e: near-duplicates make a text.neardup step and a list of groups that selects rows; search by
// meaning lists the closest texts and searches again from a found row. Locked without the AI pack.
TEST_F(UiFixture, TextTabFindsNearDuplicatesAndSearchesByMeaning) {
    test::TempDir dir("text-similar");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "tickets.csv";
    std::string text = "id,message\n";
    for (int i = 0; i < 30; ++i)
        text += std::to_string(i) + "," + (i % 3 == 0 ? "my parcel is late " + std::to_string(i) : i % 3 == 1 ? "the invoice is wrong" : "please reset my password") + "\n";
    test::writeText(csv, text);
    if (!workers::similarTextsUnavailableReason(services.textGroups).empty()) {
        TextView locked(services, nullptr);
        data::DatasetInfo ds;
        ds.name = "t";
        ds.relation = "t";
        ds.columns.push_back(data::ColumnInfo{});
        ds.columns.back().name = "message";
        ds.columns.back().type = "VARCHAR";
        locked.setDataset(ds);
        EXPECT_FALSE(locked.nearDupButton()->isEnabled());
        EXPECT_TRUE(locked.nearDupButton()->toolTip().startsWith("Locked: ")) << locked.nearDupButton()->toolTip().toStdString();
        EXPECT_FALSE(locked.searchButton()->isEnabled());
        EXPECT_TRUE(locked.searchSummary().startsWith("Locked: "));
    }
    std::atomic<int> searches{0};
    services.nearDupRunner = [this](const workers::NearDupJob& job, const CancellationToken*) -> Result<workers::NearDupSummary> {
        EXPECT_EQ(job.threshold, 0.9);
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CASE WHEN text LIKE '%parcel%' THEN 1 END::INTEGER AS near_dup_group FROM read_parquet(" +
                                                    quoteLiteral(job.dataPath.generic_string()) + ")) TO " + quoteLiteral(job.outputPath.generic_string()) +
                                                    " (FORMAT parquet)"));
        return workers::NearDupSummary{};
    };
    services.similarSearchRunner = [&searches](const workers::SimilarSearchJob& job, const CancellationToken*) -> Result<std::vector<workers::SimilarHit>> {
        ++searches;
        if (job.queryId) return std::vector<workers::SimilarHit>{{7, 0.99}};  // from a found row
        EXPECT_EQ(job.query, "late delivery");
        return std::vector<workers::SimilarHit>{{3, 0.81}, {0, 0.8}};
    };
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    w.show();
    w.showStage(WorkflowRail::Stage::Discover);
    TextView* view = w.discoverPage()->text();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    ASSERT_TRUE(view->nearDupButton()->isEnabled());
    EXPECT_FALSE(view->nearDupTable()->isVisibleTo(view)) << "no groups yet";
    view->thresholdBox()->setValue(0.9);
    view->nearDupButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    const auto made = catalog.list().back();
    EXPECT_EQ(w.project()->recipe().steps.back().op, "text.neardup");
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("threshold").toDouble(), 0.9);
    const auto grouped = queryInt64(*conn, "SELECT count(near_dup_group) FROM " + made.relation);
    ASSERT_TRUE(grouped.isOk()) << grouped.status().toString();
    EXPECT_EQ(*grouped, 10);
    ASSERT_TRUE(waitFor([&] { return view->nearDupReady(); }, 30000)) << view->nearDupSummary().toStdString();
    EXPECT_EQ(view->nearDupSummary(), "1 groups of near-duplicates, 10 rows (similarity at least 0.90). Click a group to select its rows.");
    ASSERT_EQ(view->nearDupTable()->rowCount(), 1);
    EXPECT_TRUE(view->nearDupTable()->item(0, 2)->text().startsWith("my parcel is late"));
    view->selectNearDupGroup(0);
    EXPECT_EQ(w.selection()->datasetId(), made.id);
    EXPECT_TRUE(w.selection()->describe().contains("near_dup_group")) << w.selection()->describe().toStdString();

    view->searchEdit()->setText("late delivery");
    view->searchButton()->click();
    ASSERT_TRUE(waitFor([&] { return view->searchTable()->rowCount() == 2; }, 30000)) << view->searchSummary().toStdString();
    EXPECT_EQ(view->searchTable()->item(0, 1)->text(), "my parcel is late 3");
    EXPECT_EQ(view->searchTable()->item(1, 0)->text(), QLocale().toString(0.8, 'f', 2));
    view->searchLike(0);
    ASSERT_TRUE(waitFor([&] { return view->searchTable()->rowCount() == 1; }, 30000));
    EXPECT_EQ(view->searchTable()->item(0, 1)->text(), "the invoice is wrong");
    EXPECT_EQ(searches.load(), 2);
}

// v1.2 U4f: Text > Fields (Assistant): the dialog previews 50 texts, then fills in the fields of the first rows as a
// text.fields step (typed columns), with the one-time privacy note; locked with the reason without the Assistant.
// v1.4 S2: Text health finds planted problems, a Fix adds a clean.column step, the Assistant plans and writes a
// pattern that opens in Text > Extract a pattern; Quality shows the Text health banner first for a text dataset.
TEST_F(UiFixture, TextHealthFindsFixesAndImprovesWithTheAssistant) {
    test::TempDir dir("text-health");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "notes.csv";
    std::string text = "id,message\n";
    int id = 0;
    for (int i = 0; i < 40; ++i) text += std::to_string(id++) + ",\"the parcel number " + std::string(1, char('a' + i % 26)) + std::string(1, char('a' + i / 26)) + " was checked today\"\n";
    for (int i = 0; i < 4; ++i) text += std::to_string(id++) + ",\n";                                           // 4 empty
    for (int i = 0; i < 3; ++i) text += std::to_string(id++) + ",please write to someone" + std::to_string(i) + "@example.org soon\n";  // 3 personal
    test::writeText(csv, text);
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    w.show();
    // Quality: the banner comes first and opens Text health
    w.showStage(WorkflowRail::Stage::Quality);
    w.suggestions()->setDataset(w.dataPage()->currentDataset());
    ASSERT_TRUE(w.suggestions()->textHealthBanner()->isVisibleTo(w.suggestions()));
    w.suggestions()->textHealthBanner()->findChild<QPushButton*>("suggestions.textHealth")->click();
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    TextHealthView* health = w.discoverPage()->textHealth();
    ASSERT_NE(health, nullptr);
    EXPECT_EQ(w.discoverPage()->tabs()->currentWidget(), health);
    ASSERT_TRUE(waitFor([&] { return health->hasResult() && !health->isBusy(); }, 30000));
    EXPECT_EQ(health->result()->column, "message");
    EXPECT_TRUE(health->scoreLabel()->text().contains("/ 100")) << health->scoreLabel()->text().toStdString();
    ASSERT_NE(health->card("empty"), nullptr);
    ASSERT_NE(health->card("personal"), nullptr);
    EXPECT_EQ(health->card("encoding"), nullptr) << "nothing found: no card, one line at the end";
    // the Assistant: a plan that cites the cards, and a pattern that opens in the Text tab
    health->planWithAssistant();
    ASSERT_TRUE(waitFor([&] { return health->planLabel()->text().contains("[personal]"); }, 20000)) << health->planLabel()->text().toStdString();
    health->regexWithAssistant("personal");
    ASSERT_TRUE(waitFor([&] { return w.discoverPage()->tabs()->currentWidget() == w.discoverPage()->text(); }, 20000));
    EXPECT_EQ(w.discoverPage()->text()->regexEdit()->text(), "[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[a-z]+");
    // Fix: drop the empty texts, a new dataset version
    w.discoverPage()->tabs()->setCurrentWidget(health);
    health->card("empty")->findChild<QPushButton*>("textHealth.fix.empty")->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    EXPECT_EQ(w.project()->recipe().steps.back().op, "clean.column");
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("action").toString(), "text_drop_empty");
    EXPECT_EQ(w.dataPage()->currentDataset()->rowCount, 43u);
}

TEST_F(UiFixture, TextTabFillsInFieldsWithTheAssistant) {
    test::TempDir dir("text-fields");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "tickets.csv";
    std::string text = "id,message\n";
    for (int i = 0; i < 12; ++i)
        text += std::to_string(i) + "," + (i % 2 == 0 ? "Order #10" + std::to_string(i) + ": please refund " + std::to_string(2 * i) + " EUR" : std::string("Where is my parcel?")) + "\n";
    test::writeText(csv, text);
    {
        TextView locked(services, nullptr);  // no Assistant
        data::DatasetInfo ds;
        ds.name = "t";
        ds.relation = "t";
        ds.columns.push_back(data::ColumnInfo{});
        ds.columns.back().name = "message";
        ds.columns.back().type = "VARCHAR";
        locked.setDataset(ds);
        ASSERT_NE(locked.fieldsButton(), nullptr);
        EXPECT_FALSE(locked.fieldsButton()->isEnabled());
        EXPECT_TRUE(locked.fieldsButton()->toolTip().startsWith("Locked: ")) << locked.fieldsButton()->toolTip().toStdString();
    }
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    w.discoverPage()->setDataset(w.dataPage()->currentDataset());
    w.show();
    w.showStage(WorkflowRail::Stage::Discover);
    TextView* view = w.discoverPage()->text();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    view->sections()->setCurrentIndex(2);
    ASSERT_TRUE(view->fieldsButton()->isEnabled()) << view->fieldsButton()->toolTip().toStdString();
    view->fieldsButton()->click();
    auto* dlg = w.findChild<FieldsDialog*>("fieldsDialog");
    ASSERT_NE(dlg, nullptr);
    EXPECT_EQ(dlg->column(), "message");
    EXPECT_TRUE(dlg->note()->isVisibleTo(dlg)) << "the one-time note before the first run";
    EXPECT_EQ(dlg->note()->text(), QStringLiteral("This reads the text of each row with the local Assistant. Nothing leaves this PC."));
    EXPECT_FALSE(dlg->previewButton()->isEnabled()) << "an empty field";
    dlg->fieldTable()->removeRow(0);
    dlg->addField("order_no", "text", "the order number, digits only");
    dlg->addField("amount", "number", "the amount to refund in EUR");
    EXPECT_TRUE(dlg->problem().isEmpty()) << dlg->problem().toStdString();
    EXPECT_FALSE(dlg->okButton()->isEnabled()) << "preview first";
    dlg->previewButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg->previewDone(); }, 30000)) << dlg->summary().toStdString();
    EXPECT_EQ(dlg->previewTable()->rowCount(), 12);
    EXPECT_EQ(dlg->previewTable()->item(2, 1)->text(), "102");
    EXPECT_EQ(dlg->previewTable()->item(2, 2)->text(), "4");
    EXPECT_TRUE(dlg->previewTable()->item(1, 1)->text().isEmpty());
    EXPECT_TRUE(dlg->summary().startsWith("12 texts read")) << dlg->summary().toStdString();
    EXPECT_EQ(fake->calls.load(), 12);
    ASSERT_TRUE(dlg->okButton()->isEnabled());
    dlg->rowsBox()->setValue(10);
    dlg->okButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    EXPECT_EQ(fake->calls.load(), 22);
    const auto made = catalog.list().back();
    EXPECT_EQ(w.project()->recipe().steps.back().op, "text.fields");
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("max_rows").toInt(), 10);
    const auto orders = queryInt64(*conn, "SELECT count(order_no) FROM " + made.relation);
    ASSERT_TRUE(orders.isOk()) << orders.status().toString();
    EXPECT_EQ(*orders, 5) << "rows 10 and 11 are after the first 10 texts";
    const auto amount = queryInt64(*conn, "SELECT CAST(sum(amount) AS BIGINT) FROM " + made.relation + " WHERE typeof(amount) = 'DOUBLE'");
    ASSERT_TRUE(amount.isOk()) << amount.status().toString();
    EXPECT_EQ(*amount, 0 + 4 + 8 + 12 + 16);
    EXPECT_EQ(w.discoverPage()->dataset() ? w.discoverPage()->dataset()->id : -1, made.id);
    FieldsDialog* again = w.createFieldsDialog("message");
    ASSERT_NE(again, nullptr);
    EXPECT_FALSE(again->note()->isVisibleTo(again)) << "shown once";
    delete again;
}

// v1.2 U5: Discover > Logs. Try with a sample writes the application log and imports it as a log (time,
// level, message); the levels are counted (core); Find templates adds the log.templates step (a stand-in
// for the pack's Drain3) and lists the common and the rare templates; a click selects their rows.
TEST_F(UiFixture, LogsTabReadsASampleLogAndFindsTemplates) {
    test::TempDir dir("logs-tab");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    if (!workers::logTemplatesUnavailableReason(services.textGroups).empty()) {
        LogsView locked(services, nullptr);
        data::DatasetInfo ds;
        ds.name = "t";
        ds.relation = "t";
        ds.columns.push_back(data::ColumnInfo{});
        ds.columns.back().name = "message";
        ds.columns.back().type = "VARCHAR";
        locked.setDataset(ds);
        EXPECT_FALSE(locked.findButton()->isEnabled());
        EXPECT_TRUE(locked.findButton()->toolTip().startsWith("Locked: ")) << locked.findButton()->toolTip().toStdString();
    }
    services.logTemplatesRunner = [this](const workers::LogTemplatesJob& job, const CancellationToken*) -> Result<workers::LogTemplatesSummary> {
        EXPECT_EQ(job.params, 4);
        EDA_ASSIGN_OR_RETURN(Connection c, Connection::connect(db));
        EDA_RETURN_IF_ERROR(executeStatement(c, "COPY (SELECT id, CASE WHEN text LIKE '%GET%' THEN 1 WHEN text LIKE '%Out of memory%' THEN 9 ELSE 2 END::INTEGER "
                                                "AS template_id, CASE WHEN text LIKE '%GET%' THEN 'GET <*> took <*> ms' WHEN text LIKE '%Out of memory%' "
                                                "THEN text ELSE 'other' END AS template, NULL::VARCHAR AS param_1, NULL::VARCHAR AS param_2, NULL::VARCHAR AS param_3, "
                                                "NULL::VARCHAR AS param_4 FROM read_parquet(" + quoteLiteral(job.dataPath.generic_string()) + ")) TO " +
                                                    quoteLiteral(job.outputPath.generic_string()) + " (FORMAT parquet)"));
        const std::string json = R"({"status":"ok","rows":2000,"templates":3,"rare_rows":2,"rare_templates":1,"top":[],"rare":[]})";
        test::writeText(workers::textGroupResultPath(job.jobDir), json);
        return workers::parseLogTemplatesResult(json);
    };
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    w.show();
    w.showStage(WorkflowRail::Stage::Discover);
    LogsView* view = w.discoverPage()->logs();
    w.discoverPage()->tabs()->setCurrentWidget(view);
    EXPECT_TRUE(w.discoverPage()->tabs()->isTabEnabled(4)) << "Logs is open";
    ASSERT_TRUE(view->empty()->isVisibleTo(view));
    view->empty()->button()->click();  // Try with a sample
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.discoverPage()->dataset().has_value(); }, 60000));
    EXPECT_TRUE(std::filesystem::exists(dir / "samples" / "sample_app.log"));
    const auto log = *w.discoverPage()->dataset();
    EXPECT_EQ(log.columns.size(), 4u);
    EXPECT_EQ(log.rowCount, 2000u) << "one row per entry: the stack traces stay with their error";
    EXPECT_EQ(w.project()->recipe().steps.back().op, "import.source");
    EXPECT_EQ(w.project()->recipe().steps.back().params.value("kind").toString(), "log");
    EXPECT_EQ(w.discoverPage()->tabs()->currentWidget(), view);
    EXPECT_EQ(view->columnBox()->currentText(), "message");
    ASSERT_TRUE(waitFor([&] { return view->ready(); }, 30000));
    ASSERT_GE(view->levelsTable()->rowCount(), 4);  // INFO, DEBUG, WARN, ERROR
    EXPECT_EQ(view->levelsTable()->item(0, 0)->text(), "INFO");
    EXPECT_FALSE(view->commonTable()->isVisibleTo(view)) << "no templates yet";
    view->findButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    EXPECT_EQ(w.project()->recipe().steps.back().op, "log.templates");
    const auto made = catalog.list().back();
    const auto get = queryInt64(*conn, "SELECT count(*) FROM " + made.relation + " WHERE template_id = 1 AND message LIKE '%GET%'");
    ASSERT_TRUE(get.isOk()) << get.status().toString();
    EXPECT_GT(*get, 500);
    ASSERT_TRUE(waitFor([&] { return view->ready() && view->commonTable()->rowCount() == 3; }, 30000)) << view->templatesSummary().toStdString();
    EXPECT_EQ(view->commonTable()->item(0, 0)->text(), "other") << "the most rows first";
    EXPECT_EQ(view->commonTable()->item(1, 0)->text(), "GET <*> took <*> ms");
    ASSERT_EQ(view->rareTable()->rowCount(), 1);
    EXPECT_TRUE(view->rareTable()->item(0, 0)->text().contains("Out of memory"));
    EXPECT_TRUE(view->templatesSummary().startsWith("3 templates in 2,000 messages; 1 rare")) << view->templatesSummary().toStdString();
    view->selectTemplate(view->rareTable(), 0);
    EXPECT_TRUE(w.selection()->describe().contains("template_id")) << w.selection()->describe().toStdString();
}

// v1.2 U6: File > Import data > Tables from a Word file… lists the tables in a job, the ticked ones become
// datasets (import.source, kind word_table); text documents offer one row per chunk.
TEST_F(UiFixture, WordTablesAndDocumentChunksImport) {
    test::TempDir dir("word-ui");
    services.workspaceDir = dir.path();
    const auto cell = [](const std::string& t) { return "<w:tc><w:p><w:r><w:t>" + t + "</w:t></w:r></w:p></w:tc>"; };
    const std::string table = "<w:tbl><w:tr>" + cell("city") + cell("visits") + "</w:tr><w:tr>" + cell("Oslo") + cell("3") + "</w:tr><w:tr>" + cell("Rome") +
                              cell("4") + "</w:tr></w:tbl>";
    test::writeZip(dir / "visits.docx", {{"word/document.xml", "<?xml version=\"1.0\"?><w:document><w:body><w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr>"
                                                              "<w:r><w:t>Visits</w:t></w:r></w:p>" + table + table + "</w:body></w:document>"}});
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    w.show();
    ASSERT_NE(w.findChild<QAction*>("action.import.wordtables"), nullptr);
    w.openWordTables(dir / "visits.docx");
    SourceImportDialog* dlg = nullptr;
    ASSERT_TRUE(waitFor([&] {
        for (auto* d : w.findChildren<SourceImportDialog*>())
            if (d->isVisible()) dlg = d;
        return dlg != nullptr;
    }));
    ASSERT_EQ(dlg->tableList()->count(), 2);
    EXPECT_EQ(dlg->tableList()->item(0)->text(), "Table 1 (2 columns, 2 rows)");
    EXPECT_FALSE(dlg->importButton()->isEnabled()) << "nothing ticked";
    dlg->tableList()->item(1)->setCheckState(Qt::Checked);
    ASSERT_TRUE(dlg->importButton()->isEnabled());
    dlg->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 30000));
    const auto made = catalog.list().back();
    EXPECT_EQ(made.name, "visits table 2");
    EXPECT_EQ(*queryInt64(*conn, "SELECT sum(visits) FROM " + made.relation), 7);
    const auto& step = w.project()->recipe().steps.back();
    EXPECT_EQ(step.params.value("kind").toString(), "word_table");
    EXPECT_EQ(step.params.value("table").toString(), "2");

    w.openSources({QString::fromStdWString((dir / "visits.docx").wstring())});  // the same file as a document
    SourceImportDialog* docs = nullptr;
    ASSERT_TRUE(waitFor([&] {
        for (auto* d : w.findChildren<SourceImportDialog*>())
            if (d->isVisible() && d->chunksButton()) docs = d;
        return docs != nullptr;
    }));
    docs->chunksButton()->setChecked(true);
    docs->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 30000));
    const auto chunks = catalog.list().back();
    EXPECT_EQ(*queryString(*conn, "SELECT any_value(section) FROM " + chunks.relation), "Visits");
    EXPECT_TRUE(w.project()->recipe().steps.back().params.value("chunks").toBool());
}

// docs/STYLE_AND_DS.md B: the plot style is JSON, tolerant of damaged values, and resolved per background.
TEST(PlotStyle, JsonRoundTripDefaultsAndResolution) {
    using namespace eda::ui::plotstyle;
    PlotStyle s;
    s.palette = Palette::Paired;
    s.seriesColors[2] = QColor(QStringLiteral("#123456"));
    s.background = Background::Transparent;
    s.grid = false;
    s.lineWidth = 2.5;
    s.markerSize = 6;
    s.fontFamily = "Roboto";
    s.titlePt = 14;
    s.axisPt = 9;
    s.legend = Legend::Right;
    EXPECT_EQ(fromJson(toJson(s)), s);
    EXPECT_EQ(fromJsonText(toJsonText(s)), s);
    EXPECT_FALSE(fromJsonText("").has_value());
    EXPECT_FALSE(fromJsonText("[1,2").has_value());
    // unknown names and values out of range give the default of that field
    const PlotStyle bad = *fromJsonText(R"({"palette":"rainbow","background":7,"line_width":1e9,"marker_size":-1,"title_pt":300,"legend":"left",
                                           "series_colors":{"x":"#000000","1":"not a colour","99999":"#ffffff"}})");
    EXPECT_EQ(bad, PlotStyle{});
    for (Palette p : allPalettes()) {
        EXPECT_GE(paletteColors(p, false).size(), 6u) << paletteName(p).toStdString();
        EXPECT_FALSE(paletteName(p).isEmpty());
    }
    EXPECT_EQ(paletteColors(Palette::OkabeIto, false)[0], QColor(QStringLiteral("#E69F00")));

    const Look light = resolve(s, false);
    EXPECT_EQ(light.background.alpha(), 0) << "transparent";
    EXPECT_FALSE(light.grid);
    EXPECT_EQ(light.series(2), QColor(QStringLiteral("#123456")));
    EXPECT_EQ(light.series(0), paletteColors(Palette::Paired, false)[0]);
    EXPECT_EQ(light.series(12), light.series(0)) << "the palette repeats";
    EXPECT_EQ(light.titleFont.pointSize(), 14);
    EXPECT_EQ(light.axisFont.family(), "Roboto");
    PlotStyle dark;
    dark.background = Background::Dark;
    const Look d = resolve(dark, false);
    EXPECT_TRUE(d.dark) << "a dark chart background on a light workspace";
    EXPECT_EQ(d.background, theme::colors(true).surface);
    // axis and legend text stays readable on every background
    for (Background b : {Background::Workspace, Background::White, Background::LightGrey, Background::Dark})
        for (bool ws : {false, true}) {
            PlotStyle x;
            x.background = b;
            const Look l = resolve(x, ws);
            EXPECT_GE(theme::contrastRatio(l.tokens.muted, l.background), 4.5) << int(b) << " " << ws;
            EXPECT_GE(theme::contrastRatio(l.tokens.text, l.background), 4.5) << int(b) << " " << ws;
        }
}

// v1.1 T: chart themes. Text >= 4.5:1 and marks >= 3:1 on the chart background in every theme and
// workspace; Okabe-Ito fits every theme; JSON round trip; an edit away from a theme makes it Custom.
TEST(PlotStyle, ChartThemesAreReadableAndRoundTrip) {
    using namespace eda::ui::plotstyle;
    EXPECT_EQ(allPresets().size(), 5u);
    EXPECT_EQ(PlotStyle{}.preset, Preset::Aurora) << "Aurora is the default";
    EXPECT_EQ(presetStyle(Preset::Aurora), PlotStyle{});
    for (Preset p : allPresets()) {
        const PlotStyle s = presetStyle(p);
        SCOPED_TRACE(presetName(p).toStdString());
        EXPECT_FALSE(presetName(p).isEmpty());
        EXPECT_EQ(matchingPreset(s), p);
        EXPECT_EQ(fromJson(toJson(s)), s);
        PlotStyle okabe = s;
        okabe.palette = Palette::OkabeIto;
        EXPECT_EQ(matchingPreset(okabe), p) << "Okabe-Ito is available in every theme";
        PlotStyle edited = s;
        edited.lineWidth = 7;
        EXPECT_EQ(matchingPreset(edited), Preset::Custom);
        for (bool ws : {false, true}) {
            for (const PlotStyle& st : {s, okabe}) {
                const Look l = resolve(st, ws);
                const QColor bg = l.background.alpha() ? l.background : l.tokens.surface;
                EXPECT_GE(theme::contrastRatio(l.tokens.text, bg), 4.5) << "workspace dark " << ws;
                EXPECT_GE(theme::contrastRatio(l.tokens.muted, bg), 4.5) << "workspace dark " << ws;
                // the theme's own palette: marks >= 3:1. Okabe-Ito keeps its published colours (QUESTIONS #81):
                // on light backgrounds its orange, sky blue and yellow are below 3:1, and the legend names every series.
                if (st.palette == Palette::OkabeIto && !l.dark) continue;
                for (int i = 0; i < 6; ++i)
                    EXPECT_GE(theme::contrastRatio(l.series(i), bg), 3.0) << "series " << i << " workspace dark " << ws << " "
                                                                         << l.series(i).name().toStdString();
            }
        }
    }
    // Print: black and white with hatching; the others fill solid
    const Look print = resolve(presetStyle(Preset::Print), false);
    EXPECT_TRUE(print.patterns && print.labels && !print.animate);
    EXPECT_EQ(print.pattern(0), Qt::SolidPattern);
    EXPECT_NE(print.pattern(1), Qt::SolidPattern);
    EXPECT_NE(print.pattern(1), print.pattern(2));
    EXPECT_EQ(resolve(presetStyle(Preset::Candy), false).pattern(3), Qt::SolidPattern);
    // a style saved before the themes: the default reads as Aurora, anything else as Custom
    EXPECT_EQ(fromJsonText(R"({"palette":"okabe_ito"})")->preset, Preset::Aurora);
    EXPECT_EQ(fromJsonText(R"({"palette":"dark2","grid":false})")->preset, Preset::Custom);
    EXPECT_EQ(fromJsonText(R"({"preset":"slate","palette":"slate","background":"dark","line_width":2})")->preset, Preset::Slate);
}

// v1.1 T: Settings > Appearance > Motion: Reduced turns every animation off and is remembered.
TEST(Appearance, ReduceMotionTurnsAnimationsOffAndIsSaved) {
    test::TempDir dir("motion");
    const theme::Appearance before = theme::current();
    theme::Appearance a = before;
    a.reduceMotion = true;
    theme::setMotionOverride(-1);
    theme::setCurrent(a);
    EXPECT_FALSE(theme::motionEnabled());
    {
        QSettings ini(QString::fromStdU16String((dir / "a.ini").u16string()), QSettings::IniFormat);
        saveAppearance(ini, a);
        ini.sync();
        EXPECT_EQ(ini.value("appearance/motion").toString(), "reduced");
        EXPECT_TRUE(loadAppearance(ini).reduceMotion);
        a.reduceMotion = false;
        saveAppearance(ini, a);
        EXPECT_FALSE(loadAppearance(ini).reduceMotion);
    }
    theme::setCurrent(before);
}

// v1.1 T: gallery charts grow in once (220 ms), not with motion off; exports wait for the end state.
// The Chart theme combo applies a whole theme; Maximise hides the docks and gives them back.
TEST_F(UiFixture, ChartThemesAnimationAndMaximise) {
    test::TempDir dir("charttheme");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "day,shop,sales\n";
    for (int i = 0; i < 120; ++i) text += "2026-01-" + std::to_string(10 + i % 18) + ",s" + std::to_string(i % 4) + "," + std::to_string(10 + i % 7) + "\n";
    test::writeText(dir / "shops.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    const auto roles = rolesOf(services, *ex->dataset());
    auto spec = defaultGallerySpec(data::charts::GalleryKind::Column, roles);
    ASSERT_TRUE(spec.has_value());
    spec->x = "shop";
    spec->split = "day";

    theme::setMotionOverride(1);
    auto* grown = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
    ASSERT_NE(grown, nullptr);
    ASSERT_TRUE(waitFor([&] { return grown->renders() > 0 && !grown->isBusy(); }, 20000));
    EXPECT_LT(grown->entryProgress(), 1.0) << "the bars grow in";
    ASSERT_TRUE(waitFor([&] { return grown->entryProgress() >= 1.0; }, 3000)) << "and settle within the motion budget";
    auto* exported = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
    ASSERT_TRUE(waitFor([&] { return exported->renders() > 0 && !exported->isBusy(); }, 20000));
    EXPECT_FALSE(exported->pngBytes().isEmpty());
    EXPECT_EQ(exported->entryProgress(), 1.0) << "an export draws the end state";
    theme::setMotionOverride(0);
    auto* still = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
    ASSERT_TRUE(waitFor([&] { return still->renders() > 0 && !still->isBusy(); }, 20000));
    EXPECT_EQ(still->entryProgress(), 1.0) << "no animation with motion off";
    theme::setMotionOverride(-1);

    // the Chart theme combo applies the whole theme; an edit after it shows Custom
    still->findChild<QToolButton*>("chartStyle")->click();
    ChartPanel* panel = w.chartPanel();
    ASSERT_EQ(panel->chart(), still);
    auto* preset = panel->findChild<QComboBox*>("chartPanel.preset");
    ASSERT_NE(preset, nullptr);
    EXPECT_EQ(plotstyle::Preset(preset->currentData().toInt()), plotstyle::Preset::Aurora);
    const QByteArray aurora = still->pngBytes();
    // As the palette switch (final night O1): a warm-up, then the median of 5 switches to Print.
    const auto timedPreset = [&](plotstyle::Preset to) {
        QElapsedTimer t;
        t.start();
        preset->setCurrentIndex(preset->findData(int(to)));
        still->repaint();
        return t.nsecsElapsed() / 1e6;
    };
    timedPreset(plotstyle::Preset::Print);  // warm-up
    std::vector<double> presetMs;
    for (int r = 0; r < 5; ++r) {
        timedPreset(plotstyle::Preset::Aurora);
        presetMs.push_back(timedPreset(plotstyle::Preset::Print));
    }
    std::sort(presetMs.begin(), presetMs.end());
    std::printf("[design] chart theme switch: median %.1f ms, worst %.1f ms (5 switches)\n", presetMs[2], presetMs.back());
    EXPECT_LT(presetMs[2], 150.0);
    EXPECT_EQ(still->plotStyle().preset, plotstyle::Preset::Print);
    EXPECT_TRUE(still->look().patterns);
    EXPECT_EQ(still->legendColor(0), still->look().series(0)) << "the legend follows the theme";
    EXPECT_EQ(still->legendColor(1), still->look().series(1));
    EXPECT_NE(still->pngBytes(), aurora);
    auto* palette = panel->findChild<QComboBox*>("chartPanel.palette");
    palette->setCurrentIndex(palette->findData(int(plotstyle::Palette::Dark2)));
    EXPECT_EQ(still->plotStyle().preset, plotstyle::Preset::Custom);
    EXPECT_EQ(plotstyle::Preset(preset->currentData().toInt()), plotstyle::Preset::Custom);

    // Maximise: the docks go, and come back
    QList<QDockWidget*> shown;
    for (QDockWidget* d : w.findChildren<QDockWidget*>())
        if (d->isVisible() && !d->isFloating()) shown << d;
    ASSERT_FALSE(shown.isEmpty());
    QToolButton* max = still->maximiseButton();
    ASSERT_NE(max, nullptr);
    EXPECT_FALSE(max->toolTip().isEmpty());
    EXPECT_FALSE(max->accessibleName().isEmpty());
    max->click();
    EXPECT_TRUE(still->isMaximised());
    for (QDockWidget* d : shown) EXPECT_FALSE(d->isVisible()) << d->objectName().toStdString();
    max->click();
    EXPECT_FALSE(still->isMaximised());
    for (QDockWidget* d : shown) EXPECT_TRUE(d->isVisible()) << d->objectName().toStdString();
    max->click();
    QPointer<GalleryChart> closing = still;
    emit ex->tabs()->tabCloseRequested(ex->tabs()->indexOf(still));  // a closed chart gives the panels back
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(closing.isNull());
    for (QDockWidget* d : shown) EXPECT_TRUE(d->isVisible()) << d->objectName().toStdString();
}

// v1.1 I: clicking a mark filters every other chart on the page (Ctrl+click adds or removes one,
// clicking the only pick again or Esc clears it); the clicked chart keeps its categories and highlights the pick.
TEST_F(UiFixture, ClickingAMarkCrossFiltersTheOtherCharts) {
    test::TempDir dir("crossfilter");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "day,shop,sales\n";
    for (int i = 0; i < 120; ++i) text += "2026-01-" + std::to_string(10 + i % 18) + ",s" + std::to_string(i % 4) + "," + std::to_string(10 + i % 7) + "\n";
    test::writeText(dir / "shops.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    auto add = [&](data::charts::GalleryKind k, const std::string& x) {
        data::charts::GallerySpec s;
        s.kind = k;
        s.x = x;
        s.timeBucket = "day";
        auto* v = qobject_cast<GalleryChart*>(ex->addGallery(s));
        EXPECT_NE(v, nullptr);
        EXPECT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 20000));
        return v;
    };
    GalleryChart* kpi = add(data::charts::GalleryKind::Kpi, "");
    GalleryChart* line = add(data::charts::GalleryKind::Line, "day");
    GalleryChart* bars = add(data::charts::GalleryKind::Column, "shop");
    ASSERT_TRUE(kpi && line && bars);
    EXPECT_DOUBLE_EQ(kpi->table().total, 120.0);
    QWidget* canvas = bars->findChild<QWidget*>("chartCanvas");
    canvas->grab();
    auto pointOf = [&](const QString& name) {
        for (int y = 0; y < canvas->height(); y += 3)
            for (int x = 0; x < canvas->width(); x += 3)
                if (bars->tooltipAt(QPointF(x, y)).startsWith(name + "\n")) return QPoint(x, y);
        return QPoint(-1, -1);
    };
    auto rowsShown = [&] { return kpi->isBusy() ? -1.0 : kpi->table().total; };
    auto lineRows = [&] {
        double n = 0;
        for (double v : line->table().values[0]) n += std::isnan(v) ? 0 : v;
        return n;
    };
    const QPoint s1 = pointOf("s1"), s2 = pointOf("s2");
    ASSERT_GE(s1.x(), 0);
    ASSERT_GE(s2.x(), 0);
    const int barRenders = bars->renders();
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, s1);
    EXPECT_EQ(w.selection()->describe(), "shop: s1");
    ASSERT_TRUE(waitFor([&] { return rowsShown() == 30.0 && !line->isBusy(); }, 20000)) << kpi->table().total;
    EXPECT_DOUBLE_EQ(lineRows(), 30.0) << "the line counts only s1's rows";
    EXPECT_EQ(bars->table().categories.size(), 4u) << "the clicked chart keeps every category";
    EXPECT_EQ(bars->renders(), barRenders) << "it only repaints its highlight, it does not query again";
    EXPECT_TRUE(ex->selectionLabel()->text().contains("shop: s1"));
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::ControlModifier, s2);
    ASSERT_TRUE(waitFor([&] { return rowsShown() == 60.0; }, 20000)) << kpi->table().total;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::ControlModifier, s2);
    ASSERT_TRUE(waitFor([&] { return rowsShown() == 30.0; }, 20000)) << kpi->table().total;
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, s1);  // the only pick again: cleared
    EXPECT_TRUE(w.selection()->isEmpty());
    ASSERT_TRUE(waitFor([&] { return rowsShown() == 120.0; }, 20000));
    // a time bucket picked on the line filters the bars; Esc clears
    ex->tabs()->setCurrentWidget(line);
    ASSERT_TRUE(waitFor([&] { return !line->isBusy() && lineRows() == 120.0; }, 20000));
    QWidget* lc = line->findChild<QWidget*>("chartCanvas");
    lc->grab();
    QPoint day;
    for (int x = 0; x < lc->width() && day.isNull(); x += 2)
        if (line->tooltipAt(QPointF(x, lc->height() / 2.0)).startsWith("2026-01-12")) day = QPoint(x, lc->height() / 2);
    ASSERT_FALSE(day.isNull()) << line->tooltipAt(QPointF(lc->width() / 2.0, lc->height() / 2.0)).toStdString() << " / " << lc->width() << "x" << lc->height();
    QTest::mouseClick(lc, Qt::LeftButton, Qt::NoModifier, day);
    ASSERT_TRUE(waitFor([&] { return !bars->isBusy() && bars->table().values.size() == 1 && rowsShown() >= 0; }, 20000));
    ASSERT_TRUE(waitFor([&] {
        double n = 0;
        for (double v : bars->table().values[0]) n += std::isnan(v) ? 0 : v;
        return n == 7.0;  // i % 18 == 2 for i < 120
    }, 20000)) << "the rows of 2026-01-12 only";
    lc->setFocus();
    QTest::keyClick(lc, Qt::Key_Escape);
    EXPECT_TRUE(w.selection()->isEmpty());
    ASSERT_TRUE(waitFor([&] { return rowsShown() == 120.0; }, 20000));
    ASSERT_TRUE(waitFor([&] { return !line->isBusy() && lineRows() == 120.0; }, 20000));

    // rich tooltips: the value with its share of the total; the crosshair follows the mouse
    lc->grab();
    const QString tip = line->tooltipAt(QPointF(day));
    EXPECT_TRUE(tip.startsWith("2026-01-12\nrows: 7")) << tip.toStdString();
    EXPECT_TRUE(tip.contains("of the total")) << tip.toStdString();
    EXPECT_EQ(line->hoverCategory(), -1);
    QMouseEvent move(QEvent::MouseMove, QPointF(day), lc->mapToGlobal(QPointF(day)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(lc, &move);
    EXPECT_GE(line->hoverCategory(), 0) << "the crosshair is on the point under the mouse";
    ex->tabs()->setCurrentWidget(bars);
    ASSERT_TRUE(waitFor([&] { return !bars->isBusy(); }, 20000));
    canvas->grab();
    const QPoint s1again = pointOf("s1");
    EXPECT_TRUE(bars->tooltipAt(QPointF(s1again)).contains("30 (25.0 % of the total)")) << bars->tooltipAt(QPointF(s1again)).toStdString() << " at " << s1again.x() << "," << s1again.y() << " " << canvas->width() << "x" << canvas->height() << " " << bars->table().categories.size();
}

// v1.1 I: slicers filter the whole page: a category list with search, a number range; Esc resets them.
TEST_F(UiFixture, SlicersFilterThePage) {
    test::TempDir dir("slicer");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "day,shop,sales\n";
    for (int i = 0; i < 120; ++i) text += "2026-01-" + std::to_string(10 + i % 18) + ",s" + std::to_string(i % 4) + "," + std::to_string(10 + i % 7) + "\n";
    test::writeText(dir / "shops.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    data::charts::GallerySpec ks;
    ks.kind = data::charts::GalleryKind::Kpi;
    auto* kpi = qobject_cast<GalleryChart*>(ex->addGallery(ks));
    ASSERT_TRUE(waitFor([&] { return kpi->renders() > 0 && !kpi->isBusy(); }, 20000));
    auto rows = [&] { return kpi->isBusy() ? -1.0 : kpi->table().total; };
    // the More charts menu adds a slicer
    QAction* add = ex->findChild<QAction*>("action.chart.slicer");
    ASSERT_NE(add, nullptr);
    add->trigger();
    auto* slicer = qobject_cast<SlicerView*>(ex->currentChart());
    ASSERT_NE(slicer, nullptr);
    slicer->setColumn("shop");
    ASSERT_TRUE(waitFor([&] { return !slicer->isBusy() && slicer->list()->count() == 4; }, 20000));
    slicer->list()->item(1)->setCheckState(Qt::Checked);
    const std::string picked = slicer->list()->item(1)->data(Qt::UserRole).toString().toStdString();
    EXPECT_EQ(w.selection()->picked("shop", ""), std::vector<std::string>{picked});
    ASSERT_TRUE(waitFor([&] { return rows() == 30.0; }, 20000)) << kpi->table().total;
    slicer->search()->setText("s3");
    int visible = 0;
    for (int i = 0; i < slicer->list()->count(); ++i) visible += !slicer->list()->item(i)->isHidden();
    EXPECT_EQ(visible, 1);
    slicer->list()->item(1)->setCheckState(Qt::Unchecked);
    ASSERT_TRUE(waitFor([&] { return rows() == 120.0; }, 20000));
    // a number range
    slicer->setColumn("sales");
    ASSERT_TRUE(waitFor([&] { return !slicer->isBusy() && slicer->values().kind == data::charts::SlicerValues::Kind::Number; }, 20000));
    EXPECT_DOUBLE_EQ(slicer->values().lo, 10.0);
    EXPECT_DOUBLE_EQ(slicer->values().hi, 16.0);
    slicer->setRange(10.0, 12.0);
    ASSERT_TRUE(waitFor([&] { return rows() == 52.0; }, 20000)) << kpi->table().total << " (sales 10 to 12: i % 7 <= 2)";
    EXPECT_TRUE(ex->selectionLabel()->text().contains("sales")) << ex->selectionLabel()->text().toStdString();
    // Esc clears it and the sliders go back to the whole range
    QTest::keyClick(slicer, Qt::Key_Escape);
    EXPECT_TRUE(w.selection()->isEmpty());
    ASSERT_TRUE(waitFor([&] { return rows() == 120.0; }, 20000));
    EXPECT_EQ(slicer->findChild<QSlider*>("slicer.from")->value(), 0);
    EXPECT_EQ(slicer->findChild<QSlider*>("slicer.to")->value(), 1000);
    EXPECT_TRUE(slicer->csvText().startsWith("from,to"));
}

// v1.1 I: drill down on dates (year > quarter > month) and on a category hierarchy, with breadcrumbs.
TEST_F(UiFixture, DoubleClickDrillsDownAndBreadcrumbsGoBack) {
    test::TempDir dir("drill");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "day,region,shop\n";
    for (int i = 0; i < 730; ++i) {
        const QDate d = QDate(2025, 1, 1).addDays(i);
        text += d.toString("yyyy-MM-dd").toStdString() + "," + (i % 2 ? "south" : "north") + ",s" + std::to_string(i % 4) + "\n";
    }
    test::writeText(dir / "days.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "days.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    auto rowsOf = [](const GalleryChart* v) {
        double n = 0;
        for (double x : v->table().values[0]) n += std::isnan(x) ? 0 : x;
        return n;
    };
    data::charts::GallerySpec ls;
    ls.kind = data::charts::GalleryKind::Column;
    ls.x = "day";
    ls.timeBucket = "year";
    auto* years = qobject_cast<GalleryChart*>(ex->addGallery(ls));
    ASSERT_TRUE(waitFor([&] { return years->renders() > 0 && !years->isBusy(); }, 20000));
    ASSERT_EQ(years->table().categories, (std::vector<std::string>{"2025", "2026"}));
    EXPECT_TRUE(years->canDrill());
    {  // final night O2 (I audit P3): a drillable chart says so in view, not only in the tooltip
        auto* hint = years->findChild<QLabel*>("galleryDrillHint");
        ASSERT_NE(hint, nullptr);
        EXPECT_EQ(hint->text(), "Double-click a period to drill down");
    }
    QWidget* canvas = years->findChild<QWidget*>("chartCanvas");
    canvas->grab();
    QPoint at(-1, -1);
    for (int y = 0; y < canvas->height() && at.x() < 0; y += 3)
        for (int x = 0; x < canvas->width() && at.x() < 0; x += 3)
            if (years->tooltipAt(QPointF(x, y)).startsWith("2026\n")) at = QPoint(x, y);
    ASSERT_GE(at.x(), 0);
    EXPECT_TRUE(years->tooltipAt(QPointF(at)).endsWith("Double-click to drill down"));
    QMouseEvent dbl(QEvent::MouseButtonDblClick, QPointF(at), canvas->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &dbl);
    ASSERT_TRUE(waitFor([&] { return !years->isBusy() && years->table().categoryKind == "quarter"; }, 20000));
    EXPECT_EQ(years->table().categories, (std::vector<std::string>{"2026-Q1", "2026-Q2", "2026-Q3", "2026-Q4"}));
    EXPECT_DOUBLE_EQ(rowsOf(years), 365.0) << "only 2026";
    EXPECT_EQ(years->breadcrumbs(), (QStringList{"All day", "2026"}));
    EXPECT_TRUE(w.selection()->isEmpty()) << "a drill filters this chart only";
    years->drillDown(0);
    ASSERT_TRUE(waitFor([&] { return !years->isBusy() && years->table().categoryKind == "month"; }, 20000));
    EXPECT_EQ(years->table().categories, (std::vector<std::string>{"2026-01", "2026-02", "2026-03"}));
    EXPECT_EQ(years->breadcrumbs(), (QStringList{"All day", "2026", "2026-Q1"}));
    auto* top = years->findChild<QPushButton*>("galleryCrumb.0");
    ASSERT_NE(top, nullptr);
    top->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(waitFor([&] { return !years->isBusy() && years->table().categoryKind == "year"; }, 20000));
    EXPECT_EQ(years->drillDepth(), 0u);
    EXPECT_DOUBLE_EQ(rowsOf(years), 730.0);

    // a category hierarchy: region > shop
    data::charts::GallerySpec cs;
    cs.kind = data::charts::GalleryKind::Column;
    cs.x = "region";
    auto* regions = qobject_cast<GalleryChart*>(ex->addGallery(cs));
    ASSERT_TRUE(waitFor([&] { return regions->renders() > 0 && !regions->isBusy(); }, 20000));
    EXPECT_FALSE(regions->canDrill()) << "no hierarchy chosen";
    GalleryDisplay d = regions->display();
    d.drillTo = "shop";
    regions->setDisplay(d);
    EXPECT_EQ(galleryDisplayFromJson(toJson(d)).drillTo, "shop");
    ASSERT_TRUE(regions->canDrill());
    const auto& cats = regions->table().categories;
    const auto north = std::find(cats.begin(), cats.end(), "north") - cats.begin();
    regions->drillDown(static_cast<std::size_t>(north));
    ASSERT_TRUE(waitFor([&] { return !regions->isBusy() && regions->spec().x == "shop" && regions->table().categories.size() == 2; }, 20000));
    auto shops = regions->table().categories;
    std::sort(shops.begin(), shops.end());
    EXPECT_EQ(shops, (std::vector<std::string>{"s0", "s2"})) << "the shops of north";
    EXPECT_FALSE(regions->canDrill()) << "the bottom of the hierarchy";
    regions->findChild<QPushButton*>("galleryDrillUp")->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(waitFor([&] { return !regions->isBusy() && regions->spec().x == "region"; }, 20000));
    EXPECT_EQ(regions->drillDepth(), 0u);
    EXPECT_TRUE(regions->breadcrumbs().isEmpty());
}

// v1.1 I: the wheel zooms line charts (finer dates as they zoom in) and the scatter, a drag pans, Whole range resets.
TEST_F(UiFixture, WheelZoomsDragPansAndWholeRangeResets) {
    test::TempDir dir("zoom");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "day,a,b\n";
    for (int i = 0; i < 730; ++i)
        text += QDate(2025, 1, 1).addDays(i).toString("yyyy-MM-dd").toStdString() + "," + std::to_string(i % 50) + "," + std::to_string((i * 7) % 90) + "\n";
    test::writeText(dir / "days.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "days.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    data::charts::GallerySpec ls;
    ls.kind = data::charts::GalleryKind::Line;
    ls.x = "day";
    ls.timeBucket = "auto";
    auto* line = qobject_cast<GalleryChart*>(ex->addGallery(ls));
    ASSERT_TRUE(waitFor([&] { return line->renders() > 0 && !line->isBusy(); }, 20000));
    ASSERT_TRUE(line->canZoom());
    const std::string bucket = line->table().categoryKind;
    QWidget* canvas = line->findChild<QWidget*>("chartCanvas");
    canvas->grab();
    const QPointF mid(canvas->width() / 2.0, canvas->height() / 2.0);
    auto wheel = [&](QWidget* target, QPointF at, int delta) {
        QWheelEvent we(at, target->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(target, &we);
    };
    for (int i = 0; i < 6; ++i) {
        wheel(canvas, mid, 120);
        ASSERT_TRUE(waitFor([&] { return !line->isBusy(); }, 20000));
        canvas->grab();
    }
    ASSERT_TRUE(line->zoom().has_value());
    const auto z = *line->zoom();
    EXPECT_LT(z.second - z.first, 365 * 86400.0) << "six steps in: well under a year";
    EXPECT_NE(line->table().categoryKind, bucket) << "the buckets get finer";
    auto* reset = line->findChild<QPushButton*>("galleryZoomReset");
    ASSERT_NE(reset, nullptr);
    EXPECT_TRUE(reset->isVisibleTo(line));
    // a drag to the right pans to earlier dates (one query at the end)
    const int before = line->renders();
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, mid.toPoint());
    for (int dx = 10; dx <= 200; dx += 10) {
        QMouseEvent mv(QEvent::MouseMove, mid + QPointF(dx, 0), canvas->mapToGlobal(mid + QPointF(dx, 0)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(canvas, &mv);
    }
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, (mid + QPointF(200, 0)).toPoint());
    ASSERT_TRUE(waitFor([&] { return !line->isBusy() && line->renders() > before; }, 20000));
    ASSERT_TRUE(line->zoom().has_value());
    EXPECT_LT(line->zoom()->first, z.first) << "earlier";
    EXPECT_NEAR(line->zoom()->second - line->zoom()->first, z.second - z.first, 1.0) << "the same width";
    EXPECT_TRUE(w.selection()->isEmpty()) << "a drag is not a click";
    reset->click();
    ASSERT_TRUE(waitFor([&] { return !line->isBusy() && line->table().categoryKind == bucket; }, 20000));
    EXPECT_FALSE(line->zoom().has_value());
    EXPECT_FALSE(reset->isVisibleTo(line));

    // the scatter: the wheel zooms the bins into a window; Whole range resets
    auto* dens = qobject_cast<DensityView*>(ex->addChart(ChartKind::Density, "a", "b"));
    ASSERT_NE(dens, nullptr);
    ASSERT_TRUE(waitFor([&] { return dens->renders() > 0 && !dens->isBusy(); }, 20000));
    const double width = dens->data().x1 - dens->data().x0;
    QWidget* pc = dens->plotCanvas();
    wheel(pc, QPointF(pc->width() / 2.0, pc->height() / 2.0), 120);
    ASSERT_TRUE(waitFor([&] { return !dens->isBusy() && dens->view().has_value(); }, 20000));
    ASSERT_TRUE(waitFor([&] { return !dens->isBusy() && dens->data().x1 - dens->data().x0 < width * 0.9; }, 20000));
    dens->findChild<QPushButton*>("densZoomReset")->click();
    ASSERT_TRUE(waitFor([&] { return !dens->isBusy() && !dens->view().has_value(); }, 20000));
    EXPECT_DOUBLE_EQ(dens->data().x1 - dens->data().x0, width);
}

// v1.1 I: the keyboard: Tab into a chart and through its marks, Enter picks one (Ctrl+Enter adds), Tab past the end leaves.
TEST_F(UiFixture, KeyboardWalksMarksAndEnterPicks) {
    test::TempDir dir("keys");
    services.layoutFile = dir / "cfg" / "layout.ini";
    std::string text = "shop,sales\n";
    for (int i = 0; i < 120; ++i) text += "s" + std::to_string(i % 4) + "," + std::to_string(10 + i % 7) + "\n";
    test::writeText(dir / "shops.csv", text);
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
    ExplorePage* ex = w.explorePage();
    data::charts::GallerySpec bs;
    bs.kind = data::charts::GalleryKind::Column;
    bs.x = "shop";
    auto* bars = qobject_cast<GalleryChart*>(ex->addGallery(bs));
    ASSERT_TRUE(waitFor([&] { return bars->renders() > 0 && !bars->isBusy(); }, 20000));
    QWidget* canvas = bars->findChild<QWidget*>("chartCanvas");
    EXPECT_EQ(canvas->focusPolicy(), Qt::StrongFocus);
    canvas->grab();
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_Tab);
    EXPECT_EQ(bars->focusedMark(), 0) << "Tab: the first mark";
    EXPECT_TRUE(canvas->accessibleDescription().startsWith(QString::fromStdString(bars->table().categories[0]))) << canvas->accessibleDescription().toStdString();
    QTest::keyClick(canvas, Qt::Key_Right);
    EXPECT_EQ(bars->focusedMark(), 1);
    QTest::keyClick(canvas, Qt::Key_Return);
    EXPECT_EQ(w.selection()->picked("shop", ""), std::vector<std::string>{bars->table().categories[1]});
    QTest::keyClick(canvas, Qt::Key_Tab);
    QTest::keyClick(canvas, Qt::Key_Return, Qt::ControlModifier);
    EXPECT_EQ(w.selection()->picked("shop", "").size(), 2u) << "Ctrl+Enter adds";
    QTest::keyClick(canvas, Qt::Key_Left);
    QTest::keyClick(canvas, Qt::Key_Left);
    QTest::keyClick(canvas, Qt::Key_Left);
    EXPECT_EQ(bars->focusedMark(), 3) << "the arrows wrap round";
    QTest::keyClick(canvas, Qt::Key_Tab);
    EXPECT_EQ(bars->focusedMark(), -1) << "Tab past the last mark leaves the chart";
    QTest::keyClick(canvas, Qt::Key_Escape);
    EXPECT_TRUE(w.selection()->isEmpty()) << "Esc reaches the page";
}

// The Style panel: a chart's own style, else the project style, else the user default; kept in the
// project and in the user settings; used by image exports and the report.
TEST_F(UiFixture, PlotStyleIsAppliedExportedAndKeptInTheProject) {
    test::TempDir dir("plotstyle");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Style.edaproj";
    auto countColor = [](const QImage& img, const QColor& c) {
        qint64 n = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) n += img.pixelColor(x, y).rgb() == c.rgb();
        return n;
    };
    const QColor okabe = plotstyle::paletteColors(plotstyle::Palette::OkabeIto, false)[0];
    const QColor dark2 = plotstyle::paletteColors(plotstyle::Palette::Dark2, false)[0];
    const QColor classic = plotstyle::paletteColors(plotstyle::Palette::Classic10, false)[0];
    QString key;
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Style"));
        w.openSample();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
        ChartView* v = w.explorePage()->addChart(ChartKind::Bars);
        ASSERT_NE(v, nullptr);
        ASSERT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 30000));
        key = v->styleKey();
        EXPECT_FALSE(v->hasOwnStyle());
        EXPECT_EQ(v->look().mark(), okabe) << "Okabe-Ito by default";

        // the Style button shows the panel with this chart
        v->findChild<QToolButton*>("chartStyle")->click();
        ChartPanel* panel = w.chartPanel();
        ASSERT_EQ(panel->chart(), v);
        QCoreApplication::processEvents();
        EXPECT_EQ(panel->scrollArea()->horizontalScrollBar()->value(), 0) << "the panel never scrolls sideways";
        EXPECT_LE(panel->scrollArea()->widget()->minimumSizeHint().width(), 280) << "the panel fits a narrow dock (design review 2026-12, P1)";
        auto* palette = panel->findChild<QComboBox*>("chartPanel.palette");
        ASSERT_NE(palette, nullptr);
        // Final night O1: one switch alone measured 171 ms once on a busy machine. As the theme-switch test: a
        // warm-up switch, then the median of 5 switches to Dark2 (each after an untimed switch away) within
        // the budget; the worst single switch is printed.
        const auto timedSwitch = [&](plotstyle::Palette to) {
            QElapsedTimer t;
            t.start();
            palette->setCurrentIndex(palette->findData(int(to)));
            v->repaint();
            return t.nsecsElapsed() / 1e6;
        };
        timedSwitch(plotstyle::Palette::Dark2);  // warm-up
        std::vector<double> switchMs;
        for (int r = 0; r < 5; ++r) {
            timedSwitch(plotstyle::Palette::Classic10);
            switchMs.push_back(timedSwitch(plotstyle::Palette::Dark2));
        }
        std::sort(switchMs.begin(), switchMs.end());
        std::printf("[design] palette switch: median %.1f ms, worst %.1f ms (5 switches)\n", switchMs[2], switchMs.back());
        EXPECT_LT(switchMs[2], 150.0);
        EXPECT_TRUE(v->hasOwnStyle());
        EXPECT_EQ(v->look().mark(), dark2);
        panel->findChild<QCheckBox*>("chartPanel.grid")->setChecked(false);
        EXPECT_FALSE(v->look().grid);
        EXPECT_EQ(panel->findChild<QLabel*>("chartPanel.styleSource")->text(), "This chart has its own style.");

        // an image export uses the chosen palette; the Okabe-Ito colour is gone
        const auto png = dir / "bars.png";
        ASSERT_TRUE(v->exportImage(QString::fromStdU16String(png.u16string())));
        const QImage img(QString::fromStdU16String(png.u16string()));
        ASSERT_FALSE(img.isNull());
        EXPECT_GT(countColor(img, dark2), 50);
        EXPECT_EQ(countColor(img, okabe), 0);
        // so does the report (light workspace, the palette of the chart)
        EXPECT_GT(countColor(QImage::fromData(v->pngBytes(), "PNG"), dark2), 50);

        // Save as my default: in the user settings
        panel->findChild<QPushButton*>("chartPanel.styleSaveDefault")->click();
        {
            QSettings st(QString::fromStdU16String(services.layoutFile.u16string()), QSettings::IniFormat);
            EXPECT_TRUE(st.value("plot_style/json").toString().contains("dark2"));
        }
        EXPECT_EQ(plotstyle::Styles::instance().user().palette, plotstyle::Palette::Dark2);
        // Use in this project, then the chart goes back to the defaults: the project style
        palette->setCurrentIndex(palette->findData(int(plotstyle::Palette::Set2)));
        auto* useProject = panel->findChild<QPushButton*>("chartPanel.styleProject");
        ASSERT_TRUE(useProject->isEnabled());
        useProject->click();
        panel->findChild<QPushButton*>("chartPanel.styleReset")->click();
        EXPECT_FALSE(v->hasOwnStyle());
        EXPECT_EQ(v->plotStyle().palette, plotstyle::Palette::Set2) << "the project style";
        // its own style again, and a legend on the time series
        palette->setCurrentIndex(palette->findData(int(plotstyle::Palette::Classic10)));
        EXPECT_EQ(v->look().mark(), classic);
        ChartView* ts = w.explorePage()->addChart(ChartKind::TimeSeries);
        ASSERT_NE(ts, nullptr);
        ASSERT_TRUE(waitFor([&] { return ts->renders() > 0 && !ts->isBusy(); }, 30000));
        EXPECT_FALSE(ts->legendText().isEmpty());
        EXPECT_EQ(panel->seriesButtonCount(), ts->seriesNames().size()) << "one colour button per series of the current chart";
        EXPECT_EQ(ts->seriesNames().size(), ts->legendText().count(QStringLiteral("&#9632;")));
        plotstyle::PlotStyle hidden = ts->plotStyle();
        hidden.legend = plotstyle::Legend::Hidden;
        ts->setPlotStyle(hidden);
        EXPECT_TRUE(ts->legendText().isEmpty());

        w.closeProject();
        EXPECT_FALSE(plotstyle::Styles::instance().project().has_value());
        EXPECT_FALSE(plotstyle::Styles::instance().chart(key).has_value());
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(plotstyle::Styles::instance().project().has_value());
        EXPECT_EQ(plotstyle::Styles::instance().project()->palette, plotstyle::Palette::Set2);
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
        ChartView* again = w.explorePage()->addChart(ChartKind::Bars);
        ASSERT_NE(again, nullptr);
        ASSERT_TRUE(waitFor([&] { return again->renders() > 0 && !again->isBusy(); }, 30000));
        EXPECT_EQ(again->styleKey(), key);
        EXPECT_TRUE(again->hasOwnStyle());
        EXPECT_EQ(again->look().mark(), classic) << "the style of the chart came back with the project";
    }
    // a new window reads the user default
    plotstyle::Styles::instance().setUser({});
    {
        MainWindow w(services);
        EXPECT_EQ(plotstyle::Styles::instance().user().palette, plotstyle::Palette::Dark2);
    }
    plotstyle::Styles::instance().setUser({});  // later tests expect the built-in default
    plotstyle::Styles::instance().loadProject({}, {});
}

// AI week part 2 (W2d): Overview → Run full audit: a job with progress, the health score and the top
// findings; Show rows, Apply and Dismiss; audit.json and the report.
TEST_F(UiFixture, DataAuditRunsAppliesDismissesAndIsKeptInTheProject) {
    test::TempDir dir("audit-ui");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    const auto proj = dir / "Audit.edaproj";
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Audit"));
        // the machine sensors sample as a CSV, imported with the wizard (a recorded import step)
        const auto csv = dir / "sensors.csv";
        ASSERT_TRUE(executeStatement(*conn, "COPY (" + data::samples::sampleSql(data::samples::Sample::Sensors) + ") TO " + sqlPath(csv) + " (HEADER)").isOk());
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy() && wiz->previewTable()->rowCount() > 0; }, 30000));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.project()->recipe().steps.size() == 1 && w.dataPage()->currentDataset().has_value(); }, 60000));
        AuditPanel* panel = w.overviewPage()->auditPanel();
        ASSERT_NE(panel, nullptr);
        EXPECT_TRUE(panel->runButton()->isEnabled());
        EXPECT_EQ(panel->visibleCards(), 0);
        panel->runButton()->click();
        EXPECT_TRUE(w.isAuditRunning());
        ASSERT_TRUE(waitFor([&] { return !w.isAuditRunning() && panel->result().has_value(); }, 120000));
        const auto& r = *panel->result();
        EXPECT_TRUE(r.complete);
        EXPECT_GT(r.findings.size(), 3u);
        EXPECT_TRUE(panel->scoreText().endsWith("/ 100")) << panel->scoreText().toStdString();
        EXPECT_GT(panel->visibleCards(), 0);
        EXPECT_LE(panel->visibleCards(), AuditPanel::kTop);
        EXPECT_TRUE(std::filesystem::exists(proj / project::kAuditFile));

        // Show rows: the grid shows the finding's rows
        QList<QPushButton*> shows;
        for (auto* c : panel->cards())
            if (auto* b = c->findChild<QPushButton*>("audit.showRows")) shows << b;
        ASSERT_FALSE(shows.isEmpty());
        shows.front()->click();
        EXPECT_TRUE(waitFor([&] { return w.dataPage()->isShowingSelection(); }, 10000));

        // Dismiss: the card goes, the dismissal is kept in audit.json
        const int before = panel->visibleCards();
        ASSERT_FALSE(panel->cards().empty());
        QWidget* firstCard = panel->cards().front();
        const std::string firstId = firstCard->property("findingId").toString().toStdString();
        firstCard->findChild<QPushButton*>("audit.dismiss")->click();
        QCoreApplication::processEvents();
        EXPECT_TRUE(waitFor([&] {
            for (auto* c : panel->cards())
                if (c->property("findingId").toString().toStdString() == firstId) return false;
            return true;
        }, 5000));
        (void)before;
        const auto out = w.project()->recipe().steps.front().output;
        {
            auto saved = project::readAudit(proj, out);
            ASSERT_TRUE(saved.isOk()) << saved.status().message();
            EXPECT_EQ(saved->dismissed.count(firstId), 1u);
        }

        // Apply: a new dataset version, recorded as a step
        const auto datasets = catalog.list().size();
        QList<QPushButton*> applies;
        for (auto* c : panel->cards())
            if (auto* b = c->findChild<QPushButton*>("audit.apply")) applies << b;
        ASSERT_FALSE(applies.isEmpty());
        QPushButton* apply = nullptr;
        for (auto* b : applies)
            if (!b->text().endsWith(QStringLiteral("…"))) apply = b;  // not the one that opens a dialog
        ASSERT_NE(apply, nullptr);
        const int problemsBefore = w.problems()->count();
        const int audited = w.dataPage()->currentDataset()->id;
        const std::string applied = apply->text().toStdString() + " on " + apply->parentWidget()->property("findingId").toString().toStdString();
        apply->click();
        ASSERT_TRUE(waitFor([&] { return catalog.list().size() == datasets + 1; }, 60000))
            << applied << "; problems " << problemsBefore << " -> " << w.problems()->count() << ": " << [&] {
                   std::string t;
                   if (auto* tree = w.problems()->findChild<QTreeWidget*>())
                       for (int i = 0; i < tree->topLevelItemCount(); ++i) t += tree->topLevelItem(i)->text(3).toStdString() + " | ";
                   return t;
               }();

        // the report has the audit of the dataset shown. Test week T3: the new version becomes the current one
        // a moment after it is added; the test exported the report in between and failed when it was late.
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset() && w.dataPage()->currentDataset()->id == catalog.list().back().id; }, 30000));
        const auto reportHtml = [&]() -> QByteArray {
            const QString report = w.exportReport();
            if (report.isEmpty()) return {};
            if (!waitFor([&] { return QFileInfo::exists(report) && QFileInfo(report).size() > 1000; }, 60000)) return {};
            QFile rf(report);
            if (!waitFor([&] { return rf.isOpen() || rf.open(QIODevice::ReadOnly); }, 30000)) return {};  // still being written
            return rf.readAll();
        };
        QByteArray html = reportHtml();
        EXPECT_TRUE(html.contains("<h2>Data audit</h2>"));
        EXPECT_TRUE(html.contains("No audit has been run on this dataset")) << "the new version is not audited yet";
        ASSERT_TRUE(w.dataPage()->selectDataset(audited));
        html = reportHtml();
        EXPECT_TRUE(html.contains("Data health score"));

        // reopen: the audit of the first version comes back with its dismissal
        w.closeProject();
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value(); }, 60000));
        ASSERT_TRUE(waitFor([&] { return panel->result().has_value(); }, 30000)) << "the saved audit of the replayed import";
        EXPECT_FALSE(panel->scoreText().isEmpty());
    }
}

// AI week part 3 (W3d): Model → Build pipeline…: the advisor's five confirmations, then the card with its
// reasons, a run (worker replaced here), the run saved in the project, and Export as code.
TEST_F(UiFixture, BuildPipelineFromTheMenuRunsSavesAndExports) {
    test::TempDir dir("pipeline-ui");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    std::vector<workers::PipelineJob> runs;
    services.pipelineRunner = [&](const workers::PipelineJob& job, const CancellationToken*) -> Result<workers::PipelineOutcome> {
        runs.push_back(job);
        EXPECT_GT(*queryInt64(*conn, "SELECT count(*) FROM read_parquet(" + sqlPath(job.dataPath) + ")"), 100);
        workers::PipelineOutcome o;
        o.chosen = "linear";
        o.metric = job.card.metrics.front();
        o.holdout = 0.8;
        o.result = QJsonObject{{"metric", QString::fromStdString(o.metric)}, {"higher_is_better", true}, {"chosen", "linear"}, {"holdout_rows", 80},
                               {"holdout", QJsonObject{{QString::fromStdString(o.metric), 0.8}}},
                               {"folds", QJsonArray{QJsonObject{{"shared_rows", 0}}}},
                               {"importances", QJsonArray{QJsonObject{{"input", "speed"}, {"mean", 0.2}}}},
                               {"models", QJsonArray{QJsonObject{{"model", "dummy"}, {"test", QJsonArray{0.5, 0.5}}, {"mean", 0.5}, {"std", 0.0}},
                                                     QJsonObject{{"model", "linear"}, {"test", QJsonArray{0.8, 0.82}}, {"mean", 0.81}, {"std", 0.01}}}}};
        return o;
    };
    const std::filesystem::path csv = dir / "runs.csv";
    std::string text = "ts,machine,speed,load,outcome\n";
    for (int i = 0; i < 400; ++i) {
        char when[32];
        std::snprintf(when, sizeof when, "2024-01-%02d %02d:00:00", 1 + i / 24, i % 24);
        text += std::string(when) + ",M" + std::to_string(i % 4) + "," + std::to_string(10 + 3 * std::sin(i)) + "," + std::to_string(i % 13 + 0.5) + "," +
                ((i * 7) % 5 == 0 ? "bad" : "good") + "\n";
    }
    test::writeText(csv, text);
    const auto proj = dir / "Pipe.edaproj";
    MainWindow w(services);
    ASSERT_TRUE(w.newProject(proj, "Pipe"));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.project()->recipe().steps.size() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    ASSERT_NE(w.findChild<QAction*>("action.model.pipeline"), nullptr);
    ModelAdvisorDialog* dlg = w.openPipelineBuilder();
    ASSERT_NE(dlg, nullptr);
    EXPECT_EQ(dlg->pipelineButton()->text(), "Build pipeline…");
    const auto confirm = [&](int step) { return dlg->findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step)); };
    const auto choose = [&](const char* box, const char* column) {
        auto* combo = dlg->findChild<QComboBox*>(box);
        combo->setCurrentIndex(std::max(0, combo->findData(QString::fromLatin1(column))));
    };
    choose("advisorTarget", "outcome");
    choose("advisorTime", "ts");
    choose("advisorGroup", "");  // changed while the target is still inspected: once cancelled the inspection for good
    for (int step = 1; step <= 5; ++step) {
        ASSERT_TRUE(waitFor([&] { return confirm(step)->isEnabled(); }, 15000)) << step << ": " << dlg->problem().toStdString() << " page " << int(dlg->page());
        confirm(step)->setChecked(true);
        dlg->nextButton()->click();
    }
    ASSERT_EQ(dlg->page(), ModelAdvisorDialog::Inputs);
    EXPECT_FALSE(dlg->nextButton()->isVisible()) << "in pipeline mode the main action is Build pipeline";
    ASSERT_TRUE(waitFor([&] { return dlg->pipelineButton()->isEnabled(); }, 15000)) << dlg->problem().toStdString();
    dlg->pipelineButton()->click();
    PipelineDialog* p = nullptr;
    ASSERT_TRUE(waitFor([&] { return (p = w.findChild<PipelineDialog*>()) != nullptr; }, 5000));
    ASSERT_TRUE(p->card().has_value());
    EXPECT_EQ(p->card()->validation.splitter, "TimeSeriesSplit");
    auto* steps = p->findChild<QTreeWidget*>("pipeline.steps");
    ASSERT_NE(steps, nullptr);
    EXPECT_GE(steps->topLevelItemCount(), 2) << "stages and models";
    // Thorough rebuilds the card with tuning
    p->findChild<QRadioButton*>("pipeline.thorough")->setChecked(true);
    EXPECT_EQ(p->card()->budget, analytics::pipeline::Budget::Thorough);
    ASSERT_TRUE(p->runButton()->isEnabled()) << p->problem().toStdString();
    p->runButton()->click();
    ASSERT_TRUE(waitFor([&] { return p->hasResult(); }, 60000)) << p->problem().toStdString();
    ASSERT_EQ(runs.size(), 1u);
    EXPECT_EQ(runs[0].card.budget, analytics::pipeline::Budget::Thorough);
    EXPECT_TRUE(p->findChild<QLabel*>("pipeline.outcome")->text().contains("Logistic regression")) << "the model by its title";
    EXPECT_EQ(p->findChild<QTableWidget*>("pipeline.scores")->rowCount(), 2);
    // saved in the project
    ASSERT_TRUE(waitFor([&] {
        auto r = project::readPipelineResults(proj);
        return r.isOk() && r->size() == 1;
    }, 5000));
    // Export as code
    QSignalSpy exported(p, &PipelineDialog::exported);
    p->exportTo(QString::fromStdWString((dir / "code").wstring()));
    ASSERT_EQ(exported.count(), 1);
    EXPECT_TRUE(exported.at(0).at(0).toBool()) << exported.at(0).at(1).toString().toStdString();
    for (const char* f : {"run_pipeline.py", "pipeline.ipynb", "pipeline_core.py", "card.json", "data.parquet"})
        EXPECT_TRUE(std::filesystem::exists(dir / "code" / f)) << f;
    p->reject();
    dlg->reject();
    services.pipelineRunner = nullptr;
}

// AI week part 4 (W4d): the Assistant on the audit (Explain a finding, Summarise, What should I do next?)
// and on the pipeline card (Why this model?, Explain step); locked with the reason when it is not installed.
TEST_F(UiFixture, AssistantExplainsTheAuditAndThePipeline) {
    test::TempDir dir("assistant-audit");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    auto fake = std::make_shared<FakeAssistant>();
    const auto audited = [&](MainWindow& w) {
        w.dataPage()->importFiles({QString::fromStdString(checkCsv(dir / "farm.csv"))}, StorageMode::Imported);
        AuditPanel* panel = w.overviewPage()->auditPanel();
        EXPECT_TRUE(waitFor([&] { return w.dataPage()->currentDataset().has_value() && panel->runButton()->isEnabled(); }, 30000));
        panel->runButton()->click();
        EXPECT_TRUE(waitFor([&] { return !w.isAuditRunning() && panel->result().has_value(); }, 120000));
        return panel;
    };
    {  // locked
        services.assistantLockedReason = "the Assistant is not installed (test).";
        MainWindow w(services);
        AuditPanel* panel = audited(w);
        auto* sum = panel->findChild<QPushButton*>("audit.summary");
        ASSERT_NE(sum, nullptr);
        EXPECT_FALSE(sum->isEnabled());
        EXPECT_TRUE(sum->toolTip().contains("not installed (test)")) << sum->toolTip().toStdString();
        ASSERT_FALSE(panel->cards().empty());
        auto* explain = panel->cards().front()->findChild<QPushButton*>("audit.explain");
        ASSERT_NE(explain, nullptr);
        EXPECT_FALSE(explain->isEnabled());
    }
    services.assistant = fake;
    {
        MainWindow w(services);
        AuditPanel* panel = audited(w);
        ASSERT_FALSE(panel->cards().empty());
        const std::string first = panel->cards().front()->property("findingId").toString().toStdString();
        panel->cards().front()->findChild<QPushButton*>("audit.explain")->click();
        ASSERT_TRUE(waitFor([&] { return !panel->answerText(first).isEmpty(); }, 15000));
        EXPECT_TRUE(panel->answerText(first).contains("[severity]")) << panel->answerText(first).toStdString();
        // W4d P3: shown under an "Assistant" heading, without the [field] markers
        QWidget* answered = panel->cards().front();
        QLabel* shown = answered->findChild<QLabel*>("suggestionExplanation");
        ASSERT_NE(shown, nullptr);
        EXPECT_FALSE(shown->text().contains('[')) << shown->text().toStdString();
        bool heading = false;
        for (auto* l : answered->findChildren<QLabel*>("sectionHeader")) heading = heading || l->text() == "Assistant";
        EXPECT_TRUE(heading);
        panel->findChild<QPushButton*>("audit.summary")->click();
        ASSERT_TRUE(waitFor([&] { return !panel->answerText("summary").isEmpty(); }, 15000));
        EXPECT_TRUE(panel->answerText("summary").contains(panel->scoreText().section(' ', 0, 0) + " [health_score]"))
            << "the score the panel shows: " << panel->answerText("summary").toStdString();
        panel->findChild<QPushButton*>("audit.next")->click();
        ASSERT_TRUE(waitFor([&] { return !panel->answerText("next").isEmpty(); }, 15000));
        // the answers stay when the cards are rebuilt, and go with a new audit
        panel->setDismissed("no-such-id", false);
        EXPECT_FALSE(panel->answerText(first).isEmpty());
        panel->runButton()->click();
        ASSERT_TRUE(waitFor([&] { return !w.isAuditRunning() && panel->result().has_value(); }, 120000));
        EXPECT_TRUE(panel->answerText("summary").isEmpty());
    }
    // the pipeline card
    services.pipelineRunner = [](const workers::PipelineJob& job, const CancellationToken*) -> Result<workers::PipelineOutcome> {
        workers::PipelineOutcome o;
        o.chosen = "linear";
        o.metric = job.card.metrics.front();
        o.result = QJsonObject{{"metric", QString::fromStdString(o.metric)}, {"higher_is_better", true}, {"chosen", "linear"}, {"holdout_rows", 80},
                               {"holdout", QJsonObject{{QString::fromStdString(o.metric), 0.8}}},
                               {"models", QJsonArray{QJsonObject{{"model", "dummy"}, {"mean", 0.5}, {"std", 0.0}}, QJsonObject{{"model", "linear"}, {"mean", 0.81}, {"std", 0.01}}}}};
        return o;
    };
    const auto t = catalog.createDerived(*conn, DatasetInfo{}, "customers", data::samples::sampleSql(data::samples::Sample::Customers));
    ASSERT_TRUE(t.isOk());
    analytics::AdvisorPlan plan{"outcome", analytics::ModelTask::Classification, "signup_date", "", 5, {}};
    for (auto c : analytics::kConfirmations) plan.confirmed.insert(c);
    auto facts = analytics::inspectInputs(*conn, *t, data::rules::detectRoles(*t), plan);
    ASSERT_TRUE(facts.isOk());
    analytics::pipeline::Request rq;
    rq.plan = plan;
    rq.facts = *facts;
    for (const auto& i : facts->inputs)
        if (i.proposed) rq.chosen.push_back(i.column);
    PipelineDialog dlg(services, *t, rq);
    EXPECT_FALSE(dlg.whyButton()->isEnabled()) << "before a run there is no chosen model";
    EXPECT_FALSE(dlg.explainStepButton()->isEnabled()) << "no step selected";
    auto* steps = dlg.findChild<QTreeWidget*>("pipeline.steps");
    ASSERT_GT(steps->topLevelItemCount(), 0);
    ASSERT_GT(steps->topLevelItem(0)->childCount(), 0);
    steps->setCurrentItem(steps->topLevelItem(0)->child(0));
    ASSERT_TRUE(dlg.explainStepButton()->isEnabled());
    dlg.explainStepButton()->click();
    ASSERT_TRUE(waitFor([&] { return !dlg.answerText().isEmpty(); }, 15000));
    EXPECT_TRUE(dlg.answerText().contains("[step]")) << dlg.answerText().toStdString();
    dlg.runButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg.hasResult() && dlg.whyButton()->isEnabled(); }, 60000));
    dlg.whyButton()->click();
    ASSERT_TRUE(waitFor([&] { return dlg.answerText().contains("[chosen]"); }, 15000)) << dlg.answerText().toStdString();
    services.pipelineRunner = nullptr;
    services.assistant = nullptr;
    services.assistantLockedReason.clear();
}

// AI week part 5: Help (offline): keyword search without the AI pack; by meaning, with an answer that cites
// its sections, with the AI pack and the Assistant; "I don't know" with every page when nothing matches.
TEST_F(UiFixture, HelpAnswersFromItsPagesOffline) {
    test::TempDir dir("help-ui");
    services.workspaceDir = dir.path();
    services.layoutFile = dir / "cfg" / "layout.ini";
    {  // no AI pack, no Assistant: keywords
        HelpDialog dlg(services);
        EXPECT_TRUE(dlg.modeText().contains("keywords")) << dlg.modeText().toStdString();
        EXPECT_EQ(dlg.resultIds().size(), 12) << "every page to browse (next track N2 added compare.md)";
        dlg.ask("how do I merge two files?");
        ASSERT_FALSE(dlg.resultIds().isEmpty());
        EXPECT_TRUE(dlg.resultIds().front().startsWith("combine#")) << dlg.resultIds().front().toStdString();
        EXPECT_EQ(dlg.shownSectionId(), dlg.resultIds().front());
        EXPECT_TRUE(dlg.answerText().isEmpty()) << "no Assistant: no sentences";
        dlg.ask("zebra quantum");
        EXPECT_TRUE(dlg.answerText().startsWith("I don't know")) << dlg.answerText().toStdString();
        EXPECT_EQ(dlg.resultIds().size(), 12);
    }
    std::vector<std::string> asked;
    services.helpSearchRunner = [&](const workers::HelpSearchJob& job, const CancellationToken*) -> Result<std::vector<workers::HelpSearchHit>> {
        asked.push_back(job.query);
        EXPECT_GE(job.sections.size(), 40u);
        if (job.query.find("France") != std::string::npos) return std::vector<workers::HelpSearchHit>{{"statistics#save-the-results", 0.05}};
        return std::vector<workers::HelpSearchHit>{{"combine#merge-two-files-by-a-key-join", 0.55}, {"import#several-files-as-one-dataset", 0.5},
                                                   {"clean#clean-a-column", 0.1}};
    };
    services.assistant = std::make_shared<FakeAssistant>();
    {
        HelpDialog dlg(services);
        EXPECT_TRUE(dlg.modeText().contains("by meaning")) << dlg.modeText().toStdString();
        dlg.ask("how do I merge two files?");
        ASSERT_TRUE(waitFor([&] { return !dlg.isBusy() && !dlg.answerText().isEmpty(); }, 15000));
        EXPECT_TRUE(dlg.answerText().contains("Join datasets")) << dlg.answerText().toStdString();
        EXPECT_EQ(dlg.resultIds(), (QStringList{"combine#merge-two-files-by-a-key-join", "import#several-files-as-one-dataset"}))
            << "a section below the threshold is left out";
        auto* source = dlg.findChild<QPushButton*>("help.source");
        ASSERT_NE(source, nullptr);
        dlg.showSection("clean#clean-a-column");
        source->click();
        EXPECT_EQ(dlg.shownSectionId(), "combine#merge-two-files-by-a-key-join") << "a source opens its section";
        dlg.ask("what is the capital of France");
        ASSERT_TRUE(waitFor([&] { return !dlg.isBusy(); }, 15000));
        EXPECT_TRUE(dlg.answerText().startsWith("I don't know")) << dlg.answerText().toStdString();
        EXPECT_EQ(dlg.resultIds().size(), 12);
        EXPECT_EQ(asked.size(), 2u);
    }
    {
        MainWindow w(services);
        auto* a = w.findChild<QAction*>("action.help");
        ASSERT_NE(a, nullptr);
        EXPECT_EQ(a->shortcut(), QKeySequence(QKeySequence::HelpContents));
    }
    services.helpSearchRunner = nullptr;
    services.assistant = nullptr;
}

// v1.1 D: the dashboard file is read strictly: a tile or filter that does not fit the dataset is left out
// and counted; tiles never overlap; KPI cards go on top.
TEST(Dashboard, RoundTripsAndReadsStrictly) {
    data::DatasetInfo ds;
    ds.id = 1;
    ds.name = "shops";
    ds.columns = {{"day", "DATE"}, {"shop", "VARCHAR"}, {"sales", "DOUBLE"}};
    Dashboard d;
    d.dataset = "shops";
    DashboardPage p;
    p.name = "Overview";
    DashboardTile kpi;
    kpi.spec.kind = data::charts::GalleryKind::Kpi;
    kpi.w = 3, kpi.h = 2;
    DashboardTile col;
    col.spec.kind = data::charts::GalleryKind::Column;
    col.spec.x = "shop", col.spec.measures = {"sales"}, col.spec.agg = "avg", col.spec.topN = 5, col.spec.sort = "name";
    col.w = 6, col.h = 4;
    col.note = "why";
    placeTile(p, kpi);
    p.tiles.push_back(kpi);
    placeTile(p, col);
    EXPECT_EQ(col.y, 2) << "under the KPI band";
    p.tiles.push_back(col);
    DashboardTile kpi2 = kpi;
    placeTile(p, kpi2);
    EXPECT_EQ(kpi2.y, 0) << "a second KPI card stays on top";
    EXPECT_EQ(kpi2.x, 3);
    DashboardTile sl;
    sl.kind = DashboardTile::Kind::Slicer;
    sl.column = "shop";
    p.tiles.push_back(sl);  // at 0,0 on purpose: it is moved out of the way on read
    p.filter.values.push_back({"shop", "", {"s1", "s2"}});
    p.filter.ranges.push_back({"sales", false, 10, 12});
    d.pages.push_back(p);
    d.pages.push_back({"Second", {}, {}});
    d.current = 1;
    const QJsonObject o = toJson(d);
    int skipped = -1;
    auto back = dashboardFromJson(o, ds, &skipped);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(skipped, 0);
    ASSERT_EQ(back->pages.size(), 2u);
    EXPECT_EQ(back->current, 1);
    const auto& bp = back->pages[0];
    ASSERT_EQ(bp.tiles.size(), 3u);
    EXPECT_EQ(bp.tiles[1].spec.x, "shop");
    EXPECT_EQ(bp.tiles[1].spec.agg, "avg");
    EXPECT_EQ(bp.tiles[1].spec.topN, 5);
    EXPECT_EQ(bp.tiles[1].spec.sort, "name");
    EXPECT_EQ(bp.tiles[1].note, "why");
    EXPECT_EQ(bp.tiles[2].column, "shop");
    for (std::size_t i = 0; i < bp.tiles.size(); ++i)
        for (std::size_t j = i + 1; j < bp.tiles.size(); ++j) EXPECT_FALSE(overlaps(bp.tiles[i], bp.tiles[j])) << i << " " << j;
    EXPECT_EQ(data::charts::whereSql(bp.filter), data::charts::whereSql(p.filter));
    // tampered: an unknown column, a tile off the grid, a measure that is text, a coordinate that is text,
    // a bad filter kind, a range that is not a number
    QJsonObject bad = o;
    QJsonArray pages = bad["pages"].toArray();
    QJsonObject p0 = pages[0].toObject();
    QJsonArray tiles = p0["tiles"].toArray();
    QJsonObject t = tiles[2].toObject();
    t["column"] = "secret";
    tiles[2] = t;
    QJsonObject off = tiles[0].toObject();
    off["x"] = 11;
    off["w"] = 3;
    tiles.append(off);
    QJsonObject textMeasure = tiles[1].toObject();
    QJsonObject spec = textMeasure["spec"].toObject();
    spec["measures"] = QJsonArray{"shop"};
    textMeasure["spec"] = spec;
    tiles.append(textMeasure);
    tiles.append(QJsonObject{{"x", "0"}, {"y", 0}, {"w", 1}, {"h", 1}, {"type", "slicer"}, {"column", "shop"}});
    p0["tiles"] = tiles;
    QJsonObject f = p0["filter"].toObject();
    QJsonArray vals = f["values"].toArray();
    vals.append(QJsonObject{{"column", "shop"}, {"kind", "1; DROP TABLE x"}, {"values", QJsonArray{"a"}}});
    f["values"] = vals;
    QJsonArray ranges = f["ranges"].toArray();
    ranges.append(QJsonObject{{"column", "sales"}, {"time", false}, {"lo", 5}, {"hi", "x"}});
    f["ranges"] = ranges;
    p0["filter"] = f;
    pages[0] = p0;
    bad["pages"] = pages;
    back = dashboardFromJson(bad, ds, &skipped);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(skipped, 6);
    EXPECT_EQ(back->pages[0].tiles.size(), 2u);
    EXPECT_EQ(back->pages[0].filter.values.size(), 1u);
    EXPECT_EQ(back->pages[0].filter.ranges.size(), 1u);
    QJsonObject v2 = o;
    v2["version"] = 2;
    EXPECT_FALSE(dashboardFromJson(v2, ds).has_value());
    // a moved tile pushes the tiles it covers down
    DashboardPage q;
    DashboardTile a, b;
    a.x = 0, a.y = 0, a.w = 6, a.h = 4;
    b.x = 6, b.y = 0, b.w = 6, b.h = 4;
    q.tiles = {a, b};
    q.tiles[0].x = 4;
    resolveOverlaps(q, 0);
    EXPECT_EQ(q.tiles[1].y, 4);
    EXPECT_FALSE(overlaps(q.tiles[0], q.tiles[1]));
}

// v1.1 D: Explore as a dashboard: tiles that snap to the grid, pages with their own filters, saved with the
// project, exported as PNG and PDF and put in the report; Auto dashboard with one Assistant line per tile.
TEST_F(UiFixture, DashboardPagesTilesAndAutoDashboard) {
    test::TempDir dir("dashboard");
    services.layoutFile = dir / "layout.ini";
    services.workspaceDir = dir.path();
    auto fake = std::make_shared<FakeAssistant>();
    services.assistant = fake;
    const auto proj = dir / "Shops.edaproj";
    std::string text = "day,shop,sales\n";
    for (int i = 0; i < 120; ++i) text += "2026-01-" + std::to_string(10 + i % 18) + ",s" + std::to_string(i % 4) + "," + std::to_string(10 + i % 7) + "\n";
    test::writeText(dir / "shops.csv", text);
    const auto tilesOf = [](DashboardView* dash) -> const std::vector<DashboardTile>& {
        return dash->dashboard().pages[std::size_t(dash->currentPage())].tiles;
    };
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Shops"));
        w.dataPage()->importFiles({QString::fromStdU16String((dir / "shops.csv").u16string())}, StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
        ExplorePage* ex = w.explorePage();
        w.workspace()->setCurrentWidget(ex);
        ex->findChild<QPushButton*>("explore.view.dashboard")->click();
        DashboardView* dash = ex->dashboard();
        ASSERT_TRUE(dash->isVisible());
        EXPECT_FALSE(ex->galleryButton()->isVisible()) << "the dashboard has its own + Chart";
        EXPECT_TRUE(dash->findChild<EmptyState*>()->isVisible()) << "an empty page says what to do";
        // Auto dashboard: 4 to 6 tiles from the column roles, KPI cards on top, one reason each
        dash->findChild<QPushButton*>("dashboard.auto")->click();
        ASSERT_GE(dash->tileViews().size(), 4u);
        ASSERT_LE(dash->tileViews().size(), 6u);
        EXPECT_EQ(dash->dashboard().pages[std::size_t(dash->currentPage())].name, "Overview");
        int kpiBottom = 0, othersTop = 1000;
        for (const auto& t : tilesOf(dash)) {
            EXPECT_FALSE(t.note.empty());
            if (t.isKpi()) kpiBottom = std::max(kpiBottom, t.y + t.h);
            else othersTop = std::min(othersTop, t.y);
        }
        EXPECT_GE(othersTop, kpiBottom) << "KPI cards on top";
        int bandWidth = 0;  // final night O2: the KPI cards share the whole top band, no empty columns at its end
        for (const auto& t : tilesOf(dash))
            if (t.isKpi() && t.y == 0) bandWidth += t.w;
        EXPECT_EQ(bandWidth, kDashColumns);
        EXPECT_TRUE(std::any_of(tilesOf(dash).begin(), tilesOf(dash).end(), [](const DashboardTile& t) { return t.kind == DashboardTile::Kind::Slicer; }));
        // the Assistant adds one checked line per chart tile
        ASSERT_TRUE(waitFor([&] {
            return std::all_of(tilesOf(dash).begin(), tilesOf(dash).end(), [](const DashboardTile& t) {
                return t.kind == DashboardTile::Kind::Slicer || t.note.find("Assistant: The chart shows") != std::string::npos;
            });
        }, 30000));
        EXPECT_EQ(tilesOf(dash)[0].note.find('['), std::string::npos) << "citations stay in Explain";
        // cross-filter: the slicer filters every tile of the page
        SlicerView* slicer = nullptr;
        GalleryChart* rowsKpi = nullptr;
        for (ChartView* v : dash->tileViews()) {
            if (auto* s = qobject_cast<SlicerView*>(v)) slicer = s;
            if (auto* g = qobject_cast<GalleryChart*>(v); g && !rowsKpi && g->spec().kind == data::charts::GalleryKind::Kpi) rowsKpi = g;
        }
        ASSERT_NE(slicer, nullptr);
        ASSERT_NE(rowsKpi, nullptr);
        ASSERT_TRUE(waitFor([&] { return !slicer->isBusy() && slicer->list()->count() == 4 && !rowsKpi->isBusy() && rowsKpi->renders() > 0; }, 20000));
        // a slicer tile with few values is no taller than its list needs (I audit P3): less than a grid row empty
        QCoreApplication::processEvents();
        EXPECT_LT(slicer->list()->viewport()->height() - 4 * slicer->list()->sizeHintForRow(0), 88);
        slicer->list()->item(0)->setCheckState(Qt::Checked);
        ASSERT_TRUE(waitFor([&] { return !rowsKpi->isBusy() && rowsKpi->table().total == 30.0; }, 20000)) << rowsKpi->table().total;
        // move and resize snap to the grid; the tile pushed aside moves down
        const std::size_t last = dash->tileViews().size() - 1;
        dash->moveTile(last, 0, 0);
        for (std::size_t i = 0; i < tilesOf(dash).size(); ++i)
            for (std::size_t j = i + 1; j < tilesOf(dash).size(); ++j) EXPECT_FALSE(overlaps(tilesOf(dash)[i], tilesOf(dash)[j])) << i << " " << j;
        dash->resizeTile(last, 5, 3);
        EXPECT_EQ(tilesOf(dash)[last].w, 5);
        EXPECT_GT(dash->tileRect(last).width(), 4 * dash->canvas()->width() / 12);
        // a drag of the title bar ends on a grid cell
        auto* handle = dash->tileViews()[0]->parentWidget()->findChild<QLabel*>("dashboardTileTitle");
        ASSERT_NE(handle, nullptr);
        const int x0 = tilesOf(dash)[0].x;
        const QPointF from = handle->mapToGlobal(QPointF(5, 5));
        const double cell = dash->canvas()->width() / 12.0;
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(handle, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(5, 5), from + QPointF(2.2 * cell, 0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(handle, &release);
        const int x1 = std::min(x0 + 2, kDashColumns - tilesOf(dash)[0].w);
        EXPECT_EQ(tilesOf(dash)[0].x, x1) << "snapped to the nearest cell";
        // the keyboard path: arrows on the focused title move the tile, Shift+arrows resize it
        auto* title0 = dash->tileViews()[0]->parentWidget()->findChild<QLabel*>("dashboardTileTitle");
        EXPECT_EQ(title0->focusPolicy(), Qt::TabFocus);
        QTest::keyClick(title0, Qt::Key_Left);
        EXPECT_EQ(tilesOf(dash)[0].x, x1 - 1);
        const int w0 = tilesOf(dash)[0].w;
        QTest::keyClick(title0, Qt::Key_Right, Qt::ShiftModifier);
        EXPECT_EQ(tilesOf(dash)[0].w, w0 + 1);
        for (std::size_t i = 0; i < tilesOf(dash).size(); ++i)
            for (std::size_t j = i + 1; j < tilesOf(dash).size(); ++j) EXPECT_FALSE(overlaps(tilesOf(dash)[i], tilesOf(dash)[j])) << i << " " << j;
        QTest::keyClick(title0, Qt::Key_Right);
        // final night O2: a removed tile comes back with Undo or Ctrl+Z, in its place
        {
            const std::vector<DashboardTile> before = tilesOf(dash);
            auto* undoBar = dash->findChild<QWidget*>("dashboardUndoBar");
            ASSERT_NE(undoBar, nullptr);
            EXPECT_FALSE(undoBar->isVisible());
            dash->tileViews()[1]->parentWidget()->findChild<QToolButton*>("dashboardTileRemove")->click();
            EXPECT_EQ(tilesOf(dash).size(), before.size() - 1);
            EXPECT_TRUE(undoBar->isVisible());
            EXPECT_TRUE(dash->findChild<QLabel*>("dashboardUndoLabel")->text().startsWith("Tile removed · "));
            dash->findChild<QPushButton*>("dashboard.undo")->click();
            ASSERT_EQ(tilesOf(dash).size(), before.size());
            EXPECT_EQ(tilesOf(dash)[1].x, before[1].x);
            EXPECT_EQ(tilesOf(dash)[1].y, before[1].y);
            EXPECT_EQ(tilesOf(dash)[1].note, before[1].note);
            EXPECT_FALSE(undoBar->isVisible());
            EXPECT_FALSE(dash->undoRemoveTile()) << "nothing more to undo";
            QShortcut* undoKey = nullptr;
            for (auto* sc : dash->findChildren<QShortcut*>())
                if (sc->key() == QKeySequence(QKeySequence::Undo)) undoKey = sc;
            ASSERT_NE(undoKey, nullptr) << "Ctrl+Z";
            dash->removeTile(1);
            QMetaObject::invokeMethod(undoKey, "activated");
            EXPECT_EQ(tilesOf(dash).size(), before.size());
        }
        // a second page has its own filters
        const int first = dash->currentPage();
        const int second = dash->addPage("Details");
        EXPECT_TRUE(w.selection()->isEmpty()) << "a new page starts without filters";
        dash->addChartTile(data::charts::GallerySpec{rowsKpi->spec()});
        dash->setCurrentPage(first);
        EXPECT_EQ(w.selection()->picked("shop", "").size(), 1u) << "the first page's slicer pick comes back";
        dash->setCurrentPage(second);
        EXPECT_TRUE(w.selection()->isEmpty());
        dash->setCurrentPage(first);
        // export the page
        for (ChartView* v : dash->tileViews()) ASSERT_TRUE(waitFor([&] { return !v->isBusy() && v->renders() > 0; }, 20000));
        const QString png = QString::fromStdU16String((dir / "page.png").u16string());
        const QString pdf = QString::fromStdU16String((dir / "page.pdf").u16string());
        ASSERT_TRUE(dash->exportPage(png));
        ASSERT_TRUE(dash->exportPage(pdf));
        EXPECT_GT(QImage(png).width(), 600);
        EXPECT_GT(std::filesystem::file_size(dir / "page.pdf"), 1000u);
        // and into the report
        const std::filesystem::path html = w.exportReport().toStdU16String();
        ASSERT_FALSE(html.empty());
        auto rpdf = html;
        rpdf.replace_extension(".pdf");
        ASSERT_TRUE(waitFor([&] { return std::filesystem::exists(rpdf) && std::filesystem::file_size(rpdf) > 1000; }, 60000));
        EXPECT_NE(test::readBinary(html).find("Dashboard: Overview"), std::string::npos);
        w.closeProject();
    }
    // reopened: the pages, tiles, notes and filters come back
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset().has_value(); }, 30000));
        ExplorePage* ex = w.explorePage();
        w.workspace()->setCurrentWidget(ex);
        ex->showDashboard(true);
        DashboardView* dash = ex->dashboard();
        ASSERT_EQ(dash->dashboard().pages.size(), 2u);
        EXPECT_EQ(dash->dashboard().pages[0].name, "Overview");
        EXPECT_EQ(dash->dashboard().pages[1].tiles.size(), 1u);
        EXPECT_NE(dash->dashboard().pages[0].tiles[0].note.find("Assistant: "), std::string::npos);
        EXPECT_EQ(dash->lastSkipped(), 0);
        EXPECT_EQ(w.selection()->picked("shop", "").size(), 1u) << "the page's filter is applied";
        // Charts view: the chart tabs are back
        ex->showDashboard(false);
        EXPECT_FALSE(dash->isVisible());
        EXPECT_TRUE(ex->galleryButton()->isVisible());
    }
    services.assistant = nullptr;
}

// v1.2 U7: Ask Assistant reaches the Discover tools: the sentence opens the tool with its choices filled in
// (nothing runs until the user confirms there); other questions stay questions. Text > Try with sample documents.
TEST_F(UiFixture, AskAssistantOpensDiscoverToolsWithTheChoicesFilledIn) {
    test::TempDir dir("ask-discover");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "id,flow,pressure,temp,note\n";
    const char* notes[] = {"pump noise at start", "valve leak near the inlet", "filter changed"};
    for (int i = 0; i < 150; ++i) {
        const int g = i % 4;
        text += std::to_string(1000 + i) + "," + std::to_string(g * 30 + std::sin(i * 1.3)) + "," + std::to_string((g % 2) * 30 + std::cos(i * 0.7)) + "," +
                std::to_string(20 + std::sin(i * 2.1)) + "," + notes[i % 3] + "\n";
    }
    test::writeText(csv, text);
    services.assistant = std::make_shared<FakeAssistant>();
    MainWindow w(services);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "P.edaproj", "P"));
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1 && w.dataPage()->currentDataset().has_value(); }, 30000));
    AssistantPanel* a = w.assistantPanel();
    ASSERT_NE(a, nullptr);

    a->questionEdit()->setText("Cluster these rows into 4 groups by flow and pressure");
    a->ask();
    EXPECT_FALSE(a->busy()) << "a Discover task asks no query";
    EXPECT_TRUE(a->entries().empty());
    ASSERT_TRUE(a->suggestionCard()->isVisibleTo(a));
    EXPECT_TRUE(a->suggestionText()->text().contains("Clusters (k = 4) on flow, pressure")) << a->suggestionText()->text().toStdString();
    EXPECT_EQ(a->suggestionButton()->text(), "Open the dialog…");
    a->suggestionButton()->click();
    EXPECT_FALSE(a->suggestionCard()->isVisibleTo(a));
    ClusterDialog* clusters = w.findChild<ClusterDialog*>();
    ASSERT_NE(clusters, nullptr);
    QStringList checked;
    for (int i = 0; i < clusters->columnList()->count(); ++i)
        if (clusters->columnList()->item(i)->checkState() == Qt::Checked) checked << clusters->columnList()->item(i)->text();
    EXPECT_EQ(checked, (QStringList{"flow", "pressure"}));
    ASSERT_TRUE(waitFor([&] { return clusters->ready(); }, 30000)) << clusters->problem().toStdString();
    EXPECT_EQ(clusters->kBox()->value(), 4) << "the asked-for k, not the proposed one";
    EXPECT_EQ(w.dataPage()->datasetCount(), 1) << "nothing added before the user confirms";
    clusters->reject();
    QCoreApplication::processEvents();

    a->questionEdit()->setText("Find the unusual rows, the top 2% by Mahalanobis");
    a->ask();
    ASSERT_TRUE(a->suggestionCard()->isVisibleTo(a));
    a->suggestionButton()->click();
    AnomalyDialog* anomalies = w.findChild<AnomalyDialog*>();
    ASSERT_NE(anomalies, nullptr);
    EXPECT_DOUBLE_EQ(anomalies->shareBox()->value(), 2.0);
    EXPECT_TRUE(anomalies->methodBox()->currentText().startsWith("Mahalanobis")) << anomalies->methodBox()->currentText().toStdString();
    anomalies->reject();
    QCoreApplication::processEvents();

    a->questionEdit()->setText("find rows similar to 'pump noise' in note");
    a->ask();
    ASSERT_TRUE(a->suggestionCard()->isVisibleTo(a));
    EXPECT_EQ(a->suggestionButton()->text(), "Open in Discover");
    a->suggestionButton()->click();
    DiscoverPage* d = w.discoverPage();
    EXPECT_EQ(d->tabs()->currentWidget(), d->text());
    EXPECT_EQ(d->text()->columnBox()->currentText(), "note");
    EXPECT_EQ(d->text()->sections()->currentIndex(), 1);
    EXPECT_EQ(d->text()->searchEdit()->text(), "pump noise");

    // An ordinary question stays a question for Ask.
    a->questionEdit()->setText("average flow by note");
    a->ask();
    EXPECT_FALSE(a->suggestionCard()->isVisibleTo(a));
    ASSERT_TRUE(waitFor([&] { return !a->busy(); }, 30000));
    EXPECT_EQ(a->entries().size(), 1u);

    // Text > Try with sample documents: three documents read as chunks, shown in the Text tab.
    ASSERT_NE(d->text()->documentsSampleLink(), nullptr);
    d->text()->documentsSampleLink()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2 && w.dataPage()->currentDataset() &&
                                     w.dataPage()->currentDataset()->name == "sample_documents"; }, 30000));
    const auto docs = *w.dataPage()->currentDataset();
    EXPECT_EQ(*queryString(*conn, "SELECT count(DISTINCT document)::VARCHAR || ' ' || bool_and(section IS NOT NULL)::VARCHAR FROM " + docs.relation), "3 true");
    ASSERT_TRUE(waitFor([&] { return w.discoverPage()->tabs()->currentWidget() == w.discoverPage()->text(); }));
    EXPECT_EQ(w.discoverPage()->text()->columnBox()->currentText(), "text");
}

// v1.5 Z1b: the long-job dialog offers what applies and preselects the best choice; the Jobs list shows a pause.
TEST(LongJobDialog, PreselectsTheBestChoiceAndOffersOnlyWhatApplies) {
    constexpr std::uint64_t G = 1024ull * 1024ull * 1024ull;
    plan::Machine laptop;
    laptop.threads = 2, laptop.memoryLimitBytes = 3 * G, laptop.spillFreeBytes = 100 * G, laptop.spillDisk = DiskKind::Hdd;
    const plan::Shape parquet{100000000, 8, 2000000, false};
    const plan::Estimate e = plan::estimate(plan::Op::Audit, parquet, laptop);
    {
        ui::LongJobDialog dlg("The audit", e, parquet, laptop, 10000000);
        EXPECT_EQ(dlg.choice(), plan::Choice::Background);
        EXPECT_NE(dlg.findChild<QRadioButton*>("longJob.quick"), nullptr);
        EXPECT_NE(dlg.findChild<QRadioButton*>("longJob.smaller"), nullptr);
        EXPECT_EQ(dlg.findChild<QRadioButton*>("longJob.convert"), nullptr);  // not a text file
        EXPECT_EQ(dlg.dontAskUnderMinutes(), 0);
        auto* dontAsk = dlg.findChild<QCheckBox*>("longJob.dontAsk");
        ASSERT_NE(dontAsk, nullptr);
        dontAsk->setChecked(true);
        EXPECT_EQ(dlg.dontAskUnderMinutes(), 10);
        dlg.findChild<QRadioButton*>("longJob.quick")->setChecked(true);
        EXPECT_EQ(dlg.choice(), plan::Choice::Quick);
    }
    {  // on battery with a CSV read in place: quick preselected, Convert offered, the warning shown
        plan::Machine battery = laptop;
        battery.power.onBattery = true, battery.power.batteryPercent = 30;
        const plan::Shape csv{100000000, 8, 2000000, true};
        ui::LongJobDialog dlg("The audit", plan::estimate(plan::Op::Audit, csv, battery), csv, battery, 10000000);
        EXPECT_EQ(dlg.choice(), plan::Choice::Quick);
        EXPECT_NE(dlg.findChild<QRadioButton*>("longJob.convert"), nullptr);
        bool warned = false;
        for (auto* l : dlg.findChildren<QLabel*>()) warned |= l->property("severity").toString() == "warning" && l->text().contains("30 %");
        EXPECT_TRUE(warned);
    }
    EXPECT_EQ(ui::smallerRowsFor(100000000, 500000), 10000000u);
    EXPECT_EQ(ui::smallerRowsFor(2000000, 500000), 500000u);

    ui::JobListModel jobs;
    JobSnapshot s;
    s.id = 7, s.state = JobState::Running, s.paused = true, s.runMs = 20000, s.progress.fraction = 0.25;
    jobs.upsert(s);
    EXPECT_EQ(jobs.index(0, ui::JobListModel::State).data().toString(), "Paused");
    s.paused = false;
    jobs.upsert(s);
    EXPECT_TRUE(jobs.index(0, ui::JobListModel::Time).data().toString().contains("about 60 s left")) << jobs.index(0, ui::JobListModel::Time).data().toString().toStdString();
}

// v1.5 Z2: a quick check of a random sample is marked ≈, its Show rows / Apply act on the whole dataset, and
// Check data then replaces it with the exact checks.
TEST_F(UiFixture, QuickChecksOfASampleAreMarkedAndActOnAllRows) {
    test::TempDir dir("quick-checks");
    services.layoutFile = dir / "cfg" / "layout.ini";
    services.workspaceDir = dir.path();
    const std::filesystem::path csv = dir / "plant.csv";
    std::string text = "id,temp_c\n";
    for (int i = 0; i < 4000; ++i) text += std::to_string(i) + "," + (i % 10 == 0 ? std::string("-9999") : std::to_string(20 + i % 7)) + "\n";
    test::writeText(csv, text);
    MainWindow w(services);
    ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(csv.wstring()), StorageMode::Imported);
    ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }));
    wiz->accept();
    SuggestionsPanel* panel = w.suggestions();
    ASSERT_TRUE(waitFor([&] { return panel->hasResults() && !panel->isBusy(); }, 30000));
    EXPECT_EQ(panel->sampledRows(), 0u);  // small: the exact checks ran by themselves

    panel->runChecks(1000);
    ASSERT_TRUE(waitFor([&] { return panel->sampledRows() == 1000u && !panel->isBusy(); }, 30000));
    bool marked = false;
    for (auto* l : panel->findChildren<QLabel*>()) marked |= l->text().contains(QString::fromUtf8("≈ from a random sample of 1,000 rows"));
    EXPECT_TRUE(marked);
    const data::rules::Suggestion* sentinel = nullptr;
    for (const auto& sg : panel->suggestions())
        if (sg.kind == "sentinel_values") sentinel = &sg;
    ASSERT_NE(sentinel, nullptr);
    EXPECT_EQ(sentinel->predicate.find("checks_quick_sample"), std::string::npos) << sentinel->predicate;
    {  // Show rows / Apply use the predicate on the whole dataset: it selects all 400 sentinel rows there
        auto fresh = data::Connection::connect(services.database);
        ASSERT_TRUE(fresh.isOk());
        EXPECT_EQ(*queryInt64(*fresh, "SELECT count(*) FROM " + w.dataPage()->currentDataset()->relation + " WHERE " + sentinel->predicate), 400)
            << sentinel->predicate;
    }
    EXPECT_LT(sentinel->rowsAffected, 400u);  // counted in the sample

    panel->runChecks();
    ASSERT_TRUE(waitFor([&] { return panel->sampledRows() == 0u && !panel->isBusy() && panel->hasResults(); }, 30000));
    for (const auto& sg : panel->suggestions())
        if (sg.kind == "sentinel_values") EXPECT_EQ(sg.rowsAffected, 400u);
}

// v1.5 L2: Explore > Answer with AI off: the roles are detected and confirmed once (saved), a question runs the
// rule plan on all rows and shows the cited answer with a fixed chart per result, a vague word asks with one
// button per choice, Auto insights runs without a model, Explain technically adds the notes, and Add to report
// gives the entry the report renders as "Answers".
TEST_F(UiFixture, AnswerPageAnswersAsksAndAddsToReport) {
    using data::samples::Sample;
    auto ds = catalog.createDerived(*conn, DatasetInfo{}, data::samples::fileStem(Sample::RetailSales), data::samples::sampleSql(Sample::RetailSales));
    ASSERT_TRUE(ds.isOk()) << ds.status().toString();
    SelectionModel selection;
    AnswerPage page(services, &selection);
    page.resize(1100, 800);
    page.show();
    EXPECT_FALSE(page.answerButton()->isEnabled()) << "no dataset: nothing to ask";
    EXPECT_NE(page.findChild<QPushButton*>("answer.sample.sample_student_results"), nullptr) << "the seven samples are offered";
    page.setDataset(*ds);
    ASSERT_TRUE(waitFor([&] { return page.roles().has_value(); }, 30000));
    EXPECT_FALSE(page.roles()->confirmed);
    EXPECT_TRUE(page.rolesBanner()->isVisible()) << "the roles are checked once per dataset";
    QString savedFor, savedJson;
    QObject::connect(&page, &AnswerPage::rolesConfirmed, [&](const QString& d, const QString& j) { savedFor = d, savedJson = j; });
    page.findChild<QPushButton*>("answer.banner.ok")->click();
    EXPECT_EQ(savedFor.toStdString(), ds->name);
    EXPECT_FALSE(AnswerPage::rolesFromJson(savedJson.toStdString()).empty());
    EXPECT_FALSE(page.rolesBanner()->isVisible());

    page.questionEdit()->setText("Which product category brings the most revenue?");
    ASSERT_TRUE(page.answerButton()->isEnabled());
    page.answerButton()->click();
    ASSERT_TRUE(waitFor([&] { return !page.busy() && page.runs().size() == 1u; }, 30000));
    const auto& run = page.runs()[0];
    ASSERT_FALSE(run.results.empty());
    EXPECT_EQ(run.results[0].categories.at(0), "Electronics");
    EXPECT_NE(run.answer.text.find("[r1]"), std::string::npos) << run.answer.text;
    EXPECT_NE(page.findChild<GalleryChart*>("answer.chart"), nullptr) << "a chart per result, chosen by rules";

    page.questionEdit()->setText("How is performance across stores?");
    page.answerButton()->click();
    ASSERT_TRUE(waitFor([&] { return !page.busy() && page.clarifyCard()->isVisible(); }, 30000));
    EXPECT_EQ(page.runs().size(), 1u) << "a clarifying question, no answer yet";
    const auto choices = page.clarifyCard()->findChildren<QPushButton*>();
    ASSERT_GE(choices.size(), 2);
    choices[0]->click();
    ASSERT_TRUE(waitFor([&] { return !page.busy() && page.runs().size() == 2u; }, 30000));
    EXPECT_FALSE(page.clarifyCard()->isVisible());
    EXPECT_FALSE(page.runs()[1].results.empty());

    page.autoButton()->click();
    ASSERT_TRUE(waitFor([&] { return !page.busy() && page.runs().size() == 3u; }, 60000));
    EXPECT_EQ(page.runs()[2].planBy, "auto");
    EXPECT_GE(page.runs()[2].results.size(), 3u);
    EXPECT_EQ(page.runs()[2].results[0].id, "r" + std::to_string(1 + page.runs()[0].results.size() + page.runs()[1].results.size()))
        << "result ids continue over the page";

    auto* text = page.findChildren<QLabel*>("answer.text").value(0);
    ASSERT_NE(text, nullptr);
    const QString simple = text->text();
    page.findChildren<QPushButton*>("answer.explain").value(0)->click();
    EXPECT_NE(text->text(), simple) << "Explain technically adds the notes";

    QJsonObject entry;
    QObject::connect(&page, &AnswerPage::addToReportRequested, [&](const QJsonObject& e) { entry = e; });
    page.findChildren<QPushButton*>("answer.addToReport").value(0)->click();
    ASSERT_FALSE(entry.isEmpty());
    project::ReportInput in;
    in.answers.append(entry);
    const std::string html = project::renderReportHtml(in);
    EXPECT_NE(html.find("<h2>Answers</h2>"), std::string::npos);
    EXPECT_NE(html.find("Which product category brings the most revenue?"), std::string::npos);
    EXPECT_NE(html.find("built-in rules"), std::string::npos);
}
