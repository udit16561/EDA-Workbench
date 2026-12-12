#include "ui/MainWindow.h"
#include "ui/AssistantPanel.h"
#include "ui/Tour.h"
#include "ui/charts/GalleryChart.h"

#include <QApplication>
#include <QDate>
#include <QRegularExpression>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QUuid>
#include <QCursor>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QActionGroup>
#include <QMenuBar>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPushButton>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>

#include "assistant/Install.h"
#include "assistant/LlamaServer.h"
#include "core/CrashHandler.h"
#include "core/ProcessMetrics.h"
#include "project/ModelResults.h"
#include "project/PipelineResults.h"
#include "project/ProjectLock.h"
#include "project/ProjectSession.h"
#include "project/RecipeExport.h"
#include "project/RunValidation.h"
#include "project/Report.h"
#include "project/StepParams.h"
#include "ui/OverviewPage.h"
#include "ui/DashboardView.h"
#include "ui/ExplorePage.h"
#include "ui/StatisticsPage.h"
#include "ui/SuggestionsPanel.h"
#include "data/rules/Rules.h"
#include "data/import/Xlsx.h"
#include "ui/charts/SelectionModel.h"
#include "ui/AuditPanel.h"
#include "ui/ChartPanel.h"
#include "ui/charts/ChartFormat.h"
#include "ui/theme/PlotStyle.h"
#include "ui/CommandPalette.h"
#include "ui/EnergyPackSettings.h"
#include "ui/ProjectSettingsDialog.h"
#include "ui/SourceImportDialog.h"
#include "ui/DataPage.h"
#include "ui/HeaderCards.h"
#include "ui/DiagnosticsDialog.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/JobsPage.h"
#include "ui/Panels.h"
#include "ui/StartPage.h"
#include "ui/SyntheticDataDialog.h"
#include "ui/CleanDialog.h"
#include "ui/JoinDialog.h"
#include "ui/CompareDialog.h"
#include "ui/PcaDialog.h"
#include "ui/SplitDialog.h"
#include "ui/ValidationDialog.h"
#include "ui/ModelAdvisorDialog.h"
#include "ui/PipelineDialog.h"
#include "ui/HelpDialog.h"
#include "ui/LabelRulesDialog.h"
#include "ui/ReviewDialog.h"
#include "ui/SelfCheck.h"
#include "ui/AppearanceDialog.h"
#include "ui/SaveFile.h"
#include "ui/WindowDialog.h"
#include "data/transform/Windows.h"
#include "data/transform/LabelIssues.h"
#include "data/transform/TextGroups.h"
#include "ui/TextGroupsView.h"
#include "ui/charts/DensityView.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QInputDialog>
#include <QImage>
#include <QBuffer>
#include <QPdfWriter>
#include <QTextDocument>
#include "data/import/MultiFile.h"
#include "ui/WorkflowRail.h"
#include "ui/theme/Tokens.h"

#include <algorithm>
#include <limits>
#include <tuple>
#include <cstdlib>

namespace eda::ui {

namespace {
// Bump when the set or meaning of docks changes; older saved layouts are then ignored.
constexpr int kLayoutVersion = 4;  // 3 (v0.1.1): rail toolbar, chart dock, one layout per page; 4: Statistics stage
constexpr const char* kExactOutlierScoreKey = "analysis/exact_outlier_score";  // Settings > Exact outlier score for text groups (QUESTIONS #69)
using Stage = WorkflowRail::Stage;
}  // namespace

MainWindow::MainWindow(Services services, QWidget* parent) : QMainWindow(parent), services_(std::move(services)) {
    setWindowTitle(tr("EDA & ML Intelligence Workbench"));
    resize(1360, 840);
    setDockNestingEnabled(true);
    // Bottom panels span the full width, as in the §4.1 layout.
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);

    // ---- workspace (centre): tabs for grids, charts, profiles, model results
    workspace_ = new QTabWidget(this);
    workspace_->setObjectName("workspaceTabs");
    workspace_->setDocumentMode(true);
    workspace_->tabBar()->hide();  // the rail navigates; no second row of tabs
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    overview_ = new OverviewPage(services_, workspace_);
    workspace_->addTab(overview_, tr("Overview"));
    dataPage_ = new DataPage(services_, workspace_);
    workspace_->addTab(dataPage_, tr("Data"));
    connect(dataPage_, &DataPage::datasetLoaded, overview_, &OverviewPage::addDataset);
    connect(dataPage_, &DataPage::datasetRemoved, overview_, &OverviewPage::removeDataset);
    connect(overview_, &OverviewPage::openDataset, this, [this](int id) {
        if (dataPage_->selectDataset(id)) showStage(Stage::Import);
    });
    connect(overview_, &OverviewPage::openChecks, this, [this](int id) {
        if (dataPage_->selectDataset(id)) showStage(Stage::Quality);
    });
    connect(overview_, &OverviewPage::sampleRequested, this, &MainWindow::chooseSample);
    selection_ = new SelectionModel(this);
    connect(dataPage_, &DataPage::textColumnToggled, this, &MainWindow::setTextColumn);
    explore_ = new ExplorePage(services_, selection_, workspace_);
    workspace_->addTab(explore_, tr("Explore"));
    connect(dataPage_, &DataPage::currentDatasetChanged, explore_, [this](const std::optional<data::DatasetInfo>& ds) {
        if (!dataPage_->isShowingSelection()) explore_->setDataset(ds);
    });
    connect(explore_, &ExplorePage::sampleRequested, this, &MainWindow::chooseSample);
    statistics_ = new StatisticsPage(services_, workspace_);
    workspace_->addTab(statistics_, tr("Statistics"));
    connect(dataPage_, &DataPage::currentDatasetChanged, statistics_, [this](const std::optional<data::DatasetInfo>& ds) {
        if (!dataPage_->isShowingSelection()) statistics_->setDataset(ds);
    });
    connect(statistics_, &StatisticsPage::sampleRequested, this, &MainWindow::chooseSample);
    connect(statistics_, &StatisticsPage::resultsChanged, this, [this] {
        if (!project_) return;  // kept until the app closes; a project keeps them for good
        if (Status st = project_->saveStatisticsResults(statistics_->savedResults()); !st.isOk())
            reportProjectError(tr("Could not save the statistics results"), st.message());
    });
    connect(statistics_, &StatisticsPage::exportFinished, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 8000);
        else {
            problems_->addProblem(QStringLiteral("Error"), tr("Export statistics results"), message);
            showDock(kProblemsDock);
        }
    });
    suggestions_ = new SuggestionsPanel(services_, this);
    connect(dataPage_, &DataPage::currentDatasetChanged, suggestions_, [this](const std::optional<data::DatasetInfo>& ds) {
        if (dataPage_->isShowingSelection()) return;
        suggestions_->setDataset(ds);
        if (ds) suggestions_->setDismissed(dismissedFor(ds->id));
        // findings come by themselves; not for every version a project replay passes through (test week T2:
        // with one background worker, each version's checks held the next replay step back)
        if (ds && !replaying_ && !suggestions_->hasResults() && !suggestions_->isBusy()) suggestions_->runChecks();
    });
    connect(suggestions_, &SuggestionsPanel::sampleRequested, this, &MainWindow::chooseSample);
    connect(suggestions_, &SuggestionsPanel::askAssistantRequested, this, &MainWindow::showAssistant);
    // v1.1 A2: the Assistant panel (header button, Ctrl+K), its history saved with the project
    assistant_ = new AssistantPanel(services_, this);
    connect(dataPage_, &DataPage::currentDatasetChanged, assistant_, [this](const std::optional<data::DatasetInfo>& ds) {
        if (!dataPage_->isShowingSelection()) assistant_->setDataset(ds);
    });
    connect(assistant_, &AssistantPanel::historyChanged, this, [this] {
        if (!project_) return;
        if (Status st = project_->saveAssistantHistory(assistant_->history()); !st.isOk())
            reportProjectError(tr("Could not save the Assistant's history"), st.message());
    });
    connect(assistant_, &AssistantPanel::installRequested, this, &MainWindow::installAssistant);
    connect(assistant_, &AssistantPanel::chartRequested, this, &MainWindow::chartAssistantAnswer);
    connect(assistant_, &AssistantPanel::chartSpecRequested, this, [this](const data::charts::GallerySpec& spec, const QString& made) {
        showStage(Stage::Explore);
        if (auto* g = qobject_cast<GalleryChart*>(explore_->addGallery(spec))) g->setAssistantNote(tr("Assistant made: %1").arg(made));
    });
    connect(suggestions_, &SuggestionsPanel::checksFinished, this,
            [this](const data::DatasetInfo& ds, const std::vector<data::rules::Suggestion>& list) {
                const auto dismissed = dismissedFor(ds.id);
                const bool warnings = std::any_of(list.begin(), list.end(), [&](const auto& s) { return s.severity != "info" && !dismissed.count(s.id); });
                workflow_->setState(Stage::Quality, warnings ? WorkflowRail::State::Issues : WorkflowRail::State::Done);
                for (const auto& s : list) {
                    if (s.severity == "info" || dismissed.count(s.id) || !reportedSuggestions_.insert(s.id).second) continue;
                    problems_->addProblem(s.severity == "error" ? QStringLiteral("Error") : QStringLiteral("Warning"),
                                          tr("Suggestion · %1").arg(QString::fromStdString(ds.name)),
                                          QString::fromStdString(s.title + ": " + s.evidence));
                }
            });
    connect(suggestions_, &SuggestionsPanel::showRows, this, [this](const data::rules::Suggestion& s) {
        dataPage_->showWhere(s.predicate, QString::fromStdString(s.title));
        if (stage_ != Stage::Quality) showStage(Stage::Import);  // on Quality the grid is already the page
    });
    connect(suggestions_, &SuggestionsPanel::applyRequested, this, [this](const data::DatasetInfo& base, const data::rules::Suggestion& s) {
        QJsonObject p{{"suggestion_id", QString::fromStdString(s.id)}, {"kind", QString::fromStdString(s.kind)},
                      {"action", QString::fromStdString(s.action)}, {"column", QString::fromStdString(s.column)},
                      {"predicate", QString::fromStdString(s.predicateTemplate)},  // relation-free: replays on any session
                      {"flag_column", QString::fromStdString(data::rules::defaultFlagColumn(s.kind, s.column))},
                      {"name", QString::fromStdString(base.name + " · " + s.kind + (s.column.empty() ? "" : " " + s.column))}};
        applySuggestion(base, p, {});
    });
    connect(suggestions_, &SuggestionsPanel::dismissRequested, this, [this](const data::DatasetInfo& base, const data::rules::Suggestion& s) {
        const auto it = datasetOutput_.find(base.id);
        if (!project_ || it == datasetOutput_.end()) return;  // session only: remembered until the app closes
        auto step = project_->appendStep("suggestion.dismiss",
                                         QJsonObject{{"suggestion_id", QString::fromStdString(s.id)}, {"kind", QString::fromStdString(s.kind)},
                                                     {"title", QString::fromStdString(s.title)}},
                                         {it->second}, "user");
        if (!step) reportProjectError(tr("Could not record the dismissal"), step.status().message());
    });
    // AI week part 2: the data audit on Overview
    {
        AuditPanel* panel = overview_->auditPanel();
        connect(dataPage_, &DataPage::currentDatasetChanged, this, [this](const std::optional<data::DatasetInfo>& ds) { showAuditFor(ds); });
        connect(panel, &AuditPanel::runRequested, this, &MainWindow::runAudit);
        connect(panel, &AuditPanel::cancelRequested, this, [this] {
            if (auditJob_) services_.jobs->cancel(auditJob_);
        });
        connect(panel, &AuditPanel::showRows, this, [this](const analytics::audit::Finding& f) {
            const auto ds = dataPage_->currentBaseDataset();
            if (!ds || f.predicateTemplate.empty()) return;
            dataPage_->showWhere(data::rules::bindPredicate(f.predicateTemplate, ds->relation), QString::fromStdString(f.title));
            showStage(Stage::Import);
        });
        connect(panel, &AuditPanel::applyRequested, this, &MainWindow::applyFinding);
        connect(panel, &AuditPanel::dismissRequested, this, &MainWindow::dismissFinding);
        connect(panel, &AuditPanel::pipelineRequested, this, [this] { openPipelineBuilder(); });
        panel->setAssistant(services_.assistant != nullptr, QString::fromStdString(services_.assistantLockedReason));
        connect(panel, &AuditPanel::explainRequested, this, [this](const analytics::audit::Finding& f) { askAboutAudit(f.id, f); });
        connect(panel, &AuditPanel::summaryRequested, this, [this] { askAboutAudit("summary"); });
        connect(panel, &AuditPanel::nextRequested, this, [this] { askAboutAudit("next"); });
    }
    connect(suggestions_, &SuggestionsPanel::openChartRequested, this, [this](const QString& kind, const QString& x, const QString& y) {
        const ChartKind k = kind == QLatin1String("histogram")   ? ChartKind::Histogram
                            : kind == QLatin1String("density")     ? ChartKind::Density
                            : kind == QLatin1String("correlation") ? ChartKind::Correlation
                                                                   : ChartKind::TimeSeries;
        showStage(Stage::Explore);
        explore_->addChart(k, x.toStdString(), y.toStdString());
    });
    connect(explore_, &ExplorePage::showSelectionInGrid, this, [this] {
        dataPage_->showSelection(selection_->selection());
        showStage(Stage::Import);
    });
    connect(selection_, &SelectionModel::changed, this, [this] {
        // the grid follows a selection once it shows one; clearing restores all rows
        if (selection_->isEmpty()) dataPage_->showSelection(std::nullopt);
        else if (dataPage_->isShowingSelection()) dataPage_->showSelection(selection_->selection());
    });
    setCentralWidget(workspace_);

    // ---- workflow rail (left, full height, fixed)
    workflow_ = new WorkflowRail;
    auto* railBar = new QToolBar(tr("Workflow"), this);
    railBar->setObjectName("railBar");
    railBar->setMovable(false);
    railBar->setFloatable(false);
    railBar->setContextMenuPolicy(Qt::PreventContextMenu);
    railBar->toggleViewAction()->setVisible(false);
    railBar->addWidget(workflow_);
    addToolBar(Qt::LeftToolBarArea, railBar);
    connect(workflow_, &WorkflowRail::stageActivated, this, &MainWindow::showStage);
    connect(workflow_, &WorkflowRail::problemsRequested, this, [this](WorkflowRail::Stage) {
        showStage(Stage::Quality);
        showDock(kProblemsDock);
    });
    // Pages opened from elsewhere (Show rows, a chart command, a drop) move the rail with them.
    connect(workspace_, &QTabWidget::currentChanged, this, [this] {
        if (switchingPage_) return;
        QWidget* w = workspace_->currentWidget();
        Stage s = stage_;
        if (w == startPage_) s = Stage::Start;
        else if (w == overview_) s = Stage::Overview;
        else if (w == explore_) s = Stage::Explore;
        else if (w == statistics_) s = Stage::Statistics;
        else if (w == dataPage_) s = stage_ == Stage::Quality ? Stage::Quality : Stage::Import;
        if (s != stage_) showStage(s);
    });

    QLabel* info = dataPage_->infoPanel();
    info->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    jobsPage_ = new JobsPage(services_, this);
    log_ = new LogPanel(this);
    problems_ = new ProblemsPanel(services_.jobs, this);
    steps_ = new StepsPanel(this);
    connect(dataPage_, &DataPage::datasetAdded, steps_, &StepsPanel::addStep);
    connect(dataPage_, &DataPage::csvImported, this, &MainWindow::onCsvImported);
    connect(dataPage_, &DataPage::sourcesChosen, this, &MainWindow::openSources);
    connect(dataPage_, &DataPage::profileReady, this, [this](int id) {
        if (explore_->dataset() && explore_->dataset()->id == id) explore_->updateRoles();
    });
    connect(dataPage_, &DataPage::csvImportFailed, this, [this](const QString& file, const QString& msg) {
        problems_->addProblem(QStringLiteral("Error"), tr("Import %1").arg(file), msg);
        showDock(kProblemsDock);
    });
    connect(dataPage_, &DataPage::datasetCountChanged, this, [this](int n) {
        workflow_->setState(WorkflowRail::Stage::Import, n > 0 ? WorkflowRail::State::Done : WorkflowRail::State::NotStarted);
    });

    addDock(kInspectorDock, tr("Inspector"), info, Qt::RightDockWidgetArea);
    chartPanel_ = new ChartPanel(selection_, this);
    connect(explore_, &ExplorePage::currentChartChanged, chartPanel_, &ChartPanel::setChart);
    connect(chartPanel_, &ChartPanel::showSelectionInGrid, explore_, &ExplorePage::showSelectionInGrid);
    QDockWidget* stepsDock = addDock(kStepsDock, tr("Steps"), steps_, Qt::BottomDockWidgetArea);
    QDockWidget* problemsDock = addDock(kProblemsDock, tr("Problems"), problems_, Qt::BottomDockWidgetArea);
    QDockWidget* jobsDock = addDock(kJobsDock, tr("Jobs"), jobsPage_, Qt::BottomDockWidgetArea);
    QDockWidget* logDock = addDock(kLogDock, tr("Log"), log_, Qt::BottomDockWidgetArea);
    QDockWidget* suggestionsDock = addDock(kSuggestionsDock, tr("Suggestions"), suggestions_, Qt::RightDockWidgetArea);
    QDockWidget* chartDock = addDock(kChartDock, tr("Chart"), chartPanel_, Qt::RightDockWidgetArea);
    QDockWidget* assistantDock = addDock(kAssistantDock, tr("Assistant"), assistant_, Qt::RightDockWidgetArea);
    tabifyDockWidget(dock(kInspectorDock), suggestionsDock);
    tabifyDockWidget(suggestionsDock, chartDock);
    tabifyDockWidget(chartDock, assistantDock);
    // Plot style: the Style button of a chart opens this panel at its style section.
    connect(explore_, &ExplorePage::chartStyleRequested, this, [this, chartDock](ChartView* v) {
        chartPanel_->setChart(v);
        chartDock->show();
        chartDock->raise();
        chartPanel_->showStyle();
    });
    connect(chartPanel_, &ChartPanel::saveAsUserDefault, this, [this](const plotstyle::PlotStyle& s) {
        plotstyle::Styles::instance().setUser(s);
        QSettings st(layoutFilePath(), QSettings::IniFormat);
        plotstyle::Styles::saveUser(st, s);
        statusBar()->showMessage(tr("Saved as your default chart style."), 5000);
    });
    connect(chartPanel_, &ChartPanel::useInProject, this, [this](const plotstyle::PlotStyle& s) {
        if (!project_) return;
        plotstyle::Styles::instance().setProject(s);
        statusBar()->showMessage(tr("Charts of this project without their own style use this style now."), 5000);
    });
    // v1.1: the styles are written after the repaint, once per burst of edits (a palette switch stays < 150 ms
    // even on a slow disk); a pending write is done before the project closes or the window goes.
    const auto saveSoon = [this] {
        if (!project_ || styleSavePending_) return;  // without a project a chart's style lasts until the app closes
        styleSavePending_ = true;
        QTimer::singleShot(0, this, &MainWindow::saveChartStyles);
    };
    connect(&plotstyle::Styles::instance(), &plotstyle::Styles::projectEdited, this, saveSoon);
    connect(&ChartFormats::instance(), &ChartFormats::edited, this, saveSoon);  // v1.1 F: gallery chart formats
    connect(explore_->dashboard(), &DashboardView::edited, this, saveSoon);      // v1.1 D: the dashboards
    dock(kInspectorDock)->raise();
    tabifyDockWidget(stepsDock, problemsDock);
    tabifyDockWidget(problemsDock, jobsDock);
    tabifyDockWidget(jobsDock, logDock);
    stepsDock->raise();
    resizeDocks({dock(kInspectorDock)}, {320}, Qt::Horizontal);
    resizeDocks({stepsDock}, {220}, Qt::Vertical);
    connect(problems_, &ProblemsPanel::countChanged, this, [problemsDock, this](int n) {
        problemsDock->setWindowTitle(n ? tr("Problems (%1)").arg(n) : tr("Problems"));
    });

    // ---- status bar: the thin bar of bottom panels, then friendly status (technical numbers are in
    // Help > Diagnostics)
    buildStatusBar();
    connect(dataPage_, &DataPage::statusMessage, this, &MainWindow::showStatus);
    // Bottom panels open on activity: Jobs while jobs run (closed again when it opened by itself).
    connect(services_.jobs, &JobController::jobUpdated, this, [this](const JobSnapshot& snap) {
        QDockWidget* jobs = dock(kJobsDock);
        if (snap.state == JobState::Running && jobs->isHidden() && stage_ != Stage::Start) {
            jobsAutoShown_ = true;
            showDock(kJobsDock);
        }
        updateStatus();
        if (replaying_ && isTerminal(snap.state)) {  // a failed step: the replay is over when no job is left for a while
            QTimer::singleShot(2000, this, [this] {
                if (services_.jobs->activeCount() == 0) finishReplay(true);
            });
        }
        if (jobsAutoShown_ && services_.jobs->activeCount() == 0) {
            QTimer::singleShot(2500, this, [this] {
                if (jobsAutoShown_ && services_.jobs->activeCount() == 0) {
                    jobsAutoShown_ = false;
                    if (QDockWidget* j = dock(kJobsDock)) j->hide();
                }
            });
        }
    });

    metrics_ = new MetricsMonitor(this);
    connect(metrics_, &MetricsMonitor::sampled, this, &MainWindow::onMetrics);

    setAcceptDrops(true);
    buildMenus();
    buildHeader();
    StartPage::Actions startActions;
    startActions.importCopy = findChild<QAction*>("action.import");
    startActions.importLink = findChild<QAction*>("action.link");
    startActions.sample = findChild<QAction*>("action.sample");
    startActions.openProject = findChild<QAction*>("action.project.open");
    startActions.newProject = findChild<QAction*>("action.project.new");
    startPage_ = new StartPage(startActions, workspace_);
    connect(startPage_, &StartPage::recentProjectActivated, this,
            [this](const QString& path) { openProject(path.toStdU16String()); });
    connect(startPage_, &StartPage::removeRecentRequested, this, [this](const QString& path) {
        (void)project::RecentProjects(recentFilePath().toStdU16String()).remove(path.toStdU16String());
        refreshRecent();
    });
    workspace_->insertTab(0, startPage_, tr("Start"));
    // Theme: restore the saved choice; icons re-tint on every theme change.
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] {
        icons::applyIcons(this);
        refreshFrame();
        updateStatus();
    });
    {
        QSettings st(layoutFilePath(), QSettings::IniFormat);
        if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) applyAppearance(*app, loadAppearance(st));
        plotstyle::Styles::instance().setUser(plotstyle::Styles::loadUser(st));
    }
    switchingPage_ = true;
    workspace_->setCurrentWidget(startPage_);
    switchingPage_ = false;
    refreshRecent();
    updateProjectUi();
    // The default arrangement is recorded with every dock hidden: restoring it never flashes docks
    // or leaves an empty tab bar behind; each page then shows its own docks.
    for (QDockWidget* d : findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly)) d->hide();
    defaultState_ = saveState(kLayoutVersion);
    if (!restoreLayout()) applyDefaultLayout(Stage::Start);
    updateStatus();
}

