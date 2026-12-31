#pragma once
// v1.1 C: the charts of the chart gallery (line, area, column/bar, pie, donut, rose, radar, bubble,
// waterfall, combo, KPI card), painted by us from one DuckDB aggregate table (data/charts/Gallery.h).
// They follow the theme, the palette and the plot style, have a tooltip per mark and export like every
// chart (PNG, SVG, the table as CSV). "Chart this" of the Assistant draws a fixed table the same way.

#include <QComboBox>
#include <QToolButton>

#include <limits>
#include <optional>
#include <vector>

#include "data/charts/Gallery.h"
#include "ui/charts/CategoryViews.h"
#include "ui/charts/ChartFormat.h"

class QVariantAnimation;

namespace eda::ui {

// How the table is drawn (the Format pane edits these; saved with the chart).
struct GalleryDisplay {
    enum class Stack { None, Stacked, Percent } stack = Stack::None;
    bool horizontal = false;  // column/bar: bars along x
    bool markers = true;      // line/area: a dot per point
    enum class Curve { Straight, Step, Smooth } curve = Curve::Straight;  // display only
    bool labels = false;      // data labels next to the marks
    bool percent = false;     // rose: share of rows instead of rows
    int rings = 4;            // rose and radar: rings with their labels
    int pieTop = 8;           // pie/donut: slices before "Other"
    std::string drillTo;      // v1.1 I: a double-clicked category drills down to this column ("" = none)
    bool operator==(const GalleryDisplay&) const = default;
};
QJsonObject toJson(const GalleryDisplay& d);
GalleryDisplay galleryDisplayFromJson(const QJsonObject& o);

class GalleryChart : public PaintedChart {
    Q_OBJECT
signals:
    void kindSwitchRequested(const data::charts::GallerySpec& spec);

public:
    GalleryChart(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, data::charts::GallerySpec spec,
                 QWidget* parent = nullptr);
    // A fixed table (the Assistant's "Chart this"): drawn as it is, never queried.
    GalleryChart(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, data::charts::GallerySpec spec,
                 data::charts::GalleryTable table, const QString& title, QWidget* parent = nullptr);

    void reload() override;
    QString title() const override;
    QString tooltipAt(const QPointF& pos) const override;
    QStringList seriesNames() const override;

