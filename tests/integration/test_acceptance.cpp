// End-to-end acceptance test (roadmap 1.0b + G6), only in -Mode full: real public datasets
// (docs/VALIDATION.md, outside the repo) go through the real main window: import -> suggestions ->
// statistics -> charts -> (text grouping with the real worker) -> report -> reopen the project.
// Low-spec profile, database on disk as in the app. A dataset that is not on this PC is skipped.
#include <gtest/gtest.h>

#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <set>

#include "core/HostSizing.h"
#include "data/rules/Rules.h"
#include "data/transform/TextGroups.h"
#include "project/ProjectSession.h"
#include "support/TestUtil.h"
#include "ui/DataPage.h"
#include "ui/ExplorePage.h"
#include "ui/ImportWizard.h"
#include "ui/JobController.h"
#include "ui/MainWindow.h"
#include "ui/OverviewPage.h"
#include "ui/StatisticsPage.h"
#include "ui/SuggestionsPanel.h"
#include "ui/charts/ChartBackend.h"

using namespace eda;
using namespace eda::ui;
namespace fs = std::filesystem;

namespace {

constexpr int kMinute = 60000;

fs::path dataDir() { return test::setting("EDA_DATA_DIR", EDA_DATA_DIR_DEFAULT); }

struct Acceptance : ::testing::Test {
    test::TempDir dir{"acceptance"};
    std::shared_ptr<data::Database> db;
    data::DatasetCatalog catalog;
    std::shared_ptr<JobManager> jobs;
    std::unique_ptr<JobController> controller;
    Services services;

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
        QObject::connect(controller.get(), &JobController::jobUpdated, [](const JobSnapshot& s) {
            if (isTerminal(s.state) && (s.state == JobState::Failed || s.runMs > 1000))
                std::cout << "  job " << s.name << ": " << toString(s.state) << ", " << s.runMs / 1000 << " s " << s.error << std::endl;
        });
        services = Services{db, &catalog, controller.get(), dir.path(), {}};
        services.layoutFile = dir / "layout.ini";
        const fs::path worker = EDA_TEST_LABEL_WORKER;
        services.textGroups.python = worker / ".venv" / "Scripts" / "python.exe";
        services.textGroups.script = worker / "label_job.py";
    }
    void TearDown() override {
        jobs->shutdown();
        controller.reset();
    }
    bool waitFor(const std::function<bool()>& pred, int timeoutMs) {
        QElapsedTimer t;
        t.start();
        while (!pred() && t.elapsed() < timeoutMs) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return pred();
    }
    std::int64_t count(const std::string& sql) {
        auto conn = data::Connection::connect(db);
        auto n = data::queryInt64(*conn, sql);
        EXPECT_TRUE(n.isOk()) << n.status().toString() << " in " << sql;
        return n.isOk() ? *n : -1;
    }