QWidget* MainWindow::pageFor(Stage stage) const {
    switch (stage) {
        case Stage::Start: return startPage_;
        case Stage::Import: return dataPage_;
        case Stage::Overview: return overview_;
        case Stage::Explore: return explore_;
        case Stage::Statistics: return statistics_;
        case Stage::Quality: return dataPage_;  // the grid, with Suggestions and Problems beside it
        case Stage::Label:
        case Stage::Model: break;
    }
    return nullptr;
}

void MainWindow::showStage(Stage stage) {
    QWidget* page = pageFor(stage);
    if (!page) return;  // locked stages have no page
    if (stage != stage_) {
        pageStates_[int(stage_)] = saveState(kLayoutVersion);
        stage_ = stage;
        const auto it = pageStates_.find(int(stage));
        if (it == pageStates_.end() || !restoreState(it->second, kLayoutVersion)) applyDefaultLayout(stage);
    }
    switchingPage_ = true;
    workspace_->setCurrentWidget(page);
    switchingPage_ = false;
    workflow_->setCurrent(stage);
    updateStatus();
    hideStaleDockTabBars();
    QTimer::singleShot(0, this, [this] { hideStaleDockTabBars(); });  // after the layout settles
}

int MainWindow::hideStaleDockTabBars() {
    int hidden = 0;
    for (QTabBar* bar : findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (bar->isHidden()) continue;
        int visible = 0;
        for (int i = 0; i < bar->count(); ++i) {
            for (QDockWidget* d : findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly))
                if (!d->isHidden() && !d->isFloating() && d->windowTitle() == bar->tabText(i)) ++visible;
        }
        if (visible < 2) {
            bar->hide();
            ++hidden;
        }
    }
    return hidden;
}

void MainWindow::applyDefaultLayout(Stage stage) {
    restoreState(defaultState_, kLayoutVersion);
    for (QDockWidget* d : findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
        d->setFloating(false);
        d->hide();
    }
    switch (stage) {
        case Stage::Import:
            showDock(kInspectorDock);
            resizeDocks({dock(kInspectorDock)}, {320}, Qt::Horizontal);
            break;
        case Stage::Explore:
            showDock(kChartDock);
            resizeDocks({dock(kChartDock)}, {300}, Qt::Horizontal);
            break;
        case Stage::Quality:
            showDock(kSuggestionsDock);
            showDock(kProblemsDock);
            resizeDocks({dock(kSuggestionsDock)}, {460}, Qt::Horizontal);  // evidence cards need the room
            resizeDocks({dock(kProblemsDock)}, {200}, Qt::Vertical);
            break;
        case Stage::Start:
        case Stage::Overview:
        case Stage::Statistics:
        case Stage::Label:
        case Stage::Model: break;
    }
}

void MainWindow::buildHeader() {
    auto* brand = new QLabel(tr("EDA Workbench"), menuBar());
    brand->setObjectName("appName");
    menuBar()->setCornerWidget(brand, Qt::TopLeftCorner);
    auto* right = new QWidget(menuBar());
    auto* rl = new QHBoxLayout(right);
    rl->setContentsMargins(0, 0, 4, 0);
    rl->setSpacing(theme::space::s);
    projectChip_ = new QLabel(right);
    projectChip_->setObjectName("projectChip");
    commandField_ = new QPushButton(tr("Search commands"), right);
    commandField_->setObjectName("commandField");
    commandField_->setToolTip(tr("Find any command by name (Ctrl+Shift+P)"));
    commandField_->setCursor(Qt::IBeamCursor);
    commandField_->setProperty(icons::kFrameProperty, true);
    icons::set(commandField_, "search");
    auto* shortcut = new QLabel(tr("Ctrl Shift P"), commandField_);
    auto* fl = new QHBoxLayout(commandField_);
    fl->setContentsMargins(0, 0, 10, 0);
    fl->addStretch(1);
    fl->addWidget(shortcut);
    connect(commandField_, &QPushButton::clicked, this, &MainWindow::showCommandPalette);
    // v1.1 A2: the Assistant, always one click away
    askAssistant_ = new QPushButton(tr("Ask Assistant"), right);
    askAssistant_->setObjectName("askAssistantButton");
    askAssistant_->setToolTip(tr("Ask the Assistant about your data (Ctrl+K)"));
    askAssistant_->setAccessibleName(tr("Ask Assistant"));
    icons::set(askAssistant_, "brain");
    connect(askAssistant_, &QPushButton::clicked, this, &MainWindow::showAssistant);
    rl->addWidget(projectChip_);
    rl->addWidget(askAssistant_);
    rl->addWidget(commandField_);
    menuBar()->setCornerWidget(right, Qt::TopRightCorner);
}

void MainWindow::buildStatusBar() {
    statusBar()->setSizeGripEnabled(false);
    auto* bar = new QWidget(statusBar());
    auto* bl = new QHBoxLayout(bar);
    bl->setContentsMargins(4, 0, 0, 0);
    bl->setSpacing(2);
    for (const char* name : {kStepsDock, kProblemsDock, kJobsDock, kLogDock}) {
        QDockWidget* d = dock(name);
        auto* b = new QToolButton(bar);
        b->setObjectName(QStringLiteral("toggle.") + QString::fromLatin1(name));
        b->setProperty("panelToggle", true);
        b->setAutoRaise(true);
        b->setDefaultAction(d->toggleViewAction());  // text follows the dock title, e.g. "Problems (3)"
        connect(d->toggleViewAction(), &QAction::toggled, this, [this, d](bool on) {
            if (on) d->raise();
            if (d == dock(kJobsDock)) jobsAutoShown_ = false;  // the user decides from now on
        });
        bl->addWidget(b);
        toggles_[name] = b;
    }
    statusBar()->addWidget(bar);
    messageLabel_ = new QLabel(statusBar());
    messageLabel_->setObjectName("statusMessage");
    messageLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // a long message never widens the window
    statusBar()->addWidget(messageLabel_, 1);
    messageTimer_ = new QTimer(this);
    messageTimer_->setSingleShot(true);
    connect(messageTimer_, &QTimer::timeout, messageLabel_, &QLabel::clear);
    activityLabel_ = new QLabel(statusBar());
    activityLabel_->setObjectName("statusActivity");
    offlineLabel_ = new QLabel(tr("Offline"), statusBar());
    offlineLabel_->setObjectName("statusOffline");
    offlineLabel_->setToolTip(tr("Everything runs on this PC. Nothing is sent over the network."));
    projectLabel_ = new QLabel(statusBar());
    projectLabel_->setObjectName("statusProject");
    themeLabel_ = new QLabel(statusBar());
    themeLabel_->setObjectName("statusTheme");
    profileLabel_ = new QLabel(tr("Low-spec mode"), statusBar());
    profileLabel_->setObjectName("statusProfile");
    profileLabel_->setToolTip(tr("Started with the settings for 4 cores and 8 GB of memory"));
    for (QLabel* l : {activityLabel_, offlineLabel_, projectLabel_, themeLabel_, profileLabel_}) statusBar()->addPermanentWidget(l);
    profileLabel_->setVisible(services_.resourceProfile == "low-spec");
}

QToolButton* MainWindow::panelToggle(const char* dockName) const {
    const auto it = toggles_.find(dockName);
    return it == toggles_.end() ? nullptr : it->second;
}

void MainWindow::showStatus(const QString& text, int timeoutMs) {
    if (!messageLabel_) return;
    messageLabel_->setText(text);
    messageLabel_->setToolTip(text);  // it may not fit
    if (timeoutMs > 0) messageTimer_->start(timeoutMs);
}

void MainWindow::updateStatus() {
    if (!activityLabel_) return;
    const auto n = services_.jobs ? services_.jobs->activeCount() : 0;
    activityLabel_->setText(n == 0 ? tr("Ready") : n == 1 ? tr("Running 1 job") : tr("Running %1 jobs").arg(n));
    projectLabel_->setText(project_ ? QString::fromStdString(project_->info().name) : tr("No project"));
    themeLabel_->setText(isDarkTheme() ? tr("Dark theme") : tr("Light theme"));
}

QString MainWindow::statusText() const {
    QStringList parts;
    for (QLabel* l : {activityLabel_, offlineLabel_, projectLabel_, themeLabel_, profileLabel_})
        if (l && !l->isHidden()) parts << l->text();
    return parts.join(QStringLiteral(" · "));
}

void MainWindow::loadAnalysisSettings() {
    AnalysisSettings a;
    if (project_) {
        const auto& st = project_->info().settings;
        const auto get = [&](const std::string& k) {
            const auto it = st.find(k);
            return it == st.end() ? std::string() : it->second;
        };
        a.timeZone = QString::fromStdString(get(project::settings::kTimeZone));
        a.energy = EnergyPackSettings::load(get);
        if (const std::string roles = get(project::settings::kColumnRoles); !roles.empty()) {
            const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(roles)).object();
            for (auto it = o.begin(); it != o.end(); ++it)
                if (const auto role = data::rules::roleFromString(it.value().toString().toStdString())) a.roles[it.key().toStdString()] = *role;
        } else {  // projects from before the general roles
            if (const std::string c = get("role.timestamp"); !c.empty()) a.roles[c] = data::rules::ColumnRole::Timestamp;
            if (const std::string c = get("role.turbine"); !c.empty()) a.roles[c] = data::rules::ColumnRole::Group;
        }
        const QJsonObject limits = QJsonDocument::fromJson(QByteArray::fromStdString(get(project::settings::kColumnLimits))).object();
        for (auto it = limits.begin(); it != limits.end(); ++it) {
            const QJsonArray v = it.value().toArray();
            const double inf = std::numeric_limits<double>::infinity();
            a.limits[it.key().toStdString()] = {v.at(0).toDouble(-inf), v.at(1).toDouble(inf)};
        }
        const QJsonArray text = QJsonDocument::fromJson(QByteArray::fromStdString(get(project::settings::kTextColumns))).array();
        for (const auto& v : text)
            if (v.isString()) a.textColumns.insert(v.toString().toStdString());
    }
    *services_.analysis = a;
    if (dataPage_) dataPage_->headerCards()->setTextColumns(a.textColumns);
}

void MainWindow::applyAnalysisSettings(const AnalysisSettings& a) {
    *services_.analysis = a;
    dataPage_->headerCards()->setTextColumns(a.textColumns);
    if (project_) {
        QJsonObject roles, limits;
        for (const auto& [c, role] : a.roles) roles.insert(QString::fromStdString(c), QString::fromLatin1(data::rules::toString(role)));
        for (const auto& [c, l] : a.limits)
            limits.insert(QString::fromStdString(c), QJsonArray{std::isfinite(l.first) ? QJsonValue(l.first) : QJsonValue(),
                                                                std::isfinite(l.second) ? QJsonValue(l.second) : QJsonValue()});
        const auto json = [](const QJsonObject& o) {
            return o.isEmpty() ? std::string() : QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
        };
        QJsonArray text;
        for (const auto& c : a.textColumns) text.append(QString::fromStdString(c));
        std::vector<std::pair<std::string, std::string>> values = {
            {project::settings::kTimeZone, a.timeZone.toStdString()},
            {project::settings::kColumnRoles, json(roles)},
            {project::settings::kColumnLimits, json(limits)},
            {project::settings::kTextColumns, text.isEmpty() ? std::string() : QJsonDocument(text).toJson(QJsonDocument::Compact).toStdString()},
            {"role.timestamp", std::string()},  // replaced by column_roles
            {"role.turbine", std::string()}};
        for (auto& kv : EnergyPackSettings::save(a.energy)) values.push_back(std::move(kv));
        for (const auto& [k, v] : values) {
            if (Status st = project_->setSetting(k, v); !st.isOk()) {
                reportProjectError(tr("Could not save the project settings"), st.message());
                break;
            }
        }
    }
    // the checks and the offered charts use the new settings at once
    explore_->updateRoles();
    suggestions_->invalidate();
    if (suggestions_->dataset()) suggestions_->runChecks();
    showStatus(tr("Project settings saved"));
}

void MainWindow::setTextColumn(const QString& column, bool text) {
    auto& cols = services_.analysis->textColumns;
    const std::string c = column.toStdString();
    if (text) cols.insert(c);
    else cols.erase(c);
    dataPage_->headerCards()->setTextColumns(cols);
    if (project_) {
        QJsonArray arr;
        for (const auto& n : cols) arr.append(QString::fromStdString(n));
        const std::string v = cols.empty() ? std::string() : QJsonDocument(arr).toJson(QJsonDocument::Compact).toStdString();
        if (Status st = project_->setSetting(project::settings::kTextColumns, v); !st.isOk())
            return reportProjectError(tr("Could not save the project settings"), st.message());
    }
    showStatus(text ? tr("\"%1\" is used as free text for grouping and labelling").arg(column) : tr("\"%1\" is no longer treated as free text").arg(column));
}

