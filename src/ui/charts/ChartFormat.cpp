#include "ui/charts/ChartFormat.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace eda::ui {

namespace {
template <typename E>
using Names = std::initializer_list<std::pair<E, const char*>>;

const Names<ChartFormat::Align> kAlign = {{ChartFormat::Align::Left, "left"}, {ChartFormat::Align::Center, "center"}, {ChartFormat::Align::Right, "right"}};
const Names<ChartFormat::Number> kNumber = {{ChartFormat::Number::Auto, "auto"},       {ChartFormat::Number::Thousands, "thousands"},
                                            {ChartFormat::Number::Fixed, "fixed"},     {ChartFormat::Number::Percent, "percent"},
                                            {ChartFormat::Number::SI, "si"}};
const Names<ChartFormat::Dash> kDash = {{ChartFormat::Dash::Solid, "solid"}, {ChartFormat::Dash::Dash, "dash"}, {ChartFormat::Dash::Dot, "dot"}};
const Names<ChartFormat::LegendAt> kLegend = {{ChartFormat::LegendAt::Top, "top"},       {ChartFormat::LegendAt::Right, "right"},
                                              {ChartFormat::LegendAt::Bottom, "bottom"}, {ChartFormat::LegendAt::Left, "left"},
                                              {ChartFormat::LegendAt::Inside, "inside"}};
const Names<ChartFormat::LabelAt> kLabel = {{ChartFormat::LabelAt::Outside, "outside"}, {ChartFormat::LabelAt::Inside, "inside"}, {ChartFormat::LabelAt::Center, "center"}};
const Names<ChartFormat::Band> kBand = {{ChartFormat::Band::None, "none"}, {ChartFormat::Band::MinMax, "minmax"}, {ChartFormat::Band::P10P90, "p10p90"}};
const Names<ChartFormat::RefLine::Kind> kRef = {{ChartFormat::RefLine::Kind::Mean, "mean"},
                                                {ChartFormat::RefLine::Kind::Median, "median"},
                                                {ChartFormat::RefLine::Kind::Constant, "constant"},
                                                {ChartFormat::RefLine::Kind::Target, "target"}};
const Names<ChartFormat::Trend> kTrend = {{ChartFormat::Trend::None, "none"}, {ChartFormat::Trend::Linear, "linear"}, {ChartFormat::Trend::Loess, "loess"}};
const Names<ChartFormat::Values> kValues = {{ChartFormat::Values::AsIs, "as_is"}, {ChartFormat::Values::PercentChange, "percent_change"},
                                            {ChartFormat::Values::Cumulative, "cumulative"}};
const Names<ChartFormat::Compare> kCompare = {{ChartFormat::Compare::None, "none"}, {ChartFormat::Compare::Previous, "previous"},
                                              {ChartFormat::Compare::Season, "season"}};
const Names<ChartFormat::Series::Marker> kMarker = {{ChartFormat::Series::Marker::Circle, "circle"},
                                                    {ChartFormat::Series::Marker::Square, "square"},
                                                    {ChartFormat::Series::Marker::Diamond, "diamond"},
                                                    {ChartFormat::Series::Marker::Triangle, "triangle"},
                                                    {ChartFormat::Series::Marker::None, "none"}};

template <typename E>
QString nameOf(Names<E> names, E v) {
    for (const auto& [e, n] : names)
        if (e == v) return QString::fromLatin1(n);
    return {};
}
template <typename E>
E enumOf(Names<E> names, const QJsonValue& v, E fallback) {
    const QString s = v.toString();
    for (const auto& [e, n] : names)
        if (s == QLatin1String(n)) return e;
    return fallback;
}
double num(const QJsonValue& v, double fallback, double lo, double hi) {
    if (!v.isDouble() || !std::isfinite(v.toDouble())) return fallback;
    return std::clamp(v.toDouble(), lo, hi);
}
QString text(const QJsonValue& v, int max = 200) { return v.toString().left(max); }
QColor color(const QJsonValue& v) {
    const QColor c = QColor::fromString(v.toString());
    return c.isValid() ? c : QColor();
}
std::optional<double> finite(const QJsonValue& v) {
    if (v.isDouble() && std::isfinite(v.toDouble())) return v.toDouble();
    return std::nullopt;
}
}  // namespace

