#pragma once
// v1.1b: Data > Clean a column… (the clean.column recipe step, data/transform/Cleaning.h).
// Four actions on one column: sentinel values become missing, a unit conversion, outlier flags and
// category spellings. The dialog counts, in a job, how many values change and what the column looks
// like before and after; OK stays disabled, with the reason, until the spec is valid.

#include <QDialog>
#include <QLabel>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Cleaning.h"
#include "ui/Services.h"

class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;

namespace eda::ui {

class CleanDialog : public QDialog {
    Q_OBJECT
public:
    CleanDialog(Services services, const data::DatasetInfo& base, const std::string& column, QWidget* parent = nullptr);

    data::transform::CleanSpec spec() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    bool counting() const { return counting_; }

private:
    void revalidate();
    void recount();
    void suggest(bool sentinel);
    void fillUnits();

    Services services_;
    data::DatasetInfo base_;
    QComboBox* column_ = nullptr;
    QComboBox* action_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QLineEdit* values_ = nullptr;
    QPushButton* findCodes_ = nullptr;
    QComboBox* kind_ = nullptr;
    QComboBox* from_ = nullptr;
    QComboBox* to_ = nullptr;
    QComboBox* method_ = nullptr;
    QDoubleSpinBox* k_ = nullptr;
    QPlainTextEdit* mapping_ = nullptr;
    QPushButton* findSpellings_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* problem_ = nullptr;
    QLabel* summary_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* countTimer_ = nullptr;
    int generation_ = 0;  // answers of older counts are ignored
    bool counting_ = false;
};

}  // namespace eda::ui
