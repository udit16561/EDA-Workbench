#pragma once
// v1.1 A2/A3: the Assistant side panel (header button "Ask Assistant", Ctrl+K). A chat-style history of
// the project's questions about its datasets: each answer shows its SQL, the columns it reads and the
// result table, and can be sent to a chart ("Chart this"). Questions run as Ask (assistant/Ask.h) in a
// background job. Without the model the panel shows an install card (size, offline after install,
// Install Assistant with progress and Cancel); without the AI pack it names the features that need it.

#include <QJsonArray>
#include <QStringList>
#include <QWidget>

#include <optional>
#include <string>
#include <vector>

#include "assistant/DiscoverIntent.h"
#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/Gallery.h"
#include "ui/Services.h"

class QFrame;
class QLabel;
class QToolButton;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QVBoxLayout;

namespace eda::ui {

// One question and its answer, as shown and as saved in the project (assistant.json).
struct AssistantEntry {
    QString question, dataset, time;  // time: ISO 8601, local
    QString sql, table, problem;      // problem: why there is no answer ("" when answered)
    bool answered = false, repaired = false, truncated = false;
    int columnsLeftOut = 0;           // v1.3: columns the model did not see (wide tables)
    QStringList columns;              // columns of the dataset the query reads
    QStringList header;               // result columns
    std::vector<QStringList> rows;    // result rows as text (at most 200)
    std::vector<bool> numeric;        // per result column: the values are numbers
    // v1.1 A5: a chart made from the sentence instead of an answer (sql and the result stay empty)
    QJsonObject chart;                // the spec (assistant::chartSpecJson); empty for a question
    QString made;                     // "Column chart: average of sales by shop"
    // v1.3 K4b: an answer of the Assistant with tools (cloud extra): its text, the tool calls (trace) and a proposed step
    QString answer;
    QStringList trace;                // "run_sql {…} → result" per call
    QString step;                     // proposed recipe step, in words (the user adds it)
};
inline constexpr int kAssistantHistoryMax = 50;  // oldest entries are dropped
QJsonObject toJson(const AssistantEntry& e);
// Strict: every field with its type, at most 200 rows, rows as wide as the header; otherwise nullopt.
std::optional<AssistantEntry> assistantEntryFromJson(const QJsonObject& o);

class AssistantPanel : public QWidget {
    Q_OBJECT
public:
    AssistantPanel(Services services, QWidget* parent = nullptr);
    ~AssistantPanel() override;

    void setDataset(std::optional<data::DatasetInfo> dataset);
    // Replaces the history (a project was opened or closed). Returns the number of entries left out
    // because they could not be read.
    int setHistory(const QJsonArray& entries);
    QJsonArray history() const;
    const std::vector<AssistantEntry>& entries() const { return entries_; }
    void focusQuestion();  // Ctrl+K
    void ask();            // asks the question in the box
    void makeChart();      // v1.1 A5: a chart from the sentence in the box
    bool busy() const { return job_ != 0; }
    // The install job started by the window (Install Assistant): progress and Cancel in the card.
    void setInstallJob(JobId id);

    QLineEdit* questionEdit() const { return question_; }
    QPushButton* askButton() const { return askBtn_; }
    QPushButton* chartButton() const { return chartBtn_; }
    QWidget* installCard() const { return card_; }
    // v1.2 U7: a sentence that asks for a Discover task shows this card instead of a query.
    QFrame* suggestionCard() const { return suggest_; }
    QLabel* suggestionText() const { return suggestText_; }
    QPushButton* suggestionButton() const { return suggestBtn_; }
    QPushButton* installButton() const { return installBtn_; }
    // v1.3 K7: the mode, the data-sharing chip (cloud) and the cost meter.
    QLabel* modeChip() const { return modeChip_; }
    QToolButton* sharingChip() const { return sharing_; }
    QLabel* costMeter() const { return cost_; }
    void refreshAi();                                  // after Settings > AI or a project change
    void showCall(const assistant::CallRecord& call);  // GUI thread: the meter and "answered by"

signals:
    void historyChanged();  // save it with the project
    void installRequested();
    // "Chart this": the answer's own rows (aggregates written by the query), drawn as a chart.
    void chartRequested(const eda::ui::AssistantEntry& entry);
    // v1.1 A5: open the chart the Assistant made ("Assistant made: <made>")
    void chartSpecRequested(const eda::data::charts::GallerySpec& spec, const QString& made);
    // v1.2 U7: open the Discover tool the sentence asked for, with its choices filled in (the user confirms there).
    void discoverRequested(const eda::assistant::DiscoverIntent& intent);
    void aiSettingsRequested();  // v1.3: "Open AI settings…" in the card when the Assistant is off
    void projectAiChanged();     // the data-sharing level, masking or sensitive columns changed: save them

private:
    void rebuild();
    void addEntryWidget(const AssistantEntry& e, int index);
    void updateState();
    void chooseSensitiveColumns();
    void showIntent(const QString& question, assistant::DiscoverIntent intent);
    void askWithTools(const QString& question);  // v1.3 K4b

    Services services_;
    QLabel* modeChip_ = nullptr;
    QToolButton* sharing_ = nullptr;
    QLabel* cost_ = nullptr;
    QPushButton* callLog_ = nullptr;
    QLabel* cardTitle_ = nullptr;
    std::optional<data::DatasetInfo> dataset_;
    std::vector<AssistantEntry> entries_;
    JobId job_ = 0;
    JobId installJob_ = 0;
    QLabel* about_ = nullptr;
    QWidget* card_ = nullptr;
    QLabel* cardText_ = nullptr;
    QLabel* packText_ = nullptr;
    QPushButton* installBtn_ = nullptr;
    QProgressBar* installProgress_ = nullptr;
    QPushButton* installCancel_ = nullptr;
    QWidget* chat_ = nullptr;
    QVBoxLayout* list_ = nullptr;
    QLabel* empty_ = nullptr;
    QLineEdit* question_ = nullptr;
    QPushButton* askBtn_ = nullptr;
    QPushButton* chartBtn_ = nullptr;
    QLabel* status_ = nullptr;
    QFrame* suggest_ = nullptr;
    QLabel* suggestText_ = nullptr;
    QPushButton* suggestBtn_ = nullptr;
    assistant::DiscoverIntent intent_;
};

}  // namespace eda::ui

Q_DECLARE_METATYPE(eda::ui::AssistantEntry)
