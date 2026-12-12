#pragma once
// One shared selection for all charts and the grid (Phase V linked brushing). A selection is an
// AND of column ranges on one dataset (data::charts::Filter); charts highlight it, the grid shows
// only the selected rows. Every change is announced with changed().

#include <QObject>

#include <optional>

#include "data/charts/ChartData.h"

namespace eda::ui {

class SelectionModel : public QObject {
    Q_OBJECT
public:
    explicit SelectionModel(QObject* parent = nullptr);

    int datasetId() const { return datasetId_; }
    const data::charts::Filter& filter() const { return filter_; }
    bool isEmpty() const { return filter_.empty(); }
    // The selection as an optional filter for the chart queries.
    std::optional<data::charts::Filter> selection() const;

    // Sets (or replaces) the range on `range.column`; other columns' ranges are kept.
    void setRange(int datasetId, const data::charts::Range& range);
    // Replaces the whole selection (e.g. a clicked 2-D bin sets x and y ranges together).
    void setRanges(int datasetId, std::vector<data::charts::Range> ranges);
    // v1.1 I: a clicked category. add = false (click): it alone is picked (or, clicked again, nothing);
    // add = true (Ctrl+click): it joins or leaves the picked values of its column. Ranges are kept.
    void pickValue(int datasetId, const std::string& column, const std::string& kind, const std::string& value, bool add);
    std::vector<std::string> picked(const std::string& column, const std::string& kind) const;
    // v1.1 I slicers: the picked values of a column (empty: none), a range (nullopt: none) on one column.
    void setValues(int datasetId, const std::string& column, const std::string& kind, std::vector<std::string> values);
    void setColumnRange(int datasetId, const std::string& column, std::optional<data::charts::Range> range);
    std::optional<data::charts::Range> range(const std::string& column) const;
    // v1.1 D: a dashboard page brings back its own filters
    void setFilter(int datasetId, const data::charts::Filter& filter);
    void clear();
    // Human-readable summary, e.g. "wind_speed 3.0 – 5.5 · power_kw 200 – 800".
    QString describe() const;

signals:
    void changed();

private:
    int datasetId_ = -1;
    data::charts::Filter filter_;
};

}  // namespace eda::ui