void MainWindow::showProjectSettings() {
    const auto& ds = suggestions_->dataset();
    const auto it = ds ? services_.profiles->find(ds->id) : services_.profiles->end();
    ProjectSettingsDialog dlg(*services_.analysis, ds, it == services_.profiles->end() ? nullptr : &it->second, this);
    if (dlg.exec() == QDialog::Accepted) applyAnalysisSettings(dlg.settings());
}

QDockWidget* MainWindow::addDock(const char* objectName, const QString& title, QWidget* content, Qt::DockWidgetArea area) {
    auto* d = new QDockWidget(title, this);
    d->setObjectName(QString::fromLatin1(objectName));
    d->setWidget(content);
    d->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    addDockWidget(area, d);
    return d;
}

QDockWidget* MainWindow::dock(const char* objectName) const {
    return findChild<QDockWidget*>(QString::fromLatin1(objectName), Qt::FindDirectChildrenOnly);
}

void MainWindow::showDock(const char* objectName) {
    if (QDockWidget* d = dock(objectName)) {
        d->show();
        d->raise();
    }
}

MainWindow::~MainWindow() { saveChartStyles(); }

namespace {
std::string appVersionString() {
    const QString v = QCoreApplication::applicationVersion();
    return v.isEmpty() ? std::string("dev") : v.toStdString();
}
}  // namespace

QString MainWindow::recentFilePath() const {
    return QFileInfo(layoutFilePath()).absoluteDir().filePath("recent_projects.json");
}

void MainWindow::refreshRecent() {
    project::RecentProjects recent(recentFilePath().toStdU16String());
    QList<StartPage::RecentEntry> entries;
    recentMenu_->clear();
    int i = 0;
    for (const auto& p : recent.list()) {
        const QString path = QString::fromStdU16String(p.u16string());
        const bool exists = project::looksLikeProject(p);
        entries << StartPage::RecentEntry{path, exists, QString::fromStdString(recent.openedAt(p))};
        ++i;
        QAction* a = recentMenu_->addAction(QStringLiteral("&%1  %2").arg(i).arg(QFileInfo(path).completeBaseName()),
                                            this, [this, p] { openProject(p); });
        a->setObjectName(QStringLiteral("action.recent.%1").arg(i));
        a->setToolTip(exists ? QDir::toNativeSeparators(path) : tr("Not found: %1").arg(QDir::toNativeSeparators(path)));
        a->setEnabled(exists);
    }
    if (i > 0) {
        recentMenu_->addSeparator();
        QAction* prune = recentMenu_->addAction(tr("Remove missing projects from the list"), this, [this] {
            (void)project::RecentProjects(recentFilePath().toStdU16String()).prune();
            refreshRecent();
        });
        prune->setObjectName("action.recent.prune");
    }
    recentMenu_->menuAction()->setEnabled(i > 0);
    startPage_->setRecentProjects(entries);
}

void MainWindow::reportProjectError(const QString& what, const std::string& message) {
    const QString msg = what + QStringLiteral(": ") + QString::fromStdString(message);
    problems_->addProblem(QStringLiteral("Error"), tr("Project"), msg);
    showDock(kProblemsDock);
    showStatus(msg, 10000);
}

bool MainWindow::newProject(const std::filesystem::path& dir, const QString& name) {
    auto s = project::ProjectSession::create(dir, name.toStdString(), appVersionString());
    if (!s) {
        reportProjectError(tr("Could not create the project"), s.status().message());
        return false;
    }
    auto lock = project::ProjectLock::acquire(dir);
    if (!lock) {
        reportProjectError(tr("Could not create the project"), lock.status().message());
        return false;
    }
    saveChartStyles();  // a pending edit belongs to the project that was open
    project_ = std::move(s).value();
    projectLock_ = std::move(lock).value();
    if (!statistics_->savedResults().isEmpty())  // this session's results move into the new project
        if (Status st = project_->saveStatisticsResults(statistics_->savedResults()); !st.isOk())
            reportProjectError(tr("Could not save the statistics results"), st.message());
    if (!comparisons_.isEmpty())
        if (Status st = project_->saveComparisonResults(comparisons_); !st.isOk())
            reportProjectError(tr("Could not save the comparison"), st.message());
    if (!assistant_->entries().empty())
        if (Status st = project_->saveAssistantHistory(assistant_->history()); !st.isOk())
            reportProjectError(tr("Could not save the Assistant's history"), st.message());
    if (!modelResults_.isEmpty())
        if (Status st = project::writeModelResults(project_->dir(), modelResults_); !st.isOk())
            reportProjectError(tr("Could not save the model comparison"), st.message());
    if (!validation_.isEmpty())
        if (Status st = project::writeValidationRules(project_->dir(), validation_); !st.isOk())
            reportProjectError(tr("Could not save the validation rules"), st.message());
    (void)project::RecentProjects(recentFilePath().toStdU16String()).touch(dir);
    refreshRecent();
    updateProjectUi();
    showStatus(tr("Project created: %1").arg(name), 8000);
    return true;
}

bool MainWindow::confirmServers(const QStringList& servers) {
    if (services_.confirmServers) return services_.confirmServers(servers);
    QMessageBox box(QMessageBox::Warning, tr("Files on another computer"),
                    tr("This project reads files from: %1.").arg(servers.join(QStringLiteral(", "))), QMessageBox::NoButton, this);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("Windows signs in there with your account. Open the project only if you know it and trust this server."));
    QPushButton* open = box.addButton(tr("Open the project"), QMessageBox::AcceptRole);
    box.setDefaultButton(box.addButton(QMessageBox::Cancel));
    box.exec();
    return box.clickedButton() == open;
}

bool MainWindow::openProject(const std::filesystem::path& dir) {
    // Locked before it is read: what is read is then what will be changed. (This window may open its own project again.)
    std::unique_ptr<project::ProjectLock> lock;
    if (!projectLock_ || !projectLock_->isFor(dir)) {
        auto l = project::ProjectLock::acquire(dir);
        if (!l) {
            reportProjectError(tr("Could not open the project"), l.status().message());
            return false;
        }
        lock = std::move(l).value();
    }
    auto s = project::ProjectSession::open(dir, appVersionString());
    if (!s) {
        reportProjectError(tr("Could not open the project"), s.status().message());
        return false;
    }
    if (const auto servers = project::networkSources(dir, (*s)->sources()); !servers.empty()) {
        QStringList names;
        for (const auto& n : servers) names << QString::fromStdString(n);
        if (!confirmServers(names)) {
            showStatus(tr("The project was not opened."), 8000);
            return false;
        }
    }
    saveChartStyles();  // a pending edit belongs to the project that was open
    project_ = std::move(s).value();
    if (lock) projectLock_ = std::move(lock);
    statistics_->setSavedResults(project_->statisticsResults());
    comparisons_ = project_->comparisonResults();
    if (const int bad = assistant_->setHistory(project_->assistantHistory()); bad > 0)
        reportProjectError(tr("Could not read the Assistant's history"),
                           tr("%n entries could not be read and were left out.", "", bad).toStdString());
    validation_ = project::readValidationRules(project_->dir());
    modelResults_ = {};
    if (auto saved = project::readModelResults(project_->dir())) modelResults_ = *saved;
    else reportProjectError(tr("Could not read the saved model comparisons"), saved.status().message());
    (void)project::RecentProjects(recentFilePath().toStdU16String()).touch(dir);
    refreshRecent();
    updateProjectUi();
    replayed_.clear();
    replaying_ = true;
    replayImports();
    if (services_.jobs->activeCount() == 0) replaying_ = false;  // nothing to rebuild
    showStatus(tr("Project opened: %1").arg(QString::fromStdString(project_->info().name)), 8000);
    return true;
}

void MainWindow::onCsvImported(const CsvImportOutcome& o) {
    const QString source = tr("Import %1").arg(QString::fromStdWString(o.source.path.filename().wstring()));
    for (const auto& w : o.warnings) {
        if (w.severity == "warning") problems_->addProblem(QStringLiteral("Warning"), source, QString::fromStdString(w.message));
    }
    for (const auto& i : o.info.conversionIssues) {
        problems_->addProblem(QStringLiteral("Warning"), source,
                              (i.count == 1 ? tr("%1 value in \"%2\" could not be read as %3 and is empty.")
                                            : tr("%1 values in \"%2\" could not be read as %3 and are empty."))
                                  .arg(i.count)
                                  .arg(QString::fromStdString(i.column), QString::fromLatin1(data::toString(i.kind))));
    }
    if (o.sourceChanged) {
        problems_->addProblem(QStringLiteral("Warning"), source,
                              tr("The source file changed since it was imported (%1); it was re-read as it is now.")
                                  .arg(QDir::toNativeSeparators(QString::fromStdWString(o.source.path.wstring()))));
    }
    if (o.fromRecipe) {
        if (!o.stepOutput.empty()) {
            datasetOutput_[o.info.id] = o.stepOutput;
            refreshAuditIfCurrent(o.info.id);
            replayDerived(o.info, o.stepOutput);  // suggestion steps recorded on this dataset
        }
        return;
    }
    if (!project_) return;
    if (Status st = project_->registerSource(o.source); !st.isOk()) return reportProjectError(tr("Could not record the source"), st.message());
    QJsonObject params = o.parquet ? QJsonObject() : project::csvImportParams(o.spec);
    params.insert("name", QString::fromStdString(o.info.name));
    params.insert("storage", o.mode == data::StorageMode::Linked ? "linked" : "imported");
    if (o.excel) params.insert("sheet", QString::fromStdString(o.excel->sheet));
    auto step = project_->appendStep(o.parquet ? "import.parquet" : o.excel ? "import.xlsx" : "import.csv", params, {o.source.id}, "user");
    if (!step) reportProjectError(tr("Could not record the import step"), step.status().message());
    else {
        datasetOutput_[o.info.id] = step->output;
        refreshAuditIfCurrent(o.info.id);
    }
}

void MainWindow::replayImports() {
    if (!project_) return;
    for (const auto& step : project_->recipe().steps) {
        if (step.enabled && step.op == "import.union") {
            std::vector<std::filesystem::path> files;
            bool ok = true;
            for (const auto& in : step.inputs) {
                const project::SourceRecord* src = project_->source(in);
                if (!src) {
                    ok = false;
                    break;
                }
                files.push_back(src->path);
            }
            const QString label = step.params.value("name").toString();
            if (!ok) problems_->addProblem(QStringLiteral("Error"), tr("Project"), tr("%1 (%2): a source is not registered.").arg(label, QString::fromStdString(step.id)));
            else importUnion(files, {}, label.toStdString(), step.output, step.params.value("source_column").toString().toStdString());
            continue;
        }
        if (step.enabled && step.op == "import.source") {
            const auto kind = data::sourceKindFromString(step.params.value("kind").toString().toStdString());
            data::TableSource s;
            s.name = step.params.value("name").toString().toStdString();
            bool ok = kind.has_value();
            for (const auto& in : step.inputs) {
                const project::SourceRecord* src = project_->source(in);
                if (src) s.files.push_back(src->path);
                else ok = false;
            }
            if (!ok) {
                problems_->addProblem(QStringLiteral("Error"), tr("Project"),
                                      tr("%1 (%2): a source is not registered.").arg(QString::fromStdString(s.name), QString::fromStdString(step.id)));
                continue;
            }
            s.kind = *kind;
            s.table = {step.params.value("schema").toString().toStdString(), step.params.value("table").toString().toStdString()};
            s.flatten = step.params.value("flatten").toBool(true);
            s.paragraphs = step.params.value("paragraphs").toBool(false);
            for (const auto& in : step.inputs)
                if (const auto* src = project_->source(in); project::checkSource(*src) == project::SourceState::Changed)
                    problems_->addProblem(QStringLiteral("Warning"), QString::fromStdString(s.name),
                                          tr("The source file changed since it was imported (%1); it was re-read as it is now.")
                                              .arg(QDir::toNativeSeparators(QString::fromStdWString(src->path.wstring()))));
            importSource(s, step.output);
            continue;
        }
        const bool excel = step.op == "import.xlsx";
        const bool parquet = step.op == "import.parquet";
        if (!step.enabled || (step.op != "import.csv" && !excel && !parquet) || step.inputs.empty()) continue;
        const QString label = QString::fromStdString(step.params.value("name").toString().toStdString());
        const project::SourceRecord* src = project_->source(step.inputs[0]);
        if (!src) {
            problems_->addProblem(QStringLiteral("Error"), tr("Project"), tr("%1 (%2): its source is not registered.").arg(label, QString::fromStdString(step.id)));
            continue;
        }
        const auto mode = step.params.value("storage").toString() == "linked" ? data::StorageMode::Linked : data::StorageMode::Imported;
        if (parquet) {
            dataPage_->importCsv(src->path, {}, label, mode, {}, true, *src, std::nullopt, step.output);
            continue;
        }
        auto spec = project::csvImportSpecFromParams(step.params);
        if (!spec) {
            reportProjectError(tr("Step %1 cannot be replayed").arg(QString::fromStdString(step.id)), spec.status().message());
            continue;
        }
        if (excel) {
            ExcelOrigin origin{src->path, step.params.value("sheet").toString().toStdString()};
            dataPage_->importCsv(dataPage_->excelCachePath(origin.workbook, origin.sheet), *spec, label, mode, {}, true, *src, origin, step.output);
        } else {
            dataPage_->importCsv(src->path, *spec, label, mode, {}, true, *src, std::nullopt, step.output);
        }
    }
}

void MainWindow::importUnion(const std::vector<std::filesystem::path>& filesIn, const std::filesystem::path& folder, const std::string& nameIn,
                             const std::string& replayOutput, const std::string& sourceColumnIn) {
    struct Outcome {
        std::optional<data::DatasetInfo> info;
        std::vector<std::string> warnings;
        std::vector<project::SourceRecord> sources;
        std::string sourceColumn;
        std::size_t files = 0;
    };
    auto out = std::make_shared<Outcome>();
    auto db = services_.database;
    auto* catalog = services_.catalog;
    const bool record = replayOutput.empty();
    const std::string name = nameIn.empty() ? std::string("combined files") : nameIn;
    services_.jobs->submit(
        tr("Import %1 (several files)").arg(QString::fromStdString(name)), JobLane::Background,
        [db, catalog, filesIn, folder, name, record, sourceColumnIn, out](JobContext& ctx) -> Status {
            std::vector<std::filesystem::path> files = filesIn;
            if (!folder.empty()) {
                EDA_ASSIGN_OR_RETURN(files, data::listDataFiles(folder));
                if (files.empty()) return Status{ErrorCode::NotFound, "The folder has no CSV or Parquet files: " + folder.generic_string()};
            }
            EDA_ASSIGN_OR_RETURN(data::SourceFormat format, data::commonFormat(files));
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Comparing schemas";
            EDA_ASSIGN_OR_RETURN(data::SchemaDiff diff, data::diffSchemas(conn, files, ex));
            out->warnings = diff.warnings();
            out->sourceColumn = sourceColumnIn.empty() ? data::sourceColumnName(diff) : sourceColumnIn;
            EDA_ASSIGN_OR_RETURN(std::string select, data::unionSelectSql(files, out->sourceColumn));
            data::DatasetInfo pseudo;
            pseudo.source = folder.empty() ? files.front().parent_path() : folder;
            pseudo.format = format;
            std::error_code ec;
            for (const auto& f : files) pseudo.sourceBytes += std::filesystem::file_size(f, ec);
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog->createDerived(conn, pseudo, name, select, ex));
            out->info = std::move(d);
            out->files = files.size();
            if (record) {
                for (const auto& f : files) {
                    EDA_ASSIGN_OR_RETURN(project::SourceRecord rec, project::describeSource(f, &ctx.token()));
                    out->sources.push_back(std::move(rec));
                }
            }
            return Status::ok();
        },
        [self = QPointer<MainWindow>(this), name, replayOutput, out](const JobSnapshot& snap) {
            if (!self) return;
            const QString what = tr("Import %1").arg(QString::fromStdString(name));
            if (snap.state != JobState::Completed || !out->info) return;  // failed jobs are listed in Problems by the panel
            for (const auto& w : out->warnings) self->problems_->addProblem(QStringLiteral("Warning"), what, QString::fromStdString(w));
            const data::DatasetInfo info = *out->info;
            std::string output = replayOutput;
            if (output.empty() && self->project_) {
                std::vector<std::string> ids;
                for (const auto& rec : out->sources) {
                    if (Status st = self->project_->registerSource(rec); !st.isOk()) return self->reportProjectError(tr("Could not record the source"), st.message());
                    ids.push_back(rec.id);
                }
                QJsonObject params{{"name", QString::fromStdString(name)}, {"source_column", QString::fromStdString(out->sourceColumn)}};
                auto step = self->project_->appendStep("import.union", params, ids, "user");
                if (step) output = step->output;
                else self->reportProjectError(tr("Could not record the import step"), step.status().message());
            }
            if (!output.empty()) {
                self->datasetOutput_[info.id] = output;
                self->refreshAuditIfCurrent(info.id);
            }
            self->dataPage_->addDataset(info);
            self->showStatus(tr("%1: %2 files, %3 rows in one dataset; the file name is in \"%4\"")
                                 .arg(QString::fromStdString(info.name))
                                 .arg(out->files)
                                 .arg(info.rowCount)
                                 .arg(QString::fromStdString(out->sourceColumn)),
                             10000);
            if (!replayOutput.empty()) self->replayDerived(info, replayOutput);
        });
}