QJsonObject toJson(const ChartFormat& f) {
    const ChartFormat d;
    QJsonObject o;
    const auto put = [&](const char* key, const auto& value, const auto& def, const QJsonValue& json) {
        if (!(value == def)) o.insert(QLatin1String(key), json);
    };
    put("title", f.title, d.title, f.title);
    put("subtitle", f.subtitle, d.subtitle, f.subtitle);
    put("title_font", f.titleFamily, d.titleFamily, f.titleFamily);
    put("title_pt", f.titlePt, d.titlePt, f.titlePt);
    put("title_align", f.titleAlign, d.titleAlign, nameOf(kAlign, f.titleAlign));
    put("x_title", f.xTitle, d.xTitle, f.xTitle);
    put("y_title", f.yTitle, d.yTitle, f.yTitle);
    put("y2_title", f.y2Title, d.y2Title, f.y2Title);
    if (f.yMin) o.insert("y_min", *f.yMin);
    if (f.yMax) o.insert("y_max", *f.yMax);
    put("y_log", f.yLog, d.yLog, f.yLog);
    put("number", f.number, d.number, nameOf(kNumber, f.number));
    put("decimals", f.decimals, d.decimals, f.decimals);
    put("date_format", f.dateFormat, d.dateFormat, f.dateFormat);
    put("x_label_angle", f.xLabelAngle, d.xLabelAngle, f.xLabelAngle);
    put("second_axis", f.secondAxis, d.secondAxis, f.secondAxis);
    put("grid_x", f.gridXMajor, d.gridXMajor, f.gridXMajor);
    put("grid_y", f.gridYMajor, d.gridYMajor, f.gridYMajor);
    put("grid_x_minor", f.gridXMinor, d.gridXMinor, f.gridXMinor);
    put("grid_y_minor", f.gridYMinor, d.gridYMinor, f.gridYMinor);
    if (f.gridColor.isValid()) o.insert("grid_color", f.gridColor.name(QColor::HexArgb));
    put("grid_width", f.gridWidth, d.gridWidth, f.gridWidth);
    put("grid_dash", f.gridDash, d.gridDash, nameOf(kDash, f.gridDash));
    put("grid_opacity", f.gridOpacity, d.gridOpacity, f.gridOpacity);
    put("legend", f.legend, d.legend, f.legend);
    put("legend_at", f.legendAt, d.legendAt, nameOf(kLegend, f.legendAt));
    if (!f.hidden.empty()) {
        QJsonArray a;
        for (const QString& s : f.hidden) a.append(s);
        o.insert("hidden", a);
    }
    put("label_at", f.labelAt, d.labelAt, nameOf(kLabel, f.labelAt));
    put("label_top", f.labelTop, d.labelTop, f.labelTop);
    put("fill_opacity", f.fillOpacity, d.fillOpacity, f.fillOpacity);
    put("gradient", f.gradient, d.gradient, f.gradient);
    put("band", f.band, d.band, nameOf(kBand, f.band));
    put("trend_band", f.trendBand, d.trendBand, f.trendBand);
    if (!f.thresholds.empty()) {
        QJsonArray a;
        for (const auto& t : f.thresholds) {
            QJsonObject j{{"value", t.value}, {"above", t.above}};
            if (t.color.isValid()) j.insert("color", t.color.name(QColor::HexArgb));
            a.append(j);
        }
        o.insert("thresholds", a);
    }
    if (!f.xRanges.empty()) {
        QJsonArray a;
        for (const auto& r : f.xRanges) a.append(QJsonObject{{"from", r.from}, {"to", r.to}, {"label", r.label}});
        o.insert("x_ranges", a);
    }
    if (!f.refLines.empty()) {
        QJsonArray a;
        for (const auto& r : f.refLines) a.append(QJsonObject{{"kind", nameOf(kRef, r.kind)}, {"value", r.value}, {"label", r.label}});
        o.insert("ref_lines", a);
    }
    put("trend", f.trend, d.trend, nameOf(kTrend, f.trend));
    put("moving_average", f.movingAverage, d.movingAverage, f.movingAverage);
    put("values", f.values, d.values, nameOf(kValues, f.values));
    put("compare", f.compare, d.compare, nameOf(kCompare, f.compare));
    put("expected_range", f.expectedRange, d.expectedRange, f.expectedRange);
    put("change_points", f.changePoints, d.changePoints, f.changePoints);
    if (!f.series.empty()) {
        QJsonObject s;
        for (const auto& [i, x] : f.series) {
            QJsonObject j;
            if (x.color.isValid()) j.insert("color", x.color.name(QColor::HexArgb));
            if (x.width > 0) j.insert("width", x.width);
            if (x.dash != ChartFormat::Dash::Solid) j.insert("dash", nameOf(kDash, x.dash));
            if (x.marker != ChartFormat::Series::Marker::Circle) j.insert("marker", nameOf(kMarker, x.marker));
            if (x.markerSize > 0) j.insert("marker_size", x.markerSize);
            s.insert(QString::number(i), j);
        }
        o.insert("series", s);
    }
    put("bar_radius", f.barRadius, d.barRadius, f.barRadius);
    if (f.plotBackground.isValid()) o.insert("plot_background", f.plotBackground.name(QColor::HexArgb));
    put("border", f.border, d.border, f.border);
    put("corner_radius", f.cornerRadius, d.cornerRadius, f.cornerRadius);
    return o;
}

