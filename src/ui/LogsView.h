#pragma once
// v1.2 U5: Discover's Logs tab. Without a text column: an empty state with "Try with a sample" (a
// generated application log, read by File > Import data > Log file…). With one: the message column, the
// "Levels" card (rows, first and last time per level, when the dataset has `level`; core) and the
// "Templates" card (AI pack, locked with the reason without it): Find templates adds template_id,
// template and param_1.. (log.templates, Drain3); the most common and the rare templates (likely
// unusual) are listed, and a click selects their rows. MainWindow runs the step.

#include <QWidget>

#include <optional>

#include "core/JobManager.h"
#include "data/transform/TextSimilar.h"
#include "ui/Services.h"

class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace eda::ui {

class EmptyState;
class SelectionModel;

class LogsView : public QWidget {
    Q_OBJECT
public:
    LogsView(Services services, SelectionModel* selection, QWidget* parent = nullptr);

    void setDataset(const std::optional<data::DatasetInfo>& dataset);

    EmptyState* empty() const { return empty_; }
    QComboBox* columnBox() const { return column_; }
    QString templatesLocked() const { return locked_; }  // empty: the AI pack can find templates
    QPushButton* findButton() const { return find_; }
    QTableWidget* levelsTable() const { return levels_; }
    QTableWidget* commonTable() const { return common_; }
    QTableWidget* rareTable() const { return rare_; }
    QString templatesSummary() const;
    bool ready() const { return ready_; }
    void selectTemplate(QTableWidget* table, int row);

signals:
    void templatesRequested(const data::transform::LogTemplatesSpec& spec);
    void trySampleRequested();

protected:
    void showEvent(QShowEvent* e) override;

private:
    void ensureCards();
    void load();

    Services services_;
    SelectionModel* selection_ = nullptr;
    std::optional<data::DatasetInfo> dataset_;
    QString locked_;
    QStackedWidget* stack_ = nullptr;
    EmptyState* empty_ = nullptr;
    QWidget* cards_ = nullptr;
    QComboBox* column_ = nullptr;
    QLabel* levelsNote_ = nullptr;
    QTableWidget* levels_ = nullptr;
    QPushButton* find_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* commonTitle_ = nullptr;
    QTableWidget* common_ = nullptr;
    QLabel* rareTitle_ = nullptr;
    QTableWidget* rare_ = nullptr;
    bool ready_ = false;
    bool running_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
