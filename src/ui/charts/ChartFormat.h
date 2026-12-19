#pragma once
// v1.1 F: the format of one gallery chart (the Format pane): title, axes, grid, legend, data labels,
// shading, reference lines, trend line, series, background and border. Everything left at its default
// follows the theme and the plot style. Saved with the chart in the project (JSON); unknown or
// out-of-range values fall back to the default, so a damaged file never breaks a chart.

#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QString>

#include <map>
#include <optional>
#include <set>
#include <vector>

namespace eda::ui {

struct ChartFormat {
    // title and subtitle (an empty title: the chart's own)
    QString title, subtitle;
    QString titleFamily;  // empty: the plot style's font
    int titlePt = 0;      // 0: the plot style's size
    enum class Align { Left, Center, Right } titleAlign = Align::Left;

    // axes
    QString xTitle, yTitle, y2Title;
    std::optional<double> yMin, yMax;  // nullopt: automatic
    bool yLog = false;                 // positive values only; others are left out of the scale
    enum class Number { Auto, Thousands, Fixed, Percent, SI } number = Number::Auto;
    int decimals = 1;                  // Fixed, Thousands, Percent and SI
    QString dateFormat;                // a Qt date format for time categories; empty: as the bucket says
    int xLabelAngle = 0;               // 0, 45 or 90
    bool secondAxis = true;            // combo: the line on its own right axis (off: shares the left one)

    // gridlines
    bool gridXMajor = false, gridYMajor = true, gridXMinor = false, gridYMinor = false;
    QColor gridColor;                  // invalid: the theme's border colour
    double gridWidth = 1.0;
    enum class Dash { Solid, Dash, Dot } gridDash = Dash::Dot;
    double gridOpacity = 1.0;

    // legend (drawn in the chart, so exports and the report show it)
    bool legend = true;
    enum class LegendAt { Top, Right, Bottom, Left, Inside } legendAt = LegendAt::Top;
    std::set<QString> hidden;          // series hidden by a click on the legend

    // data labels (on/off is the chart's Options > Data labels)
    enum class LabelAt { Outside, Inside, Center } labelAt = LabelAt::Outside;
    int labelTop = 0;                  // 0: every mark; N: only the N largest

    // shading
    double fillOpacity = -1;           // area fill 0..1; -1: automatic
    bool gradient = false;             // the fill fades out towards the axis
    enum class Band { None, MinMax, P10P90 } band = Band::None;  // around a line, from the rows of each point
    bool trendBand = false;            // 95 % confidence band of a linear trend
    struct Threshold {
        double value = 0;
        bool above = true;             // shade above (else below) the value
        QColor color;                  // invalid: the warning colour
        bool operator==(const Threshold&) const = default;
    };
    std::vector<Threshold> thresholds;
    struct XRange {
        QString from, to, label;       // category names as shown on the x axis
        bool operator==(const XRange&) const = default;
    };
    std::vector<XRange> xRanges;

    // reference lines
    struct RefLine {
        enum class Kind { Mean, Median, Constant, Target } kind = Kind::Mean;
        double value = 0;              // Constant and Target
        QString label;                 // empty: "mean 12.3", "target 50"...
        bool operator==(const RefLine&) const = default;
    };
    std::vector<RefLine> refLines;

    // trend line (of the first series), with R² in the legend
    enum class Trend { None, Linear, Loess } trend = Trend::None;

    // v1.4 S1: trend tools of line and area charts (data/charts/Trends.h), on the first series
    int movingAverage = 0;             // points in the window; 0: off
    enum class Values { AsIs, PercentChange, Cumulative } values = Values::AsIs;
    enum class Compare { None, Previous, Season } compare = Compare::None;  // the earlier period as a faint line
    bool expectedRange = false;        // mean ± 2 sd of the 12 points before each point
    bool changePoints = false;         // shifts in the mean, marked on the x axis

    // series
    struct Series {
        QColor color;                  // invalid: the palette
        double width = 0;              // 0: the plot style's line width
        Dash dash = Dash::Solid;
        enum class Marker { Circle, Square, Diamond, Triangle, None } marker = Marker::Circle;
        double markerSize = 0;         // 0: the plot style's point size
        bool operator==(const Series&) const = default;
    };
    std::map<int, Series> series;
    double barRadius = 2;              // px

    // background and border
    QColor plotBackground;             // invalid: the plot style's background
    bool border = false;               // a thin border around the chart
    double cornerRadius = 0;           // px, of the background and the border

    bool operator==(const ChartFormat&) const = default;
    bool isDefault() const { return *this == ChartFormat{}; }
};

QJsonObject toJson(const ChartFormat& f);  // only what differs from the default
ChartFormat chartFormatFromJson(const QJsonObject& o);

// Numbers on axes and labels as the format says (Auto: as the chart did before the Format pane).
QString formatNumber(const ChartFormat& f, double v);

// The saved state of the gallery charts of the open project (format and display options), per chart
// key (GalleryChart::formatKey). A chart with a saved state opens with it.
class ChartFormats : public QObject {
    Q_OBJECT
public:
    static ChartFormats& instance();
    std::optional<QJsonObject> get(const QString& key) const;
    void set(const QString& key, const QJsonObject& state);  // an empty object removes it
    std::string json() const;                                // for the project ("" when there is none)
    void load(const std::string& json);                      // broken text: nothing (reported by the caller)
    std::size_t size() const { return states_.size(); }

signals:
    void edited();  // save the project's part

private:
    std::map<QString, QJsonObject> states_;
};

}  // namespace eda::ui
