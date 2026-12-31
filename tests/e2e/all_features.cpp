// Final night O3: every feature of the app in one scripted session on the built-in samples, through the
// real main window (offscreen): import of every kind, Quality and Apply, every gallery chart with a format
// and every chart theme, the dashboard (Auto dashboard, slicer, cross-filter, drill-down, a second page,
// saved and reopened), statistics, PCA, splits with the leakage check, validation rules, join, labelling,
// Compare datasets, the full audit, the pipeline (build, run, export) and the recipe as code, the report,
// then the project is reopened and replayed headless (--run) with the same checksums.
// With the AI pack (the label worker and the ML worker) it also runs text grouping, the model advisor,
// PDF import and doubtful labels; with the Assistant model, Ask, Explain this chart, Make chart and the
// Auto dashboard lines. A missing part is skipped with its reason, never faked. Each step prints one
// "[e2e] <feature>: ok | skipped: <reason>" line (the feature matrix, docs/FEATURE_MATRIX.md).

#include <gtest/gtest.h>

#include <QStatusBar>
#include <QTreeWidget>
#include "ui/Panels.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>

#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

#include "assistant/Assistant.h"
#include "assistant/LlamaServer.h"
#include "assistant/DiscoverIntent.h"
#include "core/HostSizing.h"
#include "core/ProcessMetrics.h"
#include "data/rules/Rules.h"
#include "ui/charts/ChartView.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/Gallery.h"
#include "data/samples/Samples.h"
#include "project/PipelineResults.h"
#include "project/ProjectSession.h"
#include "project/Replay.h"
#include "support/TestUtil.h"
#include "support/XlsxFixture.h"
#include "ui/AnomalyDialog.h"
#include "ui/AssistantPanel.h"
#include "ui/AuditPanel.h"
#include "ui/ChartGallery.h"
#include "ui/ClusterDialog.h"
#include "ui/DiscoverPage.h"
#include "ui/CompareDialog.h"
#include "ui/DashboardModel.h"
#include "ui/DashboardView.h"
#include "ui/DataPage.h"
#include "ui/AnswerPage.h"
#include "ui/ExplorePage.h"
#include "ui/ImportWizard.h"
#include "ui/JobController.h"
#include "ui/JoinDialog.h"
#include "ui/LabelRulesDialog.h"
#include "ui/MainWindow.h"
#include "ui/ModelAdvisorDialog.h"
#include "ui/OverviewPage.h"
#include "ui/PcaDialog.h"
#include "ui/PipelineDialog.h"
#include "ui/SourceImportDialog.h"
#include "ui/SplitDialog.h"
#include "ui/StatisticsPage.h"
#include "ui/SuggestionsPanel.h"
#include "ui/TextView.h"
#include "ui/TextHealthView.h"
#include "ui/ValidationDialog.h"
#include "ui/charts/GalleryChart.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/SlicerView.h"
#include "ui/theme/PlotStyle.h"
#include "workers/TextGroupJob.h"
#include "workers/WorkerClient.h"

using namespace eda;
using namespace eda::ui;
namespace fs = std::filesystem;
namespace charts = eda::data::charts;

namespace {
std::chrono::steady_clock::time_point processStart() {
    static const auto start = std::chrono::steady_clock::now();
    return start;
}

constexpr int kMinute = 60000;

struct AllFeatures : ::testing::Test {
    test::TempDir dir{"e2e-all"};
    std::shared_ptr<data::Database> db;
    data::DatasetCatalog catalog;
    std::shared_ptr<JobManager> jobs;
    std::unique_ptr<JobController> controller;
    Services services;
    std::string packMissing;       // why the AI pack parts are skipped ("" = they run)
    std::string workerMissing;     // the ML worker (model advisor, pipeline run)
    std::string assistantMissing;  // the Assistant model