void MainWindow::openSources(const QStringList& files) {
    std::vector<std::filesystem::path> json, documents;
    showStage(Stage::Import);
    const auto ask = [this](SourceImportDialog* dlg) {
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        connect(dlg, &QDialog::accepted, this, [this, dlg] {
            for (const auto& s : dlg->sources()) importSource(s);
        });
        dlg->open();
    };
    for (const QString& f : files) {
        const std::filesystem::path path = f.toStdWString();
        const auto kind = data::sourceKindOf(path);
        if (kind == data::SourceKind::Json) {
            json.push_back(path);
        } else if (kind != data::SourceKind::Database) {
            documents.push_back(path);  // also .txt files chosen as documents
        } else {
            auto tables = std::make_shared<std::vector<data::DatabaseTable>>();
            services_.jobs->submit(
                tr("Read tables of %1").arg(QFileInfo(f).fileName()), JobLane::Interactive,
                [db = services_.database, path, tables](JobContext& ctx) -> Status {
                    EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
                    data::ExecuteOptions ex;
                    ex.token = &ctx.token();
                    EDA_ASSIGN_OR_RETURN(*tables, data::listDatabaseTables(conn, path, ex));
                    return Status::ok();
                },
                [self = QPointer<MainWindow>(this), path, tables, ask](const JobSnapshot& snap) {
                    if (self && snap.state == JobState::Completed) ask(new SourceImportDialog(data::SourceKind::Database, {path}, *tables, self));
                });
        }
    }
    if (!json.empty()) ask(new SourceImportDialog(data::SourceKind::Json, json, {}, this));
    if (!documents.empty()) {
        auto* dlg = new SourceImportDialog(data::SourceKind::Documents, documents, {}, this);
        const bool pdf = std::any_of(documents.begin(), documents.end(),
                                     [](const auto& p) { return QString::fromStdWString(p.extension().wstring()).toLower() == ".pdf"; });
        if (const std::string why = pdf ? workers::pdfUnavailableReason(services_.textGroups) : std::string(); !why.empty())
            dlg->lock(QString::fromStdString(why));
        ask(dlg);
    }
}

void MainWindow::importSource(const data::TableSource& source, const std::string& replayOutput) {
    struct Outcome {
        std::optional<data::DatasetInfo> info;
        std::vector<std::string> warnings;
        std::vector<project::SourceRecord> sources;
    };
    auto out = std::make_shared<Outcome>();
    auto* catalog = services_.catalog;
    const bool record = replayOutput.empty();
    const std::filesystem::path temp = (services_.workspaceDir.empty() ? std::filesystem::temp_directory_path() / "eda-workbench" : services_.workspaceDir) /
                                       ("import-" + QUuid::createUuid().toString(QUuid::Id128).left(8).toStdString());
    const QString label = QString::fromStdString(source.name);
    services_.jobs->submit(
        tr("Import %1").arg(label), JobLane::Background,
        [db = services_.database, catalog, source, record, temp, config = services_.textGroups, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Importing";
            const data::PdfReader pdf = [&](const std::vector<std::filesystem::path>& files, const std::filesystem::path& parquet,
                                            const CancellationToken* token) {
                return workers::readPdfText(config, files, parquet, temp / "pdf", token);
            };
            auto info = data::importTableSource(conn, *catalog, source, temp, pdf, out->warnings, ex);
            std::error_code ec;
            if (info) std::filesystem::remove_all(temp, ec);  // our own folder; kept after a failure for its worker logs
            if (!info) return info.status();
            out->info = std::move(*info);
            for (std::size_t i = 0; record && i < source.files.size(); ++i) {
                EDA_ASSIGN_OR_RETURN(project::SourceRecord rec, project::describeSource(source.files[i], &ctx.token()));
                out->sources.push_back(std::move(rec));
            }
            return Status::ok();
        },
        [self = QPointer<MainWindow>(this), source, label, replayOutput, out](const JobSnapshot& snap) {
            if (!self || snap.state != JobState::Completed || !out->info) return;  // failed jobs are listed in Problems by the panel
            for (const auto& w : out->warnings) self->problems_->addProblem(QStringLiteral("Warning"), label, QString::fromStdString(w));
            const data::DatasetInfo info = *out->info;
            std::string output = replayOutput;
            if (output.empty() && self->project_) {
                std::vector<std::string> ids;
                for (const auto& rec : out->sources) {
                    if (Status st = self->project_->registerSource(rec); !st.isOk()) return self->reportProjectError(tr("Could not record the source"), st.message());
                    ids.push_back(rec.id);
                }
                QJsonObject params{{"name", QString::fromStdString(info.name)}, {"kind", QString::fromLatin1(data::toString(source.kind))}};
                if (source.kind == data::SourceKind::Json) params.insert("flatten", source.flatten);
                if (source.kind == data::SourceKind::Documents) params.insert("paragraphs", source.paragraphs);
                if (source.kind == data::SourceKind::Database) {
                    if (!source.table.schema.empty()) params.insert("schema", QString::fromStdString(source.table.schema));
                    params.insert("table", QString::fromStdString(source.table.name));
                }
                auto step = self->project_->appendStep("import.source", params, ids, "user");
                if (step) output = step->output;
                else self->reportProjectError(tr("Could not record the import step"), step.status().message());
            }
            if (!output.empty()) {
                self->datasetOutput_[info.id] = output;
                self->refreshAuditIfCurrent(info.id);
            }
            self->dataPage_->addDataset(info);
            self->showStatus(tr("Loaded %1 (%2 rows)").arg(QString::fromStdString(info.name), QLocale().toString(qulonglong(info.rowCount))), 8000);
            if (!replayOutput.empty()) self->replayDerived(info, replayOutput);
        });
}

std::set<std::string> MainWindow::dismissedFor(int datasetId) const {
    std::set<std::string> out;
    const auto it = datasetOutput_.find(datasetId);
    if (!project_ || it == datasetOutput_.end()) return out;
    for (const auto& st : project_->recipe().steps) {
        if (st.enabled && st.op == "suggestion.dismiss" && !st.inputs.empty() && st.inputs[0] == it->second)
            out.insert(st.params.value("suggestion_id").toString().toStdString());
    }
    return out;
}

void MainWindow::applySuggestion(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    auto sql = data::rules::applySelectSql(params.value("action").toString().toStdString(), params.value("predicate").toString().toStdString(),
                                           params.value("column").toString().toStdString(), params.value("flag_column").toString().toStdString(), base);
    if (!sql) return reportProjectError(tr("Could not apply the suggestion"), sql.status().message());
    deriveDataset(base, "suggestion.apply", params, *sql, params.value("name").toString().toStdString(), replayOutput,
                  tr("Could not apply the suggestion"));
}

void MainWindow::makeTimeWindows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    auto spec = project::windowSpecFromParams(params);
    if (!spec) return reportProjectError(tr("Could not make time windows"), spec.status().message());
    auto sql = data::transform::windowSelectSql(*spec, base);
    if (!sql) return reportProjectError(tr("Could not make time windows"), sql.status().message());
    deriveDataset(base, "window.fixed", params, *sql, params.value("name").toString().toStdString(), replayOutput,
                  tr("Could not make time windows"));
}

WindowDialog* MainWindow::createWindowDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    const auto roles = rolesOf(services_, *base);
    const auto pack = data::rules::energy::columns(*base, services_.analysis->energy);
    std::vector<std::string> sigs;
    for (const std::string* r : {&pack.power, &pack.wind}) {
        if (!r->empty()) sigs.push_back(*r);
    }
    if (sigs.empty()) {
        for (std::size_t i = 0; i < roles.values.size() && i < 3; ++i) sigs.push_back(roles.values[i]);
    }
    auto* dlg = new WindowDialog(*base, roles.entity, roles.time, sigs, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    return dlg;
}

void MainWindow::acceptWindowDialog(WindowDialog* dialog) {
    const auto base = dataPage_->currentDataset();
    if (!dialog || !base) return;
    makeTimeWindows(*base, project::windowParams(dialog->spec(), dialog->datasetName()), {});
}

CleanDialog* MainWindow::createCleanDialog(const std::string& column) {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    auto* dlg = new CleanDialog(services_, *base, column, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    return dlg;
}

void MainWindow::acceptCleanDialog(CleanDialog* dialog) {
    const auto base = dataPage_->currentDataset();
    if (!dialog || !base) return;
    cleanColumn(*base, project::cleanParams(dialog->spec(), dialog->datasetName()), {}, dialog->summary());
}

void MainWindow::cleanColumn(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput, const QString& summary) {
    auto spec = project::cleanSpecFromParams(params);
    if (!spec) return reportProjectError(tr("Could not clean the column"), spec.status().message());
    auto sql = data::transform::cleanSelectSql(*spec, base);
    if (!sql) return reportProjectError(tr("Could not clean the column"), sql.status().message());
    deriveDataset(base, "clean.column", params, *sql, params.value("name").toString().toStdString(), replayOutput, tr("Could not clean the column"), {},
                  [this, summary](const data::DatasetInfo& derived) {
                      if (!summary.isEmpty()) showStatus(tr("%1: %2").arg(QString::fromStdString(derived.name), summary), 15000);
                  });
}

JoinDialog* MainWindow::createJoinDialog() {
    const auto left = dataPage_->currentDataset();
    if (!left || services_.catalog->list().size() < 2) return nullptr;
    auto* dlg = new JoinDialog(services_, *left, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    return dlg;
}

CompareDialog* MainWindow::createCompareDialog() {
    if (services_.catalog->list().empty()) return nullptr;  // one dataset: two slices of it (next track N2)
    auto* dlg = new CompareDialog(services_, dataPage_->currentDataset(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &CompareDialog::saveRequested, this, [this](QJsonObject comparison) {
        comparison.insert("app_version", QString::fromStdString(appVersionString()));
        comparisons_.append(comparison);
        if (!project_) return showStatus(tr("Comparison kept for this session; it moves into the next project you create."));
        if (Status st = project_->saveComparisonResults(comparisons_); !st.isOk())
            reportProjectError(tr("Could not save the comparison"), st.message());
    });
    connect(dlg, &CompareDialog::exportFinished, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 8000);
        else problems_->addProblem(QStringLiteral("Error"), tr("Export comparison"), message);
    });
    return dlg;
}

void MainWindow::acceptJoinDialog(JoinDialog* dialog) {
    if (dialog) joinDatasets(dialog->left(), dialog->right(), project::joinParams(dialog->spec(), dialog->datasetName()), {});
}

void MainWindow::joinDatasets(const data::DatasetInfo& left, const data::DatasetInfo& right, const QJsonObject& params,
                              const std::string& replayOutput) {
    const QString what = tr("Could not join the datasets");
    auto spec = project::joinSpecFromParams(params);
    if (!spec) return reportProjectError(what, spec.status().message());
    auto sql = data::transform::joinSelectSql(*spec, left, right);
    if (!sql) return reportProjectError(what, sql.status().message());
    deriveDataset(left, "join.tables", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, {}, {}, {right.id});
}

PcaDialog* MainWindow::createPcaDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    auto* dlg = new PcaDialog(services_, *base, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &PcaDialog::exportFinished, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 8000);
        else reportProjectError(tr("Could not export the components"), message.toStdString());
    });
    return dlg;
}

void MainWindow::acceptPcaDialog(PcaDialog* dialog) {
    if (dialog) addComponents(dialog->base(), project::pcaParams(dialog->spec(), dialog->datasetName()), {});
}

void MainWindow::addComponents(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    const QString what = tr("Could not add the principal components");
    auto spec = project::pcaSpecFromParams(params);
    if (!spec) return reportProjectError(what, spec.status().message());
    auto sql = data::transform::pcaSelectSql(*spec, base);
    if (!sql) return reportProjectError(what, sql.status().message());
    std::function<void(const data::DatasetInfo&)> done;
    if (replayOutput.empty() && spec->weights.size() > 1) {  // a new result: show the rows on the first two components
        done = [this](const data::DatasetInfo&) {
            showStage(Stage::Explore);
            explore_->addChart(ChartKind::Density, "pc1", "pc2");
        };
    }
    deriveDataset(base, "pca.scores", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, {}, std::move(done));
}

SplitDialog* MainWindow::createSplitDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    auto* dlg = new SplitDialog(services_, *base, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &SplitDialog::exportFinished, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 8000);
        else reportProjectError(tr("Could not export the splits"), message.toStdString());
    });
    return dlg;
}

void MainWindow::acceptSplitDialog(SplitDialog* dialog) {
    if (dialog) splitRows(dialog->base(), project::splitParams(dialog->spec(), dialog->datasetName()), {});
}

void MainWindow::splitRows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    const QString what = tr("Could not split the rows");
    auto spec = project::splitSpecFromParams(params);
    if (!spec) return reportProjectError(what, spec.status().message());
    auto sql = data::transform::splitSelectSql(*spec, base);
    if (!sql) return reportProjectError(what, sql.status().message());
    deriveDataset(base, "split.assign", params, *sql, params.value("name").toString().toStdString(), replayOutput, what);
}

ValidationDialog* MainWindow::createValidationDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    auto* dlg = new ValidationDialog(services_, *base, project::ruleSetFor(validation_, base->name), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &ValidationDialog::exportFinished, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 8000);
        else reportProjectError(tr("Could not export the validation rules"), message.toStdString());
    });
    return dlg;
}

void MainWindow::acceptValidationDialog(ValidationDialog* dialog) {
    if (!dialog) return;
    auto rules = dialog->rules();
    if (!rules) return reportProjectError(tr("Could not save the validation rules"), rules.status().message());
    QJsonArray next;
    for (const auto& v : validation_)
        if (v.toObject().value("dataset").toString().toStdString() != rules->dataset) next.append(v);
    next.append(project::toJson(*rules));
    validation_ = next;
    if (!project_) return showStatus(tr("Validation rules kept for this session; they move into the next project you create."));
    if (Status st = project::writeValidationRules(project_->dir(), validation_); !st.isOk())
        return reportProjectError(tr("Could not save the validation rules"), st.message());
    showStatus(tr("Validation rules saved in the project; a run without a window (--run) checks them."), 8000);
}

ModelAdvisorDialog* MainWindow::createModelAdvisorDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    auto* dlg = new ModelAdvisorDialog(services_, *base, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &ModelAdvisorDialog::saveRequested, this, [this, id = base->id](QJsonObject result) {
        const auto it = datasetOutput_.find(id);
        result.insert("dataset_output", it == datasetOutput_.end() ? QString() : QString::fromStdString(it->second));
        result.insert("app_version", QString::fromStdString(appVersionString()));
        QJsonArray next = modelResults_;
        next.append(result);
        if (!project_) {
            modelResults_ = next;
            return showStatus(tr("Model comparison kept for this session; it moves into the next project you create."));
        }
        if (Status st = project::writeModelResults(project_->dir(), next); !st.isOk())
            return reportProjectError(tr("Could not save the model comparison"), st.message());
        modelResults_ = next;
        showStatus(tr("Model comparison saved in the project."), 8000);
    });
    connect(dlg, &ModelAdvisorDialog::pipelineRequested, this, [this, dlg] { openPipelineDialog(dlg); });
    connect(dlg, &ModelAdvisorDialog::exportFinished, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 8000);
        else reportProjectError(tr("Could not export the model comparison"), message.toStdString());
    });
    return dlg;
}

LabelRulesDialog* MainWindow::createLabelRulesDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base) return nullptr;
    std::vector<data::transform::LabelRule> rules;
    if (const auto it = labelRules_.find(base->id); it != labelRules_.end())
        if (auto known = project::labelRulesFromParams(it->second)) rules = std::move(*known);
    auto* dlg = new LabelRulesDialog(services_, *base, rules, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    return dlg;
}

void MainWindow::acceptLabelRulesDialog(LabelRulesDialog* dialog) {
    if (dialog) labelWithRules(dialog->base(), project::labelRulesParams(dialog->rules(), dialog->datasetName()), {});
}

void MainWindow::labelWithRules(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    const QString what = tr("Could not label the rows");
    auto rules = project::labelRulesFromParams(params);
    if (!rules) return reportProjectError(what, rules.status().message());
    auto sql = data::transform::labelRulesSelectSql(*rules, base);
    if (!sql) return reportProjectError(what, sql.status().message());
    // Conditions are checked again before they run: a project can come from anyone.
    auto prepare = [db = services_.database, rules = *rules, base](JobContext& ctx) -> Status {
        EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
        data::ExecuteOptions ex;
        ex.token = &ctx.token();
        return data::transform::checkLabelRules(conn, rules, base, ex);
    };
    deriveDataset(base, "label.functions", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, std::move(prepare),
                  [this, params](const data::DatasetInfo& derived) { labelRules_[derived.id] = params; });
}

ReviewDialog* MainWindow::createReviewDialog() {
    const auto base = dataPage_->currentDataset();
    if (!base || !data::transform::hasRuleLabels(*base)) return nullptr;
    auto* dlg = new ReviewDialog(services_, *base, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    return dlg;
}

void MainWindow::acceptReviewDialog(ReviewDialog* dialog) {
    if (dialog) reviewRows(dialog->base(), project::reviewParams(dialog->decisions(), dialog->base().name), {});
}

void MainWindow::reviewRows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    const QString what = tr("Could not save the reviewed labels");
    auto decisions = project::reviewFromParams(params);
    if (!decisions) return reportProjectError(what, decisions.status().message());
    auto sql = data::transform::reviewSelectSql(*decisions, base);
    if (!sql) return reportProjectError(what, sql.status().message());
    auto stale = std::make_shared<std::uint64_t>(0);
    auto prepare = [db = services_.database, decisions = *decisions, base, stale](JobContext& ctx) -> Status {
        EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
        data::ExecuteOptions ex;
        ex.token = &ctx.token();
        EDA_ASSIGN_OR_RETURN(*stale, data::transform::staleDecisions(conn, decisions, base, ex));
        return Status::ok();
    };
    auto done = [this, baseId = base.id, stale, total = decisions->size()](const data::DatasetInfo& derived) {
        if (const auto it = labelRules_.find(baseId); it != labelRules_.end()) labelRules_[derived.id] = it->second;
        if (*stale > 0)
            problems_->addProblem(QStringLiteral("Warning"), QString::fromStdString(derived.name),
                                  tr("%1 of %2 reviewed rows are missing or different in this data; their reviewed labels were not used.")
                                      .arg(*stale)
                                      .arg(total));
    };
    deriveDataset(base, "label.rows", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, std::move(prepare),
                  std::move(done));
}