    // The current dataset after an import, with its column profile; it must have `rows` rows.
    void expectLoaded(MainWindow& w, int datasets, std::uint64_t rows) {
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == datasets; }, 15 * kMinute));
        ASSERT_TRUE(w.dataPage()->currentDataset().has_value());
        const auto ds = *w.dataPage()->currentDataset();
        EXPECT_EQ(ds.rowCount, rows) << ds.name;
        EXPECT_EQ(count("SELECT count(*) FROM " + ds.relation), std::int64_t(rows));
        ASSERT_TRUE(waitFor([&] { return services.profiles->count(ds.id) > 0; }, 5 * kMinute)) << "column profile; unfinished jobs: " << controller->activeCount();
        EXPECT_EQ(w.overviewPage()->tileCount(), datasets);
    }
    void importCsv(MainWindow& w, const fs::path& file) {
        ImportWizard* wizard = w.dataPage()->openCsvWizard(QString::fromStdWString(file.wstring()), data::StorageMode::Imported);
        ASSERT_TRUE(waitFor([&] { return wizard->isReady() && !wizard->isBusy(); }, kMinute));
        wizard->accept();
    }
    // Runs the data checks to the end and prints them.
    std::set<std::string> checks(MainWindow& w) {
        const int id = w.dataPage()->currentDataset()->id;
        EXPECT_TRUE(waitFor([&] {
            auto* p = w.suggestions();
            return p->dataset() && p->dataset()->id == id && p->hasResults() && !p->isBusy();
        }, 20 * kMinute));
        std::set<std::string> kinds;
        for (const auto& s : w.suggestions()->suggestions()) {
            kinds.insert(s.kind);
            EXPECT_LE(s.rowsAffected, s.rowsUsed) << s.kind;
            EXPECT_FALSE(s.evidence.empty()) << s.kind;
            for (const char* word : {"turbine", "farm", "rated"}) EXPECT_EQ(s.evidence.find(word), std::string::npos) << s.evidence;
            std::cout << "  " << s.kind << " [" << s.column << "] " << s.rowsAffected << " rows\n";
        }
        return kinds;
    }
    // One statistics test through the page; `means` = "hour" repeats it on hourly means per group.
    void runTest(MainWindow& w, const char* column, const char* other, const char* test, const char* means, analytics::stats::TestResult& out) {
        StatisticsPage* page = w.statisticsPage();
        ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, kMinute));
        page->tabs()->setCurrentIndex(1);
        auto* columnBox = page->findChild<QComboBox*>("stats.column");
        auto* otherBox = page->findChild<QComboBox*>("stats.other");
        auto* testBox = page->findChild<QComboBox*>("stats.test");
        auto* run = page->findChild<QPushButton*>("stats.run");
        const auto otherIndex = [&] { return *other ? otherBox->findData(other) : 0; };  // the first entry: (nothing)
        ASSERT_TRUE(waitFor([&] { return columnBox->findData(column) >= 0 && otherIndex() >= 0; }, kMinute)) << column << ", " << other;
        columnBox->setCurrentIndex(columnBox->findData(column));
        otherBox->setCurrentIndex(otherIndex());
        ASSERT_TRUE(waitFor([&] { return testBox->findData(test) >= 0; }, 2 * kMinute)) << test << " is not offered";
        testBox->setCurrentIndex(testBox->findData(test));
        ASSERT_TRUE(waitFor([&] { return run->isEnabled(); }, kMinute));
        QSignalSpy ready(page, &StatisticsPage::resultReady);
        run->click();
        ASSERT_TRUE(waitFor([&] { return ready.count() == 1; }, 10 * kMinute)) << test;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // the buttons of the previous card
        if (*means) {
            auto* button = page->findChild<QPushButton*>(QStringLiteral("stats.means.%1").arg(QLatin1String(means)));
            ASSERT_NE(button, nullptr) << "hourly means need a time column";
            button->click();
            ASSERT_TRUE(waitFor([&] { return ready.count() == 2; }, 10 * kMinute)) << test << " on means";
        }
        ASSERT_TRUE(page->lastResult().has_value());
        out = *page->lastResult();
        EXPECT_EQ(out.test, test);
        EXPECT_GT(out.n, 0);
        EXPECT_TRUE(out.p >= 0 && out.p <= 1) << out.p;
        std::cout << "  " << out.test << " on " << out.dataNote << ": n = " << out.n << ", p = " << out.p << "\n";
    }
    // Every chart the dataset's columns allow renders and exports its numbers.
    std::set<ChartKind> charts(MainWindow& w) {
        std::set<ChartKind> shown;
        ExplorePage* ex = w.explorePage();
        EXPECT_FALSE(ex->advice().empty());
        for (const auto& a : ex->advice()) EXPECT_TRUE(ex->canAdd(a.kind)) << toString(a.kind);
        for (ChartKind k : allChartKinds()) {
            if (!ex->canAdd(k)) {
                EXPECT_EQ(ex->addChart(k), nullptr) << toString(k);
                continue;
            }
            ChartView* v = ex->addChart(k);
            if (!v) {
                ADD_FAILURE() << toString(k);
                continue;
            }
            EXPECT_TRUE(waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 5 * kMinute)) << toString(k);
            EXPECT_FALSE(v->csvText().isEmpty()) << toString(k);
            shown.insert(k);
            std::cout << "  chart " << toString(k) << ": " << int(v->lastRenderMs()) << " ms, " << v->badgeText().toStdString() << "\n";
        }
        return shown;
    }
    // A test that cannot run says why on its card.
    void expectRefused(MainWindow& w, const char* column, const char* test, const char* reason) {
        StatisticsPage* page = w.statisticsPage();
        ASSERT_TRUE(waitFor([&] { return page->tabs() != nullptr; }, kMinute));
        page->tabs()->setCurrentIndex(1);
        auto* columnBox = page->findChild<QComboBox*>("stats.column");
        auto* testBox = page->findChild<QComboBox*>("stats.test");
        ASSERT_TRUE(waitFor([&] { return columnBox->findData(column) >= 0; }, kMinute));
        columnBox->setCurrentIndex(columnBox->findData(column));
        page->findChild<QComboBox*>("stats.other")->setCurrentIndex(0);
        ASSERT_TRUE(waitFor([&] { return testBox->findData(test) >= 0; }, kMinute));
        testBox->setCurrentIndex(testBox->findData(test));
        QSignalSpy failed(page, &StatisticsPage::testFailed);
        page->findChild<QPushButton*>("stats.run")->click();
        ASSERT_TRUE(waitFor([&] { return failed.count() == 1; }, 2 * kMinute));
        EXPECT_TRUE(failed.at(0).at(0).toString().contains(QString::fromUtf8(reason))) << failed.at(0).at(0).toString().toStdString();
    }
    void groupTexts(MainWindow& w, const char* column, int datasets, std::uint64_t rows) {
        w.groupTexts(column);
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() == datasets; }, 25 * kMinute)) << "grouped dataset";
        const auto all = catalog.list();
        const auto ds = *std::max_element(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        EXPECT_EQ(ds.rowCount, rows);
        const std::int64_t groups = count("SELECT count(DISTINCT " + std::string(data::transform::kTextGroupColumn) + ") FROM " + ds.relation + " WHERE " +
                                          data::transform::kTextGroupColumn + " >= 0");
        EXPECT_GE(groups, 3);
        std::cout << "  " << groups << " text groups\n";
    }
    void expectReport(MainWindow& w, const std::vector<std::string>& texts) {
        const QString html = w.exportReport();
        ASSERT_FALSE(html.isEmpty());
        const QString pdf = html.chopped(5) + ".pdf";
        ASSERT_TRUE(waitFor([&] {
            QFile f(pdf);
            return f.open(QIODevice::ReadOnly) && f.readAll().trimmed().endsWith("%%EOF");
        }, 15 * kMinute));
        QFile f(html);
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        const std::string text = f.readAll().toStdString();
        for (const auto& t : texts) EXPECT_NE(text.find(t), std::string::npos) << "not in the report: " << t;
        EXPECT_EQ(text.find("src=\"http"), std::string::npos) << "offline";
        std::cout << "  report " << text.size() << " bytes, PDF " << QFileInfo(pdf).size() << " bytes\n";
    }
    // Closing and reopening the project brings back the datasets (by name -> rows) and the results.
    void expectReopens(const fs::path& project, const std::map<std::string, std::uint64_t>& rows, int results) {
        MainWindow w(services);
        const auto before = catalog.list().size();
        ASSERT_TRUE(w.openProject(project));
        ASSERT_TRUE(waitFor([&] { return w.dataPage()->datasetCount() >= int(rows.size()) && controller->activeCount() == 0; }, 20 * kMinute));
        std::map<std::string, std::uint64_t> got;  // versions with the same name count once
        const auto all = catalog.list();
        for (std::size_t i = before; i < all.size(); ++i) got[all[i].name] = all[i].rowCount;
        EXPECT_EQ(got, rows);
        EXPECT_EQ(w.statisticsPage()->savedResults().size(), results);
        ASSERT_TRUE(waitFor([&] { return controller->activeCount() == 0; }, 20 * kMinute));
    }
    void finishJobs() { ASSERT_TRUE(waitFor([&] { return controller->activeCount() == 0; }, 20 * kMinute)); }
};