ChartFormat chartFormatFromJson(const QJsonObject& o) {
    ChartFormat f;
    f.title = text(o["title"]);
    f.subtitle = text(o["subtitle"]);
    f.titleFamily = text(o["title_font"], 80);
    f.titlePt = int(num(o["title_pt"], 0, 0, 48));
    f.titleAlign = enumOf(kAlign, o["title_align"], f.titleAlign);
    f.xTitle = text(o["x_title"]);
    f.yTitle = text(o["y_title"]);
    f.y2Title = text(o["y2_title"]);
    f.yMin = finite(o["y_min"]);
    f.yMax = finite(o["y_max"]);
    if (f.yMin && f.yMax && !(*f.yMax > *f.yMin)) f.yMin = f.yMax = std::nullopt;  // an empty range: automatic
    f.yLog = o["y_log"].toBool(false);
    f.number = enumOf(kNumber, o["number"], f.number);
    f.decimals = int(num(o["decimals"], f.decimals, 0, 6));
    f.dateFormat = text(o["date_format"], 40);
    const int angle = int(num(o["x_label_angle"], 0, 0, 90));
    f.xLabelAngle = angle >= 68 ? 90 : angle >= 23 ? 45 : 0;
    f.secondAxis = o["second_axis"].toBool(true);
    f.gridXMajor = o["grid_x"].toBool(false);
    f.gridYMajor = o["grid_y"].toBool(true);
    f.gridXMinor = o["grid_x_minor"].toBool(false);
    f.gridYMinor = o["grid_y_minor"].toBool(false);
    f.gridColor = color(o["grid_color"]);
    f.gridWidth = num(o["grid_width"], f.gridWidth, 0.5, 4);
    f.gridDash = enumOf(kDash, o["grid_dash"], f.gridDash);
    f.gridOpacity = num(o["grid_opacity"], f.gridOpacity, 0.1, 1);
    f.legend = o["legend"].toBool(true);
    f.legendAt = enumOf(kLegend, o["legend_at"], f.legendAt);
    for (const auto& v : o["hidden"].toArray())
        if (v.isString() && f.hidden.size() < 64) f.hidden.insert(text(v));
    f.labelAt = enumOf(kLabel, o["label_at"], f.labelAt);
    f.labelTop = int(num(o["label_top"], 0, 0, 100));
    f.fillOpacity = o["fill_opacity"].isDouble() && o["fill_opacity"].toDouble() < 0 ? -1 : num(o["fill_opacity"], -1, 0, 1);
    f.gradient = o["gradient"].toBool(false);
    f.band = enumOf(kBand, o["band"], f.band);
    f.trendBand = o["trend_band"].toBool(false);
    for (const auto& v : o["thresholds"].toArray()) {
        const QJsonObject j = v.toObject();
        if (!finite(j["value"]) || f.thresholds.size() >= 8) continue;
        f.thresholds.push_back({j["value"].toDouble(), j["above"].toBool(true), color(j["color"])});
    }
    for (const auto& v : o["x_ranges"].toArray()) {
        const QJsonObject j = v.toObject();
        if (text(j["from"]).isEmpty() || f.xRanges.size() >= 8) continue;
        f.xRanges.push_back({text(j["from"]), text(j["to"]), text(j["label"])});
    }
    for (const auto& v : o["ref_lines"].toArray()) {
        const QJsonObject j = v.toObject();
        if (f.refLines.size() >= 8) break;
        ChartFormat::RefLine r;
        r.kind = enumOf(kRef, j["kind"], r.kind);
        r.value = finite(j["value"]).value_or(0);
        r.label = text(j["label"]);
        f.refLines.push_back(r);
    }
    f.trend = enumOf(kTrend, o["trend"], f.trend);
    f.movingAverage = std::clamp(o["moving_average"].toInt(0), 0, 365);
    f.values = enumOf(kValues, o["values"], f.values);
    f.compare = enumOf(kCompare, o["compare"], f.compare);
    f.expectedRange = o["expected_range"].toBool(false);
    f.changePoints = o["change_points"].toBool(false);
    const QJsonObject s = o["series"].toObject();
    for (auto it = s.begin(); it != s.end(); ++it) {
        bool ok = false;
        const int i = it.key().toInt(&ok);
        if (!ok || i < 0 || i > 63) continue;
        const QJsonObject j = it.value().toObject();
        ChartFormat::Series x;
        x.color = color(j["color"]);
        x.width = num(j["width"], 0, 0, 8);
        x.dash = enumOf(kDash, j["dash"], ChartFormat::Dash::Solid);
        x.marker = enumOf(kMarker, j["marker"], x.marker);
        x.markerSize = num(j["marker_size"], 0, 0, 16);
        if (!(x == ChartFormat::Series{})) f.series[i] = x;
    }
    f.barRadius = num(o["bar_radius"], f.barRadius, 0, 16);
    f.plotBackground = color(o["plot_background"]);
    f.border = o["border"].toBool(false);
    f.cornerRadius = num(o["corner_radius"], 0, 0, 24);
    return f;
}