    void SetUp() override {
        data::DatabaseConfig cfg;
        cfg.path = (dir / "workspace.duckdb").string();
        cfg.tempDirectory = dir / "spill";
        cfg.threads = lowSpecProfile().duckdbThreads;
        cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
        auto opened = data::Database::open(cfg);
        ASSERT_TRUE(opened.isOk()) << opened.status().toString();
        db = *opened;
        jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        controller = std::make_unique<JobController>(jobs);
        // Every job's last state, so a failed wait can say what was still running or what failed.
        QObject::connect(controller.get(), &JobController::jobUpdated, controller.get(), [this](const JobSnapshot& s) {
            jobLog[s.id] = s;
            if (isTerminal(s.state)) std::fprintf(stderr, "[e2e job] t=%.0f s %s: %s %.0f ms %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - processStart()).count(), toString(s.state), s.name.c_str(), s.runMs, s.error.c_str());
        });
        services = Services{db, &catalog, controller.get(), dir / "ws", {}};
        services.layoutFile = dir / "cfg" / "layout.ini";
        // The AI pack as the development PC has it: the label worker with the local models, the ML worker.
        const fs::path label = EDA_TEST_LABEL_WORKER;
        services.textGroups.python = label / ".venv" / "Scripts" / "python.exe";
        services.textGroups.script = label / "label_job.py";
        services.textGroups.toolsRoot = test::setting("EDA_TOOLS_ROOT", EDA_TOOLS_ROOT_DEFAULT);
        packMissing = workers::textGroupUnavailableReason(services.textGroups);
        services.worker.python = test::setting("EDA_WORKER_PYTHON", EDA_TEST_WORKER_PYTHON_DEFAULT);
        services.worker.workerSrc = test::setting("EDA_WORKER_SRC", EDA_TEST_WORKER_SRC_DEFAULT);
        services.worker.jobsRoot = dir / "worker-jobs";
        services.worker.memoryWait = std::chrono::seconds(30);
        workerMissing = workers::modelCompareUnavailableReason(services.worker);
        // The Assistant as the app finds it (the tools root of this PC).
        auto acfg = assistant::defaultAssistantConfig(test::setting("EDA_TOOLS_ROOT", EDA_TOOLS_ROOT_DEFAULT));
        acfg.threads = 4;
        acfg.logDir = dir.path();
        const auto a = assistant::checkAvailability(acfg);
        if (a.available) services.assistant = std::make_shared<assistant::LlamaServer>(acfg);
        else {
            assistantMissing = a.reason;
            services.assistantLockedReason = a.reason;
        }
    }
    void TearDown() override {
        if (jobs) jobs->shutdown();
        controller.reset();
    }
    bool waitFor(const std::function<bool()>& pred, int timeoutMs = 30000) {
        QElapsedTimer t;
        t.start();
        while (!pred() && t.elapsed() < timeoutMs) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return pred();
    }
    static void ok(const char* feature) { std::cout << "[e2e] " << feature << ": ok" << std::endl; }
    static void skipped(const char* feature, const std::string& why) { std::cout << "[e2e] " << feature << ": skipped: " << why << std::endl; }
    std::map<std::string, std::string> checksums() {
        std::map<std::string, std::string> out;
        auto c = data::Connection::connect(db);
        EXPECT_TRUE(c.isOk());
        for (const auto& ds : catalog.list()) {
            auto sum = project::datasetChecksum(*c, ds.relation);
            EXPECT_TRUE(sum.isOk()) << ds.name;
            if (sum) out[ds.name] = *sum;
        }
        return out;
    }
    std::map<JobId, JobSnapshot> jobLog;
    std::string activeJobs() const {
        std::string out;
        for (const auto& [id, s] : jobLog)
            if (!isTerminal(s.state))
                out += s.name + " (" + toString(s.state) + (s.paused ? ", paused" : "") + (s.progress.stage.empty() ? "" : ", " + s.progress.stage) +
                       (s.progress.fraction >= 0 ? ", " + std::to_string(int(s.progress.fraction * 100)) + " %" : "") + "); ";
        return out.empty() ? "no job running" : "running: " + out;
    }
    // The dashboards that hold something: a dataset only looked at has an empty one, saved or not.
    static QJsonObject withTiles(const QJsonObject& all) {
        QJsonObject out;
        for (auto it = all.begin(); it != all.end(); ++it) {
            const QJsonArray pages = it.value().toObject().value("pages").toArray();
            if (pages.size() > 1 || std::any_of(pages.begin(), pages.end(), [](const QJsonValue& pg) { return !pg.toObject().value("tiles").toArray().isEmpty(); }))
                out.insert(it.key(), it.value());
        }
        return out;
    }
    static std::string problemsText(MainWindow& w) {
        std::string out;
        if (auto* tree = w.problems()->findChild<QTreeWidget*>())
            for (int i = 0; i < tree->topLevelItemCount(); ++i)
                out += tree->topLevelItem(i)->text(tree->columnCount() - 1).toStdString() + " | ";
        return out.empty() ? "no problems" : "problems: " + out;
    }
    std::optional<data::DatasetInfo> byName(const std::string& name) {
        for (const auto& d : catalog.list())
            if (d.name == name) return d;
        return std::nullopt;
    }
    void select(MainWindow& w, const std::string& name) {
        const auto d = byName(name);
        ASSERT_TRUE(d.has_value()) << name;
        ASSERT_TRUE(w.dataPage()->selectDataset(d->id)) << name;
        ASSERT_TRUE(waitFor([&] { return w.explorePage()->dataset() && w.explorePage()->dataset()->id == d->id; })) << name;
    }
    void importCsv(MainWindow& w, const fs::path& file) {
        const int before = w.dataPage()->datasetCount();
        ImportWizard* wiz = w.dataPage()->openCsvWizard(QString::fromStdWString(file.wstring()), data::StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wiz->isReady() && !wiz->isBusy(); }, kMinute));
        wiz->accept();
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == before + 1; }, kMinute));
    }
    SourceImportDialog* sourceDialog(MainWindow& w) {
        SourceImportDialog* open = nullptr;
        waitFor([&] {
            for (auto* d : w.findChildren<SourceImportDialog*>())
                if (d->isVisible()) open = d;
            return open != nullptr;
        }, 10000);
        return open;
    }
};

}  // namespace

