#pragma once
// v1.2c: Data > Label rows with rules… (the label.functions recipe step, data/transform/LabelRules.h).
// One table row per rule: what it looks for, the label it votes for and, counted in a job, on how many
// rows it votes, overlaps and conflicts with other rules and agrees with reviewed labels. Below it the
// matrix of the rules: conflicts of every pair. OK waits for the counts, which also check the rules.

#include <QDialog>
#include <QLabel>

#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/LabelRules.h"
#include "ui/Services.h"

class QLineEdit;
class QPushButton;
class QTableWidget;
class QTimer;

namespace eda::ui {

class LabelRulesDialog : public QDialog {
    Q_OBJECT
public:
    // `rules`: the rules the dataset was labelled with, to change them (empty = one new rule).
    LabelRulesDialog(Services services, const data::DatasetInfo& base, const std::vector<data::transform::LabelRule>& rules,
                     QWidget* parent = nullptr);

    const data::DatasetInfo& base() const { return base_; }
    std::vector<data::transform::LabelRule> rules() const;
    void setRules(const std::vector<data::transform::LabelRule>& rules);
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    QTableWidget* table() const { return table_; }
    QTableWidget* matrix() const { return matrix_; }

private:
    void addRule(const data::transform::LabelRule& rule);
    void updateRow(int row);  // which cells the kind of rule uses
    void revalidate();
    void recount();
    void showReport(const data::transform::LabelRuleReport& report);
    void updateOk();

    Services services_;
    data::DatasetInfo base_;
    QTableWidget* table_ = nullptr;
    QTableWidget* matrix_ = nullptr;
    QLabel* matrixTitle_ = nullptr;
    QPushButton* remove_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* countTimer_ = nullptr;
    int generation_ = 0;  // answers of older counts are ignored
    bool counted_ = false;
};

}  // namespace eda::ui
