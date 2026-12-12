#pragma once
// v1.1 C3: Data > Train/validation/test split… (data/transform/Splits.h, the split.assign recipe
// step). The user picks the method, the shares, the seed and the columns; a job splits the rows in
// a temporary table and runs the leakage check (analytics/SplitCheck.h), shown before OK. OK adds
// the split column to a new dataset version; Export splits… writes one Parquet or CSV file per split.
// With a time column the split is by time by default (plan v2 §5).

#include <QDialog>
#include <QLabel>

#include "analytics/SplitCheck.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTimer;

namespace eda::ui {

class SplitDialog : public QDialog {
    Q_OBJECT
public:
    SplitDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);
    ~SplitDialog() override;

    const data::DatasetInfo& base() const { return base_; }
    data::transform::SplitSpec spec() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QString problem() const { return problem_->text(); }
    // The check as plain text, one finding per line ("" while it is computed).
    QString checkText() const;
    bool checked() const { return ready_; }
    // Writes <folder>/train.<ext>, validation.<ext>, test.<ext> (the splits with a share) in a job.
    void exportTo(const QString& folder);

signals:
    void exportFinished(bool ok, const QString& message);

private:
    void changed();
    void updateOk();
    void check();
    void cancelCheck();
    void showCheck();

    Services services_;
    data::DatasetInfo base_;
    analytics::SplitCheck result_;
    QComboBox* method_ = nullptr;
    QSpinBox* train_ = nullptr;
    QSpinBox* validation_ = nullptr;
    QSpinBox* test_ = nullptr;
    QSpinBox* seed_ = nullptr;
    QComboBox* target_ = nullptr;
    QComboBox* time_ = nullptr;
    QComboBox* group_ = nullptr;
    QLineEdit* column_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* check_ = nullptr;
    QLabel* problem_ = nullptr;
    QComboBox* format_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* timer_ = nullptr;
    JobId job_{};
    bool running_ = false;
    bool ready_ = false;   // result_ belongs to the current choices
    bool valid_ = false;   // the spec can be used
    int generation_ = 0;
};

}  // namespace eda::ui
