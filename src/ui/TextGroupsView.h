#pragma once
// v1.0 item 4: the groups of a text grouping run (size and keywords per group). Clicking a group
// selects its rows in the shared SelectionModel (text_group = k), so the map highlights them and
// "Show rows in Data" lists them in the grid. "Label group…" names a whole group (a label.cluster
// step, item 4c) and "Export labels…" writes CSV or Label Studio JSON; MainWindow does the work.

#include <QWidget>

#include "workers/TextGroupJob.h"

class QPushButton;
class QTableWidget;

namespace eda::ui {

class SelectionModel;

class TextGroupsView : public QWidget {
    Q_OBJECT
public:
    TextGroupsView(int datasetId, const QString& textColumn, const workers::TextGroupSummary& summary, SelectionModel* selection,
                   QWidget* parent = nullptr);
    QTableWidget* table() const { return table_; }
    int datasetId() const { return datasetId_; }
    QString textColumn() const { return textColumn_; }
    void selectGroup(int row);  // row of the table; the noise row selects text_group = -1
    // Asks for `label` on the group in `row` (the dialog's result; empty clears the label).
    void requestLabel(int row, const QString& label);
    void setGroupLabel(int group, const QString& label);  // shows a label given earlier

signals:
    void labelRequested(int datasetId, int group, const QString& label);
    void exportRequested(int datasetId, const QString& path);

private:
    int datasetId_;
    QString textColumn_;
    SelectionModel* selection_;
    QTableWidget* table_ = nullptr;
    QPushButton* labelBtn_ = nullptr;
};

}  // namespace eda::ui