std::vector<fs::path> filesStartingWith(const fs::path& folder, const std::string& prefix) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec))
        if (e.path().filename().string().rfind(prefix, 0) == 0) out.push_back(e.path());
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// Roadmap 1.0b: six files of one year -> one dataset with a group column.
TEST_F(Acceptance, SixGroupTimeSeriesAndStatusTexts) {
    const fs::path folder = dataDir() / "kelmarsh" / "extracted-2020";
    const auto series = filesStartingWith(folder, "Turbine_Data_"), status = filesStartingWith(folder, "Status_");
    if (series.size() != 6 || status.size() != 6) GTEST_SKIP() << "Kelmarsh 2020 is not on this PC";
    const fs::path proj = dir / "Series.edaproj";
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Series"));
        w.importUnion(series, {}, "series");
        ASSERT_NO_FATAL_FAILURE(expectLoaded(w, 1, 6u * 366u * 144u));
        const auto ds = *w.dataPage()->currentDataset();
        EXPECT_EQ(ds.columns.size(), 300u) << "299 columns and the source";
        EXPECT_EQ(count("SELECT count(DISTINCT source) FROM " + ds.relation), 6);
        const auto roles = rolesOf(services, ds);
        EXPECT_EQ(roles.time, "# Date and time");
        EXPECT_EQ(roles.entity, "source");
        EXPECT_TRUE(checks(w).count("missing_values"));

        analytics::stats::TestResult r;
        ASSERT_NO_FATAL_FAILURE(runTest(w, "Power (kW)", "source", "welch_anova", "hour", r));
        EXPECT_TRUE(QString::fromStdString(r.dataNote).startsWith("hourly means per source")) << r.dataNote;
        EXPECT_LE(r.n, 6 * 366 * 24);
        EXPECT_EQ(r.groups.size(), 6u);
        ASSERT_NO_FATAL_FAILURE(runTest(w, "Power (kW)", "source", "welch_t", "hour", r));
        EXPECT_LE(r.n, 2 * 366 * 24);
        EXPECT_EQ(r.groups.size(), 2u);
        const auto shown = charts(w);
        EXPECT_TRUE(shown.count(ChartKind::TimeSeries) && shown.count(ChartKind::SmallMultiples));

        w.importUnion(status, {}, "status");
        ASSERT_NO_FATAL_FAILURE(expectLoaded(w, 2, 57515));
        (void)checks(w);
        ASSERT_NO_FATAL_FAILURE(runTest(w, "Status", "source", "chi2_independence", "", r));
        EXPECT_EQ(r.n, count("SELECT count(*) FROM " + w.dataPage()->currentDataset()->relation + " WHERE Status IS NOT NULL AND source IS NOT NULL"));
        EXPECT_EQ(w.statisticsPage()->savedResults().size(), 5) << "two tests on rows and on hourly means, one chi-square";
        if (const auto why = workers::textGroupUnavailableReason(services.textGroups); why.empty())
            ASSERT_NO_FATAL_FAILURE(groupTexts(w, "Message", 3, 57515));
        else
            ADD_FAILURE() << "text grouping could not run: " << why;
        ASSERT_NO_FATAL_FAILURE(expectReport(w, {"57,515", "Statistics results", "Chi-square"}));
        ASSERT_NO_FATAL_FAILURE(finishJobs());
        w.closeProject();
    }
    expectReopens(proj, {{"series", 6u * 366u * 144u}, {"status", 57515u}, {"status · groups of Message", 57515u}}, 5);
}

