#pragma once
// v1.2a: Data > Join datasets… (the join.tables recipe step, data/transform/Join.h). The current
// dataset is the left one; the user picks the other dataset, the key columns and which rows to keep.
// A job counts the rows of the result before anything is joined, with warnings; OK waits for these
// counts, and a many-to-many join also needs a tick in "Join anyway".
// v1.2b: "Match by" switches to a join by time (as-of): the nearest earlier (or later) row of the
// other dataset, optionally of the same group and within a time limit; the counts and the
// time zone / clock-change warnings come from the same preview job.

#include <QDialog>
#include <QLabel>

#include <utility>
#include <vector>

#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Join.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLineEdit;
class QPushButton;
class QTimer;

namespace eda::ui {

// Key pairs to propose: columns with the same name (ignoring case) and the same kind of value, when
// at least one of the two is an id; without such a pair, those with a group or timestamp column.
std::vector<std::pair<std::string, std::string>> suggestJoinKeys(const Services& services, const data::DatasetInfo& left,
                                                                 const data::DatasetInfo& right);

class JoinDialog : public QDialog {
    Q_OBJECT
public:
    // Needs at least one other dataset in the catalog.
    JoinDialog(Services services, const data::DatasetInfo& left, QWidget* parent = nullptr);
    ~JoinDialog() override;

    const data::DatasetInfo& left() const { return left_; }
    const data::DatasetInfo& right() const;
    data::transform::JoinSpec spec() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    QString warnings() const { return warnings_->text(); }

private:
    void fillRight();
    void fillType();
    void setMode();  // shows the rows of the chosen way of matching
    void proposeTimes();
    bool byTime() const;
    void revalidate();
    void updateOk();
    void count();
    void cancelCount();
    void growToFit();  // the counts and warnings need more room than the first choices

    Services services_;
    data::DatasetInfo left_;
    std::vector<data::DatasetInfo> others_;
    QComboBox* right_ = nullptr;
    QComboBox* type_ = nullptr;
    QComboBox* mode_ = nullptr;
    QWidget* timeRow_ = nullptr;
    QComboBox* leftTime_ = nullptr;
    QComboBox* rightTime_ = nullptr;
    QWidget* limitRow_ = nullptr;
    QComboBox* direction_ = nullptr;
    QDoubleSpinBox* tolerance_ = nullptr;
    QComboBox* toleranceUnit_ = nullptr;
    QFormLayout* form_ = nullptr;
    struct KeyRow {
        QWidget* row = nullptr;
        QComboBox* left = nullptr;
        QComboBox* right = nullptr;
    };
    std::vector<KeyRow> keys_;
    QLineEdit* name_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* warnings_ = nullptr;
    QCheckBox* anyway_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* timer_ = nullptr;
    JobId job_{};
    bool running_ = false;  // job_ is counting
    bool counted_ = false;  // the counts shown are those of the current choices
    bool valid_ = false;
    int generation_ = 0;    // answers of older counts are ignored
};

}  // namespace eda::ui