TEST_F(AllFeatures, OneSessionOnTheBuiltInSamples) {
    const fs::path proj = dir / "All.edaproj";
    std::map<std::string, std::string> before;
    QJsonObject dashboardsBefore;
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "All"));

        // ---- 1. import: the three samples, then the sensors sample as CSV, Parquet, an Excel sheet, JSON, documents
        int n = 0;
        for (auto s : {data::samples::Sample::Customers, data::samples::Sample::Sensors, data::samples::Sample::Tickets}) {
            w.openSample(s);
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 2 * kMinute)) << n;
        }
        const auto sensors = byName("sample_sensors"), customers = byName("sample_customers"), tickets = byName("sample_tickets");
        ASSERT_TRUE(sensors && customers && tickets);
        {
            auto c = data::Connection::connect(db);
            ASSERT_TRUE(c.isOk());
            ASSERT_TRUE(data::executeStatement(*c, "COPY (SELECT * FROM " + sensors->relation + " LIMIT 5000) TO " + data::sqlPath(dir / "sensors.csv") +
                                                       " (HEADER, DELIMITER ',')").isOk());
            ASSERT_TRUE(data::executeStatement(*c, "COPY (SELECT * FROM " + sensors->relation + " LIMIT 5000) TO " + data::sqlPath(dir / "sensors.parquet") +
                                                       " (FORMAT parquet)").isOk());
        }
        importCsv(w, dir / "sensors.csv");
        ++n;
        const int csvId = w.dataPage()->currentDataset()->id;
        QMimeData parquet;
        parquet.setUrls({QUrl::fromLocalFile(QString::fromStdWString((dir / "sensors.parquet").wstring()))});
        w.importDropped(&parquet);
        ++n;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
        const int parquetId = catalog.list().back().id;
        test::writeXlsxFixture(dir / "book.xlsx");
        ImportWizard* xl = nullptr;
        QObject::connect(w.dataPage(), &DataPage::excelWizardOpened, [&](ImportWizard* x) { xl = x; });
        w.dataPage()->openExcelImport(QString::fromStdWString((dir / "book.xlsx").wstring()), data::StorageMode::Imported, "Data");
        ASSERT_TRUE(waitFor([&] { return xl && xl->isReady() && !xl->isBusy(); }, kMinute));
        xl->accept();
        ++n;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
        test::writeText(dir / "people.json", R"([{"id": 1, "home": {"city": "Oslo"}, "income": 300}, {"id": 2, "home": {"city": "Rome"}, "income": 280}])");
        QMimeData json;
        json.setUrls({QUrl::fromLocalFile(QString::fromStdWString((dir / "people.json").wstring()))});
        w.importDropped(&json);
        SourceImportDialog* sd = sourceDialog(w);
        ASSERT_NE(sd, nullptr);
        sd->accept();
        ++n;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
        test::writeText(dir / "a.txt", "The parcel arrived late.\n\nThe invoice is wrong.");
        test::writeText(dir / "b.md", "Thank you for the quick answer.");
        w.openSources({QString::fromStdWString((dir / "a.txt").wstring()), QString::fromStdWString((dir / "b.md").wstring())});
        sd = sourceDialog(w);
        ASSERT_NE(sd, nullptr);
        sd->paragraphsButton()->setChecked(true);
        sd->nameEdit()->setText("notes");
        sd->accept();
        ++n;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
        EXPECT_EQ(w.dataPage()->currentDataset()->rowCount, 3u);
        ok("import: samples, CSV, Parquet, Excel, JSON, documents");

        // ---- 2. Quality and Apply: the checks of the sensors sample; one card applied as a new version
        select(w, "sample_sensors");
        SuggestionsPanel* panel = w.suggestions();
        ASSERT_TRUE(waitFor([&] { return panel->dataset() && panel->dataset()->id == sensors->id && panel->hasResults() && !panel->isBusy(); }, 5 * kMinute));
        ASSERT_FALSE(panel->suggestions().empty());
        QPushButton* apply = nullptr;
        for (const auto& s : panel->suggestions())
            if (QWidget* card = panel->card(s.id))
                if (auto* b = card->findChild<QPushButton*>("suggestionApply"); b && b->isEnabled() && !apply) apply = b;
        ASSERT_NE(apply, nullptr) << "no card can be applied";
        apply->click();
        ++n;
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 2 * kMinute));
        ok("quality checks and Apply");

        // ---- 3. every gallery chart kind on the customers sample, a format on each, every chart theme
        select(w, "sample_customers");
        ExplorePage* ex = w.explorePage();
        w.workspace()->setCurrentWidget(ex);
        const auto roles = rolesOf(services, *ex->dataset());
        const auto sensorRoles = rolesOf(services, *sensors);
        GalleryChart* first = nullptr;
        for (charts::GalleryKind k : charts::galleryKinds()) {
            SCOPED_TRACE(charts::galleryKindId(k));
            // The customers table draws every kind but the rose, which needs a direction: the sensors' table angle.
            auto spec = defaultGallerySpec(k, roles);
            if (!spec) {
                spec = defaultGallerySpec(k, sensorRoles);
                if (spec) select(w, "sample_sensors");
            }
            ASSERT_TRUE(spec.has_value()) << "a sample can draw every kind";
            auto* g = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
            ASSERT_NE(g, nullptr);
            ASSERT_TRUE(waitFor([&] { return !g->isBusy() && g->renders() > 0; }, kMinute)) << g->badgeText().toStdString();
            EXPECT_GE(g->csvText().count('\n'), 2);
            ChartFormat f = g->format();
            f.title = QStringLiteral("E2E %1").arg(QString::fromLatin1(charts::galleryKindId(k)));
            f.border = true;
            const QByteArray plain = g->pngBytes();
            g->setFormat(f);
            ASSERT_TRUE(waitFor([&] { return !g->isBusy(); }, kMinute));
            EXPECT_NE(g->pngBytes(), plain) << "the format changes the picture";
            if (ex->dataset()->id != customers->id) select(w, "sample_customers");
        }
        // Switching datasets rebuilds the Explore charts: the themes are tried on a fresh chart of the customers.
        first = qobject_cast<GalleryChart*>(ex->addGallery(*defaultGallerySpec(charts::GalleryKind::Column, roles)));
        ASSERT_NE(first, nullptr);
        ASSERT_TRUE(waitFor([&] { return !first->isBusy() && first->renders() > 0; }, kMinute));
        QByteArray last;
        for (auto p : {plotstyle::Preset::Aurora, plotstyle::Preset::Ocean, plotstyle::Preset::Candy, plotstyle::Preset::Slate, plotstyle::Preset::Print}) {
            first->setPlotStyle(plotstyle::presetStyle(p));
            const QByteArray png = first->pngBytes();
            EXPECT_NE(png, last) << int(p);
            last = png;
        }
        ok("gallery: every kind, a format each, every chart theme");

        // ---- 4. the dashboard: Auto dashboard, a slicer, cross-filter, drill-down, a second page
        ex->showDashboard(true);
        DashboardView* dash = ex->dashboard();
        ASSERT_GE(dash->autoDashboard(), 4);
        SlicerView* slicer = nullptr;
        GalleryChart* column = nullptr;
        for (ChartView* v : dash->tileViews()) {
            if (auto* s = qobject_cast<SlicerView*>(v)) slicer = s;
            if (auto* g = qobject_cast<GalleryChart*>(v); g && g->spec().kind == charts::GalleryKind::Column && !column) column = g;
        }
        ASSERT_NE(slicer, nullptr);
        ASSERT_NE(column, nullptr);
        for (ChartView* v : dash->tileViews()) ASSERT_TRUE(waitFor([&] { return !v->isBusy() && v->renders() > 0; }, kMinute));
        ASSERT_GT(slicer->list()->count(), 1);
        slicer->list()->item(0)->setCheckState(Qt::Checked);
        ASSERT_TRUE(waitFor([&] { return !w.selection()->isEmpty(); }, 10000)) << "the slicer filters the page";
        // cross-filter: a category of the column chart filters the others
        ASSERT_TRUE(waitFor([&] { return !column->isBusy() && !column->table().categories.empty(); }, kMinute));
        w.selection()->pickValue(customers->id, column->spec().x, column->table().categoryKind, column->table().categories.front(), true);
        EXPECT_FALSE(w.selection()->picked(column->spec().x, column->table().categoryKind).empty());
        // drill-down on the trend tile (dates)
        GalleryChart* trend = nullptr;
        for (ChartView* v : dash->tileViews())
            if (auto* g = qobject_cast<GalleryChart*>(v); g && g->spec().kind == charts::GalleryKind::Line) trend = g;
        ASSERT_NE(trend, nullptr) << "the customers sample has a date column";
        ASSERT_TRUE(waitFor([&] { return !trend->isBusy() && trend->canDrill(); }, kMinute));
        trend->drillDown(0);
        ASSERT_TRUE(waitFor([&] { return !trend->isBusy() && trend->breadcrumbs().size() == 2; }, kMinute));
        const int second = dash->addPage("Second");
        ASSERT_GE(second, 1);
        ASSERT_NE(dash->addChartTile(column->spec()), nullptr);
        dash->setCurrentPage(0);
        ok("dashboard: Auto dashboard, slicer, cross-filter, drill-down, second page");

        // ---- 5. statistics, PCA, split with the leakage check, validation rules, join, labelling
        select(w, "sample_customers");
        {
            StatisticsPage* page = w.statisticsPage();
            ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, kMinute));
            page->tabs()->setCurrentIndex(1);
            auto* col = page->findChild<QComboBox*>("stats.column");
            auto* other = page->findChild<QComboBox*>("stats.other");
            auto* test = page->findChild<QComboBox*>("stats.test");
            ASSERT_TRUE(waitFor([&] { return col->findData("monthly_spend_eur") >= 0 && other->findData("plan") >= 0; }, kMinute));
            col->setCurrentIndex(col->findData("monthly_spend_eur"));
            other->setCurrentIndex(other->findData("plan"));
            ASSERT_TRUE(waitFor([&] { return test->count() > 0; }, kMinute));
            QSignalSpy ready(page, &StatisticsPage::resultReady);
            page->findChild<QPushButton*>("stats.run")->click();
            ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 2 * kMinute));
            ASSERT_TRUE(page->lastResult().has_value());
            ok("statistics test");
        }
        {
            PcaDialog* dlg = w.createPcaDialog();
            ASSERT_NE(dlg, nullptr);
            ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, kMinute)) << dlg->problem().toStdString();
            w.acceptPcaDialog(dlg);
            delete dlg;
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
            ok("PCA");
        }
        select(w, "sample_customers");
        {
            SplitDialog* dlg = w.createSplitDialog();
            ASSERT_NE(dlg, nullptr);
            ASSERT_TRUE(waitFor([&] { return dlg->checked(); }, kMinute)) << dlg->problem().toStdString();
            EXPECT_FALSE(dlg->checkText().isEmpty()) << "the leakage check";
            w.acceptSplitDialog(dlg);
            delete dlg;
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
            ok("split with the leakage check");
        }
        select(w, "sample_customers");
        {
            ValidationDialog* dlg = w.createValidationDialog();
            ASSERT_NE(dlg, nullptr);
            ASSERT_TRUE(waitFor([&] { return !dlg->busy(); }, kMinute));
            ASSERT_TRUE(dlg->okButton()->isEnabled()) << dlg->problem().toStdString();
            dlg->runCheck();
            ASSERT_TRUE(waitFor([&] { return !dlg->busy(); }, kMinute));
            w.acceptValidationDialog(dlg);
            delete dlg;
            ok("validation rules");
        }
        test::writeText(dir / "regions.csv", "region,manager\nNorth,Ana\nSouth,Ben\nEast,Cai\nWest,Dee\n");
        importCsv(w, dir / "regions.csv");
        ++n;
        const auto regions = byName("regions");
        ASSERT_TRUE(regions.has_value());
        select(w, "sample_customers");
        {
            JoinDialog* dlg = w.createJoinDialog();
            ASSERT_NE(dlg, nullptr);
            auto* right = dlg->findChild<QComboBox*>("joinRight");
            ASSERT_GE(right->findData(regions->id), 0);
            right->setCurrentIndex(right->findData(regions->id));
            for (const char* box : {"joinLeftKey0", "joinRightKey0"}) {
                auto* c = dlg->findChild<QComboBox*>(box);
                ASSERT_NE(c, nullptr) << box;
                ASSERT_GE(c->findData("region"), 0) << box;
                c->setCurrentIndex(c->findData("region"));
            }
            ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, kMinute)) << dlg->problem().toStdString();
            dlg->findChild<QLineEdit*>("joinName")->setText("customers with manager");
            w.acceptJoinDialog(dlg);
            delete dlg;
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
            ok("join");
        }
        select(w, "sample_tickets");
        {
            LabelRulesDialog* dlg = w.createLabelRulesDialog();
            ASSERT_NE(dlg, nullptr);
            dlg->setRules({{"parcel", "pattern", "message", {}, "parcel", {}, "delivery"}, {"invoice", "sql", {}, {}, {}, "message LIKE '%invoice%'", "billing"}});
            ASSERT_TRUE(waitFor([&] { return dlg->okButton()->isEnabled(); }, kMinute)) << dlg->problem().toStdString();
            w.acceptLabelRulesDialog(dlg);
            delete dlg;
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, kMinute)) << w.dataPage()->datasetCount() << " datasets, expected " << n << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
            ok("labelling rules");
        }

        // ---- 6. Compare datasets (the CSV and the Parquet copy of the sensors sample), the full audit and its health score
        {
            CompareDialog* dlg = w.createCompareDialog();
            ASSERT_NE(dlg, nullptr);
            dlg->setDatasets(csvId, parquetId);
            QSignalSpy done(dlg, &CompareDialog::compared);
            dlg->run();
            ASSERT_TRUE(waitFor([&] { return done.count() == 1; }, 2 * kMinute));
            ASSERT_TRUE(done.at(0).at(0).toBool());
            ASSERT_TRUE(dlg->result().has_value());
            dlg->findChild<QPushButton*>("compare.save")->click();
            dlg->reject();
            ok("compare datasets");
        }
        select(w, "sample_customers");
        {
            AuditPanel* audit = w.overviewPage()->auditPanel();
            ASSERT_TRUE(waitFor([&] { return audit->runButton()->isEnabled(); }, kMinute));
            audit->runButton()->click();
            ASSERT_TRUE(waitFor([&] { return !w.isAuditRunning() && audit->result().has_value(); }, 10 * kMinute));
            EXPECT_GE(audit->result()->healthScore, 0.0);
            EXPECT_LE(audit->result()->healthScore, 100.0);
            EXPECT_FALSE(audit->scoreText().isEmpty());
            ok("full audit and health score");
        }

        // ---- 7. the pipeline: build (always), run and export (with the ML worker); the recipe as code
        select(w, "sample_customers");
        {
            ModelAdvisorDialog* adv = w.openPipelineBuilder();
            ASSERT_NE(adv, nullptr);
            auto* target = adv->findChild<QComboBox*>("advisorTarget");
            target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("outcome"))));
            for (int step = 1; step <= 5; ++step) {
                auto* confirm = adv->findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step));
                ASSERT_TRUE(waitFor([&] { return confirm->isEnabled(); }, kMinute)) << step << ": " << adv->problem().toStdString();
                confirm->setChecked(true);
                adv->nextButton()->click();
            }
            ASSERT_TRUE(waitFor([&] { return adv->pipelineButton()->isEnabled(); }, kMinute)) << adv->problem().toStdString();
            adv->pipelineButton()->click();
            PipelineDialog* p = nullptr;
            ASSERT_TRUE(waitFor([&] { return (p = w.findChild<PipelineDialog*>()) != nullptr; }, 10000));
            ASSERT_TRUE(p->card().has_value());
            ok("pipeline build");
            if (workerMissing.empty()) {
                ASSERT_TRUE(p->runButton()->isEnabled()) << p->problem().toStdString();
                p->runButton()->click();
                ASSERT_TRUE(waitFor([&] { return p->hasResult() || !p->problem().isEmpty(); }, 15 * kMinute));
                ASSERT_TRUE(p->hasResult()) << p->problem().toStdString();
                QSignalSpy exported(p, &PipelineDialog::exported);
                p->exportTo(QString::fromStdWString((dir / "pipeline-code").wstring()));
                ASSERT_EQ(exported.count(), 1);
                EXPECT_TRUE(exported.at(0).at(0).toBool()) << exported.at(0).at(1).toString().toStdString();
                for (const char* f : {"run_pipeline.py", "pipeline.ipynb"}) EXPECT_TRUE(fs::exists(dir / "pipeline-code" / f)) << f;
                ok("pipeline run and export to .py/.ipynb");
            } else {
                skipped("pipeline run and export to .py/.ipynb", workerMissing);
            }
            p->reject();
            adv->reject();
        }
        {
            const QString code = w.exportRecipeCode();
            ASSERT_FALSE(code.isEmpty());
            ASSERT_TRUE(waitFor([&] { return QFileInfo::exists(code + "/recipe.py") && QFileInfo::exists(code + "/recipe.ipynb"); }, 5 * kMinute)) << code.toStdString();
            ok("recipe as code (.py/.ipynb)");
        }

        // ---- 8. the AI pack: text grouping, model advisor, PDF import, doubtful labels
        if (packMissing.empty()) {
            select(w, "sample_tickets");
            w.groupTexts("message");
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 15 * kMinute)) << "text grouping; " << activeJobs() << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
            ok("text grouping (AI pack)");
            select(w, "sample_tickets \u00b7 rule labels");  // the labels the rules gave in step 5
            w.checkLabels("message", "weak_label", "");
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 5 * kMinute)) << "doubtful labels; " << activeJobs() << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
            ok("doubtful labels (AI pack)");
            const std::string pdfMissing = workers::pdfUnavailableReason(services.textGroups);
            if (pdfMissing.empty()) {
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
                test::writeText(dir / "letter.pdf", pdf);
                w.openSources({QString::fromStdWString((dir / "letter.pdf").wstring())});
                sd = sourceDialog(w);
                ASSERT_NE(sd, nullptr);
                ASSERT_TRUE(sd->importButton()->isEnabled());
                sd->nameEdit()->setText("letters");
                sd->accept();
                ++n;
                ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 10 * kMinute)) << "PDF import; " << activeJobs() << "; " << w.statusBar()->currentMessage().toStdString() << "; " << activeJobs() << "; " << problemsText(w);
                ok("PDF import (AI pack)");
            } else {
                skipped("PDF import (AI pack)", pdfMissing);
            }
        } else {
            for (const char* f : {"text grouping (AI pack)", "doubtful labels (AI pack)", "PDF import (AI pack)"}) skipped(f, packMissing);
        }
        if (workerMissing.empty()) {
            select(w, "sample_customers");
            ModelAdvisorDialog* adv = w.createModelAdvisorDialog();
            ASSERT_NE(adv, nullptr);
            auto* target = adv->findChild<QComboBox*>("advisorTarget");
            target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("outcome"))));
            for (int step = 1; step <= 5; ++step) {
                auto* confirm = adv->findChild<QCheckBox*>(QStringLiteral("advisorConfirm%1").arg(step));
                ASSERT_TRUE(waitFor([&] { return confirm->isEnabled(); }, kMinute)) << step << ": " << adv->problem().toStdString();
                confirm->setChecked(true);
                adv->nextButton()->click();
            }
            ASSERT_TRUE(waitFor([&] { return adv->nextButton()->isEnabled(); }, kMinute)) << adv->problem().toStdString();
            adv->nextButton()->click();
            ASSERT_TRUE(waitFor([&] { return adv->hasResult() || !adv->problem().isEmpty(); }, 15 * kMinute));
            ASSERT_TRUE(adv->hasResult()) << adv->problem().toStdString();
            adv->reject();
            ok("model advisor (AI pack)");
        } else {
            skipped("model advisor (AI pack)", workerMissing);
        }

        // ---- 8b. Discover (v1.2): clusters, unusual rows, text features and a log file, each a recipe step
        // (replayed with the same checksums in 11 and 12)
        {
            select(w, "sample_customers");
            ClusterDialog* cd = w.createClusterDialog();
            ASSERT_NE(cd, nullptr);
            ASSERT_TRUE(waitFor([&] { return cd->okButton()->isEnabled(); }, 5 * kMinute)) << cd->problem().toStdString();
            w.acceptClusterDialog(cd);
            delete cd;
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 5 * kMinute)) << "clusters; " << activeJobs() << "; " << problemsText(w);
            ok("Discover: clusters (k-means)");
            select(w, "sample_customers");
            AnomalyDialog* ad = w.createAnomalyDialog();
            ASSERT_NE(ad, nullptr);
            ASSERT_TRUE(waitFor([&] { return ad->okButton()->isEnabled(); }, 5 * kMinute)) << ad->problem().toStdString();
            w.acceptAnomalyDialog(ad);
            delete ad;
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 5 * kMinute)) << "anomalies; " << activeJobs() << "; " << problemsText(w);
            ok("Discover: unusual rows (robust z)");
            select(w, "sample_tickets");
            w.showStage(WorkflowRail::Stage::Discover);
            TextView* tv = w.discoverPage()->text();
            w.discoverPage()->tabs()->setCurrentWidget(tv);
            tv->columnBox()->setCurrentText("message");
            ASSERT_TRUE(tv->addFeaturesButton()->isEnabled());
            tv->addFeaturesButton()->click();
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 5 * kMinute)) << "text features; " << activeJobs() << "; " << problemsText(w);
            ok("Discover: text features");
            // v1.4 S2: Text health on the tickets, then its whitespace fix as a step
            select(w, "sample_tickets");
            TextHealthView* th = w.discoverPage()->textHealth();
            w.discoverPage()->tabs()->setCurrentWidget(th);
            ASSERT_TRUE(waitFor([&] { return th->hasResult() && !th->isBusy(); }, 5 * kMinute)) << "text health; " << activeJobs();
            EXPECT_FALSE(th->result()->cards.empty());
            ok(("Discover: text health (score " + std::to_string(th->result()->score) + ")").c_str());
            for (const auto c : th->result()->cards)  // a copy: the fix replaces the result while c is still read
                if (!c.fix.empty() && c.affected > 0 && c.fix != "text_boilerplate") {
                    th->card(QString::fromStdString(c.id))->findChild<QPushButton*>(QStringLiteral("textHealth.fix.%1").arg(QString::fromStdString(c.id)))->click();
                    ++n;
                    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 5 * kMinute)) << "text health fix; " << activeJobs() << "; " << problemsText(w);
                    ok(("Discover: text health fix (" + c.fix + ")").c_str());
                    break;
                }
            w.openLogSample();
            ++n;
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == n; }, 5 * kMinute)) << "log import; " << activeJobs() << "; " << problemsText(w);
            ok("Discover: log file import");
        }

        // ---- 9. the Assistant: Ask, Explain this chart, Make chart, the Auto dashboard lines
        if (assistantMissing.empty()) {
            select(w, "sample_customers");
            AssistantPanel* a = w.assistantPanel();
            w.showAssistant();
            a->questionEdit()->setText("How many customers are there per region?");
            a->askButton()->click();
            ASSERT_TRUE(waitFor([&] { return !a->busy(); }, 5 * kMinute));
            ASSERT_FALSE(a->entries().empty());
            EXPECT_TRUE(a->entries().back().answered) << a->entries().back().problem.toStdString();
            ok("Ask Assistant");
            const int charts = ex->chartCount();
            a->questionEdit()->setText("average monthly_spend_eur per plan as a column chart");
            a->chartButton()->click();
            ASSERT_TRUE(waitFor([&] { return !a->busy(); }, 5 * kMinute));
            EXPECT_TRUE(a->entries().back().answered) << a->entries().back().problem.toStdString();
            EXPECT_EQ(ex->chartCount(), charts + 1) << "Make chart opened its chart";
            ok("Make chart (chart from a sentence)");
            ex->showDashboard(false);
            ChartView* c = ex->chart(0);
            ASSERT_NE(c, nullptr);
            ASSERT_TRUE(c->explainButton()->isEnabled());
            c->explainButton()->click();
            ASSERT_TRUE(waitFor([&] { return !c->isExplaining(); }, 5 * kMinute));
            ok("Explain this chart");
            ex->showDashboard(true);
            ASSERT_TRUE(waitFor([&] {
                const auto& tiles = dash->dashboard().pages[0].tiles;
                return std::any_of(tiles.begin(), tiles.end(), [](const DashboardTile& t) { return t.note.find("Assistant: ") != std::string::npos; });
            }, 10 * kMinute)) << "no checked Assistant line on the Auto dashboard";
            ok("Auto dashboard Assistant lines");
        } else {
            for (const char* f : {"Ask Assistant", "Make chart (chart from a sentence)", "Explain this chart", "Auto dashboard Assistant lines"}) skipped(f, assistantMissing);
        }

        // ---- 10. the report (HTML and PDF)
        {
            const QString html = w.exportReport();
            ASSERT_FALSE(html.isEmpty());
            ASSERT_TRUE(waitFor([&] { return QFileInfo::exists(html.chopped(5) + ".pdf") && QFileInfo(html.chopped(5) + ".pdf").size() > 1000; }, 5 * kMinute));
            QFile f(html);
            ASSERT_TRUE(f.open(QIODevice::ReadOnly));
            const QByteArray text = f.readAll();
            EXPECT_TRUE(text.contains("Dashboard: ")) << "the dashboard page";
            EXPECT_TRUE(text.contains("Data health score"));
            ok("report (HTML and PDF)");
        }
        ASSERT_TRUE(waitFor([&] { return controller->activeCount() == 0; }, 10 * kMinute)) << activeJobs();
        before = checksums();
        dashboardsBefore = withTiles(ex->dashboard()->json());
        ASSERT_TRUE(dashboardsBefore.contains("sample_customers")) << "the dashboard of step 4";
        w.closeProject();
    }

    // ---- 11. reopen: the same datasets with the same content, the dashboards equal
    {
        MainWindow w(services);
        w.resize(1400, 900);
        w.show();
        ASSERT_TRUE(w.openProject(proj));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == int(before.size()); }, 15 * kMinute)) << w.dataPage()->datasetCount();
        ASSERT_TRUE(waitFor([&] { return controller->activeCount() == 0; }, 10 * kMinute));
        EXPECT_EQ(checksums(), before) << "reopened: the same datasets, the same checksums";
        EXPECT_EQ(QJsonDocument(withTiles(w.explorePage()->dashboard()->json())).toJson(QJsonDocument::Compact).toStdString(),
                  QJsonDocument(dashboardsBefore).toJson(QJsonDocument::Compact).toStdString())
            << "the dashboards come back as they were saved";
        EXPECT_EQ(w.explorePage()->dashboard()->lastSkipped(), 0);
        ok("save and reopen (datasets, dashboards)");
        w.closeProject();
    }

    // ---- 12. --run replay without a window: the same checksums
    {
        auto mem = test::openMemoryDb();
        project::ReplayOptions o;
        o.recipe = proj;
        o.out = dir / "run";
        o.workDir = dir / "run-work";
        o.appVersion = "e2e";
        o.textGroups = services.textGroups;
        auto run = project::replayRecipe(mem.db, o);
        ASSERT_TRUE(run.isOk()) << run.status().toString();
        std::map<std::string, std::string> headless;
        for (const auto& v : run->value("datasets").toArray())
            headless[v.toObject().value("name").toString().toStdString()] = v.toObject().value("checksum").toString().toStdString();
        EXPECT_EQ(headless, before) << "--run gives the same datasets with the same checksums";
        ok("--run replay with identical checksums");
    }
}


