#pragma once

#include "ui/charts/ChartView.h"

namespace eda::ui {

class HeatmapWidget;

// Correlation heatmap (Phase V d): Pearson r for up to 24 numeric columns (DuckDB, sample of at
// most 200k rows), diverging blue/orange scale; click a cell to open that pair's scatter.
class CorrelationView : public ChartView {
    Q_OBJECT
public:
    CorrelationView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent = nullptr);

    void reload() override;
    const data::charts::CorrelationData& data() const { return data_; }
    // As a click on cell (i, j).
    void activateCell(int i, int j);

signals:
    void openScatter(const QString& x, const QString& y);

protected:
    bool writeCsv(QTextStream& out) const override;

private:
    data::charts::CorrelationData data_;
    HeatmapWidget* heat_ = nullptr;
};

}  // namespace eda::ui
