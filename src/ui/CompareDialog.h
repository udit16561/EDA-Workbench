#pragma once
// v1.1 C2: Data > Compare datasets… Two datasets or two versions of one, column by column
// (analytics/Drift.h): type and missing-value change, KS or chi-square test, PSI, mean/median
// shift with an effect size and small overlaid histograms, most drift first. The comparison runs
// in a job; "Save in project" keeps it (comparisons.json) for the report; "Export CSV…" writes
// one row per column.
// Next track N2: also two slices of one dataset (before / from a time, or two values of a column);
// a verdict per column with its reason and a verdict card for the selected column; "Can a model tell
// them apart?" (adversarial validation in the ML worker of the AI pack: AUC and the columns that
// separate them most); Explain (the Assistant, every number checked against the comparison);
// "Export JSON…". Buttons that cannot work say why in one line directly under them.

#include <QDialog>
#include <QJsonObject>

#include <memory>
#include <optional>
#include <vector>

#include "analytics/Drift.h"
#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "ui/Services.h"

class QComboBox;
class QDateTimeEdit;
class QFrame;
class QLabel;
class QPushButton;
class QTableWidget;
class QWidget;

namespace eda::ui {

// The saved form of a comparison (comparisons.json entry; also what the report reads and Export JSON writes).
QJsonObject comparisonJson(const analytics::drift::DriftResult& r, const std::string& datasetA, const std::string& datasetB,
                           const analytics::drift::Adversarial* adversarial = nullptr, const std::string& explanation = {});

class CompareDialog : public QDialog {
    Q_OBJECT
public:
    // Needs at least one dataset in the catalog (two for "Two datasets"); `current` is the default reference.
    CompareDialog(Services services, const std::optional<data::DatasetInfo>& current, QWidget* parent = nullptr);
    ~CompareDialog() override;

    void setDatasets(int idA, int idB);  // by catalog id (tests, the gallery); switches to "Two datasets"
    // "Two slices of one dataset" (tests, the gallery). The choices of the column load in a job:
    // wait for sliceReady() before setSplitTime / setSliceValues.
    void setSlices(int datasetId, const QString& column);
    bool sliceReady() const;
    void setSplitTime(const QDateTime& at);
    void setSliceValues(const QString& a, const QString& b);
    void run();
    void runAdversarial();
    void explain();
    const std::optional<analytics::drift::DriftResult>& result() const { return result_; }
    const std::optional<analytics::drift::Adversarial>& adversarial() const { return adversarial_; }
    QString verdictCardText() const;
    QJsonObject resultJson() const;  // empty before a comparison
    void exportCsv(const QString& path);
    void exportJson(const QString& path);

signals:
    void compared(bool ok);  // a comparison ended (not on cancel)
    void adversarialFinished(bool ok);
    void explained(bool shown);
    void saveRequested(const QJsonObject& comparison);
    void exportFinished(bool ok, const QString& message);

protected:
    void showEvent(QShowEvent* e) override;  // the columns fit the table's real width once it shows

private:
    const data::DatasetInfo* byId(int id) const;
    const data::DatasetInfo* chosen(const QComboBox* box) const;
    bool slices() const;
    void modeChanged();
    void sliceDatasetChanged();
    void sliceColumnChanged();
    void choicesChanged();
    void refreshActions();
    void showResult(const analytics::drift::DriftResult& r);
    void showCard(int row);
    void fitColumns();  // the table fits its width: the widest text columns are cut, their cells keep the full text as a tooltip
    void save(const QByteArray& bytes, const QString& path);

    Services services_;
    std::vector<data::DatasetInfo> datasets_;
    QComboBox* mode_ = nullptr;
    QWidget* datasetsPage_ = nullptr;
    QWidget* slicesPage_ = nullptr;
    QComboBox* a_ = nullptr;
    QComboBox* b_ = nullptr;
    QComboBox* sliceDataset_ = nullptr;
    QComboBox* sliceColumn_ = nullptr;
    QLabel* atLabel_ = nullptr;
    QDateTimeEdit* sliceAt_ = nullptr;
    QLabel* valueALabel_ = nullptr;
    QLabel* valueBLabel_ = nullptr;
    QComboBox* valueA_ = nullptr;
    QComboBox* valueB_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* exportJson_ = nullptr;
    QPushButton* adversarialButton_ = nullptr;
    QPushButton* explain_ = nullptr;
    QLabel* adversarialLocked_ = nullptr;
    QLabel* explainLocked_ = nullptr;
    QLabel* status_ = nullptr;
    QTableWidget* table_ = nullptr;
    QFrame* card_ = nullptr;
    QLabel* cardTitle_ = nullptr;
    QLabel* cardBody_ = nullptr;
    QLabel* insight_ = nullptr;
    QLabel* explanation_ = nullptr;
    std::optional<analytics::drift::DriftResult> result_;
    std::optional<analytics::drift::Adversarial> adversarial_;
    std::string explanationText_;
    std::string nameA_, nameB_, relA_, relB_, sliceColumnName_;
    JobId job_{};
    JobId sliceJob_{};
    JobId sideJob_{};  // adversarial validation or Explain
    bool sliceLoaded_ = false;
    bool sliceTime_ = false;  // the slice column is a time
    bool sideRunning_ = false;
    int generation_ = 0;
    int sliceGeneration_ = 0;
};

}  // namespace eda::ui