// v1.5 Z5/Z6: the coordination session on a big table (100M rows on the 8 GB profile), with a scripted model.
// Skipped unless EDA_E2E_BIG_PARQUET names the Parquet file (machine sensors layout: ts, machine, numeric
// sensors, state). Steps: import; the automatic checks choose a plan (job name); the Assistant's sentence becomes a
// Discover action (rules, no model); the user confirms; clusters are fitted on a sample and every row assigned
// (streamed); a chart and the Auto dashboard draw the clustered version; Text health reads the text column; the
// data story is written by the scripted model from the facts card (its prompt is checked for size); the report is
// exported. Each step prints its time; the process's peak working set must stay far below the table's size
// in memory (no step holds the table).
namespace {
class ScriptedStory : public assistant::IChatBackend {
public:
    std::vector<assistant::ChatRequest> requests;
    Result<assistant::ChatReply> chat(const assistant::ChatRequest& r, const CancellationToken*) override {
        requests.push_back(r);
        assistant::ChatReply reply;
        reply.text = R"({"title":"Sensors","paragraphs":["The table was checked."]})";
        return reply;
    }
};
}  // namespace


// v1.5 L1: where the memory is during each step. A sampler thread reads, every 500 ms, this process's working set
// and private bytes, DuckDB's own tracked memory by tag (its own connection), and the private bytes of the child
// processes (workers, the local model server). done() prints the maxima of the step and starts a new one.
struct MemorySampler {
    struct Peak {
        std::uint64_t ws = 0, priv = 0, duck = 0, children = 0;
        std::string duckTags;  // the largest tags when DuckDB's total was highest
        double atSeconds = 0;  // when private bytes peaked
    };
    std::shared_ptr<data::Database> db;
    std::atomic<bool> stop{false};
    std::mutex m;
    Peak peak, whole;
    QElapsedTimer clock;
    std::thread th;
    explicit MemorySampler(std::shared_ptr<data::Database> d) : db(std::move(d)) {
        clock.start();
        th = std::thread([this] { run(); });
    }
    ~MemorySampler() {
        stop = true;
        if (th.joinable()) th.join();
    }
    static std::uint64_t childPrivateBytes() {
        std::uint64_t sum = 0;
#ifdef _WIN32
        const DWORD self = GetCurrentProcessId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            if (pe.th32ParentProcessID != self) continue;
            if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID)) {
                PROCESS_MEMORY_COUNTERS_EX pmc{};
                pmc.cb = sizeof(pmc);
                if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) sum += pmc.PrivateUsage;
                CloseHandle(h);
            }
        }
        CloseHandle(snap);
