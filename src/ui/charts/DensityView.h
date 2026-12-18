#pragma once

#include <array>
#include <optional>

#include <map>

#include "ui/charts/ChartView.h"

class QComboBox;
class QwtPlotZoneItem;

namespace eda::ui {

class DensityItem;

// Scatter / density (Phase V c), e.g. the power curve: x and y are binned in DuckDB (120 x 80);
// each bin is coloured by its point count (log scale) or by the mean of a chosen colour column.
// Click a bin to select its rows (x and y ranges → linked selection, the grid shows them); drag a
// rectangle to select several bins. Bins holding currently selected rows are outlined.
class DensityView : public ChartView {
    Q_OBJECT
public:
    DensityView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& x = {},
                const std::string& y = {}, QWidget* parent = nullptr);

    void reload() override;
    void setAxes(const std::string& x, const std::string& y);
    void setColorColumn(const std::string& c);  // "" = colour by count
    const std::string& colorColumn() const { return color_; }
    const data::charts::DensityData& data() const { return data_; }
    // Selects the bin at (ix, iy) as a click would.
    void selectBin(int ix, int iy);
    std::pair<std::string, std::string> axes() const { return {x_, y_}; }
    // v1.1 I zoom: the window x0, x1, y0, y1 the bins cover (nullopt: all rows); the wheel zooms, Ctrl+drag pans
    using Window = std::array<double, 4>;
    std::optional<Window> view() const { return view_; }
    void setView(std::optional<Window> w);
    void zoomAt(double x, double y, double factor);  // factor < 1: in
    QWidget* plotCanvas() const;                     // where the mouse and the wheel act
    QString title() const override { return tr("%1 vs %2").arg(QString::fromStdString(y_), QString::fromStdString(x_)); }

signals:
    void colorColumnChanged();

protected:
    QwtPlot* exportPlot() const override { return plot_; }
    bool writeCsv(QTextStream& out) const override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void updateLegend();
    std::string x_, y_, color_;
    data::charts::DensityData data_;
    std::map<std::string, data::charts::DensityData> base_;  // per x|y|colour, without selection
    QComboBox* xBox_ = nullptr;
    QComboBox* yBox_ = nullptr;
    QComboBox* colorBox_ = nullptr;
    class QLabel* legend_ = nullptr;  // the categories of a text colour column
    QwtPlot* plot_ = nullptr;
    DensityItem* item_ = nullptr;
    QPointF press_;
    bool pressed_ = false;
    bool panning_ = false;
    std::optional<Window> view_;
    class QPushButton* resetView_ = nullptr;
};

}  // namespace eda::ui