void MainWindow::groupTexts(const std::string& column) {
    const auto base = dataPage_->currentDataset();
    if (!base) return showStatus(tr("Open or import a dataset first."));
    const QString col = QString::fromStdString(column);
    QJsonObject params{{"column", col}, {"model", "minilm-l6-v2"}, {"seed", 42},
                       {"name", tr("%1 · groups of %2").arg(QString::fromStdString(base->name), col)}};
    // QUESTIONS #69: approximate outlier score from 4096 texts on, unless Settings asks for the exact one
    if (QSettings(layoutFilePath(), QSettings::IniFormat).value(kExactOutlierScoreKey).toBool()) params.insert("outlier_score", "exact");
    groupTexts(*base, params, {});
}

void MainWindow::groupTexts(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    namespace fs = std::filesystem;
    const QString what = tr("Could not group the texts");
    const std::string column = params.value("column").toString().toStdString();
    // The run is cached per input dataset version, column, model and seed: a replay reuses it.
    const auto it = datasetOutput_.find(base.id);
    const std::string input = it != datasetOutput_.end() ? it->second : base.relation;
    const bool exact = params.value("outlier_score").toString() == QLatin1String("exact");
    const QByteArray key = QByteArray::fromStdString(input + "|" + column + "|" + params.value("model").toString().toStdString() + "|" +
                                                     std::to_string(params.value("seed").toInt()) + (exact ? "|exact" : ""));
    fs::path root = project_ ? project_->dir() / "cache" : services_.workspaceDir;
    if (root.empty()) root = fs::temp_directory_path() / "eda-workbench";
    workers::TextGroupJob job;
    job.exactOutlierScore = exact;
    job.jobDir = root / "text-groups" / QCryptographicHash::hash(key, QCryptographicHash::Sha256).left(12).toHex().toStdString();
    job.dataPath = job.jobDir / "texts.parquet";
    job.outputPath = job.jobDir / "groups.parquet";
    job.cacheDir = root / "embeddings";
    job.model = params.value("model").toString().toStdString();
    job.seed = params.value("seed").toInt();
    auto sql = data::transform::textGroupsSelectSql(base, job.outputPath);
    if (!sql) return reportProjectError(what, sql.status().message());
    auto copy = data::transform::textInputCopySql(base, column, job.dataPath);
    if (!copy) return reportProjectError(what, copy.status().message());

    auto summary = std::make_shared<workers::TextGroupSummary>();
    auto prepare = [db = services_.database, job, copy = *copy, config = services_.textGroups, runner = services_.textGroupRunner,
                    summary](JobContext& ctx) -> Status {
        std::error_code ec;
        if (fs::exists(job.outputPath, ec)) {
            if (auto cached = workers::readTextGroupResult(job.jobDir); cached.isOk()) {
                *summary = std::move(*cached);
                return Status::ok();
            }
        }
        fs::create_directories(job.jobDir, ec);
        {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Exporting texts";
            EDA_RETURN_IF_ERROR(data::executeStatement(conn, copy, ex));
        }
        auto r = runner ? runner(job, &ctx.token()) : workers::runTextGroups(config, job, &ctx.token());
        if (!r) return r.status();
        *summary = std::move(*r);
        return Status::ok();
    };
    auto done = [this, summary, replayOutput, column = params.value("column").toString()](const data::DatasetInfo& derived) {
        if (!replayOutput.empty()) return;  // reopening: the dataset comes back, the map opens on request
        textGroups_ = {*summary, column, {}};
        openTextGroups(derived);
    };
    deriveDataset(base, "text.groups", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, std::move(prepare),
                  std::move(done));
}

void MainWindow::checkLabels(const std::string& textColumn, const std::string& labelColumn, const std::string& group) {
    const auto base = dataPage_->currentDataset();
    if (!base) return showStatus(tr("Open or import a dataset first."));
    checkLabels(*base,
                QJsonObject{{"column", QString::fromStdString(textColumn)}, {"label_column", QString::fromStdString(labelColumn)},
                            {"group", QString::fromStdString(group)}, {"model", "minilm-l6-v2"}, {"seed", 42},
                            {"name", tr("%1 · label check").arg(QString::fromStdString(base->name))}},
                {});
}

void MainWindow::checkLabels(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    namespace fs = std::filesystem;
    const QString what = tr("Could not check the labels");
    const std::string column = params.value("column").toString().toStdString(), label = params.value("label_column").toString().toStdString(),
                      group = params.value("group").toString().toStdString();
    // The run is cached per input dataset version, columns, model and seed: a replay reuses it.
    const auto it = datasetOutput_.find(base.id);
    const std::string input = it != datasetOutput_.end() ? it->second : base.relation;
    const QByteArray key = QByteArray::fromStdString(input + "|" + column + "|" + label + "|" + group + "|" + params.value("model").toString().toStdString() +
                                                     "|" + std::to_string(params.value("seed").toInt()));
    fs::path root = project_ ? project_->dir() / "cache" : services_.workspaceDir;
    if (root.empty()) root = fs::temp_directory_path() / "eda-workbench";
    workers::LabelIssuesJob job;
    job.jobDir = root / "label-issues" / QCryptographicHash::hash(key, QCryptographicHash::Sha256).left(12).toHex().toStdString();
    job.dataPath = job.jobDir / "labels.parquet";
    job.outputPath = job.jobDir / "issues.parquet";
    job.cacheDir = root / "embeddings";
    job.model = params.value("model").toString().toStdString();
    job.seed = params.value("seed").toInt();
    auto sql = data::transform::labelIssuesSelectSql(base, job.outputPath);
    if (!sql) return reportProjectError(what, sql.status().message());
    auto copy = data::transform::labelIssuesInputCopySql(base, column, label, group, job.dataPath);
    if (!copy) return reportProjectError(what, copy.status().message());

    auto summary = std::make_shared<workers::LabelIssuesSummary>();
    auto prepare = [db = services_.database, job, copy = *copy, config = services_.textGroups, runner = services_.labelIssuesRunner,
                    summary](JobContext& ctx) -> Status {
        std::error_code ec;
        if (fs::exists(job.outputPath, ec)) {
            if (auto cached = workers::readLabelIssuesResult(job.jobDir); cached.isOk()) {
                *summary = std::move(*cached);
                return Status::ok();
            }
        }
        fs::create_directories(job.jobDir, ec);
        {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Exporting labels";
            EDA_RETURN_IF_ERROR(data::executeStatement(conn, copy, ex));
        }
        auto r = runner ? runner(job, &ctx.token()) : workers::runLabelIssues(config, job, &ctx.token());
        if (!r) return r.status();
        *summary = std::move(*r);
        return Status::ok();
    };
    auto done = [this, summary, replayOutput, baseId = base.id](const data::DatasetInfo& derived) {
        if (const auto r = labelRules_.find(baseId); r != labelRules_.end()) labelRules_[derived.id] = r->second;
        if (!replayOutput.empty()) return;  // reopening: the dataset comes back
        showStatus(tr("Label check: %1 of %2 labels look wrong (%3 rows left out: a label with too few rows). Nothing was changed; see Suggestions and Data > Review labels….")
                       .arg(summary->issues)
                       .arg(summary->checkedRows)
                       .arg(summary->skippedRows));
    };
    deriveDataset(base, "label.issues", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, std::move(prepare),
                  std::move(done));
}

void MainWindow::openTextGroups(const data::DatasetInfo& grouped) {
    showStage(Stage::Explore);
    if (auto* map = qobject_cast<DensityView*>(explore_->addChart(ChartKind::Density, data::transform::kTextMapX, data::transform::kTextMapY)))
        map->setColorColumn(data::transform::kTextGroupColumn);
    if (auto* old = findChild<TextGroupsView*>("textGroupsView")) old->setObjectName({});  // its tab is closing
    auto* groups = new TextGroupsView(grouped.id, textGroups_.column, textGroups_.summary, selection_);
    for (const auto& [group, label] : textGroups_.labels) groups->setGroupLabel(group, label);
    connect(groups, &TextGroupsView::labelRequested, this, [this](int id, int group, const QString& label) { labelTextGroup(id, group, label); });
    connect(groups, &TextGroupsView::exportRequested, this,
            [this, groups](int id, const QString& path) { exportTextLabels(id, groups->textColumn(), path); });
    groups->setObjectName("textGroupsView");
    explore_->tabs()->setCurrentIndex(explore_->tabs()->addTab(groups, tr("Text groups")));
}

void MainWindow::labelTextGroup(int datasetId, int group, const QString& label) {
    const auto base = services_.catalog->get(datasetId);
    if (!base) return showStatus(tr("That dataset is no longer open."));
    const bool again = std::any_of(base->columns.begin(), base->columns.end(),
                                   [](const auto& c) { return c.name == data::transform::kTextLabelColumn; });
    const QString name = again ? QString::fromStdString(base->name) : tr("%1 · labelled").arg(QString::fromStdString(base->name));
    labelTextGroup(*base, QJsonObject{{"group", group}, {"label", label}, {"name", name}}, {});
}

void MainWindow::labelTextGroup(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput) {
    const QString what = tr("Could not label the group");
    const int group = params.value("group").toInt();
    const QString label = params.value("label").toString();
    auto sql = data::transform::labelGroupSelectSql(base, group, label.toStdString());
    if (!sql) return reportProjectError(what, sql.status().message());
    auto done = [this, group, label, replayOutput](const data::DatasetInfo& derived) {
        if (!replayOutput.empty()) return;
        textGroups_.labels[group] = label;
        openTextGroups(derived);  // the new version is current, so Explore starts afresh
    };
    deriveDataset(base, "label.cluster", params, *sql, params.value("name").toString().toStdString(), replayOutput, what, {},
                  std::move(done));
}

void MainWindow::exportTextLabels(int datasetId, const QString& textColumn, const QString& path) {
    const auto base = services_.catalog->get(datasetId);
    if (!base) return showStatus(tr("That dataset is no longer open."));
    const std::filesystem::path file = path.toStdU16String();
    const bool labelStudio = path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive);
    auto sql = labelStudio ? data::transform::labelStudioCopySql(*base, textColumn.toStdString(), file)
                           : data::transform::labelsCsvCopySql(*base, QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString(), file);
    const QString what = tr("Could not export the labels");
    if (!sql) return reportProjectError(what, sql.status().message());
    services_.jobs->submit(
        tr("Export labels"), JobLane::Interactive,
        [db = services_.database, copy = *sql](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            return data::executeStatement(conn, copy, ex);
        },
        [self = QPointer<MainWindow>(this), path, what](const JobSnapshot& snap) {
            if (!self) return;
            if (snap.state != JobState::Completed) return self->reportProjectError(what, snap.error);
            self->showStatus(tr("Labels exported to %1").arg(QDir::toNativeSeparators(path)), 8000);
        });
}

QString MainWindow::exportReport() {
    if (!project_) return {};
    auto in = std::make_shared<project::ReportInput>();
    in->project = project_->info();
    in->generatedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    in->appVersion = appVersionString();
    in->duckdbVersion = data::Database::libraryVersion();
    in->recipe = project_->recipe();
    in->sources = project_->sources();
    in->statistics = statistics_->savedResults();
    in->comparisons = comparisons_;
    in->modelResults = modelResults_;
    if (auto runs = project::readPipelineResults(project_->dir())) in->pipelines = *runs;  // a damaged file: left out, reported at the run
    const auto ds = dataPage_->currentDataset();
    if (ds) {
        in->datasetName = ds->name;
        if (const auto it = datasetOutput_.find(ds->id); it != datasetOutput_.end()) in->datasetOutput = it->second;
        for (const auto& c : ds->columns) in->columns.push_back({c.name, c.type, -1});
        const auto dismissed = dismissedFor(ds->id);
        for (const auto& sg : suggestions_->suggestions())
            if (!dismissed.count(sg.id)) in->suggestions.push_back(sg);
        if (const auto a = audits_.find(ds->id); a != audits_.end()) {
            in->audit = a->second.first;
            in->auditDismissed = a->second.second;
        }
    }
    if (ChartView* chart = explore_->currentChart()) {
        const QByteArray png = chart->pngBytes();
        in->charts.push_back({chart->title().toStdString(), chart->badgeText().toStdString(), png.toStdString(),
                              chart->csvText().toStdString()});
    }
    if (DashboardView* dash = explore_->dashboard(); !dash->tileViews().empty()) {  // v1.1 D: the current page
        const auto& d = dash->dashboard();
        const QImage img = dash->pageImage();
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        if (!img.isNull() && img.save(&buf, "PNG")) {
            std::string csv = "tile,shows\n";
            for (ChartView* v : dash->tileViews()) {
                QString t = v->title(), b = v->badgeText();
                t.replace('"', QLatin1String("\"\""));
                b.replace('"', QLatin1String("\"\""));
                csv += QStringLiteral("\"%1\",\"%2\"\n").arg(t, b).toStdString();
            }
            in->charts.push_back({tr("Dashboard: %1").arg(QString::fromStdString(d.pages[std::size_t(d.current)].name)).toStdString(),
                                  (dash->tileViews().size() == 1 ? tr("1 tile") : tr("%1 tiles").arg(dash->tileViews().size())).toStdString(), png.toStdString(), csv});
        }
    }
    std::vector<std::pair<std::string, std::string>> outputs;  // recipe output id, relation
    for (const auto& d : services_.catalog->list())
        if (auto it = datasetOutput_.find(d.id); it != datasetOutput_.end()) outputs.emplace_back(it->second, d.relation);
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const std::filesystem::path dir = project_->dir() / "reports";
    // two exports in the same second get their own files (the second never overwrites the first)
    std::string name = "report-" + stamp.toStdString();
    std::error_code existsError;
    for (int n = 2; std::filesystem::exists(dir / (name + ".html"), existsError); ++n)
        name = "report-" + stamp.toStdString() + "-" + std::to_string(n);
    const std::filesystem::path html = dir / (name + ".html");
    const std::filesystem::path pdf = dir / (name + ".pdf");
    const QString what = tr("Could not export the report");
    services_.jobs->submit(
        tr("Export report"), JobLane::Background,
        [db = services_.database, in, outputs, relation = ds ? ds->relation : std::string(), dir, html, pdf](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            for (const auto& [output, rel] : outputs) {
                EDA_ASSIGN_OR_RETURN(std::int64_t n, data::queryInt64(conn, "SELECT count(*) FROM " + rel, ex));
                in->rowsByOutput[output] = n;
            }
            if (!relation.empty()) {
                EDA_ASSIGN_OR_RETURN(in->datasetRows, data::queryInt64(conn, "SELECT count(*) FROM " + relation, ex));
                if (!in->columns.empty()) {
                    std::string sql = "SELECT concat_ws(',', ";
                    for (std::size_t i = 0; i < in->columns.size(); ++i)
                        sql += (i ? ", " : "") + std::string("(count(*) - count(") + data::quoteIdentifier(in->columns[i].name) + "))::VARCHAR";
                    EDA_ASSIGN_OR_RETURN(std::string missing, data::queryString(conn, sql + ") FROM " + relation, ex));
                    const QStringList parts = QString::fromStdString(missing).split(',');
                    for (std::size_t i = 0; i < in->columns.size() && i < std::size_t(parts.size()); ++i)
                        in->columns[i].missing = parts[qsizetype(i)].toLongLong();
                }
            }
            const std::string text = project::renderReportHtml(*in);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            // PDF: the same HTML through QTextDocument; the embedded PNGs are given as resources.
            QTextDocument doc;
            for (const auto& c : in->charts) {
                if (c.png.empty()) continue;
                const QByteArray png(c.png.data(), qsizetype(c.png.size()));
                doc.addResource(QTextDocument::ImageResource, QUrl(QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64())),
                                QImage::fromData(png, "PNG"));
            }
            doc.setHtml(QString::fromStdString(text));
            // Made in memory: QPdfWriter does not report a full disk.
            QByteArray pdfBytes;
            QBuffer pdfBuffer(&pdfBytes);
            pdfBuffer.open(QIODevice::WriteOnly);
            {
            QPdfWriter writer(&pdfBuffer);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(96);
            writer.setTitle(QString::fromStdString(in->project.name));
            doc.print(&writer);  // paginates
            }  // the writer completes the PDF
            if (!pdfBytes.trimmed().endsWith("%%EOF")) return Status(ErrorCode::Internal, "the PDF report could not be made");
            const QString htmlPath = QString::fromStdU16String(html.u16string());
            EDA_RETURN_IF_ERROR(saveFile(htmlPath, QByteArray::fromStdString(text)));
            if (Status st = saveFile(QString::fromStdU16String(pdf.u16string()), pdfBytes); !st.isOk()) {
                QFile::remove(htmlPath);  // both files or none
                return st;
            }
            return Status::ok();
        },
        [self = QPointer<MainWindow>(this), html, what](const JobSnapshot& snap) {
            if (!self) return;
            if (snap.state != JobState::Completed) return self->reportProjectError(what, snap.error);
            self->showStatus(tr("Report saved to %1").arg(QDir::toNativeSeparators(QString::fromStdU16String(html.u16string()))), 10000);
        });
    return QString::fromStdU16String(html.u16string());
}