#endif
        return sum;
    }
    void run() {
        auto conn = data::Connection::connect(db);
        int tick = 0;
        while (!stop) {
            const MemorySnapshot s = currentMemory();
            std::uint64_t duck = 0;
            std::string tags;
            if (conn && tick % 2 == 0) {
                if (auto n = data::queryInt64(*conn, "SELECT coalesce(sum(memory_usage_bytes), 0)::BIGINT FROM duckdb_memory()")) duck = static_cast<std::uint64_t>(*n);
                if (auto s2 = data::queryString(*conn, "SELECT coalesce(string_agg(tag || ' ' || (memory_usage_bytes >> 20)::VARCHAR || ' MB', '; ' ORDER BY memory_usage_bytes DESC), '') FROM duckdb_memory() WHERE memory_usage_bytes > 67108864")) tags = *s2;
            }
            const std::uint64_t kids = tick % 4 == 0 ? childPrivateBytes() : 0;
            {
                std::lock_guard lk(m);
                for (Peak* p : {&peak, &whole}) {
                    p->ws = std::max<std::uint64_t>(p->ws, s.workingSetBytes);
                    if (s.privateBytes > p->priv) {
                        p->priv = s.privateBytes;
                        p->atSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - processStart()).count();
                    }
                    if (duck > p->duck) {
                        p->duck = duck;
                        p->duckTags = tags;
                    }
                    p->children = std::max(p->children, kids);
                }
            }
            ++tick;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }
    std::string stepReport() {
        std::lock_guard lk(m);
        std::ostringstream o;
        o << "working set " << (peak.ws >> 20) << " MB, private " << (peak.priv >> 20) << " MB (at " << peak.atSeconds
          << " s), DuckDB tracked " << (peak.duck >> 20) << " MB [" << peak.duckTags << "], children private "
          << (peak.children >> 20) << " MB";
        peak = {};
        return o.str();
    }
};