TEST_F(Acceptance, TableWithoutTime) {
    const fs::path file = dataDir() / "uci" / "students-697" / "extracted" / "data.csv";
    if (!fs::exists(file)) GTEST_SKIP() << file;
    const fs::path proj = dir / "Table.edaproj";
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Table"));
        ASSERT_NO_FATAL_FAILURE(importCsv(w, file));
        ASSERT_NO_FATAL_FAILURE(expectLoaded(w, 1, 4424));
        const auto roles = rolesOf(services, *w.dataPage()->currentDataset());
        EXPECT_EQ(roles.time, "");
        EXPECT_EQ(roles.target, "Target");
        const auto kinds = checks(w);
        EXPECT_FALSE(kinds.empty());
        for (const char* k : {"timestamp_gap", "timestamp_duplicate", "flatline", "stuck_sensor", "dst_anomaly", "correlation_drift"}) EXPECT_FALSE(kinds.count(k)) << k;
        analytics::stats::TestResult r;
        ASSERT_NO_FATAL_FAILURE(runTest(w, "Admission grade", "Target", "welch_anova", "", r));
        EXPECT_EQ(r.n, 4424);
        EXPECT_EQ(r.groups.size(), 3u);
        EXPECT_EQ(w.statisticsPage()->findChild<QPushButton*>("stats.means.hour"), nullptr) << "no time column";
        ASSERT_NO_FATAL_FAILURE(runTest(w, "Admission grade", "Age at enrollment", "spearman", "", r));
        const auto shown = charts(w);
        EXPECT_FALSE(shown.count(ChartKind::TimeSeries));
        for (ChartKind k : {ChartKind::Bars, ChartKind::Box, ChartKind::ScatterMatrix, ChartKind::Missing, ChartKind::Histogram}) EXPECT_TRUE(shown.count(k)) << toString(k);
        ASSERT_NO_FATAL_FAILURE(expectReport(w, {"4,424", "Admission grade"}));
        ASSERT_NO_FATAL_FAILURE(finishJobs());
        w.closeProject();
    }
    expectReopens(proj, {{"data", 4424u}}, 2);
}