QString MainWindow::exportRecipeCode() {
    if (!project_) return {};
    const auto& steps = project_->recipe().steps;
    if (std::none_of(steps.begin(), steps.end(), [](const project::RecipeStep& s) { return s.enabled && s.op != "suggestion.dismiss"; })) {
        showStatus(tr("The recipe has no steps yet: import a file into the project first."));
        return {};
    }
    const std::string stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")).toStdString();
    project::RecipeExportOptions o;
    o.replay.recipe = project_->dir();
    o.replay.workDir = services_.workspaceDir / ("recipe-code-" + stamp);
    o.replay.appVersion = appVersionString();
    o.replay.textGroups = services_.textGroups;
    o.replay.textGroupRunner = services_.textGroupRunner;
    o.replay.labelIssuesRunner = services_.labelIssuesRunner;
    o.out = project_->dir() / "code" / ("recipe-" + stamp);
    o.title = project_->info().name;
    data::DatabaseConfig engine = services_.database->config();
    engine.path = ":memory:";  // its own database: the replay starts from the source files
    engine.tempDirectory = o.replay.workDir / "spill";
    auto made = std::make_shared<project::RecipeExportResult>();
    const QString what = tr("Could not export the recipe as code");
    services_.jobs->submit(
        tr("Export recipe as code"), JobLane::Background,
        [o, engine, made](JobContext& ctx) -> Status {
            Status st;
            {
                auto db = data::Database::open(engine);
                auto r = db ? project::exportRecipeCode(*db, o, &ctx.token()) : Result<project::RecipeExportResult>(db.status());
                if (r) *made = std::move(*r);
                else st = r.status();
            }  // closed before its files are removed
            std::error_code ec;
            std::filesystem::remove_all(o.replay.workDir, ec);
            return st;
        },
        [self = QPointer<MainWindow>(this), out = o.out, made, what](const JobSnapshot& snap) {
            if (!self) return;
            if (snap.state != JobState::Completed) return self->reportProjectError(what, snap.error);
            QString text = tr("Recipe code saved to %1").arg(QDir::toNativeSeparators(QString::fromStdU16String(out.u16string())));
            if (!made->fromFiles.empty()) text += tr("; steps only the app can do are read from their saved results");
            self->showStatus(text, 10000);
        });
    return QString::fromStdU16String(o.out.u16string());
}

void MainWindow::deriveDataset(const data::DatasetInfo& base, const std::string& op, const QJsonObject& params, const std::string& select,
                               const std::string& name, const std::string& replayOutput, const QString& what,
                               std::function<Status(JobContext&)> prepare, std::function<void(const data::DatasetInfo&)> done,
                               const std::vector<int>& otherInputs) {
    auto db = services_.database;
    auto* catalog = services_.catalog;
    auto out = std::make_shared<std::optional<data::DatasetInfo>>();
    const QString kind = op == "clean.column"    ? tr("Clean")
                         : op == "join.tables"   ? tr("Join")
                         : op == "pca.scores"    ? tr("Principal components")
                         : op == "split.assign"  ? tr("Split")
                         : op == "window.fixed"  ? tr("Windows")
                         : op == "text.groups"   ? tr("Text groups")
                         : op == "label.cluster" ? tr("Label group")
                         : op == "label.issues"  ? tr("Check labels")
                         : op == "label.functions" ? tr("Label with rules")
                         : op == "label.rows"    ? tr("Save reviewed labels")
                                                 : tr("Apply");
    services_.jobs->submit(
        QStringLiteral("%1: %2").arg(kind, QString::fromStdString(name)), JobLane::Background,
        [db, catalog, base, name, select, out, prepare](JobContext& ctx) -> Status {
            if (prepare) EDA_RETURN_IF_ERROR(prepare(ctx));
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog->createDerived(conn, base, name, select, ex));
            *out = std::move(d);
            return Status::ok();
        },
        [self = QPointer<MainWindow>(this), base, op, params, replayOutput, out, what, done, otherInputs](const JobSnapshot& snap) {
            if (!self) return;
            if (snap.state != JobState::Completed || !*out) {
                self->reportProjectError(what, snap.error);
                return;
            }
            const data::DatasetInfo derived = **out;
            std::string output = replayOutput;
            if (output.empty() && self->project_) {  // a new decision: record it
                std::vector<int> ids{base.id};
                ids.insert(ids.end(), otherInputs.begin(), otherInputs.end());
                std::vector<std::string> inputs;
                for (const int id : ids)
                    if (const auto it = self->datasetOutput_.find(id); it != self->datasetOutput_.end()) inputs.push_back(it->second);
                if (inputs.size() == ids.size()) {
                    auto step = self->project_->appendStep(op, params, inputs, "user");
                    if (step) output = step->output;
                    else self->reportProjectError(tr("Could not record the step"), step.status().message());
                } else if (!otherInputs.empty()) {
                    self->problems_->addProblem(QStringLiteral("Warning"), QString::fromStdString(derived.name),
                                                tr("Not saved in the project: one of its two datasets is not part of the project."));
                }
            }
            if (!output.empty()) {
                self->datasetOutput_[derived.id] = output;
                self->refreshAuditIfCurrent(derived.id);
            }
            self->dataPage_->addDataset(derived);
            self->showStatus(tr("New dataset version: %1 (%2 rows)").arg(QString::fromStdString(derived.name)).arg(derived.rowCount), 8000);
            if (done) done(derived);
            if (!replayOutput.empty()) self->replayDerived(derived, replayOutput);
        });
}

void MainWindow::replayDerived(const data::DatasetInfo& base, const std::string& output) {
    if (!project_) return;
    replayed_[output] = base.id;
    for (const auto& st : project_->recipe().steps) {
        if (st.enabled && st.op == "join.tables" && std::find(st.inputs.begin(), st.inputs.end(), output) != st.inputs.end()) {
            // The inputs come back in any order: the last one to arrive starts the join.
            const auto l = replayed_.find(st.inputs[0]), r = replayed_.find(st.inputs[1]);
            if (l == replayed_.end() || r == replayed_.end()) continue;
            const auto left = services_.catalog->get(l->second), right = services_.catalog->get(r->second);
            if (left && right) joinDatasets(*left, *right, st.params, st.output);
            else reportProjectError(tr("Could not join the datasets"), "one of the two datasets was removed");
            continue;
        }
        if (!st.enabled || st.inputs.empty() || st.inputs[0] != output) continue;
        if (st.op == "suggestion.apply") applySuggestion(base, st.params, st.output);
        else if (st.op == "window.fixed") makeTimeWindows(base, st.params, st.output);
        else if (st.op == "clean.column") cleanColumn(base, st.params, st.output);
        else if (st.op == "pca.scores") addComponents(base, st.params, st.output);
        else if (st.op == "split.assign") splitRows(base, st.params, st.output);
        else if (st.op == "text.groups") groupTexts(base, st.params, st.output);
        else if (st.op == "label.cluster") labelTextGroup(base, st.params, st.output);
        else if (st.op == "label.issues") checkLabels(base, st.params, st.output);
        else if (st.op == "label.functions") labelWithRules(base, st.params, st.output);
        else if (st.op == "label.rows") reviewRows(base, st.params, st.output);
    }
    finishReplay(false);
}

void MainWindow::finishReplay(bool force) {
    if (!replaying_ || !project_) return;
    if (!force) {
        for (const auto& st : project_->recipe().steps)
            if (st.enabled && !st.output.empty() && !replayed_.count(st.output)) return;
    }
    replaying_ = false;
    if (suggestions_->dataset() && !suggestions_->hasResults() && !suggestions_->isBusy()) suggestions_->runChecks();
}

void MainWindow::saveChartStyles() {
    if (!styleSavePending_) return;
    styleSavePending_ = false;
    if (!project_) return;
    const auto& styles = plotstyle::Styles::instance();
    for (const auto& [k, v] : {std::pair{project::settings::kPlotStyle, styles.projectJson()}, std::pair{project::settings::kChartStyles, styles.chartsJson()},
                               std::pair{project::settings::kChartFormats, ChartFormats::instance().json()},
                               std::pair{project::settings::kDashboards,
                                         QJsonDocument(explore_->dashboard()->json()).toJson(QJsonDocument::Compact).toStdString()}}) {
        if (Status st = project_->setSetting(k, v); !st.isOk()) {
            reportProjectError(tr("Could not save the chart style"), st.message());
            return;
        }
    }
}

void MainWindow::closeProject() {
    saveChartStyles();
    project_.reset();  // nothing to save: every change is already on disk
    replaying_ = false;
    projectLock_.reset();
    statistics_->setSavedResults({});
    comparisons_ = {};
    assistant_->setHistory({});
    modelResults_ = {};
    validation_ = {};
    updateProjectUi();
    suggestions_->invalidate();
}

void MainWindow::updateProjectUi() {
    setCrashProjectLogDir(project_ ? project_->dir() / "logs" : std::filesystem::path());
    const QString app = tr("EDA & ML Intelligence Workbench");
    setWindowTitle(project_ ? QStringLiteral("%1 — %2").arg(QString::fromStdString(project_->info().name), app) : app);
    if (QAction* a = findChild<QAction*>("action.project.close")) a->setEnabled(project_ != nullptr);
    if (QAction* a = findChild<QAction*>("action.report.export")) a->setEnabled(project_ != nullptr);
    if (QAction* a = findChild<QAction*>("action.recipe.code")) a->setEnabled(project_ != nullptr);
    if (projectChip_) {
        projectChip_->setText(project_ ? QString::fromStdString(project_->info().name) : tr("No project"));
        projectChip_->setToolTip(project_ ? QDir::toNativeSeparators(QString::fromStdU16String(project_->dir().u16string()))
                                          : tr("Changes are kept until you close the app. Create a project to keep them."));
    }
    loadAnalysisSettings();
    {
        const auto get = [this](const char* k) {
            if (!project_) return std::string();
            const auto it = project_->info().settings.find(k);
            return it == project_->info().settings.end() ? std::string() : it->second;
        };
        plotstyle::Styles::instance().loadProject(get(project::settings::kPlotStyle), get(project::settings::kChartStyles));
        ChartFormats::instance().load(get(project::settings::kChartFormats));
        // v1.1 D: read strictly; a damaged file or tile is left out (and said so), never drawn
        const std::string dash = get(project::settings::kDashboards);
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(dash));
        explore_->dashboard()->load(doc.isObject() ? doc.object() : QJsonObject());
        if (!dash.empty() && (!doc.isObject() || explore_->dashboard()->lastSkipped() > 0))
            statusBar()->showMessage(tr("Parts of the saved dashboard did not fit the data and were left out."), 8000);
        chartPanel_->setProjectOpen(project_ != nullptr);
    }
    updateStatus();
}