TEST_F(AllFeatures, BigTableCoordinationSession) {
    const QString big = qEnvironmentVariable("EDA_E2E_BIG_PARQUET");
    if (big.isEmpty()) GTEST_SKIP() << "set EDA_E2E_BIG_PARQUET to a big machine-sensors Parquet file";
    QElapsedTimer step;
    MemorySampler sampler(db);
    const auto done = [&](const char* what) {
        std::cout << "[e2e-big] " << what << ": ok in " << step.elapsed() / 1000.0 << " s, step peaks: "
                  << sampler.stepReport() << std::endl;
        step.restart();
    };
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "Big.edaproj", "Big"));
    step.start();
    QTimer heartbeat;  // every 2 minutes: what is still running (a long wait shows its cause in the log)
    QObject::connect(&heartbeat, &QTimer::timeout, [&] { std::cout << "[e2e-big] at " << step.elapsed() / 1000 << " s: " << activeJobs() << std::endl; });
    heartbeat.start(2 * 60 * 1000);

    // 1. import
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(big)});
    w.importDropped(&mime);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 60 * kMinute)) << activeJobs() << "; " << problemsText(w);
    const data::DatasetInfo base = *w.dataPage()->currentDataset();
    ASSERT_GE(base.rowCount, 1'000'000u);
    done("import");

    // 2. the automatic checks name their plan (exact, or ≈ on a sample for a big table)
    ASSERT_TRUE(waitFor([&] {
        for (const auto& [id, s] : jobLog)
            if (s.name.rfind("Check data: ", 0) == 0 && isTerminal(s.state)) return true;
        return false;
    }, 30 * kMinute)) << activeJobs();
    bool planned = false;
    for (const auto& [id, s] : jobLog)
        if (s.name.rfind("Check data: ", 0) == 0) planned |= s.name.find(" · ") != std::string::npos;
    EXPECT_TRUE(planned) << "the check job names its plan";
    done("checks (plan in the job name)");

    // 3-4. the Assistant proposes a Discover action (the rules, the same every time); the user confirms
    std::vector<std::string> names;
    for (const auto& c : base.columns) names.push_back(c.name);
    const auto intent = assistant::discoverIntent("cluster these rows into 3 groups by pressure_bar and temperature_c", names);
    ASSERT_EQ(intent.action, assistant::DiscoverAction::Clusters);
    EXPECT_EQ(intent.k, 3);
    w.openDiscoverIntent(intent);
    ClusterDialog* cd = nullptr;
    ASSERT_TRUE(waitFor([&] {
        for (auto* d : w.findChildren<ClusterDialog*>())
            if (d->isVisible()) cd = d;
        return cd != nullptr;
    }));
    ASSERT_TRUE(waitFor([&] { return cd->okButton()->isEnabled(); }, 30 * kMinute)) << cd->problem().toStdString();
    cd->okButton()->click();
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 60 * kMinute)) << activeJobs() << "; " << problemsText(w);
    const data::DatasetInfo clustered = *w.dataPage()->currentDataset();
    EXPECT_TRUE(std::any_of(clustered.columns.begin(), clustered.columns.end(), [](const data::ColumnInfo& c) { return c.name == "cluster"; }));
    done("Discover action confirmed: clusters, every row assigned");

    // 5. a chart and the dashboard on the clustered version
    select(w, clustered.name);
    ExplorePage* ex = w.explorePage();
    ChartView* chart = ex->addChart(ChartKind::Histogram);
    ASSERT_NE(chart, nullptr);
    ASSERT_TRUE(waitFor([&] { return chart->renders() > 0 && !chart->isBusy(); }, 30 * kMinute));
    ex->showDashboard(true);
    EXPECT_GE(ex->dashboard()->autoDashboard(), 1);
    ASSERT_TRUE(waitFor([&] { return activeJobs() == "no job running"; }, 30 * kMinute)) << activeJobs();
    done("chart and dashboard tiles");

    // 6. Text health on the text column
    w.showStage(WorkflowRail::Stage::Discover);
    TextHealthView* th = w.discoverPage()->textHealth();
    w.discoverPage()->tabs()->setCurrentWidget(th);
    th->columnBox()->setCurrentText("state");
    ASSERT_TRUE(waitFor([&] { return th->hasResult() && !th->isBusy(); }, 60 * kMinute)) << activeJobs();
    done("Text health");

    // 7. the data story from the facts card (scripted model): its prompt does not hold rows
    ScriptedStory model;
    const QJsonObject facts = assistant::datasetFacts(clustered, data::rules::detectRoles(clustered), {});
    auto story = assistant::writeDataStory(model, facts, nullptr);
    ASSERT_FALSE(model.requests.empty());
    EXPECT_LT(model.requests.front().system.size() + model.requests.front().user.size(), 40000u) << "the prompt does not grow with the rows";
    done("data story (scripted model)");

    // 8. the report
    const QString html = w.exportReport();
    ASSERT_FALSE(html.isEmpty());
    ASSERT_TRUE(waitFor([&] { return QFileInfo::exists(html.chopped(5) + ".pdf"); }, 30 * kMinute));
    done("report");

    // no step held the table: its numeric columns alone take rows x 8 bytes each
    const std::uint64_t tableBytes = base.rowCount * 8u * base.columns.size();
    const MemorySnapshot end = currentMemory();
    const std::uint64_t peak = end.peakPrivateBytes;  // v1.5 L1: private bytes (file pages are not the app's memory)
    std::cout << "[e2e-big] rows " << base.rowCount << ", table in memory would be about " << tableBytes / (1024 * 1024)
              << " MB, peak private bytes " << peak / (1024 * 1024) << " MB, peak working set "
              << end.peakWorkingSetBytes / (1024 * 1024) << " MB" << std::endl;
    // the v1.5 Z1 budget: DuckDB's own limit plus 1.5 GB for the app (at 100M rows the table alone would be ~6 GB)
    const std::uint64_t budget = lowSpecProfile().duckdbMemoryBytes + 1536ull * 1024 * 1024;
    EXPECT_LT(peak, budget) << "peak private bytes over DuckDB's limit + 1.5 GB";
}

