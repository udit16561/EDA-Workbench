#pragma once
// v1.4 S2: Discover > Text health. A score for a text column and one card per problem found
// (data/transform/TextHealth.h): what it is, how many rows, why it matters, up to 3 examples, a Fix that
// adds a clean.column step (a new dataset version, nothing changes before the click) and "Improve with
// Assistant" (an ML plan citing the cards, a pattern rule with a preview, labels from text groups, fields
// from 10 examples), locked with the reason without the Assistant. Checks that found nothing are one line
// at the end. Without a text column: an empty state with the support tickets sample.

#include <QWidget>

#include <optional>

#include "core/JobManager.h"
#include "data/transform/Cleaning.h"
#include "data/transform/TextHealth.h"
#include "ui/Services.h"

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

namespace eda::ui {

class EmptyState;

class TextHealthView : public QWidget {
    Q_OBJECT
public:
    TextHealthView(Services services, QWidget* parent = nullptr);
    ~TextHealthView() override;

    void setDataset(const std::optional<data::DatasetInfo>& dataset);
    bool isBusy() const { return running_; }
    bool hasResult() const { return result_.has_value(); }
    const std::optional<data::transform::TextHealth>& result() const { return result_; }
    QComboBox* columnBox() const { return column_; }
    QComboBox* labelBox() const { return label_; }
    QLabel* scoreLabel() const { return score_; }
    QLabel* planLabel() const { return plan_; }
    EmptyState* empty() const { return empty_; }
    QWidget* card(const QString& id) const;  // nullptr when that check found nothing
    // A card's Improve with Assistant actions, run directly (tests; the menu calls the same).
    void planWithAssistant();
    void regexWithAssistant(const QString& cardId);

signals:
    void fixRequested(const data::transform::CleanSpec& spec, const QString& summary);
    void patternRequested(const QString& column, const QString& regex);  // opens Text > Extract a pattern with it
    void groupTextsRequested(const QString& column);
    void fieldsRequested(const QString& column);
    void trySampleRequested();

protected:
    void showEvent(QShowEvent* e) override;

private:
    void run();
    void show(const data::transform::TextHealth& h);
    QWidget* makeCard(const data::transform::TextHealthCard& c);
    void setNote(const QString& text);

    Services services_;
    std::optional<data::DatasetInfo> dataset_;
    std::optional<data::transform::TextHealth> result_;
    QStackedWidget* stack_ = nullptr;
    EmptyState* empty_ = nullptr;
    QComboBox* column_ = nullptr;
    QComboBox* label_ = nullptr;
    QLabel* score_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* plan_ = nullptr;
    QLabel* okLine_ = nullptr;
    QPushButton* planBtn_ = nullptr;
    QVBoxLayout* cards_ = nullptr;
    std::map<QString, QWidget*> cardById_;
    bool running_ = false, pending_ = false;
    JobId job_ = 0;
    int generation_ = 0;
};

}  // namespace eda::ui
