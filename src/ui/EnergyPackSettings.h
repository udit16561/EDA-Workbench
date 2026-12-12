#pragma once

// UI of the Energy pack (ADR-015): its page in Project settings > Domain packs, its project setting
// keys and its rule names. Nothing here is shown anywhere else while the pack is off.

#include <QWidget>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/rules/EnergyPack.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace eda::ui {

class EnergyPackSettings : public QWidget {
    Q_OBJECT
public:
    enum Column { WindSpeed, Power, Direction, Status, kColumnCount };

    EnergyPackSettings(const data::rules::energy::Settings& current, const std::optional<data::DatasetInfo>& dataset,
                       QWidget* parent = nullptr);
    data::rules::energy::Settings settings() const;

    QCheckBox* enabledBox() const { return enabled_; }
    QDoubleSpinBox* ratedBox() const { return rated_; }
    QComboBox* columnBox(Column column) const { return columns_[column]; }

    // Rule name for a card, empty when the kind is not one of the pack's.
    static QString kindLabel(const std::string& kind);

    // Project settings (string values). `get` returns "" for a missing key.
    static data::rules::energy::Settings load(const std::function<std::string(const std::string&)>& get);
    static std::vector<std::pair<std::string, std::string>> save(const data::rules::energy::Settings& s);

private:
    data::rules::energy::Settings current_;
    QCheckBox* enabled_ = nullptr;
    QWidget* options_ = nullptr;  // hidden while the pack is off
    QDoubleSpinBox* rated_ = nullptr;
    QComboBox* columns_[kColumnCount] = {};
};

}  // namespace eda::ui
