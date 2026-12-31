#pragma once

#include <QWidget>

#include <map>

#include "data/catalog/ColumnProfile.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/ChartData.h"
#include "project/Sources.h"
#include "ui/Services.h"

class QLabel;
class QListWidget;
class QSpinBox;
class QTableView;
class QToolButton;

namespace eda::ui {

class EmptyState;

class QueryTableModel;
class ImportWizard;
class HeaderCards;

// A CSV import through the wizard (or replayed from the recipe), reported to the main window,
// which records it as an import.csv step and sends the findings to Problems.
// An Excel sheet imported through its CSV conversion (data/import/Xlsx.h).
struct ExcelOrigin {
    std::filesystem::path workbook;
    std::string sheet;
};

struct CsvImportOutcome {
    data::DatasetInfo info;
    data::CsvImportSpec spec;
    project::SourceRecord source;
    std::vector<data::ImportWarning> warnings;
    data::StorageMode mode = data::StorageMode::Imported;
    bool fromRecipe = false;  // replayed on project open: already recorded
    bool sourceChanged = false;  // replay: size or time differs from the recorded source
    std::optional<ExcelOrigin> excel;  // set for an Excel sheet (the source is the workbook)
    std::string stepOutput;  // replay: the recipe output id of the import step
    bool parquet = false;    // a Parquet file (step import.parquet; `spec` unused)
};

// Dataset list + query-backed virtualized preview + Phase 0 interchange actions.
class DataPage : public QWidget {
    Q_OBJECT
public:
    // The dataset selected in the list (nullopt if none).
    std::optional<data::DatasetInfo> currentDataset() const;
    // The header menu for a column (tests trigger its actions); the caller owns it.
    QMenu* headerMenu(int logicalIndex);
    // v1.5 Z2: Run exact for a column's estimated distinct count (a background job; updates the card)
    void countDistinctExactly(const QString& column);
    explicit DataPage(Services services, QWidget* parent = nullptr);

    // Starts background import jobs for the given CSV/TSV or Parquet files (no wizard: a CSV is read as
    // the wizard detects it). Each import is recorded like a wizard import (csvImported).
    void importFiles(const QStringList& paths, data::StorageMode mode);
    // Opens the import wizard (non-modal, deletes itself on close); on Import it calls importCsv.
    ImportWizard* openCsvWizard(const QString& path, data::StorageMode mode, std::optional<ExcelOrigin> excel = std::nullopt);
    // Excel: lists the sheets (job), asks for one unless `sheet` is given or there is only one,
    // converts it to a cached CSV (job) and opens the wizard on it. Emits excelWizardOpened.
    void openExcelImport(const QString& path, data::StorageMode mode, const QString& sheet = {});
    // Cache file for a converted sheet (under the workspace folder).
    std::filesystem::path excelCachePath(const std::filesystem::path& workbook, const std::string& sheet) const;
    // Background job: hashes the source (SHA-256) and imports it with `spec`; emits csvImported.
    // A Parquet file is read as it is; a CSV with an empty `spec` is read as the wizard detects it.
    void importCsv(const std::filesystem::path& path, const data::CsvImportSpec& spec, const QString& name,
                   data::StorageMode mode, std::vector<data::ImportWarning> warnings, bool fromRecipe,
                   std::optional<project::SourceRecord> expected = std::nullopt, std::optional<ExcelOrigin> excel = std::nullopt,
                   const std::string& stepOutput = {});
    void addDataset(const data::DatasetInfo& info);
    QueryTableModel* previewModel() const { return model_; }
    HeaderCards* headerCards() const { return cards_; }
    int datasetCount() const;
    // Selects the dataset in the list (and so in the grid); false if unknown.
    bool selectDataset(int id);
    // Linked selection (Phase V): the grid lists only the rows matching `filter` (a database view
    // over the selected dataset); std::nullopt shows the whole dataset again.
    void showSelection(std::optional<data::charts::Filter> filter);
    // The grid lists only the rows matching a SQL predicate (suggestions: Show rows).
    void showWhere(const std::string& predicate, const QString& label);
    bool isShowingSelection() const { return showingSelection_; }
    // The dataset selected in the list (not the selection view).
    std::optional<data::DatasetInfo> currentBaseDataset() const;

public slots:
    void promptImport(data::StorageMode mode);
    // Interchange proofs, run from Help → Diagnostics (not on the Data toolbar).
    void exportArrow();
    void summarizeColumn();

    // Dataset information panel. Not placed in this page's layout: the main window shows it in
    // the Inspector dock.
    QLabel* infoPanel() const { return info_; }

signals:
    void statusMessage(const QString& text, int timeoutMs);
    // One line per dataset added to the session (Steps panel).
    void datasetAdded(const QString& description);
    // Number of datasets in the session after an add or remove (workflow rail: Import done).
    void datasetCountChanged(int count);
    void csvImported(const eda::ui::CsvImportOutcome& outcome);
    // Every dataset added to / removed from this page (Overview tiles).
    void datasetLoaded(const eda::data::DatasetInfo& info);
    void datasetRemoved(int id);
    void currentDatasetChanged(const std::optional<eda::data::DatasetInfo>& dataset);
    // Phase U: the user marked (or unmarked) a column as free text in the header menu.
    void textColumnToggled(const QString& column, bool text);
    void csvImportFailed(const QString& file, const QString& message);
    void excelWizardOpened(eda::ui::ImportWizard* wizard);
    // JSON, database and document files chosen in the import dialog (data::sourceKindOf).
    void sourcesChosen(const QStringList& files);
    // The column profile of a dataset is in services.profiles now.
    void profileReady(int datasetId);

private:
    void onDatasetSelected();
    void refreshInfo();
    void removeSelected();
    void goToRow();
    int spinRows() const;

    Services services_;
    EmptyState* empty_ = nullptr;
    QWidget* split_ = nullptr;
    QListWidget* list_ = nullptr;
    QLabel* info_ = nullptr;
    QTableView* table_ = nullptr;
    QSpinBox* rowSpin_ = nullptr;
    QueryTableModel* model_ = nullptr;
    HeaderCards* cards_ = nullptr;
    bool showingSelection_ = false;
    std::uint64_t selectionGeneration_ = 0;
    void loadProfiles(const data::DatasetInfo& info);
    void refineDistinct(const data::DatasetInfo& info, data::ColumnProfiles profiles);
    void showWhereSql(const data::DatasetInfo& base, const std::string& where, std::uint64_t gen);
    double lastPageMs_ = -1.0;
};

}  // namespace eda::ui