QString formatNumber(const ChartFormat& f, double v) {
    if (std::isnan(v)) return QStringLiteral("–");
    const QLocale loc;
    const double a = std::fabs(v);
    switch (f.number) {
        case ChartFormat::Number::Auto:
            if (a >= 1e15 || (a > 0 && a < 1e-4)) return loc.toString(v, 'g', 4);
            return loc.toString(v, 'f', a >= 1000 || v == std::round(v) ? 0 : a >= 10 ? 1 : 2);
        case ChartFormat::Number::Thousands: return loc.toString(v, 'f', f.decimals);
        case ChartFormat::Number::Fixed: {
            QLocale plain = loc;
            plain.setNumberOptions(QLocale::OmitGroupSeparator);
            return plain.toString(v, 'f', f.decimals);
        }
        case ChartFormat::Number::Percent: return loc.toString(100.0 * v, 'f', f.decimals) + QStringLiteral(" %");
        case ChartFormat::Number::SI: {
            static const std::pair<double, const char*> units[] = {{1e12, "T"}, {1e9, "G"}, {1e6, "M"}, {1e3, "k"}};
            for (const auto& [scale, unit] : units)
                if (a >= scale) return loc.toString(v / scale, 'f', f.decimals) + QLatin1String(unit);
            return loc.toString(v, 'f', a == std::round(a) ? 0 : f.decimals);
        }
    }
    return loc.toString(v);
}

ChartFormats& ChartFormats::instance() {
    static ChartFormats s;
    return s;
}

std::optional<QJsonObject> ChartFormats::get(const QString& key) const {
    const auto it = states_.find(key);
    if (it == states_.end()) return std::nullopt;
    return it->second;
}

void ChartFormats::set(const QString& key, const QJsonObject& state) {
    const auto it = states_.find(key);
    if (state.isEmpty()) {
        if (it == states_.end()) return;
        states_.erase(it);
    } else {
        if (it != states_.end() && it->second == state) return;
        states_[key] = state;
    }
    emit edited();
}

std::string ChartFormats::json() const {
    if (states_.empty()) return {};
    QJsonObject o;
    for (const auto& [k, v] : states_) o.insert(k, v);
    return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

void ChartFormats::load(const std::string& json) {
    states_.clear();
    const QJsonDocument d = QJsonDocument::fromJson(QByteArray::fromStdString(json));
    const QJsonObject o = d.object();
    for (auto it = o.begin(); it != o.end() && states_.size() < 500; ++it)
        if (it.value().isObject()) states_[it.key()] = it.value().toObject();
}

}  // namespace eda::ui
