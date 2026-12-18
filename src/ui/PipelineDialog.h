#pragma once
// AI week part 3 (W3d): Build pipeline. Shows the pipeline card the rules made from the confirmed plan of
// the model advisor and the latest data audit: every step with its reason and the findings it answers,
// the models, the validation (from the plan, not changeable here) and the metrics. Quick or Thorough sets
// the budget. Run sends the card to the worker (a background job, Cancel); the scores, the chosen model,
// its holdout score and the most important inputs appear, the run is saved in the project
// (pipelines.json), and Export as code writes a script and a notebook that reproduce the scores.
// AI week part 4 (W4d): Why this model? (after a run) and Explain step (the selected step): the AI
// Assistant answers from the card and the result only; locked with the reason when it is not installed.

#include <QDialog>
#include <QJsonObject>

#include <optional>

#include "analytics/Pipeline.h"
#include "ui/Services.h"

class QLabel;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QTableWidget;
class QTreeWidget;

namespace eda::ui {

class PipelineDialog : public QDialog {
    Q_OBJECT
public:
    // `request.budget` is the starting budget; `audit` may be null (no audit yet).
    PipelineDialog(Services services, const data::DatasetInfo& base, analytics::pipeline::Request request, QWidget* parent = nullptr);
    ~PipelineDialog() override;

    const std::optional<analytics::pipeline::Card>& card() const { return card_; }
    bool isRunning() const { return running_; }
    bool hasResult() const { return !result_.isEmpty(); }
    const QJsonObject& result() const { return result_; }
    QString problem() const;
    QPushButton* runButton() const { return run_; }
    QPushButton* whyButton() const { return why_; }
    QPushButton* explainStepButton() const { return explainStep_; }
    QPushButton* reviewButton() const { return review_; }
    QString answerText() const;  // the Assistant's last answer ("" while none is shown)
    // Writes the export into `folder` (Export as code… asks for it). Emits exported().
    void exportTo(const QString& folder);

signals:
    void finished(const QJsonObject& entryForProject);  // a run: the pipelines.json entry without the dataset version
    void exported(bool ok, const QString& message);

private:
    void rebuildCard();
    void showCard();
    void showResult();
    void run();
    void setProblem(const QString& text);
    void ask(int step);  // -1: Why this model? -2: review (cloud)
    void updateAssistantButtons();

    Services services_;
    data::DatasetInfo base_;
    analytics::pipeline::Request request_;
    std::optional<analytics::audit::Result> audit_;  // a copy: request_.audit points here
    std::optional<analytics::pipeline::Card> card_;
    std::vector<analytics::pipeline::DataInput> inputs_;
    QJsonObject result_;
    std::filesystem::path data_;  // the rows of the last run (kept for the export)
    bool running_ = false;
    std::uint64_t job_ = 0;

    QLabel* summary_ = nullptr;
    QRadioButton* quick_ = nullptr;
    QRadioButton* thorough_ = nullptr;
    QTreeWidget* steps_ = nullptr;
    QLabel* warnings_ = nullptr;
    QProgressBar* busy_ = nullptr;
    QLabel* outcome_ = nullptr;
    QTableWidget* scores_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* why_ = nullptr;
    QPushButton* explainStep_ = nullptr;
    QPushButton* review_ = nullptr;  // v1.3 K4c: cloud extra; null unless Cloud and the switch are on
    QLabel* note_ = nullptr;    // working / could not answer
    QLabel* answer_ = nullptr;
    QLabel* cited_ = nullptr;
    bool asking_ = false;
};

}  // namespace eda::ui
