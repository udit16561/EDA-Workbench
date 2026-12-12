#pragma once
// v1.1 C4: Data > Validation rules… (analytics/Validation.h). One row per column of the dataset:
// its type, "No missing values", Min/Max (numbers), "No repeated values" and the allowed values
// (text, separated by commas). New rules start from Suggest from data (a job); Check now runs them
// in a job and lists the failures; Export pandera… writes schema.py and check.py; Save rules keeps
// them in the project (validation.json), where `--run` applies them.

#include <QDialog>

#include <optional>

#include "analytics/Validation.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QLabel;
class QPushButton;
class QTableWidget;

namespace eda::ui {

class ValidationDialog : public QDialog {
    Q_OBJECT
public:
    ValidationDialog(Services services, const data::DatasetInfo& base, std::optional<analytics::validation::RuleSet> saved,
                     QWidget* parent = nullptr);
    ~ValidationDialog() override;

    const data::DatasetInfo& base() const { return base_; }
    // The rules in the table (an error names the first problem).
    Result<analytics::validation::RuleSet> rules() const;
    QTableWidget* table() const { return table_; }
    QPushButton* okButton() const { return ok_; }
    QString problem() const;
    bool busy() const { return running_; }
    // The last check as plain text, one line per failure ("" before the first check).
    QString resultText() const { return resultText_; }

    void suggest();
    void runCheck();
    // Writes <folder>/schema.py and check.py in a job.
    void exportTo(const QString& folder);

signals:
    void exportFinished(bool ok, const QString& message);

private:
    void fill(const analytics::validation::RuleSet& rules);
    void changed();
    void cancelJob();

    Services services_;
    data::DatasetInfo base_;
    QTableWidget* table_ = nullptr;
    QLabel* result_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* suggest_ = nullptr;
    QPushButton* check_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* ok_ = nullptr;
    QString resultText_;
    JobId job_{};
    bool running_ = false;
    bool filling_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