void MainWindow::promptNewProject() {
    QString path = QFileDialog::getSaveFileName(this, tr("New project"), QString(), tr("EDA Workbench project (*.edaproj)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".edaproj"), Qt::CaseInsensitive)) path += QStringLiteral(".edaproj");
    newProject(path.toStdU16String(), QFileInfo(path).completeBaseName());
}

void MainWindow::promptOpenProject() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Open project folder (.edaproj)"));
    if (!dir.isEmpty()) openProject(dir.toStdU16String());
}

QString MainWindow::layoutFilePath() const {
    if (!services_.layoutFile.empty()) return QString::fromStdWString(services_.layoutFile.wstring());
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("layout.ini");
}

void MainWindow::saveLayout() const {
    const QString path = layoutFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings st(path, QSettings::IniFormat);
    st.remove("layout");
    st.setValue("layout/version", kLayoutVersion);
    st.setValue("layout/geometry", saveGeometry());
    auto states = pageStates_;
    states[int(stage_)] = saveState(kLayoutVersion);  // the page on screen, as it is now
    for (const auto& [stage, state] : states) st.setValue(QStringLiteral("layout/page%1").arg(stage), state);
    st.sync();
}

bool MainWindow::restoreLayout() {
    const QString path = layoutFilePath();
    if (!QFileInfo::exists(path)) return false;
    QSettings st(path, QSettings::IniFormat);
    if (st.value("layout/version").toInt() != kLayoutVersion) return false;
    restoreGeometry(st.value("layout/geometry").toByteArray());
    pageStates_.clear();
    for (int i = 0; i < WorkflowRail::kStageCount; ++i) {
        const QByteArray state = st.value(QStringLiteral("layout/page%1").arg(i)).toByteArray();
        if (!state.isEmpty()) pageStates_[i] = state;
    }
    const auto it = pageStates_.find(int(stage_));
    if (it == pageStates_.end() || !restoreState(it->second, kLayoutVersion)) applyDefaultLayout(stage_);
    return true;
}

void MainWindow::resetLayout() {
    pageStates_.erase(int(stage_));
    applyDefaultLayout(stage_);
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    QAction* newProj = file->addAction(tr("&New project…"), QKeySequence(tr("Ctrl+Shift+N")), this, &MainWindow::promptNewProject);
    newProj->setObjectName("action.project.new");
    icons::set(newProj, "folder-plus");
    newProj->setToolTip(tr("Create a project folder (.edaproj). Every change is saved automatically."));
    QAction* openProj = file->addAction(tr("&Open project…"), QKeySequence(tr("Ctrl+Shift+O")), this, &MainWindow::promptOpenProject);
    openProj->setObjectName("action.project.open");
    icons::set(openProj, "folder-open");
    openProj->setToolTip(tr("Open an existing project folder (.edaproj)"));
    recentMenu_ = file->addMenu(tr("Open &recent"));
    recentMenu_->setObjectName("menu.recent");
    QAction* closeProj = file->addAction(tr("&Close project"), this, &MainWindow::closeProject);
    closeProj->setObjectName("action.project.close");
    icons::set(closeProj, "folder-x");
    QAction* settingsAct = file->addAction(tr("Project se&ttings…"), this, &MainWindow::showProjectSettings);
    settingsAct->setObjectName("action.project.settings");
    icons::set(settingsAct, "settings");
    settingsAct->setToolTip(tr("Time zone, column roles and limits, domain packs"));
    file->addSeparator();
    QMenu* importMenu = file->addMenu(tr("&Import data"));
    importMenu->setObjectName("menu.import");
    importMenu->setToolTipsVisible(true);
    QAction* importAct = importMenu->addAction(tr("&Copy into project…"), QKeySequence::Open, dataPage_,
                                               [this] { dataPage_->promptImport(data::StorageMode::Imported); });
    importAct->setObjectName("action.import");
    icons::set(importAct, "file-up");
    importAct->setToolTip(tr("Fast to explore; the original file is never changed."));
    QAction* linkAct = importMenu->addAction(tr("&Read original file (no copy)…"), dataPage_,
                                             [this] { dataPage_->promptImport(data::StorageMode::Linked); });
    linkAct->setObjectName("action.link");
    icons::set(linkAct, "link");
    linkAct->setToolTip(tr("Saves disk space; slower, because the file is read every time."));
    importMenu->addSeparator();
    QAction* manyAct = importMenu->addAction(tr("Several &files as one dataset…"), this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Files with the same columns"), QString(),
                                                                tr("CSV or Parquet (*.csv *.tsv *.txt *.parquet *.pq)"));
        if (paths.isEmpty()) return;
        std::vector<std::filesystem::path> files;
        for (const QString& p : paths) files.push_back(p.toStdWString());
        showStage(Stage::Import);
        importUnion(files, {}, QFileInfo(QFileInfo(paths.front()).absolutePath()).fileName().toStdString());
    });
    manyAct->setObjectName("action.import.union");
    icons::set(manyAct, "file-up");
    manyAct->setToolTip(tr("For example one CSV per site: one dataset, with the file name in a \"source\" column"));
    QAction* folderAct = importMenu->addAction(tr("F&older as one dataset…"), this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder of CSV or Parquet files"));
        if (dir.isEmpty()) return;
        showStage(Stage::Import);
        importUnion({}, dir.toStdWString(), QFileInfo(dir).fileName().toStdString());
    });
    folderAct->setObjectName("action.import.folder");
    icons::set(folderAct, "folder-open");
    folderAct->setToolTip(tr("Every CSV or Parquet file directly in the folder, matched by column name"));
    QAction* docsAct = importMenu->addAction(tr("Text &documents as one dataset…"), this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Text documents"), QString(), tr("Documents (*.txt *.md *.docx *.pdf)"));
        if (!paths.isEmpty()) openSources(paths);
    });
    docsAct->setObjectName("action.import.documents");
    icons::set(docsAct, "file-text");
    docsAct->setToolTip(tr("Text, Word and PDF files: one row per document or paragraph, ready for grouping similar texts"));
    samplesMenu_ = file->addMenu(tr("Try a &sample dataset"));
    samplesMenu_->setObjectName("menu.samples");
    samplesMenu_->setToolTipsVisible(true);
    using data::samples::Sample;
    const std::tuple<Sample, const char*, QString, QString, const char*> samples[] = {
        {Sample::Customers, "action.sample.customers", tr("&Customers (table)"),
         tr("2,000 customers: numbers, categories, a date, missing values and a target (who left)"), "table"},
        {Sample::Sensors, "action.sample.sensors", tr("&Machine sensors (time series)"),
         tr("Six machines, six weeks, one row every 10 minutes: pressure, flow, temperature, vibration and the angle of the rotary table"), "chart-line"},
        {Sample::Tickets, "action.sample.tickets", tr("Support &tickets (texts)"),
         tr("420 short messages about deliveries, accounts, invoices, the app and returns"), "file-text"}};
    for (const auto& [sample, name, text, tip, icon] : samples) {
        QAction* a = samplesMenu_->addAction(text, this, [this, s = sample] { openSample(s); });
        a->setObjectName(QString::fromLatin1(name));
        a->setToolTip(tip + tr(". Generated, with known problems to find."));
        icons::set(a, QString::fromLatin1(icon));
    }
    auto* sampleAct = new QAction(tr("Try sample dataset"), this);  // the Start page's button: opens the list
    sampleAct->setObjectName("action.sample");
    icons::set(sampleAct, "table");
    sampleAct->setToolTip(tr("Choose a generated dataset: a table, a time series or texts"));
    connect(sampleAct, &QAction::triggered, this, &MainWindow::chooseSample);
    QAction* reportAct = file->addAction(tr("Export &report…"), this, [this] {
        if (!confirmPersonalData(tr("Export report"))) return;
        const QString path = exportReport();
        if (!path.isEmpty()) showStatus(tr("Writing the report (HTML and PDF)…"));
    });
    reportAct->setObjectName("action.report.export");
    icons::set(reportAct, "file-text");
    reportAct->setToolTip(tr("One offline HTML file and a PDF in the project's reports folder: dataset summary, steps with row counts, "
                             "suggestions, statistics results, the current chart and where everything came from"));
    QAction* codeAct = file->addAction(tr("Export recipe as &code…"), this, [this] {
        if (!exportRecipeCode().isEmpty()) showStatus(tr("Writing the recipe as Python code…"));
    });
    codeAct->setObjectName("action.recipe.code");
    icons::set(codeAct, "file-text");
    codeAct->setToolTip(tr("A Python script and a Jupyter notebook in the project's code folder that make every dataset of the recipe again "
                           "with DuckDB and pandas, and check that each one is the same as in the app"));
    file->addSeparator();
    file->addAction(tr("&Generate synthetic dataset…"), this, &MainWindow::generateSynthetic);
    file->addSeparator();
    icons::set(file->addAction(tr("E&xit"), QKeySequence::Quit, this, &QWidget::close), "log-out");

    QMenu* view = menuBar()->addMenu(tr("&View"));
    for (const char* name : {kInspectorDock, kSuggestionsDock, kChartDock, kStepsDock, kProblemsDock, kJobsDock, kLogDock})
        view->addAction(dock(name)->toggleViewAction());
    view->addSeparator();
    icons::set(view->addAction(tr("&Reset layout"), this, &MainWindow::resetLayout), "layout-dashboard");
    icons::set(view->addAction(tr("&Start page"), this, [this] { showStage(Stage::Start); }), "house");
    QAction* goOverview = view->addAction(tr("&Overview"), this, [this] { showStage(Stage::Overview); });
    goOverview->setObjectName("action.view.overview");
    icons::set(goOverview, "layout-dashboard");
    QAction* goData = view->addAction(tr("&Data grid"), this, [this] { showStage(Stage::Import); });
    goData->setObjectName("action.view.data");
    icons::set(goData, "table");
    QAction* goExplore = view->addAction(tr("E&xplore (charts)"), this, [this] { showStage(Stage::Explore); });
    goExplore->setObjectName("action.view.explore");
    icons::set(goExplore, "chart-line");
    QAction* goStats = view->addAction(tr("S&tatistics (tests)"), this, [this] { showStage(Stage::Statistics); });
    goStats->setObjectName("action.view.statistics");
    icons::set(goStats, "sigma");
    QAction* goQuality = view->addAction(tr("&Quality (data checks)"), this, [this] { showStage(Stage::Quality); });
    goQuality->setObjectName("action.view.quality");
    icons::set(goQuality, "shield-check");
    QMenu* theme = view->addMenu(tr("&Workspace"));
    auto* themeGroup = new QActionGroup(this);
    struct ThemeItem { ThemeMode mode; const char* name; QString text; const char* icon; };
    for (const ThemeItem& t : {ThemeItem{ThemeMode::Light, "action.theme.light", tr("&Light"), "sun"},
                               ThemeItem{ThemeMode::Dark, "action.theme.dark", tr("&Dark"), "moon"}}) {
        QAction* a = theme->addAction(t.text, this, [this, mode = t.mode] { setTheme(mode); });
        a->setObjectName(QString::fromLatin1(t.name));
        a->setCheckable(true);
        a->setActionGroup(themeGroup);
        icons::set(a, QString::fromLatin1(t.icon));
    }
    view->addSeparator();
    // v1.1 A2 (QUESTIONS #77): Ctrl+K asks the Assistant; the command palette moved to Ctrl+Shift+P
    QAction* askAction = view->addAction(tr("Ask &Assistant…"), QKeySequence(Qt::CTRL | Qt::Key_K), this, &MainWindow::showAssistant);
    askAction->setObjectName("action.assistant.ask");
    askAction->setShortcutContext(Qt::ApplicationShortcut);
    icons::set(askAction, "brain");
    QAction* palette = view->addAction(tr("&Command palette…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P), this,
                                       &MainWindow::showCommandPalette);
    palette->setShortcutContext(Qt::ApplicationShortcut);
    palette->setObjectName(QString::fromLatin1(CommandPalette::kExcludeName));
    icons::set(palette, "command");

    QMenu* dataMenu = menuBar()->addMenu(tr("&Data"));
    dataMenu->setObjectName("menu.data");
    QAction* windowsAct = dataMenu->addAction(tr("Make time &windows…"), this, [this] {
        WindowDialog* dlg = createWindowDialog();
        if (!dlg) {
            showStatus(tr("Open or import a dataset first."));
            return;
        }
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptWindowDialog(dlg); });
        dlg->open();
    });
    windowsAct->setObjectName("action.data.windows");
    icons::set(windowsAct, "chart-line");
    windowsAct->setToolTip(tr("A new dataset with one row per fixed window of each group's series (for grouping and labelling)"));
    QAction* cleanAct = dataMenu->addAction(tr("&Clean a column…"), this, [this] {
        CleanDialog* dlg = createCleanDialog();
        if (!dlg) {
            showStatus(tr("Open or import a dataset first."));
            return;
        }
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptCleanDialog(dlg); });
        dlg->open();
    });
    cleanAct->setObjectName("action.data.clean");
    icons::set(cleanAct, "chart-line");
    cleanAct->setToolTip(tr("Treat codes such as -999 as missing, convert units, flag outliers or fix category spellings, in a new dataset version"));
    QAction* joinAct = dataMenu->addAction(tr("&Join datasets…"), this, [this] {
        JoinDialog* dlg = createJoinDialog();
        if (!dlg) {
            showStatus(tr("Open or import two datasets first."));
            return;
        }
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptJoinDialog(dlg); });
        dlg->open();
    });
    joinAct->setObjectName("action.data.join");
    QAction* compareAct = dataMenu->addAction(tr("C&ompare datasets…"), this, [this] {
        CompareDialog* dlg = createCompareDialog();
        if (!dlg) return showStatus(tr("Open or import a dataset first."));
        dlg->open();
    });
    compareAct->setObjectName("action.data.compare");
    icons::set(compareAct, "activity");
    compareAct->setToolTip(tr("Compare two datasets, two versions or two slices of one dataset column by column: a verdict per column, missing values, "
                              "new categories, tests, PSI and shifts, most drift first"));
    icons::set(joinAct, "merge");
    joinAct->setToolTip(tr("Add the columns of another dataset by matching key columns; shows the number of rows and any problems first"));
    QAction* pcaAct = dataMenu->addAction(tr("&Principal components…"), this, [this] {
        PcaDialog* dlg = createPcaDialog();
        if (!dlg) return showStatus(tr("Open or import a dataset first."));
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptPcaDialog(dlg); });
        dlg->open();
    });
    pcaAct->setObjectName("action.data.pca");
    icons::set(pcaAct, "sigma");
    pcaAct->setToolTip(tr("Combine number columns that move together into a few new columns (PCA); shows first how much they keep"));
    QAction* splitAct = dataMenu->addAction(tr("&Train/validation/test split…"), this, [this] {
        SplitDialog* dlg = createSplitDialog();
        if (!dlg) return showStatus(tr("Open or import a dataset first."));
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptSplitDialog(dlg); });
        dlg->open();
    });
    splitAct->setObjectName("action.data.split");
    icons::set(splitAct, "shield-check");
    splitAct->setToolTip(tr("Put every row in train, validation or test (random, by class, by time or by group) and check for leaks first"));
    QAction* validationAct = dataMenu->addAction(tr("&Validation rules…"), this, [this] {
        ValidationDialog* dlg = createValidationDialog();
        if (!dlg) return showStatus(tr("Open or import a dataset first."));
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptValidationDialog(dlg); });
        dlg->open();
    });
    validationAct->setObjectName("action.data.validation");
    icons::set(validationAct, "shield-check");
    validationAct->setToolTip(tr("Rules the data must follow (types, no missing values, limits, no repeats, allowed values); "
                                 "checked now, on every run without a window, and exportable as a pandera schema"));
    QAction* advisorAct = dataMenu->addAction(tr("&Model advisor…"), this, [this] {
        ModelAdvisorDialog* dlg = createModelAdvisorDialog();
        if (!dlg) return showStatus(tr("Open or import a dataset first."));
        dlg->open();
    });
    advisorAct->setObjectName("action.data.modeladvisor");
    icons::set(advisorAct, "brain");
    advisorAct->setToolTip(tr("Five questions, a leakage audit, and a fair comparison of a baseline and three models; changes no data"));
    QAction* groupAct = dataMenu->addAction(tr("&Group similar texts…"), this, [this] {
        const auto base = dataPage_->currentDataset();
        if (!base) return showStatus(tr("Open or import a dataset first."));
        QStringList cols;  // marked free-text columns first, then the other text columns
        for (const auto& c : base->columns)
            if (c.type == "VARCHAR" && services_.analysis->textColumns.count(c.name)) cols << QString::fromStdString(c.name);
        for (const auto& c : base->columns)
            if (c.type == "VARCHAR" && !services_.analysis->textColumns.count(c.name)) cols << QString::fromStdString(c.name);
        if (cols.isEmpty()) return showStatus(tr("This dataset has no text column."));
        bool ok = false;
        const QString col = QInputDialog::getItem(this, tr("Group similar texts"), tr("Text column:"), cols, 0, false, &ok);
        if (ok) groupTexts(col.toStdString());
    });
    groupAct->setObjectName("action.data.textgroups");
    icons::set(groupAct, "chart-line");
    if (const std::string why = workers::textGroupUnavailableReason(services_.textGroups); !why.empty() && !services_.textGroupRunner) {
        groupAct->setEnabled(false);
        groupAct->setToolTip(tr("Locked: %1").arg(QString::fromStdString(why)));
    } else {
        groupAct->setToolTip(tr("Groups the texts of a column by meaning (local model, offline); a new dataset with the group of every row and a map"));
    }

    QAction* checkAct = dataMenu->addAction(tr("Chec&k labels…"), this, [this] {
        const auto base = dataPage_->currentDataset();
        if (!base) return showStatus(tr("Open or import a dataset first."));
        QStringList texts, labels, groups{tr("(none)")};
        for (const auto& c : base->columns) {
            if (c.type != "VARCHAR") continue;
            const QString name = QString::fromStdString(c.name);
            if (services_.analysis->textColumns.count(c.name)) texts.prepend(name);
            else texts.append(name);
            if (c.name == "final_label" || c.name == "text_label") labels.prepend(name);
            else labels.append(name);
            groups << name;
        }
        if (texts.size() < 2) return showStatus(tr("This dataset needs a text column and a label column."));
        bool ok = false;
        const QString text = QInputDialog::getItem(this, tr("Check labels"), tr("Text column:"), texts, 0, false, &ok);
        if (!ok) return;
        labels.removeAll(text);
        const QString label = QInputDialog::getItem(this, tr("Check labels"), tr("Label column:"), labels, 0, false, &ok);
        if (!ok) return;
        groups.removeAll(text);
        groups.removeAll(label);
        const QString group = QInputDialog::getItem(this, tr("Check labels"),
                                                    tr("Keep rows of the same group together while checking (for example a machine; optional):"), groups, 0,
                                                    false, &ok);
        if (!ok) return;
        checkLabels(text.toStdString(), label.toStdString(), group == tr("(none)") ? std::string() : group.toStdString());
    });
    checkAct->setObjectName("action.data.checklabels");
    icons::set(checkAct, "shield-check");
    if (const std::string why = workers::labelIssuesUnavailableReason(services_.textGroups); !why.empty() && !services_.labelIssuesRunner) {
        checkAct->setEnabled(false);
        checkAct->setToolTip(tr("Locked: %1").arg(QString::fromStdString(why)));
    } else {
        checkAct->setToolTip(tr("Finds labels that probably are wrong (local model, offline); adds label_issue, label_quality and label_suggested and changes no label"));
    }

    QAction* rulesAct = dataMenu->addAction(tr("&Label rows with rules…"), this, [this] {
        LabelRulesDialog* dlg = createLabelRulesDialog();
        if (!dlg) return showStatus(tr("Open or import a dataset first."));
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptLabelRulesDialog(dlg); });
        dlg->open();
    });
    rulesAct->setObjectName("action.data.labelrules");
    icons::set(rulesAct, "tag");
    rulesAct->setToolTip(tr("Rules (values, text patterns or conditions) vote for a label on every row; shows where they overlap and disagree"));
    QAction* reviewAct = dataMenu->addAction(tr("&Review labels…"), this, [this] {
        ReviewDialog* dlg = createReviewDialog();
        if (!dlg) return showStatus(tr("Label the rows of this dataset first (Data > Label rows with rules…)."));
        connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptReviewDialog(dlg); });
        dlg->open();
    });
    reviewAct->setObjectName("action.data.review");
    icons::set(reviewAct, "tag");
    reviewAct->setToolTip(tr("Confirm or correct the labels of the most uncertain rows, one by one (after Label rows with rules…)"));

    // AI week part 3: Model → Model advisor… and Build pipeline…
    QMenu* modelMenu = menuBar()->addMenu(tr("&Model"));
    modelMenu->addAction(advisorAct);
    QAction* pipelineAct = modelMenu->addAction(tr("&Build pipeline…"), this, [this] { openPipelineBuilder(); });
    pipelineAct->setObjectName("action.model.pipeline");
    icons::set(pipelineAct, "wrench");
    pipelineAct->setToolTip(tr("The model advisor's five questions, then a full pipeline with its reasons, run in the background and exportable as Python code"));
    QMenu* sugg = menuBar()->addMenu(tr("&Suggestions"));
    QAction* runChecks = sugg->addAction(tr("&Check data of the current dataset"), this, [this] {
        showStage(Stage::Quality);
        suggestions_->runChecks();
    });
    runChecks->setObjectName("action.suggestions.run");
    icons::set(runChecks, "shield-check");
    QAction* showSugg = sugg->addAction(tr("Show &suggestions"), this, [this] { showStage(Stage::Quality); });
    showSugg->setObjectName("action.suggestions.show");

    QMenu* charts = menuBar()->addMenu(tr("&Charts"));
    charts->setObjectName("menu.charts");
    const std::pair<ChartKind, QString> chartActions[] = {{ChartKind::TimeSeries, tr("Add &time-series chart")},
                                                          {ChartKind::Histogram, tr("Add &histogram")},
                                                          {ChartKind::Density, tr("Add &scatter / density")},
                                                          {ChartKind::Correlation, tr("Add &correlation heatmap")}};
    for (const auto& [kind, label] : chartActions) {
        QAction* a = charts->addAction(label, this, [this, k = kind] {
            showStage(Stage::Explore);
            explore_->addChart(k);
        });
        a->setObjectName(QStringLiteral("action.chart.%1").arg(int(kind)));
        icons::set(a, "chart-line");
        // offered only when the dataset has the columns; a time series only appears with a timestamp role
        const auto update = [this, a, k = kind] {
            const bool ok = explore_->canAdd(k);
            a->setEnabled(ok || (!explore_->dataset() && k != ChartKind::TimeSeries));
            if (k == ChartKind::TimeSeries) a->setVisible(ok);
        };
        connect(explore_, &ExplorePage::rolesUpdated, a, update);
        update();
    }
    QAction* galleryAction = charts->addAction(tr("Chart &gallery…"), this, [this] {
        showStage(Stage::Explore);
        explore_->openGallery();
    });
    galleryAction->setObjectName("action.chart.gallery");
    icons::set(galleryAction, "layout-dashboard");
    connect(explore_, &ExplorePage::rolesUpdated, galleryAction, [this, galleryAction] { galleryAction->setEnabled(explore_->dataset().has_value()); });
    galleryAction->setEnabled(false);
    for (const auto& [kind, a] : explore_->moreActions()) {
        charts->addAction(a);
        connect(a, &QAction::triggered, this, [this] { showStage(Stage::Explore); });
    }
    charts->addAction(explore_->slicerAction());
    connect(explore_->slicerAction(), &QAction::triggered, this, [this] { showStage(Stage::Explore); });
    charts->addSeparator();
    QAction* clearSel = charts->addAction(tr("Clear selection"), selection_, &SelectionModel::clear);
    clearSel->setObjectName("action.selection.clear");

    QMenu* jobs = menuBar()->addMenu(tr("&Jobs"));
    jobs->addAction(tr("Show jobs"), this, [this] { showDock(kJobsDock); });
    icons::set(jobs->addAction(tr("Cancel all running jobs"), services_.jobs, &JobController::cancelAll), "x");

    QMenu* settings = menuBar()->addMenu(tr("S&ettings"));
    QAction* appearance = settings->addAction(tr("&Appearance…"), this, &MainWindow::showAppearance);
    appearance->setObjectName("action.settings.appearance");
    appearance->setToolTip(tr("Colours, font, font size and spacing of the app"));
    icons::set(appearance, "sliders-horizontal");
    QAction* exactOutliers = settings->addAction(tr("&Exact outlier score for text groups"));
    exactOutliers->setObjectName("action.settings.exactOutlierScore");
    exactOutliers->setCheckable(true);
    exactOutliers->setChecked(QSettings(layoutFilePath(), QSettings::IniFormat).value(kExactOutlierScoreKey).toBool());
    exactOutliers->setToolTip(tr("Group similar texts: compute the outlier score exactly also for 4,096 texts or more (slower). "
                                 "Off: from 4,096 texts on it is read from the map's neighbour graph."));
    connect(exactOutliers, &QAction::toggled, this, [this](bool on) {
        QSettings st(layoutFilePath(), QSettings::IniFormat);
        st.setValue(kExactOutlierScoreKey, on);
    });

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    // AI week part 5: Help (offline): the built-in pages, keyword search; by meaning and with answers with the AI pack and the Assistant
    QAction* helpPages = help->addAction(tr("&Help…"), this, [this] {
        auto* dlg = new HelpDialog(services_, this);
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        dlg->show();
    });
    helpPages->setObjectName("action.help");
    helpPages->setShortcut(QKeySequence::HelpContents);
    helpPages->setToolTip(tr("Ask a question about the app; the answers come from its Help pages, offline"));
    icons::set(helpPages, "search");
    help->addSeparator();
    // Diagnostics (environment, worker check, Arrow/Eigen proofs): available, but kept away from
    // the user tasks on the Data toolbar and the Jobs dock (UPGRADE_PLAN §4.1).
    diagnostics_ = new DiagnosticsDialog(services_, this);
    QAction* check = help->addAction(tr("&System check…"), this, [this] { (new SelfCheckDialog(services_, this))->show(); });
    check->setObjectName("action.systemCheck");
    check->setToolTip(tr("Check this PC, the program files and which features are available; save a report"));
    icons::set(check, "shield-check");
    QMenu* diag = help->addMenu(tr("&Diagnostics"));
    QAction* showDiag = diag->addAction(tr("Show &diagnostics…"), this, [this] {
        diagnostics_->show();
        diagnostics_->raise();
        diagnostics_->activateWindow();
    });
    showDiag->setObjectName("action.diag.show");
    icons::set(showDiag, "activity");
    diag->addSeparator();
    QAction* worker = diag->addAction(tr("Run &worker integration check"), this, [this] { diagnostics_->runWorkerCheck(); });
    worker->setObjectName("action.diag.worker");
    icons::set(worker, "cpu");
    worker->setEnabled(diagnostics_->workerAvailable());
    worker->setToolTip(diagnostics_->workerAvailable()
                           ? tr("Exports a synthetic table to Arrow IPC/Parquet and runs two ML jobs in the isolated "
                                "Python worker (separate process, cancellable, %1 s timeout).")
                                 .arg(services_.worker.timeout.count() / 1000)
                           : diagnostics_->workerUnavailableReason());
    connect(diagnostics_, &DiagnosticsDialog::workerCheckRunning, worker,
            [this, worker](bool running) { worker->setEnabled(!running && diagnostics_->workerAvailable()); });
    QAction* arrow = diag->addAction(tr("&Export selected dataset to Arrow IPC…"), this, [this] {
        if (confirmPersonalData(tr("Export"))) dataPage_->exportArrow();
    });
    arrow->setObjectName("action.diag.exportArrow");
    icons::set(arrow, "file-output");
    arrow->setToolTip(tr("Stream the dataset through DuckDB → Arrow C Data Interface → Arrow IPC file"));
    QAction* summary = diag->addAction(tr("&Summarize selected column (Arrow → Eigen)"), dataPage_, &DataPage::summarizeColumn);
    summary->setObjectName("action.diag.summarize");
    icons::set(summary, "sigma");
    summary->setToolTip(tr("Interchange proof: numeric summary via Arrow/Eigen, cross-checked against DuckDB SQL"));
    diagnostics_->setActions({worker, arrow, summary});
    if (!services_.assistantInstallRoot.empty()) {
        // v1.0 item 5c: opt-in download, offered only while the assistant is missing and allowed.
        help->addSeparator();
        installAssistant_ = help->addAction(tr("Install &Assistant…"), this, &MainWindow::installAssistant);
        installAssistant_->setObjectName("action.assistant.install");
        icons::set(installAssistant_, "download");
        installAssistant_->setToolTip(tr("Download the Assistant (llama.cpp + Qwen3-4B, %1 GB) for Explain and Recommend")
                                          .arg(double(assistant::totalBytes(assistant::assistantDownloads())) / 1e9, 0, 'f', 1));
    }
    help->addSeparator();
    QAction* tourAction = help->addAction(tr("Take the &tour"), this, &MainWindow::startTour);
    tourAction->setObjectName("action.help.tour");
    icons::set(tourAction, "arrow-right");
    icons::set(help->addAction(tr("About"), this, &MainWindow::showAbout), "info");
}

