#pragma once
// AI week part 2: the data audit on the Overview page (docs/AUDIT.md). Run full audit (the one primary
// action of the page) checks the current dataset in a background job; the findings arrive category by
// category. Shows the Data health score (formula in its tooltip), the top 10 findings ranked, and on
// request all of them. Each finding card: severity, title, the evidence with its method and sample,
// and Show rows (when rows are affected), Apply (when an existing step can fix it) and Dismiss.
// The panel only displays; MainWindow runs the job, saves audit.json and applies.
// AI week part 4 (W4d): Explain on each card (relationship pairs are findings too), and Summarise and
// What next? above the cards: the Assistant answers from the audit's facts (MainWindow runs the job;
// locked with the reason when the assistant is not installed).

#include <QStringList>
#include <QWidget>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "analytics/Audit.h"

class QLabel;
class QProgressBar;
class QPushButton;
class QVBoxLayout;

namespace eda::ui {

class AuditPanel : public QWidget {
    Q_OBJECT
public:
    static constexpr int kTop = 10;

    explicit AuditPanel(QWidget* parent = nullptr);

    // The dataset the audit is about ("" = none: the panel shows its empty state).
    void setDataset(const QString& name);
    void setRunning(const QString& category, double fraction, const std::vector<analytics::audit::Finding>& soFar);
    void setResult(const analytics::audit::Result& result, const std::set<std::string>& dismissed);
    void clearResult();
    void setFailed(const QString& message);
    void setDismissed(const std::string& id, bool dismissed);

    bool isRunning() const { return running_; }
    const std::optional<analytics::audit::Result>& result() const { return result_; }
    int visibleCards() const;  // finding cards in the list
    std::vector<QWidget*> cards() const;
    QString scoreText() const;
    QPushButton* runButton() const { return run_; }

    enum class AnswerState { Working, Shown, Rejected, Failed };
    void setAssistant(bool available, const QString& lockedReason);
    // key: a finding id, "summary" or "next". `text`: the answer (Shown) or the error (Failed); `cited`:
    // "field = value" items. Answers are cleared by a new audit.
    void setAnswer(const std::string& key, AnswerState state, const QString& text = {}, const QStringList& cited = {});
    QString answerText(const std::string& key) const;

signals:
    void runRequested();
    void cancelRequested();
    void showRows(const eda::analytics::audit::Finding& finding);
    void applyRequested(const eda::analytics::audit::Finding& finding);
    void dismissRequested(const eda::analytics::audit::Finding& finding, bool dismissed);
    void pipelineRequested();  // "Build a pipeline…": the model advisor in pipeline mode, with this audit
    void explainRequested(const eda::analytics::audit::Finding& finding);
    void summaryRequested();
    void nextRequested();

private:
    void rebuild();
    QWidget* card(const analytics::audit::Finding& f, bool dismissed);
    void addAnswer(QVBoxLayout* l, QWidget* parent, const std::string& key) const;
    QPushButton* assistantButton(const QString& text, const char* name, const QString& tip, QWidget* parent) const;

    struct Answer {
        AnswerState state = AnswerState::Working;
        QString text;
        QStringList cited;
    };
    std::map<std::string, Answer> answers_;
    bool assistant_ = false;
    QString assistantLocked_;

    QString dataset_;
    bool running_ = false;
    bool showAll_ = false;
    bool showDismissed_ = false;
    std::optional<analytics::audit::Result> result_;
    std::vector<analytics::audit::Finding> partial_;
    std::set<std::string> dismissed_;
    QLabel* title_ = nullptr;
    QLabel* intro_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* status_ = nullptr;
    QWidget* scoreRow_ = nullptr;
    QLabel* score_ = nullptr;
    QLabel* counts_ = nullptr;
    QVBoxLayout* cards_ = nullptr;
    QPushButton* more_ = nullptr;
    QPushButton* dismissedBtn_ = nullptr;
    QPushButton* pipeline_ = nullptr;
    QWidget* aiRow_ = nullptr;           // Summarise, What next?
    QVBoxLayout* aiAnswers_ = nullptr;   // their answers
};

}  // namespace eda::ui
