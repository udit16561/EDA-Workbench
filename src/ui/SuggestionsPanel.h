#pragma once

#include <QWidget>

#include <optional>
#include <map>
#include <set>

#include "assistant/Assistant.h"
#include "data/catalog/DatasetCatalog.h"
#include "core/JobManager.h"
#include "data/rules/Rules.h"
#include "ui/Services.h"

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace eda::ui {

// Suggestions (Phase S, ADR-014): evidence cards from the Tier 0 rules for the current dataset.
// Each card: severity, title, evidence, rows affected of rows used and the period, a mini timeline
// of where the rows are, and Show rows / Apply / Dismiss. Nothing is applied automatically: Apply
// asks the main window to create a new dataset version (recorded as a recipe step); Dismiss hides
// the card and is remembered (also a recipe step when a project is open).
class EmptyState;

class SuggestionsPanel : public QWidget {
    Q_OBJECT
public:
    SuggestionsPanel(Services services, QWidget* parent = nullptr);

    void setDataset(std::optional<data::DatasetInfo> dataset);
    const std::optional<data::DatasetInfo>& dataset() const { return dataset_; }
    // Runs the rules for the current dataset (job); results replace the cards.
    // sampleRows > 0: a quick check of that many random rows (results marked ≈ in the header).
    void runChecks(std::uint64_t sampleRows = 0);
    // v1.5 Z1b/Z2: checks the cost model puts under 30 s on this PC run by themselves; longer ones first give a
    // quick answer from a random sample sized to about 2 s, marked ≈, and "Check data" runs all rows.
    void autoRunChecks();
    std::uint64_t sampledRows() const { return dataset_ && sampled_.count(dataset_->id) ? sampled_.at(dataset_->id) : 0; }
    void setOptions(const data::rules::RuleOptions& o) { options_ = o; }
    // The options of the next run: setOptions() plus Project settings (roles, rated power, DST).
    data::rules::RuleOptions effectiveOptions() const;
    // Project settings changed: forget cached results so the checks run again.
    void invalidate();
    // A readable name for a rule kind ("dst_anomaly" -> "Daylight saving").
    static QString kindLabel(const std::string& kind);
    // Suggestions already dismissed (by id): their cards are not shown.
    void setDismissed(std::set<std::string> ids);
    void markDismissed(const std::string& id);

    // Tier 1 assistant (Spike C: Explain and Recommend; Ask locked). Explain runs as a job and the
    // answer appears in the card with the cited values; Recommend lists next steps, each with an
    // "Open chart" button. Without the assistant both are locked with the reason as tooltip.
    void explain(const std::string& suggestionId);
    void recommend();
    void openAsk();  // v1.1 A2: opens the Assistant panel (askAssistantRequested)
    bool isExplaining() const { return !explaining_.empty(); }
    bool isRecommending() const { return recommending_; }
    QPushButton* recommendButton() const { return recommendBtn_; }
    QPushButton* askButton() const { return askBtn_; }
    QWidget* recommendationsBox() const { return recoBox_; }
    QWidget* textHealthBanner() const { return textHealth_; }

    bool isBusy() const { return busy_; }
    bool hasResults() const { return dataset_ && cache_.count(dataset_->id); }
    const std::vector<data::rules::Suggestion>& suggestions() const { return suggestions_; }
    int visibleCards() const;
    QWidget* card(const std::string& id) const;

signals:
    void sampleRequested();  // "Try sample dataset" in the empty state
    void askAssistantRequested();  // v1.1 A2: "Ask Assistant"
    void textHealthRequested();    // v1.4 S2: the Text health banner of a text dataset
    void checksFinished(const eda::data::DatasetInfo& dataset, const std::vector<eda::data::rules::Suggestion>& suggestions);
    void showRows(const eda::data::rules::Suggestion& s);
    void applyRequested(const eda::data::DatasetInfo& dataset, const eda::data::rules::Suggestion& s);
    void dismissRequested(const eda::data::DatasetInfo& dataset, const eda::data::rules::Suggestion& s);
    // A recommendation's "Open chart": kind is time_series | histogram | density | correlation.
    void openChartRequested(const QString& kind, const QString& x, const QString& y);

private:
    void rebuild();
    void rebuildRecommendations();
    QWidget* makeCard(const data::rules::Suggestion& s);
    void addExplanation(QVBoxLayout* l, QWidget* card, const std::string& id);

    Services services_;
    EmptyState* empty_ = nullptr;
    QWidget* scroll_ = nullptr;
    data::rules::RuleOptions options_;
    std::optional<data::DatasetInfo> dataset_;
    std::vector<data::rules::Suggestion> suggestions_;
    std::vector<std::string> notApplicable_;
    std::set<std::string> dismissed_;
    std::map<int, std::pair<std::vector<data::rules::Suggestion>, std::vector<std::string>>> cache_;  // per dataset id
    std::map<int, std::uint64_t> sampled_;  // dataset id -> rows of the quick check its cached results come from
    bool busy_ = false;
    std::uint64_t generation_ = 0;
    eda::JobId job_ = 0;  // the running checks (0 = none); cancelled when the dataset changes
    QLabel* header_ = nullptr;
    QPushButton* runBtn_ = nullptr;
    QWidget* cardsHost_ = nullptr;
    QVBoxLayout* cards_ = nullptr;
    QLabel* footer_ = nullptr;
    QPushButton* recommendBtn_ = nullptr;
    QPushButton* askBtn_ = nullptr;
    QWidget* recoBox_ = nullptr;
    QWidget* textHealth_ = nullptr;
    QVBoxLayout* reco_ = nullptr;
    std::map<std::string, assistant::Explanation> explanations_;  // by suggestion id
    std::map<std::string, std::string> explainErrors_;
    std::set<std::string> explaining_;
    std::map<int, assistant::Recommendations> recommendations_;   // by dataset id
    QString recoError_;
    bool recommending_ = false;
};

// Mini chart of a suggestion: affected rows per time bucket (bars, accent colour).
class TimelineStrip : public QWidget {
public:
    explicit TimelineStrip(std::vector<std::uint64_t> counts, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {240, 22}; }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::vector<std::uint64_t> counts_;
};

}  // namespace eda::ui