void MainWindow::setTheme(ThemeMode mode) {
    theme::Appearance a = currentAppearance();
    a.workspaceDark = mode == ThemeMode::Dark;
    setAppearance(a);
}

void MainWindow::setAppearance(const theme::Appearance& appearance) {
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) applyAppearance(*app, appearance);
    const QString path = layoutFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings st(path, QSettings::IniFormat);
    saveAppearance(st, appearance);
}

AppearanceDialog* MainWindow::showAppearance() {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    const theme::Appearance before = currentAppearance();
    auto* dlg = new AppearanceDialog(before, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &AppearanceDialog::changed, this, [app](const theme::Appearance& a) { applyAppearance(*app, a); });
    connect(dlg, &QDialog::accepted, this, [this, dlg] { setAppearance(dlg->appearance()); });
    connect(dlg, &QDialog::rejected, this, [app, before] { applyAppearance(*app, before); });
    dlg->open();
    return dlg;
}

void MainWindow::refreshFrame() {
    if (QAction* a = findChild<QAction*>(QStringLiteral("action.theme.") + toString(currentThemeMode()))) a->setChecked(true);
    // Room for the icon, the text and the shortcut in the chosen font.
    commandField_->ensurePolished();
    const QFontMetrics fm(commandField_->font());
    commandField_->setMinimumWidth(std::max(280, 64 + fm.horizontalAdvance(commandField_->text()) + fm.horizontalAdvance(tr("Ctrl Shift P"))));
    // Qt keeps the icons that the title buttons of the docks got when they were made.
    const QColor text = theme::frameColors(currentAppearance().frame).text;
    for (QDockWidget* d : findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (auto* b = d->findChild<QAbstractButton*>(QStringLiteral("qt_dockwidget_closebutton"))) b->setIcon(icons::get(QStringLiteral("x"), text));
        if (auto* b = d->findChild<QAbstractButton*>(QStringLiteral("qt_dockwidget_floatbutton"))) b->setIcon(icons::get(QStringLiteral("square"), text));
    }
}

void MainWindow::showCommandPalette() {
    if (!palette_) palette_ = new CommandPalette(this);
    palette_->showPalette();
}

void MainWindow::chooseSample() { samplesMenu_->popup(QCursor::pos()); }

void MainWindow::openSample(data::samples::Sample sample) {
    runGeneration(data::samples::sampleSql(sample), services_.workspaceDir / "samples" / (std::string(data::samples::fileStem(sample)) + ".parquet"),
                  data::samples::rowCount(sample), true);
}

void MainWindow::generateSynthetic() {
    const QString defaultDir = QDir(QString::fromStdWString(services_.workspaceDir.wstring())).filePath("synthetic");
    SyntheticDataDialog dlg(defaultDir, this);
    if (dlg.exec() != QDialog::Accepted) return;
    runGeneration(data::samples::sensorSql(dlg.spec()),
                  std::filesystem::path(dlg.outputDir().toStdWString()) / (dlg.baseName().toStdString() + ".parquet"), dlg.spec().rows, dlg.importAfter());
}

void MainWindow::runGeneration(const std::string& select, const std::filesystem::path& file, std::uint64_t rows, bool importAfter) {
    data::DatabaseConfig engine = services_.database->config();
    services_.jobs->submit(
        tr("Generate synthetic data (%L1 rows)").arg(qulonglong(rows)), JobLane::Background,
        [select, file, engine](JobContext& ctx) -> Status {
            data::ExecuteOptions opts;
            opts.token = &ctx.token();
            opts.progress = ctx.progressFn();
            opts.stage = "Generating";
            return data::samples::writeFile(select, file, engine, opts);
        },
        [this, file, importAfter](const JobSnapshot& snap) {
            if (snap.state == JobState::Completed) {
                showStatus(tr("Sample data generated"), 6000);
                steps_->addStep(tr("Generate synthetic data → %1").arg(QString::fromStdWString(file.parent_path().wstring())));
                if (importAfter) {
                    showStage(Stage::Import);
                    dataPage_->importFiles({QString::fromStdWString(file.wstring())}, data::StorageMode::Imported);
                }
            } else if (snap.state == JobState::Failed) {
                QMessageBox::warning(this, tr("Generation failed"), QString::fromStdString(snap.error));
            }
        });
}

void MainWindow::onMetrics(const MetricsSample& s) {
    updateStatus();
    if (diagnostics_) diagnostics_->setMetrics(s);
}

void MainWindow::installAssistant() {
    const auto files = assistant::assistantDownloads();
    const std::filesystem::path root = services_.assistantInstallRoot;
    const std::uint64_t total = assistant::totalBytes(files);
    QMessageBox ask(QMessageBox::Question, tr("Install Assistant"),
                    tr("Download the Assistant (%1 GB)?").arg(double(total) / 1e9, 0, 'f', 1),
                    QMessageBox::Yes | QMessageBox::Cancel, this);
    ask.setInformativeText(tr("llama.cpp %1 (MIT) from github.com and Qwen3-4B Q4_K_M (Apache-2.0) from huggingface.co, "
                              "each checked against a pinned SHA-256. It runs on this PC only; your data is never sent anywhere. "
                              "An interrupted download continues where it stopped.\n\nSaved in: %2")
                               .arg(QString::fromLatin1(assistant::kLlamaBuild), QString::fromStdWString(root.wstring())));
    ask.setDefaultButton(QMessageBox::Yes);
    if (ask.exec() != QMessageBox::Yes) return;
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    const std::uint64_t needed = total + (512ull << 20);
    if (const auto space = std::filesystem::space(root, ec); !ec && space.available < needed) {
        QMessageBox::warning(this, tr("Install Assistant"),
                             tr("Not enough free disk space: %1 GB needed, %2 GB free.")
                                 .arg(double(needed) / 1e9, 0, 'f', 1)
                                 .arg(double(space.available) / 1e9, 0, 'f', 1));
        return;
    }
    if (installAssistant_) installAssistant_->setEnabled(false);
    const JobId install = services_.jobs->submit(
        tr("Install Assistant"), JobLane::Background,
        [files, root](JobContext& ctx) -> Status {
            const ProgressFn report = ctx.progressFn();
            double shown = -1.0;
            return assistant::installAssistant(
                root, files, assistant::httpFetch,
                [&](std::uint64_t done, std::uint64_t all) {
                    const double f = all ? double(done) / double(all) : -1.0;
                    if (done != all && f < shown + 0.001) return;  // about 1000 updates per install
                    shown = f;
                    ProgressUpdate u;
                    u.fraction = f;
                    u.stage = "Downloading (" + std::to_string(done >> 20) + " of " + std::to_string(all >> 20) + " MB)";
                    report(u);
                },
                &ctx.token());
        },
        [this](const JobSnapshot& snap) {
            if (snap.state == JobState::Completed) {
                if (installAssistant_) installAssistant_->setVisible(false);
                QMessageBox::information(this, tr("Install Assistant"),
                                         tr("The Assistant is installed. Restart EDA Workbench to use Explain and Recommend."));
            } else {
                if (installAssistant_) installAssistant_->setEnabled(true);
                if (snap.state == JobState::Failed)
                    QMessageBox::warning(this, tr("Install Assistant"), QString::fromStdString(snap.error));
            }
        });
    assistant_->setInstallJob(install);
}

void MainWindow::showAssistant() {
    showDock(kAssistantDock);
    if (QDockWidget* d = dock(kAssistantDock)) resizeDocks({d}, {std::max(d->width(), 420)}, Qt::Horizontal);
    assistant_->focusQuestion();
}

// v1.1 A2 "Chart this": the answer's rows (aggregates the query wrote) as a chart in Explore. The first
// column that is not a number names the categories (a time when every value reads as a date); every number
// column is a series. Line for times, columns otherwise.
void MainWindow::chartAssistantAnswer(const AssistantEntry& e) {
    if (!explore_->dataset() || e.header.size() < 2 || e.rows.empty()) return;
    int cat = 0;
    for (int c = 0; c < e.header.size(); ++c)
        if (!e.numeric[static_cast<std::size_t>(c)]) {
            cat = c;
            break;
        }
    static const QRegularExpression yearMonth(QStringLiteral("^\\d{4}(-\\d{2})?$"));
    data::charts::GalleryTable t;
    bool dates = true;
    for (const auto& r : e.rows) {
        const QString v = r.value(cat);
        t.categories.push_back(v.toStdString());
        dates = dates && (QDate::fromString(v.left(10), Qt::ISODate).isValid() || yearMonth.match(v).hasMatch());
    }
    for (int c = 0; c < e.header.size(); ++c) {
        if (c == cat || !e.numeric[static_cast<std::size_t>(c)]) continue;
        t.series.push_back(e.header[c].toStdString());
        std::vector<double> values;
        for (const auto& r : e.rows) {
            bool ok = false;
            const double v = r.value(c).toDouble(&ok);
            values.push_back(ok ? v : std::numeric_limits<double>::quiet_NaN());
        }
        t.values.push_back(std::move(values));
    }
    if (t.series.empty()) return;
    t.xKind = dates ? data::charts::GalleryTable::XKind::Time : data::charts::GalleryTable::XKind::Names;
    data::charts::GallerySpec spec;
    spec.kind = dates ? data::charts::GalleryKind::Line : data::charts::GalleryKind::Column;
    spec.x = e.header[cat].toStdString();
    for (const auto& n : t.series) spec.measures.push_back(n);
    showStage(Stage::Explore);
    explore_->addFixedGallery(spec, t, e.question);
}

// v1.1 A6: the tour of the Assistant's three entry points; once at the first start, again from Help.
void MainWindow::startTour() {
    if (tour_) return;
    showStage(Stage::Start);
    std::vector<Tour::Step> steps = {
        {tr("Ask Assistant"),
         tr("Ask a question about your data in plain words (Ctrl+K). The answer comes with its SQL and the result; Chart this "
            "draws it. It runs on this PC."),
         askAssistant_},
        {tr("Explain a chart"),
         tr("Every chart in Explore has Explain in its header and its right-click menu: what the chart shows and what to "
            "check next, from the values it draws."),
         workflow_->button(Stage::Explore)},
        {tr("Suggestions"),
         tr("The Suggestions panel lists what the checks found in the current dataset, each with Explain, and Recommend "
            "proposes the next charts."),
         workflow_->button(Stage::Quality)},
    };
    tour_ = new Tour(std::move(steps), this);
    connect(tour_, &Tour::finished, this, [this] {
        QSettings st(layoutFilePath(), QSettings::IniFormat);
        st.setValue(kTourDoneKey, true);
        tour_ = nullptr;
    });
}

bool MainWindow::startTourOnFirstStart() {
    if (QSettings(layoutFilePath(), QSettings::IniFormat).value(kTourDoneKey).toBool()) return false;
    startTour();
    return true;
}

void MainWindow::showAbout() {
    QMessageBox::about(this, tr("About"),
                       tr("<b>EDA &amp; ML Intelligence Workbench</b> %1<br><br>"
                          "Explore, check and analyse tables, time series and texts on your own PC. "
                          "Everything runs locally; source files are never changed.<br><br>"
                          "Built with Qt %2, DuckDB %3, Apache Arrow, Eigen and Qwt. Licences: NOTICE.txt.")
                           .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion()),
                                QString::fromStdString(data::Database::libraryVersion())));
}

MainWindow::DropSplit MainWindow::splitDrop(const QMimeData* mime) {
    DropSplit out;
    if (!mime || !mime->hasUrls()) return out;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile()) {
            out.rejected << url.toDisplayString();
            continue;
        }
        // Extension only: no file system access on the GUI thread. A path without an extension is
        // taken as a folder; the import job lists it (and reports it if it is not one).
        const QString path = url.toLocalFile();
        if (data::detectFormat(path.toStdWString()).isOk() || data::isExcelFile(path.toStdWString())) out.importable << path;
        else if (data::sourceKindOf(path.toStdWString())) out.sources << path;
        else if (QFileInfo(path).suffix().isEmpty() && !QFileInfo(path).fileName().isEmpty()) out.folders << path;  // checked in the job
        else out.rejected << path;
    }
    return out;
}

int MainWindow::importDropped(const QMimeData* mime) {
    const DropSplit split = splitDrop(mime);
    for (const QString& path : split.rejected)
        problems_->addProblem(QStringLiteral("Warning"), tr("Import"),
                              tr("Not imported: %1. Drop CSV/TSV (.csv, .tsv, .txt), Excel (.xlsx, .xlsm), Parquet (.parquet, .pq), JSON (.json, .jsonl), "
                                 "SQLite or DuckDB (.db, .sqlite, .duckdb) or document (.docx, .pdf, .md) files, or a folder of CSV or Parquet files.")
                                  .arg(QFileInfo(path).fileName().isEmpty() ? path : QFileInfo(path).fileName()));
    if (!split.importable.isEmpty()) {
        showStage(Stage::Import);
        QStringList direct;
        for (const QString& p : split.importable) {
            // Excel goes through the sheet picker and the import wizard; CSV/TSV/Parquet load directly
            if (data::isExcelFile(p.toStdWString())) dataPage_->openExcelImport(p, data::StorageMode::Imported);
            else direct << p;
        }
        if (!direct.isEmpty()) dataPage_->importFiles(direct, data::StorageMode::Imported);
    }
    if (!split.sources.isEmpty()) openSources(split.sources);
    if (!split.folders.isEmpty()) showStage(Stage::Import);
    for (const QString& f : split.folders) importUnion({}, f.toStdWString(), QFileInfo(f).fileName().toStdString());
    if (!split.rejected.isEmpty())
        showStatus(split.rejected.size() == 1 ? tr("1 dropped item was not imported; see Problems.")
                                              : tr("%1 dropped items were not imported; see Problems.").arg(split.rejected.size()), 8000);
    return int(split.importable.size() + split.sources.size() + split.folders.size());
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (const DropSplit d = splitDrop(event->mimeData()); !d.importable.isEmpty() || !d.sources.isEmpty() || !d.folders.isEmpty()) event->acceptProposedAction();
    else event->ignore();
}

void MainWindow::dragMoveEvent(QDragMoveEvent* event) {
    if (const DropSplit d = splitDrop(event->mimeData()); !d.importable.isEmpty() || !d.sources.isEmpty() || !d.folders.isEmpty()) event->acceptProposedAction();
    else event->ignore();
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (importDropped(event->mimeData()) > 0) event->acceptProposedAction();
    else event->ignore();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    const auto active = services_.jobs->activeCount();
    if (active > 0) {
        const auto answer = QMessageBox::question(
            this, tr("Jobs running"), (active == 1 ? tr("A job is still running. Cancel it and exit?") : tr("%1 jobs are still running. Cancel them and exit?").arg(active)));
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
        services_.jobs->cancelAll();
    }
    saveLayout();
    event->accept();
}

}  // namespace eda::ui
