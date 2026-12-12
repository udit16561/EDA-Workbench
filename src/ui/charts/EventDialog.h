#pragma once
// Events… on the time-series chart (v1.1c): which table holds the events, its columns, and how far
// before an event a row of the series may lie (data/charts/EventMarkers.h).

#include <QDialog>

#include "data/charts/EventMarkers.h"
#include "ui/Services.h"

class QComboBox;
class QLabel;

namespace eda::ui {

class EventDialog : public QDialog {
    Q_OBJECT
public:
    // `series`: the charted dataset, `time` and `entity` its time and group columns; `current`: the
    // events shown now (no relation = none).
    EventDialog(const Services& services, const data::DatasetInfo& series, const std::string& time, const std::string& entity,
                const data::charts::EventSpec& current, QWidget* parent = nullptr);

    data::charts::EventSpec spec() const;  // no relation = no events
    QString tableName() const;

private:
    void fillColumns();
    void updateState();
    const data::DatasetInfo* table() const;

    const Services& services_;
    std::vector<data::DatasetInfo> tables_;  // datasets with a time column
    std::string seriesTimeType_, seriesEntity_;
    QComboBox *table_ = nullptr, *time_ = nullptr, *end_ = nullptr, *label_ = nullptr, *entity_ = nullptr, *tolerance_ = nullptr;
    QLabel* note_ = nullptr;
};

}  // namespace eda::ui
