#pragma once

#include "analytics/Audit.h"

#include <QJsonArray>
#include <QByteArray>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

#include <QJsonObject>

#include <map>
#include <memory>
#include <set>

#include "assistant/Assistant.h"
#include "assistant/DiscoverIntent.h"
#include "core/JobManager.h"
#include "ui/DataPage.h"
#include "ui/MetricsMonitor.h"
#include "ui/Services.h"
#include "ui/Theme.h"
#include "ui/WorkflowRail.h"
#include "data/import/SourceTables.h"
#include "data/samples/Samples.h"

class QDockWidget;
class QMenu;
class QLabel;
class QMimeData;
class QPushButton;
class QTabWidget;
class QTimer;
class QToolButton;

namespace eda::project {
class ProjectLock;
class ProjectSession;
}

namespace eda::ui {

class AppearanceDialog;

class OverviewPage;
class ExplorePage;
class DiscoverPage;
class AnomalyDialog;
class FieldsDialog;
class MapDialog;
class ClusterDialog;
class StatisticsPage;
class SuggestionsPanel;
class AssistantPanel;
class Tour;
struct AssistantEntry;
class SelectionModel;
class DataPage;
class JobsPage;
class LogPanel;
class ProblemsPanel;
class StepsPanel;
class StartPage;
class DiagnosticsDialog;
class CommandPalette;
class ChartPanel;
class WindowDialog;
class CleanDialog;
class JoinDialog;
class CompareDialog;
class PcaDialog;
class SplitDialog;
class ValidationDialog;
class ModelAdvisorDialog;
class PipelineDialog;
class LabelRulesDialog;
class ReviewDialog;

// Main window (v0.1.1 layout, DESIGN_SYSTEM.md): a header (app name, project chip, command field),
// the slim workflow rail on the left, the current page in the centre (no tab row: the rail
// navigates) and docks per page: Start none, Import the Inspector, Explore the chart properties,
// Quality Suggestions + Problems. Steps / Problems / Jobs / Log sit at the bottom, collapsed to the
// thin bar in the status bar; they open on click or on activity. Each page's dock layout is saved
// separately (Services::layoutFile); View → Reset layout restores the current page's default.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(Services services, QWidget* parent = nullptr);
    ~MainWindow() override;

    // Projects (Phase 1, src/project): every change is written to disk at once (autosave), so
    // there is no Save command. Errors go to Problems; the functions return false then.
    bool newProject(const std::filesystem::path& dir, const QString& name);
    bool openProject(const std::filesystem::path& dir);
    void closeProject();
    project::ProjectSession* project() const { return project_.get(); }
    // Recent-projects list (JSON), next to the layout file.
    QString recentFilePath() const;
    void refreshRecent();
    QMenu* recentMenu() const { return recentMenu_; }