// v1.5 L6 (Z6): the soak. One window and one project for EDA_SOAK_MINUTES (skipped when unset), with the
// customers and sensors samples. Every cycle switches to the other dataset (which clears Explore's charts and the
// Answer page's runs), draws three gallery charts, runs Auto insights on the Answer page and exports the report.
// Private bytes are read at the end of every cycle. Pass: the median of the last 10 % of cycles is within 5 % of
// the median of the first 10 % after 3 warm-up cycles; caches fill for about 15 minutes, so only a run of hours can pass. One line per cycle goes to stderr ("[soak] cycle …").
TEST_F(AllFeatures, SoakKeepsMemoryFlat) {
    const int minutes = qEnvironmentVariableIntValue("EDA_SOAK_MINUTES");
    if (minutes <= 0) GTEST_SKIP() << "set EDA_SOAK_MINUTES (the plan: 480)";
    MainWindow w(services);
    w.resize(1400, 900);
    w.show();
    ASSERT_TRUE(w.newProject(dir / "Soak.edaproj", "Soak"));
    w.openSample(data::samples::Sample::Customers);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 1; }, 2 * kMinute));
    w.openSample(data::samples::Sample::Sensors);
    ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == 2; }, 2 * kMinute));
    ExplorePage* ex = w.explorePage();
    w.workspace()->setCurrentWidget(ex);
    std::vector<double> privMb;
    QElapsedTimer clock;
    clock.start();
    for (int cycle = 0; clock.elapsed() < qint64(minutes) * 60000; ++cycle) {
        SCOPED_TRACE(cycle);
        select(w, cycle % 2 ? "sample_sensors" : "sample_customers");
        if (HasFatalFailure()) return;
        ex->showAnswer(false);
        const auto roles = rolesOf(services, *ex->dataset());
        for (charts::GalleryKind k : {charts::GalleryKind::Column, charts::GalleryKind::Line, charts::GalleryKind::Donut}) {
            const auto spec = defaultGallerySpec(k, roles);
            if (!spec) continue;
            QPointer<GalleryChart> g = qobject_cast<GalleryChart*>(ex->addGallery(*spec));
            ASSERT_NE(g, nullptr);
            ASSERT_TRUE(waitFor([&] { return !g || (!g->isBusy() && g->renders() > 0); }, kMinute)) << activeJobs();
            ASSERT_TRUE(g) << "the chart was closed while it drew";
        }
        ex->showAnswer(true);
        AnswerPage* page = ex->answerPage();
        ASSERT_TRUE(waitFor([&] { return page->roles().has_value() && page->runs().empty() && !page->busy(); }, kMinute));
        page->autoInsights();
        ASSERT_TRUE(waitFor([&] { return !page->busy() && !page->runs().empty(); }, 2 * kMinute));
        const QString html = w.exportReport();
        ASSERT_FALSE(html.isEmpty());
        ASSERT_TRUE(waitFor([&] { return activeJobs() == "no job running"; }, 2 * kMinute)) << activeJobs();
        const QFileInfo report(html);  // a long run would leave tens of thousands of reports
        for (const QFileInfo& f : report.dir().entryInfoList({report.completeBaseName() + ".*"}, QDir::Files)) QFile::remove(f.filePath());
        jobLog.clear();  // the test's own record, not the app's
        QCoreApplication::processEvents();
        // The app runs inside exec(), which deletes what deleteLater() left. Here the test calls the window from outside
        // an event loop, where Qt keeps those objects until told otherwise.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const MemorySnapshot s = currentMemory();
        privMb.push_back(double(s.privateBytes) / 1048576.0);
        std::fprintf(stderr, "[soak] cycle %d at %.1f min: private %.1f MB, working set %.1f MB\n", cycle, clock.elapsed() / 60000.0, privMb.back(),
                     double(s.workingSetBytes) / 1048576.0);
    }
    w.closeProject();
    ASSERT_GE(privMb.size(), 23u) << "too few cycles to judge growth";
    const auto median = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    const std::size_t warm = 3, tenth = std::max<std::size_t>(2, (privMb.size() - warm) / 10);
    const double first = median({privMb.begin() + warm, privMb.begin() + warm + tenth});
    const double last = median({privMb.end() - tenth, privMb.end()});
    std::fprintf(stderr, "[soak] %zu cycles in %d min: private %.1f MB at the start, %.1f MB at the end (%+.1f %%)\n", privMb.size(), minutes, first, last,
                 100.0 * (last - first) / first);
    EXPECT_LT(last, first * 1.05) << "memory grew by more than 5 %";
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
