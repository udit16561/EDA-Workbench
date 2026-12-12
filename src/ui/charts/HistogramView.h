#pragma once

#include <map>

#include "ui/charts/ChartView.h"

class QComboBox;
class QwtPlotHistogram;
class QwtPlotZoneItem;

namespace eda::ui {

// Histogram (Phase V b): 40 DuckDB bins of one column; drag across the bars to select a range
// (linked selection: filters the grid and highlights the other charts); double-click clears.
// Bars of the current selection (from any chart) are drawn on top in the accent colour.
class HistogramView : public ChartView {
    Q_OBJECT
public:
    HistogramView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& column = {},
                  QWidget* parent = nullptr);

    void reload() override;
    void restyle() override;
    void setColumn(const std::string& column);
    const std::string& column() const { return column_; }
    QString title() const override { return tr("Histogram: %1").arg(QString::fromStdString(column_)); }
    const data::charts::HistogramData& data() const { return data_; }
    // As a mouse drag from value a to value b would (tests, perf gate).
    void brush(double a, double b);

protected:
    QwtPlot* exportPlot() const override { return plot_; }
    bool writeCsv(QTextStream& out) const override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void apply();
    std::string column_;
    data::charts::HistogramData data_;
    std::map<std::string, data::charts::HistogramData> base_;  // per column, without selection (computed once)
    QComboBox* columnBox_ = nullptr;
    QwtPlot* plot_ = nullptr;
    QwtPlotHistogram* all_ = nullptr;
    QwtPlotHistogram* sel_ = nullptr;
    QwtPlotZoneItem* rubber_ = nullptr;
    bool dragging_ = false;
    double dragFrom_ = 0;
};

}  // namespace eda::ui