    DataPage* dataPage() const { return dataPage_; }
    OverviewPage* overviewPage() const { return overview_; }
    ExplorePage* explorePage() const { return explore_; }
    DiscoverPage* discoverPage() const { return discover_; }
    StatisticsPage* statisticsPage() const { return statistics_; }
    SuggestionsPanel* suggestions() const { return suggestions_; }
    SelectionModel* selection() const { return selection_; }
    JobsPage* jobsPage() const { return jobsPage_; }
    ProblemsPanel* problems() const { return problems_; }
    StepsPanel* steps() const { return steps_; }
    WorkflowRail* workflow() const { return workflow_; }
    ChartPanel* chartPanel() const { return chartPanel_; }
    // The page on screen (the rail's current stage) and switching pages, with their dock layouts.
    WorkflowRail::Stage stage() const { return stage_; }
    void showStage(WorkflowRail::Stage stage);
    QWidget* pageFor(WorkflowRail::Stage stage) const;
    // Project settings (rated power, time zone, column roles): saved in the project when one is
    // open, used by the data checks and the charts at once.
    void applyAnalysisSettings(const AnalysisSettings& settings);
    const AnalysisSettings& analysisSettings() const { return *services_.analysis; }
    void showProjectSettings();
    void showAiSettings();  // v1.3 K2: Settings > AI
    void installAssistant();  // v1.0 item 5c: Help > Install local assistant… (v1.5 L4: also after the first-run choice Local)
    // v1.0: several files (or every CSV/Parquet file in `folder`) as one dataset with a source
    // column; schema differences go to Problems; recorded as import.union, replayed on reopen.
    void importUnion(const std::vector<std::filesystem::path>& files, const std::filesystem::path& folder, const std::string& name,
                     const std::string& replayOutput = {}, const std::string& sourceColumn = {});
    // JSON, database files and documents (data/import/SourceTables.h). openSources asks for the options
    // (one dialog per kind, one per database file; for a database after its tables were listed in a
    // job); importSource runs one import in a job and records it as import.source, replayed on reopen.
    void openSources(const QStringList& files);
    void importSource(const data::TableSource& source, const std::string& replayOutput = {});
    // Phase U: mark / unmark a column as free text (project setting text_columns).
    void setTextColumn(const QString& column, bool text);
    // Data > Make time windows...: the dialog for the current dataset (nullptr if there is none).
    // Tests accept it themselves; the menu action opens it.
    WindowDialog* createWindowDialog();
    void acceptWindowDialog(WindowDialog* dialog);
    // Data > Clean a column...: the dialog for the current dataset (nullptr if there is none), and the
    // clean.column step it makes (also replayed from the recipe).
    CleanDialog* createCleanDialog(const std::string& column = {});
    void acceptCleanDialog(CleanDialog* dialog);
    void cleanColumn(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput, const QString& summary = {});
    // AI week part 2: Overview → Run full audit on the current dataset (a background job; partial
    // results on screen), and what a finding's buttons do. Audits are kept per dataset and in audit.json.
    void runAudit();
    // v1.5 Z1b: the long-job dialog. The shape of a dataset for the cost model; Smaller and Convert are carried out
    // here (a rows.sample version, or the text file copied into the workspace) and return true.
    plan::Shape shapeOf(const data::DatasetInfo& ds) const;
    bool handleSmallerOrConvert(const data::DatasetInfo& ds, plan::Choice choice);
    bool isAuditRunning() const { return auditJob_ != 0; }
    void applyFinding(const analytics::audit::Finding& finding);
    void dismissFinding(const analytics::audit::Finding& finding, bool dismissed);
    std::vector<analytics::audit::Finding> personalDataFindings(int datasetId) const;
    bool confirmPersonalData(const QString& what);  // the warning before a report or an export
    // AI week part 4 (W4d): the Assistant on the audit: explain a finding (`finding` set), or "summary" / "next".
    void askAboutAudit(const std::string& key, const std::optional<analytics::audit::Finding>& finding = std::nullopt);
    // AI week part 3: Model → Build pipeline… (the advisor in pipeline mode), and the dialog for a confirmed plan.
    ModelAdvisorDialog* openPipelineBuilder();
    PipelineDialog* openPipelineDialog(ModelAdvisorDialog* advisor);
    // Data > Join datasets...: the dialog with the current dataset on the left (nullptr with fewer
    // than two datasets), and the join.tables step it makes (also replayed from the recipe).
    JoinDialog* createJoinDialog();
    void acceptJoinDialog(JoinDialog* dialog);
    // v1.1 C2 Data > Compare datasets...: nullptr with fewer than two datasets. A saved comparison
    // goes into the project (comparisons.json) and the report.
    CompareDialog* createCompareDialog();
    const QJsonArray& savedComparisons() const { return comparisons_; }
    const QJsonArray& savedModelResults() const { return modelResults_; }
    void joinDatasets(const data::DatasetInfo& left, const data::DatasetInfo& right, const QJsonObject& params,
                      const std::string& replayOutput);
    // Data > Label rows with rules...: the dialog for the current dataset (nullptr if there is none),
    // with the rules it was labelled with, and the label.functions step it makes.
    LabelRulesDialog* createLabelRulesDialog();
    void acceptLabelRulesDialog(LabelRulesDialog* dialog);
    void labelWithRules(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // Data > Review labels...: nullptr unless the current dataset was labelled with rules; its
    // decisions become one label.rows step.
    ReviewDialog* createReviewDialog();
    void acceptReviewDialog(ReviewDialog* dialog);
    void reviewRows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // Data > Group similar texts...: groups the texts of `column` of the current dataset (a
    // text.groups step); then Explore shows the map and the group list.
    // method: "hdbscan" (the default) or "dbscan" (v1.4 S3), recorded in the step as cluster_method
    void groupTexts(const std::string& column, const std::string& method = "hdbscan");
    // v1.3a: Data > Principal components...: the dialog for the current dataset (nullptr if there is
    // none), and the pca.scores step it makes (also replayed from the recipe).
    PcaDialog* createPcaDialog();
    // v1.2 U1: Discover > Clusters...: the dialog for the current dataset (nullptr without one), and the
    // cluster.assign step it makes (also replayed from the recipe).
    ClusterDialog* createClusterDialog();
    void openClusterDialog();
    void acceptClusterDialog(ClusterDialog* dialog);
    void addClusters(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // HDBSCAN or agglomerative by the AI pack: the cluster.pack step (the worker's Parquet, cached per input and choices).
    void findPackClusters(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.2 U2: Discover > Anomalies...: the dialog for the current dataset (nullptr without one), the
    // anomaly.assign step (robust z, Mahalanobis) and the anomaly.pack step (Isolation Forest, LOF).
    AnomalyDialog* createAnomalyDialog();
    void openAnomalyDialog();
    void acceptAnomalyDialog(AnomalyDialog* dialog);
    void addAnomalies(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    void findPackAnomalies(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.2 U3: Discover > Map...: the dialog for the current dataset (nullptr without one); PCA adds the
    // pca.scores step with two components, UMAP / t-SNE the map.pack step; both open the Map tab.
    MapDialog* createMapDialog();
    void openMapDialog();
    void acceptMapDialog(MapDialog* dialog);
    void findPackMap(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    void extractText(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);  // v1.2 U4
    void findNearDuplicates(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);  // v1.2 U4d
    void searchSimilar(const data::DatasetInfo& base, const std::string& column, const QString& query, std::optional<std::int64_t> rowId);  // U4e
    // v1.2 U4f: Text > Fields (Assistant) > Extract fields…: the dialog for the Discover dataset (nullptr without one or
    // without the Assistant) and the text.fields step (the answers are kept as Parquet per input and fields; a replay reuses them).
    FieldsDialog* createFieldsDialog(const std::string& column);
    // v1.2 U5: Logs > Try with a sample writes the generated application log and imports it as a log;
    // Find templates adds the log.templates step (Drain3 in the AI pack, cached per input and choices).
    void openLogSample();
    void openDocumentsSample();  // v1.2 U7: Text > Try with sample documents (written, then imported as chunks)
    // v1.2 U7: Ask Assistant recognised a Discover task: opens its dialog or tab with the choices filled in; the user confirms.
    void openDiscoverIntent(const assistant::DiscoverIntent& intent);
    // v1.2 U6: File > Import data > Tables from a Word file…: lists its tables in a job, then the dialog.
    void openWordTables(const std::filesystem::path& file);
    void findLogTemplates(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    void acceptFieldsDialog(FieldsDialog* dialog);
    void fillTextFields(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    void acceptPcaDialog(PcaDialog* dialog);
    void addComponents(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.1 C3: Data > Train/validation/test split...: the dialog for the current dataset (nullptr if
    // there is none), and the split.assign step it makes (also replayed from the recipe).
    SplitDialog* createSplitDialog();
    void acceptSplitDialog(SplitDialog* dialog);
    // v1.1 C4: Data > Validation rules… for the current dataset (nullptr without one). Save rules keeps
    // them in the project (validation.json) or, without a project, for this session.
    ValidationDialog* createValidationDialog();
    void acceptValidationDialog(ValidationDialog* dialog);
    const QJsonArray& savedValidationRules() const { return validation_; }
    void splitRows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.3b: Data > Model advisor... for the current dataset (nullptr if there is none).
    ModelAdvisorDialog* createModelAdvisorDialog();
    // v1.2 U1: the columns of a cluster.assign step in the dataset's lineage that was fitted on the train split only.
    std::set<std::string> trainFittedColumns(int datasetId) const;
    // v1.2e: Data > Check labels...: the label.issues step on the current dataset (`group` may be empty).
    void checkLabels(const std::string& textColumn, const std::string& labelColumn, const std::string& group);
    // v1.0 item 4c: labels every text of `group` in dataset `datasetId` (a label.cluster step, a new
    // dataset version with text_label) and exports the labels (.json = Label Studio tasks, else CSV).
    void labelTextGroup(int datasetId, int group, const QString& label);
    void exportTextLabels(int datasetId, const QString& textColumn, const QString& path);
    // File > Export report… (v1.0 item 6): in a job, <project>/reports/report-<time>.html (one offline
    // file) and the same as .pdf. Returns the HTML path, empty without a project.
    QString exportReport();
    std::map<std::string, std::string> savedAnalystRoles() const;  // v1.5 L2
    // File > Export recipe as code… (C1): in a job, <project>/code/recipe-<time>/ with recipe.py and
    // recipe.ipynb (project/RecipeExport.h). Returns that folder, empty without a project.
    QString exportRecipeCode();
    // The friendly status line (Ready / Running N jobs, Offline, project, theme, low-spec mode).
    QString statusText() const;
    QToolButton* panelToggle(const char* dockName) const;
    QPushButton* commandField() const { return commandField_; }
    QPushButton* askAssistantButton() const { return askAssistant_; }
    AssistantPanel* assistantPanel() const { return assistant_; }
    void showAssistant();  // v1.1 A2: header button and Ctrl+K
    // v1.1 A6: the tour of Ask Assistant, Explain and Suggestions (skippable). startTourOnFirstStart shows it
    // unless it was done or skipped before (main.cpp calls it; tests do not).
    void startTour();
    bool startTourOnFirstStart();
    Tour* tour() const { return tour_; }
    static constexpr const char* kTourDoneKey = "tour/v1.1-done";
    QLabel* projectChip() const { return projectChip_; }
    void showStatus(const QString& text, int timeoutMs = 6000);
    CommandPalette* commandPalette() const { return palette_; }
    StartPage* startPage() const { return startPage_; }
    DiagnosticsDialog* diagnostics() const { return diagnostics_; }
    // Generates a built-in sample into <workspace>/samples and imports it.
    void openSample(data::samples::Sample sample = data::samples::Sample::Sensors);
    // v1.4 S6: a Start tile (StartPage::featureTiles ids): loads its sample, then opens the feature.
    bool openFeatureTile(const QString& id);
    // Shows the list of samples at the mouse pointer (Start page and empty pages).
    void chooseSample();
    void showCommandPalette();
    // Applies and saves the theme (View → Theme); the saved choice is restored on start.
    void setTheme(ThemeMode mode);  // the workspace
    AppearanceDialog* showAppearance();  // Settings > Appearance…
    void setAppearance(const theme::Appearance& appearance);  // applied and saved for this user
    // v1.4 S4: Glass must draw a frame within the budget (16 ms); else it is switched to the gradient, saved,
    // and the status bar says so once. Measured on 5 repaints of the window; true when Glass was switched off.
    bool checkGlassBudget(double budgetMs = 16.0);
    double lastFrameMs() const { return lastFrameMs_; }
    QTabWidget* workspace() const { return workspace_; }
    MetricsMonitor* metrics() const { return metrics_; }

    // Object names of the docks, stable because they key the saved layout.
    static constexpr const char* kInspectorDock = "dock.inspector";
    static constexpr const char* kStepsDock = "dock.steps";
    static constexpr const char* kProblemsDock = "dock.problems";
    static constexpr const char* kJobsDock = "dock.jobs";
    static constexpr const char* kLogDock = "dock.log";
    static constexpr const char* kSuggestionsDock = "dock.suggestions";
    static constexpr const char* kChartDock = "dock.chart";
    static constexpr const char* kAssistantDock = "dock.assistant";
    QDockWidget* dock(const char* objectName) const;

    // Drag and drop (UPGRADE_PLAN §4.2): files dropped anywhere on the window are imported.
    struct DropSplit {
        QStringList importable;  // local files with a supported extension (data::detectFormat)
        QStringList sources;     // JSON, database and document files (data::sourceKindOf)
        QStringList folders;     // local paths without an extension: imported as one dataset (union)
        QStringList rejected;    // everything else
    };
    static DropSplit splitDrop(const QMimeData* mime);
    // Queues imports for the supported files and reports the rest in Problems; returns the number queued.
    int importDropped(const QMimeData* mime);

    QString layoutFilePath() const;
    void saveLayout() const;
    bool restoreLayout();  // false if there is no saved layout or it is from another layout version
    void resetLayout();    // the current page's default dock layout

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    QDockWidget* addDock(const char* objectName, const QString& title, QWidget* content, Qt::DockWidgetArea area);
    void buildMenus();
    void showDock(const char* objectName);
    void applyDefaultLayout(WorkflowRail::Stage stage);
public:
    // Hides dock tab bars whose group has fewer than two visible docks (Qt can leave one on screen
    // after every dock of a tabbed group is hidden). Returns how many it hid.
    int hideStaleDockTabBars();
private:
    void buildHeader();
    void buildStatusBar();
    void updateStatus();
    void loadAnalysisSettings();
    void saveProjectAi();
    void writeDataStory();       // v1.3 K4a: File > Write a data story for the report… (cloud extra)
    void updateStoryAction();
    void editDataStory(const QString& draft, const std::vector<assistant::Citation>& cited);
    // v1.3 K2: before a job of more than 20 cloud calls, the estimate; true = go on (also Off/Local or few calls).
    bool confirmCloudJob(const QString& job, int calls, int inputTokensPerCall, int outputTokensPerCall);          // v1.3: the project's data-sharing level, masking, sensitive columns, consents
    void updateAssistantButton();  // v1.3 K7: "Assistant · Off / Local / Cloud · provider"
    void generateSynthetic();
    QMenu* samplesMenu_ = nullptr;
    void runGeneration(const std::string& select, const std::filesystem::path& file, std::uint64_t rows, bool importAfter);
    bool confirmServers(const QStringList& servers);  // true = open a project with files on these servers
    void refreshFrame();  // after a change of the appearance
    void showAbout();
    void showWhatsNew();
    void chartAssistantAnswer(const AssistantEntry& e);  // v1.1 A2: "Chart this"
    void saveChartStyles();  // the project's chart styles, if an edit is pending
    void onMetrics(const MetricsSample& s);
    void promptNewProject();
    void promptOpenProject();
    void updateProjectUi();
    void reportProjectError(const QString& what, const std::string& message);
    void onCsvImported(const CsvImportOutcome& outcome);
    // Replays the project's enabled import steps (datasets come back on reopen).
    void replayImports();
    // Phase S: Apply (a new dataset version) and Dismiss, recorded as recipe steps; replay on reopen.
    void applySuggestion(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // Phase U: Data > Make time windows... (window.fixed step).
    void makeTimeWindows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.5 Z1b: rows.sample ("Make it smaller" in the long-job dialog).
    void sampleRows(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.0 item 4: text.groups (worker run, or its cached output when replaying).
    void groupTexts(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    void labelTextGroup(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    // v1.2e: Data > Check labels... (label.issues step: a worker run, or its cached output when replaying).
    void checkLabels(const data::DatasetInfo& base, const QJsonObject& params, const std::string& replayOutput);
    void openTextGroups(const data::DatasetInfo& grouped);  // Explore: the map + the group list (textGroups_)
    void nameTextGroups(int datasetId);  // v1.2 U4c: the Assistant names each group (a background job)
    // Runs `select` as a new dataset version of `base` in a job, records `op` (unless replaying
    // `replayOutput`) and replays the steps recorded on the result. `prepare` runs first in the
    // job; `done` runs on the GUI thread with the new dataset. `otherInputs`: the datasets besides
    // `base` that `select` reads; the step is recorded only when all of them are in the project.
    void deriveDataset(const data::DatasetInfo& base, const std::string& op, const QJsonObject& params, const std::string& select,
                       const std::string& name, const std::string& replayOutput, const QString& what,
                       std::function<Status(JobContext&)> prepare = {}, std::function<void(const data::DatasetInfo&)> done = {},
                       const std::vector<int>& otherInputs = {});
    // Replays the derived steps that read `output`; a join starts once both of its datasets are back.
    void replayDerived(const data::DatasetInfo& base, const std::string& output);
    void finishReplay(bool force);  // ends replaying_ when every step is back (or, forced, when no job is left)
    std::set<std::string> dismissedFor(int datasetId) const;

    Services services_;
    QAction* installAssistant_ = nullptr;
    QTabWidget* workspace_ = nullptr;
    WorkflowRail* workflow_ = nullptr;
    WorkflowRail::Stage stage_ = WorkflowRail::Stage::Start;
    std::map<int, QByteArray> pageStates_;  // saved dock layout per stage
    bool switchingPage_ = false;
    ChartPanel* chartPanel_ = nullptr;
    QPushButton* commandField_ = nullptr;
    QPushButton* askAssistant_ = nullptr;
    AssistantPanel* assistant_ = nullptr;
    Tour* tour_ = nullptr;
    std::function<void()> afterSampleLoad_;  // v1.4 S6: the feature a Start tile opens once its sample is loaded
    bool styleSavePending_ = false;  // while the tour is shown
    QLabel* projectChip_ = nullptr;
    QLabel* messageLabel_ = nullptr;
    QTimer* messageTimer_ = nullptr;
    QLabel* activityLabel_ = nullptr;
    QLabel* offlineLabel_ = nullptr;
    QLabel* projectLabel_ = nullptr;
    QLabel* themeLabel_ = nullptr;
    QLabel* profileLabel_ = nullptr;
    std::map<std::string, QToolButton*> toggles_;
    bool jobsAutoShown_ = false;
    CommandPalette* palette_ = nullptr;
    StartPage* startPage_ = nullptr;
    DiagnosticsDialog* diagnostics_ = nullptr;
    DataPage* dataPage_ = nullptr;
    OverviewPage* overview_ = nullptr;
    ExplorePage* explore_ = nullptr;
    StatisticsPage* statistics_ = nullptr;
    DiscoverPage* discover_ = nullptr;
    bool clustersAfterSample_ = false;  // Discover > Try with a sample: open Find clusters once the sample is in
    bool anomaliesAfterSample_ = false;  // the same for Find unusual rows (v1.2 U2)
    bool mapAfterSample_ = false;        // and for Make a map (v1.2 U3)
    bool textAfterSample_ = false;       // and for the Text tab (v1.2 U4)
    bool logsAfterSample_ = false;       // and for the Logs tab (v1.2 U5)
    bool textHealthAfterSample_ = false; // and for the Text health tab (v1.4 S2)
    double lastFrameMs_ = 0;  // v1.4 S4: the last Glass budget check
    QJsonArray comparisons_;  // saved dataset comparisons (project or this session)
    QJsonArray modelResults_;  // saved model advisor results (project or this session)
    QJsonArray validation_;   // saved validation rule sets (project or this session)
    SuggestionsPanel* suggestions_ = nullptr;
    std::map<int, std::pair<analytics::audit::Result, std::set<std::string>>> audits_;  // dataset id -> latest audit, dismissed ids
    std::uint64_t auditJob_ = 0;
    int auditDataset_ = -1;
    void showAuditFor(const std::optional<data::DatasetInfo>& ds);
    void refreshAuditIfCurrent(int datasetId);  // the dataset's recipe output became known: its saved audit can be read
    std::map<int, std::string> datasetOutput_;       // catalog dataset id -> recipe output id (ds_...)
    std::map<std::string, int> replayed_;            // recipe output id -> dataset id, since the project was opened
    bool replaying_ = false;  // a project is being rebuilt: no automatic checks until its jobs are done (test week T2)
    // v1.0 item 4: the last text grouping run (summary, text column, labels given so far); the map
    // and the group list reopen on every labelled version of it.
    struct TextGroupsState {
        workers::TextGroupSummary summary;
        QString column;
        std::map<int, QString> labels;
        std::map<int, std::pair<QString, QStringList>> names;  // v1.2 U4c: the Assistant's names and their terms
    } textGroups_;
    std::map<int, QJsonObject> labelRules_;  // dataset id -> params of the label.functions step behind it
    std::set<std::string> reportedSuggestions_;      // already listed in Problems
    SelectionModel* selection_ = nullptr;
    JobsPage* jobsPage_ = nullptr;
    LogPanel* log_ = nullptr;
    ProblemsPanel* problems_ = nullptr;
    StepsPanel* steps_ = nullptr;
    MetricsMonitor* metrics_ = nullptr;
    QByteArray defaultState_;
    QMenu* recentMenu_ = nullptr;
    std::unique_ptr<project::ProjectLock> projectLock_;  // before project_: released after it is closed
    std::unique_ptr<project::ProjectSession> project_;
};

}  // namespace eda::ui
