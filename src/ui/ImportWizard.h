#pragma once

#include <QDialog>

#include <filesystem>
#include <optional>
#include <vector>

#include <QStringList>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/CsvImport.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;

namespace eda::ui {

// Import wizard for one CSV/TSV file (Phase 1, UPGRADE_PLAN §6).
//  * Detection (CsvSniffer) runs as an Interactive job; nothing reads the file on the GUI thread.
//  * The user reviews the dialect (delimiter, header, skipped lines, encoding, decimal and
//    thousands separators, null tokens) and the column plan (name, type, date format).
//    Structural changes re-run detection with the user's overrides; the rest only changes the spec.
//  * The preview shows the typed result (DuckDB, 100 rows, in a job) exactly as the import will
//    produce it, so what you see is what is imported.
//  * Warnings are listed here; on Import the caller sends them to Problems.
// The dialog never imports; it produces a spec (accepted()).
class ImportWizard : public QDialog {
    Q_OBJECT
public:
    ImportWizard(Services services, const std::filesystem::path& file, data::StorageMode mode, QWidget* parent = nullptr);

    const std::filesystem::path& file() const { return file_; }
    data::StorageMode mode() const { return mode_; }
    QString datasetName() const;
    void setDatasetName(const QString& name);
    // Valid once ready() was emitted; reflects the user's edits.
    data::CsvImportSpec spec() const;
    const std::vector<data::ImportWarning>& warnings() const { return warnings_; }
    bool isReady() const { return sniffed_.has_value(); }
    bool isBusy() const { return pendingJobs_ > 0; }

    // Widgets, for tests and the screenshot gallery.
    QTableWidget* columnTable() const { return columns_; }
    QTableWidget* previewTable() const { return preview_; }
    QListWidget* warningList() const { return warningList_; }
    QComboBox* delimiterBox() const { return delimiter_; }
    QSpinBox* skipBox() const { return skip_; }
    QCheckBox* headerBox() const { return header_; }
    // Fill down report columns (v0.1.1): shown when the preview finds columns written only on their
    // first row; on by default then. Names of the detected columns.
    QCheckBox* fillDownBox() const { return fillDown_; }
    QStringList fillDownColumns() const;

    // Sets the type of column `col` in the plan (as the combo in the column table does).
    void setColumnKind(int col, data::ColumnKind kind, const QString& format = {});

signals:
    void ready();           // detection finished (first time and after each re-detection)
    void previewUpdated();  // the typed preview finished (or failed: see the status line)
    void failed(const QString& message);

private:
    void startSniff(bool useOverrides);
    void applySniff(const data::CsvSniffResult& r);
    void schedulePreview();
    void runPreview();
    void onKindChanged(int row);
    void setBusy(bool busy);

    Services services_;
    std::filesystem::path file_;
    data::StorageMode mode_;
    std::optional<data::CsvSniffResult> sniffed_;
    std::vector<data::ImportWarning> warnings_;
    int pendingJobs_ = 0;
    int sniffGeneration_ = 0, previewGeneration_ = 0;
    bool updating_ = false;

    QLabel* summary_ = nullptr;
    QLabel* status_ = nullptr;
    QLineEdit* name_ = nullptr;
    QComboBox* delimiter_ = nullptr;
    QCheckBox* header_ = nullptr;
    QCheckBox* fillDown_ = nullptr;
    std::vector<int> fillCandidates_;
    bool fillDetected_ = false;
    void updateFillDown();
    QSpinBox* skip_ = nullptr;
    QComboBox* encoding_ = nullptr;
    QComboBox* decimal_ = nullptr;
    QComboBox* thousands_ = nullptr;
    QLineEdit* nulls_ = nullptr;
    QTableWidget* columns_ = nullptr;
    QTableWidget* preview_ = nullptr;
    QListWidget* warningList_ = nullptr;
    QPushButton* importBtn_ = nullptr;
    QTimer* previewTimer_ = nullptr;
};

}  // namespace eda::ui
