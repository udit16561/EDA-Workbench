#pragma once

#include <QJsonArray>
#include <QWidget>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "analytics/StatEngine.h"
#include "data/catalog/DatasetCatalog.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QPushButton;
class QTableWidget;
class QTabWidget;
class QVBoxLayout;

namespace eda::ui {

class EmptyState;

// Statistics (v1.0): "Describe" (a descriptive table per numeric column, optionally per group)
// and "Test" (the advisor: pick a column and what to compare it with -> the fitting tests,
// recommendation first -> parameters -> a result card with statistic, df, p, 95% CI, effect
// size, one plain sentence and the assumption checks). DuckDB computes everything in a job
// (analytics/StatEngine); this page only shows aggregates.
class StatisticsPage : public QWidget {
    Q_OBJECT
public:
    explicit StatisticsPage(Services services, QWidget* parent = nullptr);

    void setDataset(std::optional<data::DatasetInfo> dataset);
    const std::optional<analytics::stats::TestResult>& lastResult() const { return last_; }
    QTabWidget* tabs() const { return tabs_; }  // null until the first dataset
    // Every finished test is kept (newest last, at most 200): saved in the project by MainWindow,
    // listed on the Results tab and exported as CSV.
    void setSavedResults(const QJsonArray& results);
    const QJsonArray& savedResults() const { return saved_; }
    void exportCsv(const QString& path);  // in a job; then exportFinished

signals:
    void sampleRequested();                 // empty state: "Try sample dataset"
    void resultReady();                     // a test finished and its card is on screen
    void testFailed(const QString& message);
    void resultsChanged();  // savedResults() changed (a test finished, or results were removed)
    void exportFinished(bool ok, const QString& message);

private:
    void build();
    void columnsChanged();
    void refreshAdvice();
    void updateParams();
    void runDescribe();
    void runTest();
    void runSpec(const analytics::stats::TestSpec& spec);
    void showResult(const analytics::stats::TestResult& r, const analytics::stats::TestSpec& spec);
    void refreshResults();
    void showError(const QString& message);
    analytics::stats::ColumnKind kind(const QComboBox* box) const;
    std::string currentTest() const;
    std::string groupColumn() const;  // the category column whose groups A/B are chosen
    analytics::stats::TestSpec buildSpec() const;

    Services services_;
    std::optional<data::DatasetInfo> dataset_;
    EmptyState* empty_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    // Describe
    QComboBox* descGroup_ = nullptr;
    QPushButton* descRun_ = nullptr;
    QTableWidget* descTable_ = nullptr;
    QLabel* descNote_ = nullptr;
    // Test
    QFormLayout* form_ = nullptr;
    QComboBox *column_ = nullptr, *other_ = nullptr, *test_ = nullptr;
    QComboBox *levelA_ = nullptr, *levelB_ = nullptr, *success_ = nullptr;
    QCheckBox* paired_ = nullptr;
    QLabel* reason_ = nullptr;
    QDoubleSpinBox *p0_ = nullptr, *mu0_ = nullptr, *sigma_ = nullptr;
    QWidget* groupsRow_ = nullptr;
    QPushButton* run_ = nullptr;
    QVBoxLayout* card_ = nullptr;  // the result card's contents, rebuilt per result
    std::map<std::string, std::vector<std::string>> levels_;  // category column -> its values
    int serial_ = 0;  // drops results of superseded level lookups
    std::optional<analytics::stats::TestResult> last_;
    QJsonArray saved_;
    QTableWidget* results_ = nullptr;
};

}  // namespace eda::ui