    const data::charts::GallerySpec& spec() const { return spec_; }
    void setSpec(const data::charts::GallerySpec& spec);  // reloads
    const GalleryDisplay& display() const { return display_; }
    void setDisplay(const GalleryDisplay& d);             // repaints
    const data::charts::GalleryTable& table() const { return table_; }
    bool isFixed() const { return fixed_; }
    // In the chart, under the title: what to watch out for (more than 8 slices, negative values...).
    QString warning() const;
    // v1.1 F: the Format pane's settings; saved with the chart (ChartFormats, under formatKey) and used by exports
    const ChartFormat& format() const override { return format_; }
    void setFormat(const ChartFormat& f) override;  // repaints; a new band queries again
    QString formatKind() const override { return QStringLiteral("gallery:") + QString::fromLatin1(data::charts::galleryKindId(spec_.kind)); }
    FormatScope formatScope() const override { return FormatScope::Gallery; }
    QString formatKey() const;             // dataset, kind and columns
    QString categoryText(std::size_t category) const;  // as the x axis shows it (Format's date format for times)
    struct Trend {                         // the trend line of the first series, per category (NaN: none)
        std::vector<double> fit, lo, hi;   // lo/hi: 95 % confidence band (linear)
        double r2 = std::numeric_limits<double>::quiet_NaN();
        double slope = std::numeric_limits<double>::quiet_NaN();  // linear: change per category (one time bucket)
    };
    const Trend& trend() const { return trend_; }
    // v1.4 S1: the trend tools (Trends menu; line and area charts of times or numbers). view() is the table as
    // drawn: the values as the tools say (% change, cumulative) and the extra lines (moving average, the
    // earlier period); the expected range is its band. changePoints(): categories where a new level starts.
    bool hasTrendTools() const;
    const data::charts::GalleryTable& view() const { return view_; }
    const std::vector<std::size_t>& changePoints() const { return changePts_; }
    int seasonLength() const;  // of the time bucket (0: none)
    void showDecomposition();   // the trend / seasonal / remainder panels of the first series
    // v1.4 S1: the chart type box (the page that shows the chart turns it on): kinds that draw the same columns.
    // Picking one keeps the columns and the format (copied to the new kind's key) and asks for a replacement.
    static std::vector<data::charts::GalleryKind> switchableKinds(const data::charts::GallerySpec& spec, const data::DatasetInfo& ds);
    static QString formatKeyFor(const data::DatasetInfo& ds, const data::charts::GallerySpec& spec);
    void setKindSwitchable(bool on);
    QComboBox* typeBox() const { return type_; }
    // v1.1 A5: "Assistant made: …" over the chart's controls (the controls change the spec)
    void setAssistantNote(const QString& text);
    QString assistantNote() const;

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return !table_.categories.empty() || spec_.kind == data::charts::GalleryKind::Kpi; }
    bool writeCsv(QTextStream& out) const override;
    void clicked(const QPointF& pos) override;  // a legend entry: hide or show its series
    void hovered(const QPointF& pos) override;  // the crosshair follows the mouse
    void doubleClicked(const QPointF& pos) override;  // drills down into the category
    void dragged(double dx) override;                  // pans a zoomed chart
    void dragEnded() override;
    bool wheeled(const QPointF& pos, int delta) override;  // zooms line and area charts of times or numbers
    bool stepMark(int dir, bool leaveAtEnd) override;
    void activateMark() override;
    void focusLeft() override;

public:
    void settle() override;   // the entry animation jumps to its end (exports, the report)
    void restyle() override;  // the legend swatches follow the new colours
    double entryProgress() const { return grow_; }
    int hoverCategory() const { return hoverCat_; }  // the crosshair's category, -1: none
    // v1.1 I drill down: dates go year > quarter > month > day (> hour), names to display().drillTo.
    bool canDrill() const;
    void drillDown(std::size_t category);
    void drillUp(std::size_t level = 0);  // back to that level (0: the top)
    std::size_t drillDepth() const { return drill_.size(); }
    QStringList breadcrumbs() const;      // the top, then each drilled value
    // v1.1 I zoom: the x window (times in epoch seconds) of a line or area chart; nullopt: everything
    bool canZoom() const;
    std::optional<std::pair<double, double>> zoom() const { return zoom_; }
    void setZoom(std::optional<std::pair<double, double>> window);  // queries again
    void zoomAt(std::size_t category, double factor);                // factor < 1: in
    int focusedMark() const { return focusMark_; }  // the category the keyboard is on, -1: none
    QColor legendColor(std::size_t i) const { return i < legendItems_.size() ? legendItems_[i].color : QColor(); }
    QStringList legendNames() const {
        QStringList n;
        for (const auto& item : legendItems_) n << item.name;
        return n;
    }

protected:

private:
    struct LegendItem {
        QString name;
        QColor color;
        int series = -1;  // >= 0: a click hides or shows it
        bool band = false;  // drawn as a band, not a square
    };
    QString fmtNum(double v) const;
    double tickRoom(const QFontMetricsF& fm, const std::vector<double>& ticks) const;
    QColor seriesColor(int i) const;
    bool shown(std::size_t series) const;
    QPen gridPen(bool minor) const;
    QRectF paintLegend(QPainter& p, QRectF area);
    void computeTrend();
    void applyTrendTools();
    void buildTrendsMenu();
    void saveState();
    data::charts::Filter queryFilter() const;  // the shared selection without this chart's own picked categories
    QString pickValue(std::size_t category) const;  // the value a category stands for in the selection
    bool dimmed(std::size_t category) const;        // other categories are picked
    void selectionChanged();
    void fillShape(QPainter& p, const QPainterPath& path, int series, const QColor& c) const;
    void startEntry();
    void buildControls();
    void buildOptions();
    void applySpecToControls();
    void paintCartesian(QPainter& p, const QRectF& area);
    void paintPie(QPainter& p, const QRectF& area);
    void paintRose(QPainter& p, const QRectF& area);
    void paintRadar(QPainter& p, const QRectF& area);
    void paintBubble(QPainter& p, const QRectF& area);
    void paintWaterfall(QPainter& p, const QRectF& area);
    void paintKpi(QPainter& p, const QRectF& area);
    void paintTreemap(QPainter& p, const QRectF& area);
    void paintFunnel(QPainter& p, const QRectF& area);
    void paintSlope(QPainter& p, const QRectF& area);
    void updateLegend();
    ChartFormat format_;
    std::vector<LegendItem> legendItems_;
    std::vector<std::pair<QRectF, int>> legendHits_;
    Trend trend_;
    data::charts::GalleryTable view_;
    std::vector<int> overlay_;              // per view_ series: 0 data, 1 moving average, 2 earlier period
    std::vector<std::size_t> changePts_;
    QToolButton* trends_ = nullptr;
    QComboBox* type_ = nullptr;
    QVariantAnimation* entry_ = nullptr;
    double grow_ = 1.0;  // entry animation 0..1
    bool entered_ = false;
    std::string lastWhere_;               // the filter of the last query (a pick on this chart does not query again)
    std::vector<std::string> picked_;     // this chart's picked categories (highlighted)
    int hoverCat_ = -1;                   // the category under the mouse (crosshair), -1: none

    data::charts::GallerySpec spec_;
    GalleryDisplay display_;
    data::charts::GalleryTable table_;
    bool fixed_ = false;
    QString fixedTitle_;
    QComboBox* x_ = nullptr;
    QComboBox* measure_ = nullptr;
    QComboBox* agg_ = nullptr;
    QComboBox* split_ = nullptr;
    QComboBox* extra_ = nullptr;  // bubble: y and size come from measures 2 and 3; rose: the value column
    bool building_ = false;
    QLabel* note_ = nullptr;
    struct Drill {                      // one step down: where it came from and the value it keeps
        std::string x, bucket;
        QString label;
        data::charts::ValueSet keep;
    };
    std::vector<Drill> drill_;
    QWidget* crumbs_ = nullptr;
    int focusMark_ = -1;
    void pickCategory(std::size_t c);
    std::vector<int> markOrder() const;  // the categories that have marks, in order
    std::optional<std::pair<double, double>> zoom_;
    std::pair<double, double> full_{0, 0};  // the x extent without zoom
    QRectF plot_;                           // the last plot area (pixels to x units)
    double panDx_ = 0;
    class QPushButton* resetZoom_ = nullptr;
    void updateCrumbs();
    std::string finerBucket() const;    // "" when there is none
    QToolButton* options_ = nullptr;
};

const char* galleryKindTitle(data::charts::GalleryKind k);  // "Line", "Pie"... (not translated here)

}  // namespace eda::ui