TEST_F(Acceptance, TimeSeriesWithoutGroups) {
    const fs::path file = dataDir() / "uci" / "metro-traffic-492" / "extracted" / "Metro_Interstate_Traffic_Volume.csv";
    if (!fs::exists(file)) GTEST_SKIP() << file;
    const fs::path proj = dir / "Hourly.edaproj";
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Hourly"));
        ASSERT_NO_FATAL_FAILURE(importCsv(w, file));
        ASSERT_NO_FATAL_FAILURE(expectLoaded(w, 1, 48204));
        const auto roles = rolesOf(services, *w.dataPage()->currentDataset());
        EXPECT_EQ(roles.time, "date_time");
        EXPECT_EQ(roles.entity, "");
        const auto kinds = checks(w);
        EXPECT_TRUE(kinds.count("timestamp_gap"));
        EXPECT_TRUE(kinds.count("timestamp_duplicate"));
        analytics::stats::TestResult r;
        ASSERT_NO_FATAL_FAILURE(runTest(w, "traffic_volume", "weather_main", "kruskal", "", r));
        EXPECT_EQ(r.n, 48204);
        const auto shown = charts(w);
        EXPECT_TRUE(shown.count(ChartKind::TimeSeries) && shown.count(ChartKind::SmallMultiples));
        ASSERT_NO_FATAL_FAILURE(expectReport(w, {"48,204", "traffic_volume"}));
        ASSERT_NO_FATAL_FAILURE(finishJobs());
        w.closeProject();
    }
    expectReopens(proj, {{"Metro_Interstate_Traffic_Volume", 48204u}}, 1);
}

TEST_F(Acceptance, TextCollection) {
    const fs::path file = dataDir() / "banking77" / "train.csv";
    if (!fs::exists(file)) GTEST_SKIP() << file;
    const fs::path proj = dir / "Texts.edaproj";
    {
        MainWindow w(services);
        w.show();
        ASSERT_TRUE(w.newProject(proj, "Texts"));
        ASSERT_NO_FATAL_FAILURE(importCsv(w, file));
        ASSERT_NO_FATAL_FAILURE(expectLoaded(w, 1, 10003));
        const auto roles = rolesOf(services, *w.dataPage()->currentDataset());
        EXPECT_EQ(roles.texts, (std::vector<std::string>{"text"}));
        EXPECT_TRUE(checks(w).count("high_cardinality")) << "77 categories";
        ASSERT_NO_FATAL_FAILURE(expectRefused(w, "category", "chi2_gof", "more than 50 categories"));
        const auto shown = charts(w);
        EXPECT_TRUE(shown.count(ChartKind::Bars) && shown.count(ChartKind::Missing));
        EXPECT_FALSE(shown.count(ChartKind::Histogram)) << "there are no numbers";
        if (const auto why = workers::textGroupUnavailableReason(services.textGroups); why.empty())
            ASSERT_NO_FATAL_FAILURE(groupTexts(w, "text", 2, 10003));
        else
            ADD_FAILURE() << "text grouping could not run: " << why;
        // label two groups, then compare how many texts have each label
        std::int64_t labelled = 0;
        for (int group = 0; group < 2; ++group) {
            const auto all = catalog.list();
            const auto latest = *std::max_element(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
            labelled += count("SELECT count(*) FROM " + latest.relation + " WHERE " + data::transform::kTextGroupColumn + " = " + std::to_string(group));
            w.labelTextGroup(latest.id, group, group ? "second" : "first");
            ASSERT_TRUE(waitFor([&] { return w.dataPage()->currentDataset() && w.dataPage()->currentDataset()->id > latest.id; }, 2 * kMinute));
        }
        analytics::stats::TestResult r;
        ASSERT_NO_FATAL_FAILURE(runTest(w, data::transform::kTextLabelColumn, "", "chi2_gof", "", r));
        EXPECT_EQ(r.n, labelled) << "the texts of the two labelled groups";
        EXPECT_EQ(r.groups.size(), 2u);
        ASSERT_NO_FATAL_FAILURE(expectReport(w, {"10,003", "Chi-square", "text_label"}));
        ASSERT_NO_FATAL_FAILURE(finishJobs());
        w.closeProject();
    }
    expectReopens(proj, {{"train", 10003u}, {"train · groups of text", 10003u}, {"train · groups of text · labelled", 10003u}}, 1);
}
