#pragma once
// v1.3b: Data > Model advisor… (analytics/ModelAdvisor.h, workers/ModelCompare.h). Five steps that each
// have to be confirmed (target, task, time, groups, validation), then the inputs with the leakage audit
// and a card per model, then the comparison: scores per fold, the suggested model and the measured audit.
// Changing an answer takes back its confirmation and the later ones. Nothing is changed in the data.
// "Save in project" keeps a comparison (project/ModelResults.h) for the report.

#include <QDialog>
#include <QJsonObject>

#include <array>
#include <memory>
#include <set>

#include "analytics/ModelAdvisor.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTextBrowser;
class QVBoxLayout;

namespace eda::ui {

class ModelAdvisorDialog : public QDialog {
    Q_OBJECT
public:
    enum Page { Target, Task, Time, Groups, Validation, Inputs, Results };

    ModelAdvisorDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);
    ~ModelAdvisorDialog() override;

    Page page() const;
    analytics::AdvisorPlan plan() const;  // with the confirmations given so far
    // v1.2 U1: the Discover columns of this dataset whose step was fitted on the train split only.
    void setTrainFitted(std::set<std::string> columns) { trainFitted_ = std::move(columns); }
    std::vector<std::string> chosenInputs() const;
    QPushButton* nextButton() const { return next_; }
    QString problem() const;
    bool hasResult() const { return done_; }
    // The settings, the scores per fold and the audit as CSV.
    QString csv() const;
    // The advisor.json entry of the result, without the dataset version and app version; empty before a result.
    QJsonObject resultJson() const;
    // AI week part 3: "Try this pipeline…" (or, in pipeline mode, the page's main action "Build pipeline…")
    // asks for a pipeline card of the confirmed plan and the chosen inputs.
    void setPipelineMode(bool on);
    QPushButton* pipelineButton() const { return pipeline_; }
    const analytics::AdvisorFacts& facts() const { return facts_; }

signals:
    void exportFinished(bool ok, const QString& message);
    void saveRequested(const QJsonObject& result);
    void pipelineRequested();  // plan(), facts() and chosenInputs() say what

private:
    std::set<std::string> trainFitted_;
    static constexpr int kSteps = 5;
    QVBoxLayout* addPage(const QString& title, const QString& text);
    void addConfirmation(QVBoxLayout* layout, Page step, const QString& text);
    void changed(Page step);  // an answer of this step: its confirmation and everything after it is open again
    void showPage(Page page);
    void back();
    void next();
    void refresh();
    void showTask();
    void showValidation();
    void showInputs();
    void showAudit();
    void showResult();
    void setProblem(const QString& text);
    void cancelJob();
    void inspectTarget();
    void inspectInputs();
    void compare();
    void exportCsv();
    void explain();
    void clearExplanation();

    Services services_;
    data::DatasetInfo base_;
    data::rules::Roles roles_;
    analytics::TargetFacts target_;
    analytics::AdvisorFacts facts_;
    analytics::ModelComparison result_;
    std::vector<std::string> compared_;  // the inputs of result_
    bool targetReady_ = false, factsReady_ = false, done_ = false;
    bool saved_ = false;  // the result shown has been saved

    QLabel* step_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    std::array<QCheckBox*, kSteps> confirm_{};
    QComboBox* targetBox_ = nullptr;
    QLabel* targetFacts_ = nullptr;
    QRadioButton* classification_ = nullptr;
    QRadioButton* regression_ = nullptr;
    QLabel* taskReason_ = nullptr;
    QComboBox* timeBox_ = nullptr;
    QComboBox* groupBox_ = nullptr;
    QLabel* validation_ = nullptr;
    QSpinBox* folds_ = nullptr;
    QListWidget* inputs_ = nullptr;
    QTextBrowser* audit_ = nullptr;
    QLabel* recommendation_ = nullptr;
    QTableWidget* scores_ = nullptr;
    QTextBrowser* measured_ = nullptr;
    QLabel* problem_ = nullptr;
    QProgressBar* busy_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* explain_ = nullptr;
    QLabel* explainLocked_ = nullptr;  // the locked reason in words under the buttons (final polish F1)
    QPushButton* pipeline_ = nullptr;
    bool pipelineMode_ = false;
    QLabel* explanation_ = nullptr;
    QLabel* cited_ = nullptr;
    QPushButton* back_ = nullptr;
    QPushButton* next_ = nullptr;

    JobId job_{};
    bool running_ = false;
    int explainGeneration_ = 0;  // an explanation of older facts is ignored
    int generation_ = 0;  // answers of older jobs are ignored
};

}  // namespace eda::ui
