#pragma once

#include <map>
#include <vector>

#include "data/charts/EventMarkers.h"
#include "ui/charts/ChartView.h"

class QComboBox;
class QTimer;
class QToolButton;
class QLabel;
class QwtPlotCurve;
class QwtPlotMarker;
class QwtPlotZoneItem;

namespace eda::ui {

class EnvelopeItem;
class EventItem;

// Time-series explorer (Phase V a): stacked plots on one shared time axis; per series the mean
// line inside the min/max band of each bucket (DuckDB envelope, one bucket per pixel). Wheel =
// zoom around the cursor, drag = pan, Shift+drag = select a time range (linked selection),
// crosshair synced across plots; the overview strip below shows the whole range and the window
// (click or drag it to move). Each zoom/pan re-aggregates in a job (debounced, stale results dropped).
// Events… marks the events of any dataset: a line per moment, a band per period, dotted when the
// series has no row for it; hover = the details (v1.1c).
class TimeSeriesExplorer : public ChartView {
    Q_OBJECT
public:
    TimeSeriesExplorer(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent = nullptr);

    void reload() override;
    void restyle() override;
    QStringList seriesNames() const override;
    // Programmatic navigation (tests, perf gate): epoch seconds.
    void setRange(double t0, double t1);
    std::pair<double, double> range() const { return {t0_, t1_}; }
    std::pair<double, double> fullRange() const { return {full0_, full1_}; }
    void setSeries(const std::vector<std::string>& columns);
    const std::vector<std::string>& series() const { return columns_; }
    int plotCount() const { return int(plots_.size()); }
    bool hasData() const { return !data_.series.empty(); }
    // True once both summary levels exist for every shown series (zoom/pan then never scan the rows).
    bool summariesReady() const;
    const data::charts::TimeSeriesData& data() const { return data_; }
    // Events from the table `name` (spec without a relation = none).
    void setEvents(const data::charts::EventSpec& spec, const QString& name);
    const data::charts::EventMarkers& events() const { return events_; }
    QString eventCaption() const;
    // The events within `tolerance` seconds of `t`, or lasting at `t` (rich text; empty = none).
    QString eventTooltip(double t, double tolerance) const;

signals:
    // v1.4 S1: Trends… opens the first shown series as a line chart with the trend tools
    void trendsRequested(const QString& timeColumn, const QString& column);

protected:
    QwtPlot* exportPlot() const override { return plots_.empty() ? nullptr : plots_.front(); }
    std::vector<QwtPlot*> formatPlots() const override { return {plots_.begin(), plots_.end()}; }
    QWidget* exportWidget() const override { return plotArea_; }
    bool writeCsv(QTextStream& out) const override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    struct PlotItems {
        EnvelopeItem* band = nullptr;
        EventItem* events = nullptr;
        QwtPlotCurve* mean = nullptr;
        QwtPlotMarker* cross = nullptr;
        QwtPlotZoneItem* sel = nullptr;
    };
    void rebuildPlots();
    void applyData();
    void applyAxes();
    void applySelection();
    void requery();
    void loadOverview();
    void buildPyramids();
    void matchEvents();   // joins the events to the rows shown (once per spec, group and series)
    void queryEvents();   // reads the events of the visible range
    void applyEvents();
    std::string pyramidKey(const std::string& column) const;
    QwtPlot* plotOf(QObject* canvas) const;

    std::string timeColumn_;
    std::string entityColumn_;
    std::vector<std::string> columns_;
    double full0_ = 0, full1_ = 0, t0_ = 0, t1_ = 0;
    data::charts::TimeSeriesData data_, overview_;
    std::map<std::string, data::charts::Pyramid> pyramids_;  // per column|entity, built once
    bool buildingPyramids_ = false;
    // v1.5 Z3: a big table opens from its summaries: one scan builds them, then the view and the overview strip
    // are read from them (instead of two more scans of all rows)
    bool waitForSummaries_ = false;
    data::charts::EventSpec eventSpec_;
    QString eventName_;
    data::charts::EventMatches eventMatches_;  // no table = none, or not matched yet
    data::charts::EventMarkers events_;
    int eventGeneration_ = 0;  // results of older settings are dropped
    QLabel* eventCaption_ = nullptr;
    QWidget* plotArea_ = nullptr;
    std::vector<QwtPlot*> plots_;
    std::vector<PlotItems> items_;
    QwtPlot* overviewPlot_ = nullptr;
    QwtPlotCurve* overviewCurve_ = nullptr;
    QwtPlotZoneItem* overviewWindow_ = nullptr;
    QComboBox* entity_ = nullptr;
    QToolButton* seriesBtn_ = nullptr;
    QTimer* debounce_ = nullptr;
    // drag state
    enum class Drag { None, Pan, Brush, Overview } drag_ = Drag::None;
    double dragX0_ = 0, dragT0_ = 0, dragT1_ = 0;
};

}  // namespace eda::ui
