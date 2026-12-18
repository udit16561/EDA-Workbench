#pragma once
// v1.0 item 4: the groups of a text grouping run (size and keywords per group). Clicking a group
// selects its rows in the shared SelectionModel (text_group = k), so the map highlights them and
// "Show rows in Data" lists them in the grid. "Label group…" names a whole group (a label.cluster
// step, item 4c) and "Export labels…" writes CSV or Label Studio JSON; MainWindow does the work.
// v1.2 U4c: "Suggest names" asks the Assistant for a short name per group from its terms and 3 example
// texts (MainWindow runs it); the name is editable, cites its terms, and is what "Label group…" offers.

#include <QWidget>

#include "workers/TextGroupJob.h"

class QLabel;
class QPushButton;
class QTableWidget;

namespace eda::ui {

class SelectionModel;

class TextGroupsView : public QWidget {
    Q_OBJECT
public:
    // assistantLocked: empty when the Assistant can name the groups, else why not
    TextGroupsView(int datasetId, const QString& textColumn, const workers::TextGroupSummary& summary, SelectionModel* selection,
                   const QString& assistantLocked = {}, QWidget* parent = nullptr);
    static constexpr int kNameColumn = 4;
    QTableWidget* table() const { return table_; }
    int datasetId() const { return datasetId_; }
    QString textColumn() const { return textColumn_; }
    void selectGroup(int row);  // row of the table; the noise row selects text_group = -1
    // Asks for `label` on the group in `row` (the dialog's result; empty clears the label).
    void requestLabel(int row, const QString& label);
    void setGroupLabel(int group, const QString& label);  // shows a label given earlier
    // The Assistant's name for a group and the terms it used (an empty name: it could not name it).
    void setSuggestedName(int group, const QString& name, const QStringList& terms);
    void namingFinished(const QString& message);  // all groups done (or failed): the button again
    QString suggestedName(int group) const;
    QPushButton* suggestButton() const { return suggestBtn_; }

signals:
    void labelRequested(int datasetId, int group, const QString& label);
    void exportRequested(int datasetId, const QString& path);
    void namesRequested(int datasetId);

private:
    int datasetId_;
    QString textColumn_;
    SelectionModel* selection_;
    QTableWidget* table_ = nullptr;
    QPushButton* labelBtn_ = nullptr;
    QPushButton* suggestBtn_ = nullptr;
    QLabel* naming_ = nullptr;
};

}  // namespace eda::ui
