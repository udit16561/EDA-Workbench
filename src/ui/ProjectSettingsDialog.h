#pragma once

// Project settings, three tabs:
//  - General: time zone (enables the daylight-saving check);
//  - Columns: the role of every column of the current dataset ("Automatic (…)" = as detected) and
//    optional limits for numbers (used by the out-of-range check);
//  - Domain packs: optional extras for one field of work, all off by default (ADR-015).
// The data checks, the statistics and the charts use them.

#include <QDialog>

#include <optional>
#include <string>

#include "data/catalog/ColumnProfile.h"
#include "data/catalog/DatasetCatalog.h"
#include "ui/Services.h"

class QComboBox;
class QLineEdit;
class QTableWidget;
class QTabWidget;

namespace eda::ui {

class EnergyPackSettings;

class ProjectSettingsDialog : public QDialog {
    Q_OBJECT
public:
    ProjectSettingsDialog(const AnalysisSettings& current, const std::optional<data::DatasetInfo>& dataset,
                          const data::ColumnProfiles* profiles = nullptr, QWidget* parent = nullptr);
    AnalysisSettings settings() const;

    QTabWidget* tabs() const { return tabs_; }
    QComboBox* timeZoneBox() const { return zone_; }
    QTableWidget* columnTable() const { return table_; }
    QComboBox* roleBox(const std::string& column) const;  // data: "" = automatic, else the role's key
    QLineEdit* minEdit(const std::string& column) const;  // null when the column is not a number
    QLineEdit* maxEdit(const std::string& column) const;
    EnergyPackSettings* energyPack() const { return energy_; }
    static QString roleLabel(data::rules::ColumnRole role);

private:
    int rowOf(const std::string& column) const;

    AnalysisSettings current_;
    std::optional<data::DatasetInfo> dataset_;
    QTabWidget* tabs_ = nullptr;
    QComboBox* zone_ = nullptr;
    QTableWidget* table_ = nullptr;
    EnergyPackSettings* energy_ = nullptr;
};

}  // namespace eda::ui
