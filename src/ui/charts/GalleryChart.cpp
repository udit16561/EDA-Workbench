#include "ui/charts/GalleryChart.h"
#include "ui/charts/ChartStyles.h"

#include <QActionGroup>
#include <QDateTime>
#include <QJsonObject>
#include <QApplication>
#include <QHBoxLayout>
#include <QLinearGradient>
#include <QPushButton>
#include <QToolTip>
#include <QVariantAnimation>
#include <QLabel>
#include <QtMath>
#include <QMenu>
#include <QToolButton>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <limits>
#include <memory>

#include "core/SafeText.h"
#include "data/charts/ChartData.h"
#include "data/charts/Trends.h"
#include "ui/charts/DecompositionView.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {
namespace charts = data::charts;
using charts::GalleryKind;
using Display = GalleryDisplay;

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }
QString percent(double share) { return QLocale().toString(100.0 * share, 'f', 1) + QStringLiteral(" %"); }
QString csv(const std::string& s) { return qs(eda::csvText(s, true)); }
Qt::PenStyle penStyle(ChartFormat::Dash d) {
    return d == ChartFormat::Dash::Dash ? Qt::DashLine : d == ChartFormat::Dash::Dot ? Qt::DotLine : Qt::SolidLine;
}
void drawMarker(QPainter& p, ChartFormat::Series::Marker m, const QPointF& c, double r) {
    using M = ChartFormat::Series::Marker;
    switch (m) {
        case M::Circle: p.drawEllipse(c, r, r); break;
        case M::Square: p.drawRect(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r)); break;
        case M::Diamond: p.drawPolygon(QPolygonF{{c.x(), c.y() - r * 1.3}, {c.x() + r * 1.3, c.y()}, {c.x(), c.y() + r * 1.3}, {c.x() - r * 1.3, c.y()}}); break;
        case M::Triangle: p.drawPolygon(QPolygonF{{c.x(), c.y() - r * 1.3}, {c.x() + r * 1.2, c.y() + r}, {c.x() - r * 1.2, c.y() + r}}); break;
        case M::None: break;
    }
}

std::vector<double> niceTicks(double lo, double hi, int n) {
    std::vector<double> t;
    if (!(hi > lo)) return {lo};
    const double raw = (hi - lo) / std::max(1, n), mag = std::pow(10.0, std::floor(std::log10(raw)));
    double step = mag;
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (mag * m >= raw) {
            step = mag * m;
            break;
        }
    for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-9; v += step) t.push_back(std::fabs(v) < step * 1e-9 ? 0 : v);
    return t;
}
// lo/hi extended to nice ticks, always including 0 for bars and areas
std::pair<double, double> niceRange(double lo, double hi, bool zero) {
    if (zero) {
        lo = std::min(lo, 0.0);
        hi = std::max(hi, 0.0);
    }
    if (!(hi > lo)) hi = lo + 1;
    const auto t = niceTicks(lo, hi, 5);
    const double step = t.size() > 1 ? t[1] - t[0] : (hi - lo);
    return {std::floor(lo / step + 1e-9) * step, std::ceil(hi / step - 1e-9) * step};
}
}  // namespace

QJsonObject toJson(const GalleryDisplay& d) {
    return {{"stack", int(d.stack)}, {"horizontal", d.horizontal}, {"markers", d.markers}, {"curve", int(d.curve)},
            {"labels", d.labels},    {"percent", d.percent},       {"rings", d.rings},     {"pie_top", d.pieTop},
            {"drill_to", QString::fromStdString(d.drillTo)}};
}

GalleryDisplay galleryDisplayFromJson(const QJsonObject& o) {
    GalleryDisplay d;
    d.stack = Display::Stack(std::clamp(o["stack"].toInt(0), 0, 2));
    d.horizontal = o["horizontal"].toBool(false);
    d.markers = o["markers"].toBool(true);
    d.curve = Display::Curve(std::clamp(o["curve"].toInt(0), 0, 2));
    d.labels = o["labels"].toBool(false);
    d.percent = o["percent"].toBool(false);
    d.rings = std::clamp(o["rings"].toInt(4), 3, 5);
    const int top = o["pie_top"].toInt(8);
    d.pieTop = top == 5 || top == 12 ? top : 8;
    d.drillTo = o["drill_to"].toString().left(256).toStdString();
    return d;
}

const char* galleryKindTitle(GalleryKind k) {
    switch (k) {
        case GalleryKind::Line: return "Line";
        case GalleryKind::Area: return "Area";
        case GalleryKind::Column: return "Column";
        case GalleryKind::Pie: return "Pie";
        case GalleryKind::Donut: return "Donut";
        case GalleryKind::Rose: return "Rose chart";
        case GalleryKind::Radar: return "Radar";
        case GalleryKind::Bubble: return "Bubble";
        case GalleryKind::Waterfall: return "Waterfall";
        case GalleryKind::Combo: return "Combo";
        case GalleryKind::Kpi: return "KPI card";
        case GalleryKind::StepLine: return "Step line";
        case GalleryKind::RangeArea: return "Range area";
        case GalleryKind::Histogram: return "Histogram";
        case GalleryKind::Pareto: return "Pareto";
        case GalleryKind::Treemap: return "Treemap";
        case GalleryKind::Funnel: return "Funnel";
        case GalleryKind::Slope: return "Slope";
        case GalleryKind::DualLine: return "Dual-axis line";
    }
    return "Chart";
}

GalleryChart::GalleryChart(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, charts::GallerySpec spec, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, QString::fromLatin1(galleryKindTitle(spec.kind)).toUpper(), parent), spec_(std::move(spec)) {
    setObjectName(QStringLiteral("galleryChart"));
    setProperty("galleryKind", QString::fromLatin1(charts::galleryKindId(spec_.kind)));
    if (auto* style = findChild<QToolButton*>("chartStyle"))
        style->setToolTip(tr("Customize this chart: title, axes, grid, legend, labels, shading, lines, series, colours"));
    if (const auto saved = ChartFormats::instance().get(formatKey())) {  // v1.1 F: the chart as it was saved
        format_ = chartFormatFromJson((*saved)["format"].toObject());
        display_ = galleryDisplayFromJson((*saved)["display"].toObject());
    } else {
        display_.labels = look().labels;  // v1.1 T: the chart theme says whether new charts show their values
        if (const auto style = ChartStyles::instance().defaultFor(formatKind())) format_ = ChartStyles::lookOnly(*style);  // v1.4 S1
    }
    spec_.band = format_.band == ChartFormat::Band::MinMax ? "minmax" : format_.band == ChartFormat::Band::P10P90 ? "p10p90" : "";
    if (spec_.kind == GalleryKind::Pie || spec_.kind == GalleryKind::Donut) spec_.topN = display_.pieTop;
    buildControls();
    buildOptions();
    buildTrendsMenu();
    if (selection_) connect(selection_, &SelectionModel::changed, this, &GalleryChart::selectionChanged);
    reload();
}

GalleryChart::GalleryChart(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, charts::GallerySpec spec,
                           charts::GalleryTable table, const QString& title, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, QString::fromLatin1(galleryKindTitle(spec.kind)).toUpper(), parent),
      spec_(std::move(spec)), table_(std::move(table)), fixed_(true), fixedTitle_(title) {
    setObjectName(QStringLiteral("galleryChart"));
    setProperty("galleryKind", QString::fromLatin1(charts::galleryKindId(spec_.kind)));
    if (auto* style = findChild<QToolButton*>("chartStyle"))
        style->setToolTip(tr("Customize this chart: title, axes, grid, legend, labels, shading, lines, series, colours"));
    auto* source = new QLabel(tr("From the Assistant's answer"), this);
    source->setObjectName("gallerySource");  // v1.2 U1: Discover's cluster radar names its own source
    controls()->addWidget(source);
    display_.labels = look().labels;
    buildOptions();
    updateLegend();
    startEntry();
    refresh(table_.info);
}

void GalleryChart::buildControls() {
    building_ = true;
    const auto roles = rolesOf(services_, dataset_);
    std::vector<std::string> xs;  // names, times, numbers
    for (const auto& c : dataset_.columns) xs.push_back(c.name);
    const auto nums = numericColumns(false);
    auto box = [&](const QString& label, const char* name, const std::vector<std::string>& cols, const std::string& cur, const QString& none = {}) {
        QComboBox* b = columnBox(label, name, cols, cur, none);
        disconnect(b, &QComboBox::currentIndexChanged, nullptr, nullptr);
        connect(b, &QComboBox::currentIndexChanged, this, [this, nums] {
            if (building_) return;
            charts::GallerySpec s = spec_;
            s.x = columnOf(x_);
            s.measures.clear();
            if (measure_ && !columnOf(measure_).empty()) s.measures.push_back(columnOf(measure_));
            if (extra_ && spec_.kind != GalleryKind::Rose && !columnOf(extra_).empty()) {
                if (s.measures.empty()) s.measures.push_back(nums.empty() ? std::string() : nums.front());
                s.measures.push_back(columnOf(extra_));
            }
            if (extra_ && spec_.kind == GalleryKind::Rose) s.roseValue = columnOf(extra_);
            if (agg_) s.agg = agg_->currentData().toString().toStdString();
            if (split_) s.split = columnOf(split_);
            setSpec(s);
        });
        return b;
    };
    const QString xl = spec_.kind == GalleryKind::Rose ? tr("direction:") : spec_.kind == GalleryKind::Kpi ? tr("trend over:") : tr("x:");
    x_ = box(xl, "galleryX", spec_.kind == GalleryKind::Rose ? nums : xs, spec_.x, spec_.kind == GalleryKind::Kpi ? tr("(none)") : QString());
    if (spec_.kind != GalleryKind::Rose) {
        if (spec_.kind != GalleryKind::Radar)  // a radar's measures are chosen when it is added
            measure_ = box(tr("value:"), "galleryMeasure", nums, spec_.measures.empty() ? std::string() : spec_.measures[0], tr("number of rows"));
        agg_ = new QComboBox(this);
        agg_->setObjectName("galleryAgg");
        for (const auto& [id, name] : std::vector<std::pair<const char*, QString>>{
                 {"sum", tr("sum")}, {"avg", tr("average")}, {"min", tr("minimum")}, {"max", tr("maximum")}, {"median", tr("median")}, {"count", tr("count")}})
            agg_->addItem(name, QString::fromLatin1(id));
        agg_->setCurrentIndex(std::max(0, agg_->findData(qs(spec_.agg))));
        controls()->addWidget(agg_);
        connect(agg_, &QComboBox::currentIndexChanged, this, [this] {
            if (building_) return;
            charts::GallerySpec s = spec_;
            s.agg = agg_->currentData().toString().toStdString();
            setSpec(s);
        });
    }
    if (spec_.kind == GalleryKind::Line || spec_.kind == GalleryKind::Area || spec_.kind == GalleryKind::Column) {
        std::vector<std::string> cats = roles.categories;
        if (!roles.entity.empty()) cats.insert(cats.begin(), roles.entity);
        split_ = box(tr("split by:"), "gallerySplit", cats, spec_.split, tr("(none)"));
    }
    if (spec_.kind == GalleryKind::Combo || spec_.kind == GalleryKind::Bubble)
        extra_ = box(spec_.kind == GalleryKind::Combo ? tr("line:") : tr("y:"), "galleryExtra", nums, spec_.measures.size() > 1 ? spec_.measures[1] : std::string(), tr("(none)"));
    if (spec_.kind == GalleryKind::Rose) extra_ = box(tr("value:"), "galleryExtra", nums, spec_.roseValue, tr("(none: rows)"));
    building_ = false;
}

// v1.1 C: the display options of the kind (Options menu): stacking, orientation, sort, top N, markers,
// curve, data labels; rose sectors, share and rings. Display options repaint; sort, top N and sectors reload.
void GalleryChart::buildOptions() {
    using K = GalleryKind;
    const K k = spec_.kind;
    if (k == K::Kpi) return;
    options_ = new QToolButton(this);
    options_->setObjectName("galleryOptions");
    options_->setText(tr("Options"));
    options_->setPopupMode(QToolButton::InstantPopup);
    options_->setToolTip(tr("How this chart is drawn"));
    auto* menu = new QMenu(options_);
    auto radio = [&](const QString& title, const char* name, const std::vector<std::pair<QString, int>>& items, int current,
                     std::function<void(int)> apply) {
        menu->addSection(title);
        auto* group = new QActionGroup(menu);
        for (const auto& [label, value] : items) {
            QAction* a = menu->addAction(label);
            a->setObjectName(QStringLiteral("%1.%2").arg(QLatin1String(name)).arg(value));
            a->setCheckable(true);
            a->setChecked(value == current);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [apply, value] { apply(value); });
        }
    };
    auto check = [&](const QString& label, const char* name, bool on, std::function<void(bool)> apply) {
        QAction* a = menu->addAction(label);
        a->setObjectName(QLatin1String(name));
        a->setCheckable(true);
        a->setChecked(on);
        connect(a, &QAction::toggled, this, [apply](bool v) { apply(v); });
    };
    auto display = [this](const std::function<void(GalleryDisplay&)>& f) {
        GalleryDisplay d = display_;
        f(d);
        setDisplay(d);
    };
    auto respec = [this](const std::function<void(charts::GallerySpec&)>& f) {
        charts::GallerySpec s = spec_;
        f(s);
        setSpec(s);
    };
    if (k == K::Line || k == K::Area || k == K::Column)
        radio(tr("Series"), "galleryStack", {{tr("Side by side"), 0}, {tr("Stacked"), 1}, {tr("100 %"), 2}}, int(display_.stack),
              [display](int v) { display([v](GalleryDisplay& d) { d.stack = GalleryDisplay::Stack(v); }); });
    if (k == K::Column) {
        menu->addSeparator();
        check(tr("Horizontal bars"), "galleryHorizontal", display_.horizontal, [display](bool v) { display([v](GalleryDisplay& d) { d.horizontal = v; }); });
        if (!fixed_) {
            radio(tr("Order"), "gallerySort", {{tr("Largest first"), 0}, {tr("By name"), 1}}, spec_.sort == "name" ? 1 : 0,
                  [respec](int v) { respec([v](charts::GallerySpec& s) { s.sort = v ? "name" : "value"; }); });
            radio(tr("Categories"), "galleryTop", {{tr("Top 5 + Other"), 5}, {tr("Top 8 + Other"), 8}, {tr("Top 12 + Other"), 12}, {tr("Top 20 + Other"), 20}},
                  spec_.topN, [respec](int v) { respec([v](charts::GallerySpec& s) { s.topN = v; }); });
        }
    }
    if (k == K::Line || k == K::Area || k == K::Combo) {
        menu->addSeparator();
        check(tr("Markers"), "galleryMarkers", display_.markers, [display](bool v) { display([v](GalleryDisplay& d) { d.markers = v; }); });
        radio(tr("Line"), "galleryCurve", {{tr("Straight"), 0}, {tr("Stepped"), 1}, {tr("Smoothed"), 2}}, int(display_.curve),
              [display](int v) { display([v](GalleryDisplay& d) { d.curve = GalleryDisplay::Curve(v); }); });
    }
    if ((k == K::Pie || k == K::Donut) && !fixed_)
        radio(tr("Slices"), "galleryPieTop", {{tr("Top 5 + Other"), 5}, {tr("Top 8 + Other"), 8}, {tr("Top 12 + Other"), 12}}, display_.pieTop,
              [display](int v) { display([v](GalleryDisplay& d) { d.pieTop = v; }); });
    if (k == K::Rose) {
        if (!fixed_)
            radio(tr("Sectors"), "gallerySectors", {{tr("8"), 8}, {tr("12"), 12}, {tr("16"), 16}, {tr("36"), 36}}, spec_.sectors,
                  [respec](int v) { respec([v](charts::GallerySpec& s) { s.sectors = v; }); });
        radio(tr("Petals show"), "galleryRoseValue", {{tr("Rows"), 0}, {tr("Share of rows (%)"), 1}}, display_.percent ? 1 : 0,
              [display](int v) { display([v](GalleryDisplay& d) { d.percent = v == 1; }); });
    }
    if (k == K::Rose || k == K::Radar)
        radio(tr("Rings"), "galleryRings", {{tr("3"), 3}, {tr("4"), 4}, {tr("5"), 5}}, display_.rings,
              [display](int v) { display([v](GalleryDisplay& d) { d.rings = v; }); });
    if ((k == K::Column || k == K::Pie || k == K::Donut) && !fixed_) {  // v1.1 I: a category hierarchy
        std::vector<std::pair<QString, int>> items = {{tr("Nothing (no drill down)"), 0}};
        std::vector<std::string> names;
        for (const auto& c : dataset_.columns)
            if (c.type == "VARCHAR" || c.type == "BOOLEAN") {
                names.push_back(c.name);
                items.push_back({qs(c.name), static_cast<int>(names.size())});
            }
        if (!names.empty()) {
            int cur = 0;
            for (std::size_t i = 0; i < names.size(); ++i)
                if (names[i] == display_.drillTo) cur = static_cast<int>(i + 1);
            radio(tr("Double-click drills down to"), "galleryDrillTo", items, cur,
                  [display, names](int v) { display([&](GalleryDisplay& d) { d.drillTo = v > 0 ? names[static_cast<std::size_t>(v - 1)] : std::string(); }); });
        }
    }
    menu->addSeparator();
    check(tr("Data labels"), "galleryLabels", display_.labels, [display](bool v) { display([v](GalleryDisplay& d) { d.labels = v; }); });
    options_->setMenu(menu);
    controls()->addWidget(options_);
}

void GalleryChart::setAssistantNote(const QString& text) {
    if (!note_) {
        note_ = new QLabel(this);
        note_->setObjectName("assistantMade");
        note_->setWordWrap(true);
        controls()->addWidget(note_);
    }
    note_->setText(text);
}

QString GalleryChart::assistantNote() const { return note_ ? note_->text() : QString(); }

QString GalleryChart::title() const {
    if (fixed_) return fixedTitle_;
    const QString what = spec_.measures.empty() ? tr("Rows") : tr("%1 of %2").arg(agg_ ? agg_->currentText() : qs(spec_.agg), qs(spec_.measures[0]));
    switch (spec_.kind) {
        case GalleryKind::Rose: return spec_.roseValue.empty() ? tr("Rose chart of %1").arg(qs(spec_.x)) : tr("Rose chart of %1 by %2").arg(qs(spec_.x), qs(spec_.roseValue));
        case GalleryKind::Kpi: return what;
        default: return spec_.x.empty() ? what : tr("%1 by %2").arg(what, qs(spec_.x));
    }
}

QStringList GalleryChart::seriesNames() const {
    QStringList s;
    for (const auto& n : table_.series) s << qs(n);
    return s;
}

void GalleryChart::setSpec(const charts::GallerySpec& spec) {
    zoom_.reset();
    if (resetZoom_) resetZoom_->hide();
    if (!drill_.empty()) {
        drill_.clear();
        updateCrumbs();
    }
    spec_ = spec;
    saveState();
    if (!fixed_) reload();
}

QString GalleryChart::formatKey() const {
    charts::GallerySpec s = spec_;
    if (!drill_.empty()) s.x = drill_.front().x;
    return formatKeyFor(dataset_, s);
}

QString GalleryChart::formatKeyFor(const data::DatasetInfo& ds, const charts::GallerySpec& spec) {
    QStringList measures;
    for (const auto& m : spec.measures) measures << qs(m);
    return QStringLiteral("%1|%2|%3|%4|%5")
        .arg(qs(ds.name), QString::fromLatin1(charts::galleryKindId(spec.kind)), qs(spec.x), measures.join(QLatin1Char(',')), qs(spec.split));
}

std::vector<GalleryKind> GalleryChart::switchableKinds(const charts::GallerySpec& spec, const data::DatasetInfo& ds) {
    using K = GalleryKind;
    std::string xt;
    for (const auto& c : ds.columns)
        if (c.name == spec.x) xt = c.type;
    const bool time = xt.rfind("TIMESTAMP", 0) == 0 || xt == "DATE";
    const bool number = !time && !xt.empty() && xt != "VARCHAR" && xt != "BOOLEAN";
    const bool split = !spec.split.empty();
    const std::size_t nm = spec.measures.size();
    std::vector<K> out;
    if (spec.x.empty() || spec.kind == K::Rose || spec.kind == K::Kpi || spec.kind == K::Radar || spec.kind == K::Bubble) return out;
    if (nm <= 1 || !split) {  // series over x
        if (nm <= 1 || spec.kind == K::Line || spec.kind == K::Area || spec.kind == K::Column || spec.kind == K::StepLine)
            for (K k : {K::Line, K::Area, K::StepLine, K::Column}) out.push_back(k);
    }
    if (nm == 1 && !split) out.push_back(K::RangeArea);
    if (nm <= 1 && !split && !time && !number)
        for (K k : {K::Pie, K::Donut, K::Treemap, K::Funnel, K::Pareto, K::Waterfall}) out.push_back(k);
    if (nm == 2 && !split)
        for (K k : {K::Combo, K::DualLine}) out.push_back(k);
    if (time && split && nm <= 1) out.push_back(K::Slope);
    if (std::find(out.begin(), out.end(), spec.kind) == out.end()) out.insert(out.begin(), spec.kind);
    return out;
}

void GalleryChart::setKindSwitchable(bool on) {
    if (!on || type_ || fixed_) {
        if (type_) type_->setVisible(on);
        return;
    }
    const auto kinds = switchableKinds(spec_, dataset_);
    if (kinds.size() < 2) return;
    type_ = new QComboBox(this);
    type_->setObjectName("galleryType");
    type_->setAccessibleName(tr("Chart type"));
    type_->setToolTip(tr("Draw the same columns as another kind of chart; the format is kept where it applies"));
    for (GalleryKind k : kinds) type_->addItem(tr(galleryKindTitle(k)), int(k));
    type_->setCurrentIndex(std::max(0, type_->findData(int(spec_.kind))));
    connect(type_, &QComboBox::currentIndexChanged, this, [this] {
        const auto k = static_cast<GalleryKind>(type_->currentData().toInt());
        if (k == spec_.kind) return;
        charts::GallerySpec s = spec_;
        s.kind = k;
        if (k == GalleryKind::Pie || k == GalleryKind::Donut) s.topN = display_.pieTop;
        if (k == GalleryKind::Pareto || k == GalleryKind::Treemap) s.topN = std::max(s.topN, 20);
        // the format and display go with the columns to the new kind
        ChartFormats::instance().set(formatKeyFor(dataset_, s), QJsonObject{{"format", toJson(format_)}, {"display", toJson(display_)}});
        emit kindSwitchRequested(s);
    });
    controls()->insertWidget(0, type_);
}

void GalleryChart::saveState() {
    if (fixed_) return;  // the Assistant's fixed tables are not kept
    const bool plain = format_.isDefault() && display_ == GalleryDisplay{};
    ChartFormats::instance().set(formatKey(), plain ? QJsonObject() : QJsonObject{{"format", toJson(format_)}, {"display", toJson(display_)}});
}

void GalleryChart::setFormat(const ChartFormat& f) {
    if (f == format_) return;
    const bool bandChanged = f.band != format_.band;
    format_ = f;
    saveState();
    if (bandChanged && !fixed_) {
        spec_.band = f.band == ChartFormat::Band::MinMax ? "minmax" : f.band == ChartFormat::Band::P10P90 ? "p10p90" : "";
        reload();
        return;
    }
    updateLegend();
    refresh(table_.info);
}

QString GalleryChart::categoryText(std::size_t c) const {
    if (c >= table_.categories.size()) return {};
    QString s = qs(table_.categories[c]);
    if (table_.xKind == charts::GalleryTable::XKind::Time && !format_.dateFormat.isEmpty()) {
        QDateTime d = QDateTime::fromString(s, QStringLiteral("yyyy-MM-dd HH:mm"));
        if (!d.isValid()) d = QDateTime(QDate::fromString(s, QStringLiteral("yyyy-MM-dd")), QTime(0, 0));
        if (!d.isValid()) d = QDateTime(QDate::fromString(s, QStringLiteral("yyyy-MM")), QTime(0, 0));
        if (d.isValid()) s = QLocale().toString(d, format_.dateFormat);
    }
    return s;
}

QString GalleryChart::fmtNum(double v) const { return formatNumber(format_, v); }

// Room for the value labels beside an axis: 56 px, more when a label needs it (10,00,000 was cut off)
double GalleryChart::tickRoom(const QFontMetricsF& fm, const std::vector<double>& ticks) const {
    double w = 56;
    for (double v : ticks) w = std::max(w, fm.horizontalAdvance(fmtNum(v)) + 10);
    return std::min(w, 140.0);
}

// A filled mark: solid, or (chart theme Print) hatched in the series' colour over the background.
void GalleryChart::fillShape(QPainter& p, const QPainterPath& path, int series, const QColor& c) const {
    const Qt::BrushStyle hatch = look().pattern(series);
    if (hatch == Qt::SolidPattern) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(path);
        return;
    }
    p.setPen(Qt::NoPen);
    p.setBrush(look().background.alpha() ? look().background : look().tokens.surface);
    p.drawPath(path);
    p.setBrush(QBrush(c, hatch));
    p.setPen(QPen(c, 1));
    p.drawPath(path);
}

// v1.1 T: the first time a chart has data it grows in (bars from the axis, lines from the left, pies sweep,
// petals open) in 220 ms, unless the chart theme, Settings > Appearance > Motion or Windows say no.
void GalleryChart::startEntry() {
    if (entered_) return;
    entered_ = true;
    if (!look().animate || !theme::motionEnabled()) return;
    entry_ = new QVariantAnimation(this);
    entry_->setDuration(220);
    entry_->setStartValue(0.0);
    entry_->setEndValue(1.0);
    entry_->setEasingCurve(QEasingCurve::OutCubic);
    connect(entry_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        grow_ = v.toDouble();
        if (QWidget* c = exportWidget()) c->update();
    });
    connect(entry_, &QVariantAnimation::finished, this, [this] {
        grow_ = 1.0;
        if (QWidget* c = exportWidget()) c->update();
    });
    grow_ = 0.0;
    entry_->start();
}

void GalleryChart::restyle() {
    updateLegend();
    ChartView::restyle();
}

void GalleryChart::settle() {
    if (entry_ && entry_->state() == QAbstractAnimation::Running) entry_->stop();
    if (grow_ < 1.0) {
        grow_ = 1.0;
        if (QWidget* c = exportWidget()) c->update();
    }
}

QColor GalleryChart::seriesColor(int i) const {
    const auto it = format_.series.find(i);
    return it != format_.series.end() && it->second.color.isValid() ? it->second.color : look().series(i);
}

bool GalleryChart::shown(std::size_t s) const { return s >= table_.series.size() || !format_.hidden.count(qs(table_.series[s])); }

QPen GalleryChart::gridPen(bool minor) const {
    QColor c = format_.gridColor.isValid() ? format_.gridColor : look().tokens.border;
    c.setAlphaF(float(c.alphaF() * format_.gridOpacity * (minor ? 0.6 : 1.0)));
    return QPen(c, minor ? std::max(0.5, format_.gridWidth * 0.5) : format_.gridWidth, penStyle(format_.gridDash));
}

void GalleryChart::setDisplay(const GalleryDisplay& d) {
    const bool reloadPie = d.pieTop != display_.pieTop && (spec_.kind == GalleryKind::Pie || spec_.kind == GalleryKind::Donut);
    display_ = d;
    saveState();
    if (reloadPie && !fixed_) {
        spec_.topN = d.pieTop;
        reload();
        return;
    }
    updateLegend();
    refresh(table_.info);
}

void GalleryChart::reload() {
    if (fixed_) return;
    if (spec_.x.empty() && spec_.kind != GalleryKind::Kpi) return;
    auto out = std::make_shared<charts::GalleryTable>();
    const auto info = dataset_;
    const auto spec = spec_;
    const charts::Filter filter = queryFilter();
    lastWhere_ = charts::whereSql(filter);
    runQuery(
        QStringLiteral("Gallery %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::galleryData(conn, info, spec, filter, ex));
            return Status::ok();
        },
        [this, out, zoomed = zoom_.has_value()] {
            table_ = *out;
            if (!zoomed && !table_.xLo.empty()) {
                const auto lo = std::min_element(table_.xLo.begin(), table_.xLo.end()), hi = std::max_element(table_.xHi.begin(), table_.xHi.end());
                full_ = {*lo, *hi};
            }
            picked_ = selection_ ? selection_->picked(spec_.x, table_.categoryKind) : std::vector<std::string>{};
            if (drill_.empty()) updateCrumbs();  // the drill hint follows what this table allows
            updateLegend();
            startEntry();
            refresh(table_.info);
        });
}

void GalleryChart::updateLegend() {
    applyTrendTools();
    computeTrend();
    legendItems_.clear();
    // pies and donuts draw their own share list beside the pie; a legend row as well showed every slice twice
    const bool pie = spec_.kind == GalleryKind::Pie || spec_.kind == GalleryKind::Donut;
    if (spec_.kind == GalleryKind::Radar) {
        const std::size_t n = std::min<std::size_t>(table_.categories.size(), 8);
        for (std::size_t i = 0; i < n; ++i) legendItems_.push_back({qs(table_.categories[i]), seriesColor(static_cast<int>(i))});
    } else if (!pie && (table_.series.size() > 1 || spec_.kind == GalleryKind::Combo || spec_.kind == GalleryKind::DualLine)) {
        for (std::size_t i = 0; i < table_.series.size(); ++i) legendItems_.push_back({qs(table_.series[i]), seriesColor(static_cast<int>(i)), static_cast<int>(i)});
    }
    if (!table_.bandLo.empty() && (format_.band != ChartFormat::Band::None || spec_.kind == GalleryKind::RangeArea) && !format_.expectedRange)
        legendItems_.push_back({format_.band == ChartFormat::Band::P10P90 ? tr("p10–p90 of the rows") : tr("min–max of the rows"), seriesColor(0), -1, true});
    if (table_.series.size() == 1 && view_.series.size() > 1 && legendItems_.empty())  // the data itself, beside its overlays
        legendItems_.push_back({qs(table_.series[0]), seriesColor(0), 0});
    for (std::size_t s = table_.series.size(); s < view_.series.size(); ++s)  // v1.4 S1: moving average, earlier period, density, share
        legendItems_.push_back({qs(view_.series[s]), s < overlay_.size() && overlay_[s] == 3 ? look().tokens.text
                                                     : s < overlay_.size() && overlay_[s] == 4 ? seriesColor(1)
                                                                                                : seriesColor(0)});
    if (format_.expectedRange && hasTrendTools() && !view_.bandLo.empty())
        legendItems_.push_back({tr("expected range (± 2 sd)"), seriesColor(0), -1, true});
    if (!trend_.fit.empty()) {
        QString name = (format_.trend == ChartFormat::Trend::Linear ? tr("linear trend (R² %1)") : tr("LOESS trend (R² %1)"))
                           .arg(QLocale().toString(trend_.r2, 'f', 2));
        if (!std::isnan(trend_.slope)) {
            const QString unit = table_.xKind == charts::GalleryTable::XKind::Time ? qs(table_.bucket)
                                 : table_.categoryKind == "bins"                  ? tr("bin")
                                                                                  : tr("step");
            name += tr(", %1%2 per %3").arg(trend_.slope > 0 ? QStringLiteral("+") : QString(), fmtNum(trend_.slope), unit);
        }
        legendItems_.push_back({name, look().tokens.text});
    }
    if (!changePts_.empty()) legendItems_.push_back({changePts_.size() == 1 ? tr("1 change point in the level") : tr("%1 change points in the level").arg(changePts_.size()), look().tokens.warning});
    setLegend({});  // drawn in the chart (exports and the report show it)
}

QString GalleryChart::warning() const {
    if (spec_.kind == GalleryKind::Pie || spec_.kind == GalleryKind::Donut) {
        bool negative = false;
        if (!table_.values.empty())
            for (double v : table_.values[0]) negative = negative || v < 0;
        if (negative) return tr("Some values are negative: a pie cannot show them. Use a column chart.");
        if (table_.categories.size() > 8) return tr("More than 8 slices are hard to compare. Use a column chart, or fewer slices.");
    }
    return {};
}

QString GalleryChart::tooltipAt(const QPointF& pos) const {
    QString t = PaintedChart::tooltipAt(pos);
    if (!t.isEmpty() && canDrill())
        for (const Hit& h : hits_)
            if (h.category >= 0 && h.rect.contains(pos)) return t + tr("\nDouble-click to drill down");
    return t;
}

bool GalleryChart::writeCsv(QTextStream& out) const {
    out << (spec_.kind == GalleryKind::Rose ? QStringLiteral("sector") : spec_.x.empty() ? QStringLiteral("category") : csv(spec_.x));
    for (const auto& s : table_.series) out << ',' << csv(s);
    out << '\n';
    for (std::size_t c = 0; c < table_.categories.size(); ++c) {
        out << csv(table_.categories[c]);
        for (const auto& s : table_.values) out << ',' << (std::isnan(s[c]) ? QString() : QString::number(s[c], 'g', 12));
        out << '\n';
    }
    if (spec_.kind == GalleryKind::Kpi) out << "\"(all rows)\"," << (std::isnan(table_.total) ? QString() : QString::number(table_.total, 'g', 12)) << '\n';
    return true;
}

void GalleryChart::paintChart(QPainter& p, const QRectF& full) {
    QRectF area = full;
    legendHits_.clear();
    const auto& tk = look().tokens;
    // background and border
    if (format_.plotBackground.isValid() || format_.border || format_.cornerRadius > 0) {
        p.setPen(format_.border ? QPen(tk.border, 1) : QPen(Qt::NoPen));
        p.setBrush(format_.plotBackground.isValid() ? format_.plotBackground : look().background.alpha() ? look().background : tk.surface);
        p.drawRoundedRect(full.adjusted(-4, -4, 4, 4), format_.cornerRadius, format_.cornerRadius);
        area = full.adjusted(6, 6, -6, -6);
    }
    // title and subtitle (in the chart, so exports and the report show them)
    if (!format_.title.isEmpty() || !format_.subtitle.isEmpty()) {
        const Qt::Alignment al = format_.titleAlign == ChartFormat::Align::Center ? Qt::AlignHCenter
                                 : format_.titleAlign == ChartFormat::Align::Right ? Qt::AlignRight
                                                                                    : Qt::AlignLeft;
        if (!format_.title.isEmpty()) {
            QFont f = p.font();
            f.setFamily(format_.titleFamily.isEmpty() ? look().titleFont.family() : format_.titleFamily);
            if (format_.titlePt > 0) f.setPointSize(format_.titlePt);
            else f.setPixelSize(theme::sizes().cardTitle);
            f.setWeight(QFont::DemiBold);
            const QFontMetricsF fm(f);
            const QRectF r(area.left(), area.top(), area.width(), fm.height());
            p.save();
            p.setFont(f);
            p.setPen(tk.text);
            p.drawText(r, al | Qt::AlignVCenter, fm.elidedText(format_.title, Qt::ElideRight, r.width()));
            p.restore();
            area.setTop(r.bottom() + 2);
        }
        if (!format_.subtitle.isEmpty()) {
            const QFontMetricsF fm(p.font());
            const QRectF r(area.left(), area.top(), area.width(), fm.height());
            p.setPen(tk.muted);
            p.drawText(r, al | Qt::AlignVCenter, fm.elidedText(format_.subtitle, Qt::ElideRight, r.width()));
            area.setTop(r.bottom() + 2);
        }
        area.setTop(area.top() + 6);
    }
    if (const QString w = warning(); !w.isEmpty()) {
        p.setPen(tk.warningText);
        const QRectF wr(area.left(), area.top(), area.width(), p.fontMetrics().height() + 4);
        p.drawText(wr, Qt::AlignLeft | Qt::AlignVCenter, w);
        area.setTop(wr.bottom() + 4);
    }
    area = paintLegend(p, area);
    switch (spec_.kind) {
        case GalleryKind::Pie:
        case GalleryKind::Donut: paintPie(p, area); break;
        case GalleryKind::Rose: paintRose(p, area); break;
        case GalleryKind::Radar: paintRadar(p, area); break;
        case GalleryKind::Bubble: paintBubble(p, area); break;
        case GalleryKind::Waterfall: paintWaterfall(p, area); break;
        case GalleryKind::Kpi: paintKpi(p, area); break;
        case GalleryKind::Treemap: paintTreemap(p, area); break;
        case GalleryKind::Funnel: paintFunnel(p, area); break;
        case GalleryKind::Slope: paintSlope(p, area); break;
        default: paintCartesian(p, area); break;
    }
    // v1.1 I: the focus ring of the mark the keyboard is on (never in exports)
    QWidget* canvas = exportWidget();
    if (focusMark_ >= 0 && canvas && canvas->hasFocus() && p.device() == canvas) {
        QRectF ring;
        for (const Hit& h : hits_)
            if (h.category == focusMark_) ring = ring.isNull() ? h.rect : ring.united(h.rect);
        if (!ring.isNull()) {
            p.setPen(QPen(tk.accentFill, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(ring.adjusted(-3, -3, 3, 3), 4, 4);
        }
    }
}

// The legend, in the chart: a row (top, bottom), a column (left, right) or a box over the plot (inside).
// A click on a series entry hides or shows it.
QRectF GalleryChart::paintLegend(QPainter& p, QRectF area) {
    if (!format_.legend || look().legend == plotstyle::Legend::Hidden || legendItems_.empty()) return area;
    auto at = format_.legendAt;
    if (at == ChartFormat::LegendAt::Top && look().legend == plotstyle::Legend::Bottom) at = ChartFormat::LegendAt::Bottom;
    if (at == ChartFormat::LegendAt::Top && look().legend == plotstyle::Legend::Right) at = ChartFormat::LegendAt::Right;
    const auto& tk = look().tokens;
    const QFontMetricsF fm(p.font());
    const double h = fm.height() + 4;
    const auto itemW = [&](const LegendItem& it) { return 14 + std::min(fm.horizontalAdvance(it.name), 220.0) + 14; };
    std::vector<QRectF> rects(legendItems_.size());
    std::size_t count = 0;
    if (at == ChartFormat::LegendAt::Top || at == ChartFormat::LegendAt::Bottom) {
        int lines = 1;
        double x = 0;
        std::vector<int> lineOf(legendItems_.size());
        for (std::size_t i = 0; i < legendItems_.size(); ++i) {
            const double w = itemW(legendItems_[i]);
            if (x > 0 && x + w > area.width()) ++lines, x = 0;
            lineOf[i] = lines - 1;
            x += w;
        }
        lines = std::min(lines, 3);
        const double total = lines * h;
        const double top = at == ChartFormat::LegendAt::Top ? area.top() : area.bottom() - total;
        x = area.left();
        int line = 0;
        for (std::size_t i = 0; i < legendItems_.size() && lineOf[i] < 3; ++i) {
            if (lineOf[i] != line) line = lineOf[i], x = area.left();
            const double w = std::min(itemW(legendItems_[i]), area.width());
            rects[i] = QRectF(x, top + line * h, w, h);
            x += w;
            ++count;
        }
        if (at == ChartFormat::LegendAt::Top) area.setTop(area.top() + total + 4);
        else area.setBottom(area.bottom() - total - 4);
    } else {
        double colW = 0;
        for (const auto& it : legendItems_) colW = std::max(colW, itemW(it));
        colW = std::min(colW, area.width() * 0.35);
        count = std::min<std::size_t>(legendItems_.size(), static_cast<std::size_t>(std::max(1.0, std::floor((area.height() - 8) / h))));
        const bool inside = at == ChartFormat::LegendAt::Inside;
        const double x = at == ChartFormat::LegendAt::Left ? area.left() : area.right() - colW - (inside ? 12 : 0);
        const double y = area.top() + (inside ? 8 : 0);
        if (inside) {
            p.setPen(QPen(tk.border, 1));
            p.setBrush(look().background.alpha() ? look().background : tk.surface);
            p.drawRoundedRect(QRectF(x - 6, y - 4, colW + 12, double(count) * h + 8), 4, 4);
        }
        for (std::size_t i = 0; i < count; ++i) rects[i] = QRectF(x, y + double(i) * h, colW, h);
        if (at == ChartFormat::LegendAt::Left) area.setLeft(x + colW + 8);
        else if (at == ChartFormat::LegendAt::Right) area.setRight(x - 8);
    }
    for (std::size_t i = 0; i < count; ++i) {
        const LegendItem& it = legendItems_[i];
        const QRectF r = rects[i];
        const bool hidden = it.series >= 0 && format_.hidden.count(it.name);
        const QRectF sw(r.left(), r.center().y() - 5, 10, 10);
        if (it.band) {
            QColor c = it.color;
            c.setAlphaF(0.3f);
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRect(sw);
        } else if (hidden) {
            p.setPen(QPen(it.color, 1.5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(sw.adjusted(0.75, 0.75, -0.75, -0.75), 2, 2);
        } else {
            QPainterPath box;
            box.addRoundedRect(sw, 2, 2);
            fillShape(p, box, it.series >= 0 ? it.series : static_cast<int>(i), it.color);
        }
        p.setPen(hidden ? tk.muted : tk.text);
        p.drawText(r.adjusted(14, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(it.name, Qt::ElideRight, r.width() - 18));
        if (it.series >= 0) {
            legendHits_.push_back({r, it.series});
            hits_.push_back({r, hidden ? tr("%1 is hidden. Click to show it.").arg(it.name) : tr("Click to hide %1.").arg(it.name)});
        }
    }
    return area;
}

void GalleryChart::clicked(const QPointF& pos) {
    for (const auto& [r, s] : legendHits_)
        if (r.contains(pos) && s >= 0 && static_cast<std::size_t>(s) < table_.series.size()) {
            ChartFormat f = format_;
            const QString name = qs(table_.series[static_cast<std::size_t>(s)]);
            if (!f.hidden.erase(name)) f.hidden.insert(name);
            setFormat(f);
            return;
        }
    // v1.1 I: a mark picks its category for every other chart (Ctrl+click: add or remove one)
    for (const Hit& h : hits_)
        if (h.category >= 0 && h.rect.contains(pos)) {
            pickCategory(static_cast<std::size_t>(h.category));
            return;
        }
}

void GalleryChart::pickCategory(std::size_t c) {
    if (fixed_ || !selection_ || table_.categoryKind == "bins" || table_.categoryKind == "kpi") return;
    const QString v = pickValue(c);
    if (v.isNull()) return;
    selection_->pickValue(dataset_.id, spec_.x, table_.categoryKind, v.toStdString(), bool(clickModifiers_ & Qt::ControlModifier));
}

std::vector<int> GalleryChart::markOrder() const {
    std::vector<int> cats;
    for (const Hit& h : hits_)
        if (h.category >= 0) cats.push_back(h.category);
    std::sort(cats.begin(), cats.end());
    cats.erase(std::unique(cats.begin(), cats.end()), cats.end());
    return cats;
}

// v1.1 I: Tab / Shift+Tab and the arrows walk the marks; the mark's tooltip is shown and read out.
bool GalleryChart::stepMark(int dir, bool leaveAtEnd) {
    const std::vector<int> cats = markOrder();
    QWidget* canvas = exportWidget();
    if (cats.empty() || !canvas) return false;
    auto it = std::find(cats.begin(), cats.end(), focusMark_);
    int i = it == cats.end() ? (dir > 0 ? 0 : static_cast<int>(cats.size()) - 1) : static_cast<int>(it - cats.begin()) + dir;
    if (i < 0 || i >= static_cast<int>(cats.size())) {
        if (leaveAtEnd) {  // past the last mark: Tab goes on to the next control
            focusMark_ = -1;
            canvas->update();
            return false;
        }
        i = (i + static_cast<int>(cats.size())) % static_cast<int>(cats.size());
    }
    focusMark_ = cats[static_cast<std::size_t>(i)];
    QRectF ring;
    for (const Hit& h : hits_)
        if (h.category == focusMark_) ring = ring.isNull() ? h.rect : ring.united(h.rect);
    const QString tip = tooltipAt(ring.center());
    canvas->setAccessibleDescription(tip);
    if (!tip.isEmpty()) QToolTip::showText(canvas->mapToGlobal(ring.center().toPoint()), tip, canvas);
    canvas->update();
    return true;
}

void GalleryChart::activateMark() {
    if (focusMark_ >= 0) pickCategory(static_cast<std::size_t>(focusMark_));
}

void GalleryChart::focusLeft() {
    if (focusMark_ < 0) return;
    focusMark_ = -1;
    if (QWidget* c = exportWidget()) c->update();
}

void GalleryChart::hovered(const QPointF& pos) {
    int cat = -1;
    for (const Hit& h : hits_)
        if (h.category >= 0 && h.rect.contains(pos)) {
            cat = h.category;
            break;
        }
    if (cat == hoverCat_) return;
    hoverCat_ = cat;
    if (QWidget* c = exportWidget()) c->update();
}

std::string GalleryChart::finerBucket() const {
    const std::string& b = table_.categoryKind;
    if (b == "year") return "quarter";
    if (b == "quarter") return "month";
    if (b == "month" || b == "week") return "day";
    if (b == "day") {
        for (const auto& c : dataset_.columns)
            if (c.name == spec_.x && c.type.rfind("TIMESTAMP", 0) == 0) return "hour";
    }
    return {};
}

bool GalleryChart::canDrill() const {
    if (fixed_ || spec_.kind == GalleryKind::Kpi || spec_.kind == GalleryKind::Rose) return false;
    if (table_.xKind == charts::GalleryTable::XKind::Time) return !finerBucket().empty();
    return table_.categoryKind.empty() && !display_.drillTo.empty() && display_.drillTo != spec_.x &&
           std::none_of(drill_.begin(), drill_.end(), [&](const Drill& d) { return d.x == display_.drillTo; });
}

void GalleryChart::drillDown(std::size_t c) {
    const QString v = pickValue(c);
    if (!canDrill() || v.isNull()) return;
    Drill d{spec_.x, spec_.timeBucket, qs(table_.categories[c]), {spec_.x, table_.categoryKind, {v.toStdString()}}};
    if (selection_) {  // the drilled value is this chart's own filter now, not a pick for the others
        auto picked = selection_->picked(spec_.x, table_.categoryKind);
        if (std::erase(picked, v.toStdString())) selection_->setValues(dataset_.id, spec_.x, table_.categoryKind, picked);
    }
    if (table_.xKind == charts::GalleryTable::XKind::Time) spec_.timeBucket = finerBucket();
    else spec_.x = display_.drillTo;
    zoom_.reset();
    drill_.push_back(std::move(d));
    updateCrumbs();
    reload();
}

void GalleryChart::drillUp(std::size_t level) {
    if (level >= drill_.size()) return;
    spec_.x = drill_[level].x;
    spec_.timeBucket = drill_[level].bucket;
    drill_.resize(level);
    updateCrumbs();
    reload();
}

QStringList GalleryChart::breadcrumbs() const {
    if (drill_.empty()) return {};
    QStringList out{tr("All %1").arg(qs(drill_.front().x))};
    for (const Drill& d : drill_) out << d.label;
    return out;
}

void GalleryChart::updateCrumbs() {
    if (!crumbs_) {
        crumbs_ = new QWidget(this);
        crumbs_->setObjectName("galleryCrumbs");
        auto* l = new QHBoxLayout(crumbs_);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(theme::space::xs);
        controls()->addWidget(crumbs_);
    }
    auto* l = static_cast<QHBoxLayout*>(crumbs_->layout());
    while (QLayoutItem* it = l->takeAt(0)) {
        if (QWidget* w = it->widget()) {  // a crumb may be the button being clicked
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    // I audit P3 (final night O2): drilling was found only through the tooltip; a drillable chart says so
    const bool hint = drill_.empty() && canDrill() && !table_.categories.empty();
    crumbs_->setVisible(!drill_.empty() || hint);
    if (hint) {
        auto* h = new QLabel(table_.xKind == charts::GalleryTable::XKind::Time ? tr("Double-click a period to drill down")
                                                                               : tr("Double-click a value to drill down to %1").arg(qs(display_.drillTo)),
                             crumbs_);
        h->setObjectName("galleryDrillHint");
        h->setProperty("muted", true);
        l->addWidget(h);
        return;
    }
    if (drill_.empty()) return;
    auto* up = new QPushButton(tr("Drill up"), crumbs_);
    up->setObjectName("galleryDrillUp");
    up->setToolTip(tr("Back one level"));
    connect(up, &QPushButton::clicked, this, [this] { drillUp(drill_.size() - 1); });
    l->addWidget(up);
    const QStringList names = breadcrumbs();
    for (int i = 0; i < names.size(); ++i) {
        if (i > 0) l->addWidget(new QLabel(QStringLiteral("›"), crumbs_));
        auto* b = new QPushButton(names[i], crumbs_);
        b->setObjectName(QStringLiteral("galleryCrumb.%1").arg(i));
        b->setProperty("ghost", true);
        b->setEnabled(i < names.size() - 1);  // the last one is where the chart is
        b->setToolTip(i < names.size() - 1 ? tr("Back to %1").arg(names[i]) : tr("The chart shows this now"));
        connect(b, &QPushButton::clicked, this, [this, i] { drillUp(static_cast<std::size_t>(i)); });
        l->addWidget(b);
    }
}

bool GalleryChart::canZoom() const {
    const bool lines = spec_.kind == GalleryKind::Line || spec_.kind == GalleryKind::Area || spec_.kind == GalleryKind::Combo;
    return lines && !fixed_ && !table_.xLo.empty() && full_.second > full_.first;
}

void GalleryChart::setZoom(std::optional<std::pair<double, double>> w) {
    if (w) {
        w->first = std::max(w->first, full_.first);
        w->second = std::min(w->second, full_.second);
        if (!(w->second > w->first) || (w->first <= full_.first && w->second >= full_.second)) w.reset();  // everything: no zoom
    }
    if (w == zoom_) return;
    zoom_ = w;
    if (!resetZoom_) {
        resetZoom_ = new QPushButton(tr("Whole range"), this);
        resetZoom_->setObjectName("galleryZoomReset");
        resetZoom_->setToolTip(tr("Show every value of x again (the wheel zooms, a drag pans)"));
        connect(resetZoom_, &QPushButton::clicked, this, [this] { setZoom(std::nullopt); });
        controls()->addWidget(resetZoom_);
    }
    resetZoom_->setVisible(zoom_.has_value());
    reload();
}

void GalleryChart::zoomAt(std::size_t c, double factor) {
    if (!canZoom() || c >= table_.xLo.size() || std::isnan(table_.xLo[c])) return;
    const double lo = zoom_ ? zoom_->first : full_.first, hi = zoom_ ? zoom_->second : full_.second;
    const double at = (table_.xLo[c] + table_.xHi[c]) / 2;
    double a = at - (at - lo) * factor, b = at + (hi - at) * factor;
    const double minSpan = (full_.second - full_.first) / 2000;  // a zoom keeps a few rows in view
    if (b - a < minSpan) a = at - minSpan / 2, b = at + minSpan / 2;
    setZoom(std::pair{a, b});
}

bool GalleryChart::wheeled(const QPointF& pos, int delta) {
    if (!canZoom() || delta == 0) return false;
    for (const Hit& h : hits_)
        if (h.category >= 0 && h.rect.contains(pos)) {
            zoomAt(static_cast<std::size_t>(h.category), delta > 0 ? 0.7 : 1 / 0.7);
            return true;
        }
    return false;
}

void GalleryChart::dragged(double dx) {
    if (!zoom_ || plot_.width() <= 0) return;
    panDx_ += dx;
}

void GalleryChart::dragEnded() {  // one query per drag
    if (!zoom_ || plot_.width() <= 0 || panDx_ == 0) return;
    const double span = zoom_->second - zoom_->first;
    double shift = -panDx_ / plot_.width() * span;
    panDx_ = 0;
    shift = std::clamp(shift, full_.first - zoom_->first, full_.second - zoom_->second);  // never past the data
    setZoom(std::pair{zoom_->first + shift, zoom_->second + shift});
}

void GalleryChart::doubleClicked(const QPointF& pos) {
    if (!canDrill()) return;
    for (const Hit& h : hits_)
        if (h.category >= 0 && h.rect.contains(pos)) {
            drillDown(static_cast<std::size_t>(h.category));
            return;
        }
}

QString GalleryChart::pickValue(std::size_t c) const {
    if (c >= table_.categories.size() || static_cast<int>(c) == table_.otherIndex) return {};
    if (table_.categoryKind.rfind("sectors:", 0) == 0) return QString::number(c);
    return qs(table_.categories[c]);
}

bool GalleryChart::dimmed(std::size_t c) const {
    if (picked_.empty()) return false;
    const QString v = pickValue(c);
    return v.isNull() || std::find(picked_.begin(), picked_.end(), v.toStdString()) == picked_.end();
}

charts::Filter GalleryChart::queryFilter() const {
    charts::Filter f;
    if (selection_ && selection_->datasetId() == dataset_.id) f = selection_->filter();
    std::erase_if(f.values, [&](const charts::ValueSet& v) { return v.column == spec_.x; });  // highlighted here, not filtered
    for (const Drill& d : drill_) f.values.push_back(d.keep);                                 // the drilled values
    if (zoom_) f.ranges.push_back({spec_.x, table_.xKind == charts::GalleryTable::XKind::Time, zoom_->first, zoom_->second});
    return f;
}

void GalleryChart::selectionChanged() {
    if (fixed_) return;
    if (charts::whereSql(queryFilter()) != lastWhere_) {
        reload();
        return;
    }
    picked_ = selection_->picked(spec_.x, table_.categoryKind);  // only this chart's picks changed: repaint
    if (QWidget* c = exportWidget()) c->update();
}

// The trend of the first series over the category order: least squares (with its 95 % confidence band)
// or LOESS (local linear, tricube weights, 30 % of the points); R² against the series' own values.
void GalleryChart::computeTrend() {
    trend_ = {};
    const auto& t = view_;
    const std::size_t nc = t.categories.size();
    const bool cartesian = spec_.kind == GalleryKind::Line || spec_.kind == GalleryKind::Area || spec_.kind == GalleryKind::Column || spec_.kind == GalleryKind::Combo ||
                           spec_.kind == GalleryKind::StepLine || spec_.kind == GalleryKind::RangeArea || spec_.kind == GalleryKind::DualLine;
    if (format_.trend == ChartFormat::Trend::None || !cartesian || t.values.empty() || display_.stack == Display::Stack::Percent) return;
    std::vector<double> xs, ys;
    for (std::size_t c = 0; c < nc; ++c)
        if (!std::isnan(t.values[0][c]) && static_cast<int>(c) != t.otherIndex) xs.push_back(double(c)), ys.push_back(t.values[0][c]);
    const std::size_t n = xs.size();
    if (n < 3) return;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    trend_.fit.assign(nc, nan);
    double my = 0;
    for (double y : ys) my += y;
    my /= double(n);
    double sst = 0, sse = 0;
    if (format_.trend == ChartFormat::Trend::Linear) {
        double mx = 0;
        for (double x : xs) mx += x;
        mx /= double(n);
        double sxx = 0, sxy = 0;
        for (std::size_t i = 0; i < n; ++i) sxx += (xs[i] - mx) * (xs[i] - mx), sxy += (xs[i] - mx) * (ys[i] - my);
        const double b = sxx > 0 ? sxy / sxx : 0, a = my - b * mx;
        trend_.slope = b;
        for (std::size_t i = 0; i < n; ++i) sse += std::pow(ys[i] - (a + b * xs[i]), 2), sst += std::pow(ys[i] - my, 2);
        // Student t (0.975, n - 2) by the Cornish-Fisher expansion around z
        const double z = 1.959963985, nu = double(n - 2);
        const double tq = z + (z * z * z + z) / (4 * nu) + (5 * std::pow(z, 5) + 16 * z * z * z + 3 * z) / (96 * nu * nu);
        const double s = std::sqrt(sse / nu);
        trend_.lo.assign(nc, nan);
        trend_.hi.assign(nc, nan);
        for (std::size_t c = 0; c < nc; ++c) {
            const double x = double(c);
            trend_.fit[c] = a + b * x;
            const double half = tq * s * std::sqrt(1.0 / double(n) + (sxx > 0 ? (x - mx) * (x - mx) / sxx : 0));
            trend_.lo[c] = trend_.fit[c] - half;
            trend_.hi[c] = trend_.fit[c] + half;
        }
    } else {
        const std::size_t q = std::min(n, std::max<std::size_t>(5, static_cast<std::size_t>(std::ceil(0.3 * double(n)))));
        std::vector<double> d(n);
        const auto at = [&](double x0) {
            for (std::size_t j = 0; j < n; ++j) d[j] = std::fabs(xs[j] - x0);
            std::vector<double> sorted = d;
            std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(q - 1), sorted.end());
            const double hmax = std::max(sorted[q - 1], 1e-9) * 1.0001;
            double sw = 0, swx = 0, swy = 0, swxx = 0, swxy = 0;
            for (std::size_t j = 0; j < n; ++j) {
                if (d[j] >= hmax) continue;
                const double u = d[j] / hmax, w = std::pow(1 - u * u * u, 3);
                sw += w, swx += w * xs[j], swy += w * ys[j], swxx += w * xs[j] * xs[j], swxy += w * xs[j] * ys[j];
            }
            const double den = sw * swxx - swx * swx;
            if (sw <= 0) return nan;
            if (std::fabs(den) < 1e-12) return swy / sw;
            const double b = (sw * swxy - swx * swy) / den, a = (swy - b * swx) / sw;
            return a + b * x0;
        };
        for (std::size_t c = 0; c < nc; ++c) trend_.fit[c] = at(double(c));
        for (std::size_t i = 0; i < n; ++i) sse += std::pow(ys[i] - trend_.fit[static_cast<std::size_t>(xs[i])], 2), sst += std::pow(ys[i] - my, 2);
    }
    trend_.r2 = sst > 0 ? 1 - sse / sst : nan;
}

// v1.4 S1: the trend tools work on line and area charts whose x is times or numbers (an order), side by side.
bool GalleryChart::hasTrendTools() const {
    const bool lineLike = spec_.kind == GalleryKind::Line || spec_.kind == GalleryKind::Area || spec_.kind == GalleryKind::StepLine;
    return lineLike && table_.xKind != charts::GalleryTable::XKind::Names && display_.stack == Display::Stack::None;
}

int GalleryChart::seasonLength() const {
    return table_.xKind == charts::GalleryTable::XKind::Time ? charts::seasonLength(table_.bucket) : 0;
}

void GalleryChart::applyTrendTools() {
    view_ = table_;
    overlay_.assign(view_.series.size(), 0);
    changePts_.clear();
    const std::size_t nc = view_.categories.size();
    if (spec_.kind == GalleryKind::Histogram && !view_.values.empty() && nc > 1) {
        // the density: the bin counts smoothed by a Gaussian kernel, Silverman's bandwidth in bins (at least 0.8)
        const auto& n = view_.values[0];
        double w = 0, m = 0, var = 0;
        for (std::size_t i = 0; i < nc; ++i)
            if (!std::isnan(n[i])) w += n[i], m += double(i) * n[i];
        if (w > 0) {
            m /= w;
            for (std::size_t i = 0; i < nc; ++i)
                if (!std::isnan(n[i])) var += n[i] * (double(i) - m) * (double(i) - m);
            const double h = std::max(0.8, 1.06 * std::sqrt(var / w) * std::pow(w, -0.2));
            std::vector<double> d(nc, 0.0);
            for (std::size_t i = 0; i < nc; ++i)
                for (std::size_t j = 0; j < nc; ++j)
                    if (!std::isnan(n[j])) d[i] += n[j] * std::exp(-0.5 * std::pow((double(i) - double(j)) / h, 2)) / (h * std::sqrt(2 * std::numbers::pi));
            view_.series.push_back(tr("density").toStdString());
            view_.values.push_back(std::move(d));
            overlay_.push_back(3);
        }
    }
    if (spec_.kind == GalleryKind::Pareto && !view_.values.empty()) {  // the running share of the total, in %
        double total = 0;
        for (double v : view_.values[0])
            if (!std::isnan(v) && v > 0) total += v;
        std::vector<double> share(nc, std::numeric_limits<double>::quiet_NaN());
        double acc = 0;
        for (std::size_t i = 0; i < nc && total > 0; ++i) {
            const double v = view_.values[0][i];
            if (!std::isnan(v) && v > 0) acc += v;
            share[i] = acc / total * 100.0;
        }
        view_.series.push_back(tr("running share of the total").toStdString());
        view_.values.push_back(std::move(share));
        overlay_.push_back(4);
    }
    if (!hasTrendTools() || view_.values.empty()) return;
    using V = ChartFormat::Values;
    if (format_.values != V::AsIs)
        for (auto& s : view_.values) s = format_.values == V::PercentChange ? charts::percentChange(s) : charts::cumulative(s);
    const std::vector<double> first = view_.values[0];
    const QString name = qs(view_.series[0]);
    if (format_.movingAverage > 1) {
        view_.series.push_back(tr("%1, moving average of %2").arg(name).arg(format_.movingAverage).toStdString());
        view_.values.push_back(charts::movingAverage(first, format_.movingAverage));
        overlay_.push_back(1);
    }
    const int season = seasonLength();
    if (format_.compare == ChartFormat::Compare::Previous || (format_.compare == ChartFormat::Compare::Season && season > 0)) {
        const int by = format_.compare == ChartFormat::Compare::Previous ? 1 : season;
        view_.series.push_back((by == 1 ? tr("%1, previous %2").arg(name, qs(table_.bucket.empty() ? std::string("point") : table_.bucket))
                                        : tr("%1, %2 %3s earlier").arg(name).arg(by).arg(qs(table_.bucket)))
                                   .toStdString());
        view_.values.push_back(charts::shifted(first, by));
        overlay_.push_back(2);
    }
    if (format_.expectedRange) {
        const charts::ExpectedRange r = charts::expectedRange(first, 12, 2.0);
        view_.bandLo = r.lo;
        view_.bandHi = r.hi;
    }
    if (format_.changePoints) changePts_ = charts::changePoints(first);
}

void GalleryChart::buildTrendsMenu() {
    if (fixed_ || !(spec_.kind == GalleryKind::Line || spec_.kind == GalleryKind::Area || spec_.kind == GalleryKind::StepLine)) return;
    trends_ = new QToolButton(this);
    trends_->setObjectName("galleryTrends");
    trends_->setText(tr("Trends"));
    trends_->setPopupMode(QToolButton::InstantPopup);
    trends_->setToolTip(tr("Moving average, trend line, % change, cumulative, the earlier period, the expected range, change points and the "
                           "seasonal pattern (x must be times or numbers)"));
    auto* menu = new QMenu(trends_);
    const auto edit = [this](const std::function<void(ChartFormat&)>& f) {
        ChartFormat fm = format_;
        f(fm);
        setFormat(fm);
    };
    const auto radio = [&](const QString& title, const char* name, const std::vector<std::pair<QString, int>>& items,
                           std::function<int()> current, std::function<void(int)> apply) {
        menu->addSection(title);
        auto* group = new QActionGroup(menu);
        for (const auto& [label, value] : items) {
            QAction* a = menu->addAction(label);
            a->setObjectName(QStringLiteral("%1.%2").arg(QLatin1String(name)).arg(value));
            a->setCheckable(true);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [apply, value] { apply(value); });
            connect(menu, &QMenu::aboutToShow, a, [a, current, value] { a->setChecked(current() == value); });
        }
    };
    radio(tr("Values"), "trendValues", {{tr("As they are"), 0}, {tr("% change from the previous point"), 1}, {tr("Cumulative (running total)"), 2}},
          [this] { return int(format_.values); }, [edit](int v) { edit([v](ChartFormat& f) { f.values = ChartFormat::Values(v); }); });
    radio(tr("Moving average"), "trendAverage", {{tr("Off"), 0}, {tr("3 points"), 3}, {tr("7 points"), 7}, {tr("12 points"), 12}, {tr("30 points"), 30}},
          [this] { return format_.movingAverage; }, [edit](int v) { edit([v](ChartFormat& f) { f.movingAverage = v; }); });
    radio(tr("Trend line"), "trendLine", {{tr("None"), 0}, {tr("Linear (slope and R²)"), 1}, {tr("LOESS (local)"), 2}}, [this] { return int(format_.trend); },
          [edit](int v) { edit([v](ChartFormat& f) { f.trend = ChartFormat::Trend(v); }); });
    radio(tr("Compare with"), "trendCompare", {{tr("Nothing"), 0}, {tr("The previous point"), 1}, {tr("The same point a season earlier"), 2}},
          [this] { return int(format_.compare); }, [edit](int v) { edit([v](ChartFormat& f) { f.compare = ChartFormat::Compare(v); }); });
    menu->addSeparator();
    const auto check = [&](const QString& label, const char* name, std::function<bool()> current, std::function<void(bool)> apply) {
        QAction* a = menu->addAction(label);
        a->setObjectName(QLatin1String(name));
        a->setCheckable(true);
        connect(menu, &QMenu::aboutToShow, a, [a, current] { a->setChecked(current()); });
        connect(a, &QAction::triggered, this, [apply](bool v) { apply(v); });
    };
    check(tr("Expected range (mean ± 2 sd of the 12 points before)"), "trendRange", [this] { return format_.expectedRange; },
          [edit](bool v) { edit([v](ChartFormat& f) { f.expectedRange = v; }); });
    check(tr("Mark change points (shifts in the level)"), "trendChangePoints", [this] { return format_.changePoints; },
          [edit](bool v) { edit([v](ChartFormat& f) { f.changePoints = v; }); });
    QAction* dec = menu->addAction(tr("Seasonal pattern (trend, seasonal, remainder)…"), this, &GalleryChart::showDecomposition);
    dec->setObjectName("trendDecompose");
    connect(menu, &QMenu::aboutToShow, dec, [this, dec] {
        const bool ok = seasonLength() > 0 && table_.categories.size() >= 2 * std::size_t(seasonLength());
        dec->setEnabled(ok);
        dec->setToolTip(ok ? QString() : tr("Needs times by hour, day, week, month or quarter, and two full seasons"));
    });
    menu->setToolTipsVisible(true);
    connect(menu, &QMenu::aboutToShow, trends_, [this, menu] {
        const bool on = hasTrendTools();
        for (QAction* a : menu->actions())
            if (a->objectName() != "trendDecompose" && !a->isSeparator()) a->setEnabled(on);
        menu->setToolTip(on ? QString() : tr("Trend tools need x as times or numbers, and series side by side (not stacked)"));
    });
    trends_->setMenu(menu);
    controls()->addWidget(trends_);
}

void GalleryChart::showDecomposition() {
    const int m = seasonLength();
    const charts::Decomposition d = charts::decompose(table_.values.empty() ? std::vector<double>() : table_.values[0], m);
    if (!d.ok) return;
    QStringList cats;
    for (std::size_t c = 0; c < table_.categories.size(); ++c) cats << categoryText(c);
    auto* view = new DecompositionDialog(tr("Seasonal pattern of %1").arg(title()), cats, d, look(), this);
    view->setAttribute(Qt::WA_DeleteOnClose);
    view->show();
}

// ---- line, area, column/bar, combo
void GalleryChart::paintCartesian(QPainter& p, const QRectF& area) {
    const auto& t = view_;
    const std::size_t nc = t.categories.size();
    if (nc == 0) return;
    // combo and Pareto: columns of the first series and a line of the second; dual-axis line: two lines, the second on the right
    const bool combo = spec_.kind == GalleryKind::Combo || spec_.kind == GalleryKind::Pareto;
    const bool dual = spec_.kind == GalleryKind::DualLine;
    const bool hist = spec_.kind == GalleryKind::Histogram;
    const bool pareto = spec_.kind == GalleryKind::Pareto;
    const bool bars = spec_.kind == GalleryKind::Column || combo || hist;
    const std::size_t barSeries = combo || dual || hist ? std::min<std::size_t>(1, t.series.size()) : t.series.size();
    const auto stack = combo || dual || hist ? Display::Stack::None : display_.stack;
    const bool horizontal = spec_.kind == GalleryKind::Column && display_.horizontal;
    const bool logY = format_.yLog && stack == Display::Stack::None;
    const bool lineOf2 = (combo || dual) && t.series.size() > 1 && shown(1);
    const bool twoAxes = lineOf2 && (format_.secondAxis || pareto);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // the values as drawn (stacked: cumulated; percent: shares); hidden series and, on a log scale, values <= 0 left out
    std::vector<std::vector<double>> lo(barSeries, std::vector<double>(nc, 0)), hi(barSeries, std::vector<double>(nc, 0));
    double vmin = std::numeric_limits<double>::infinity(), vmax = -vmin, vminPos = vmin;
    const auto extend = [&](double v) {
        if (std::isnan(v) || (logY && v <= 0)) return;
        vmin = std::min(vmin, v), vmax = std::max(vmax, v);
        if (v > 0) vminPos = std::min(vminPos, v);
    };
    const bool lineOnly = !bars && stack == Display::Stack::None;  // a line's axis need not start at 0
    for (std::size_t c = 0; c < nc; ++c) {
        double total = 0, posAcc = 0, negAcc = 0;
        for (std::size_t s = 0; s < barSeries; ++s)
            if (shown(s) && !std::isnan(t.values[s][c])) total += std::fabs(t.values[s][c]);
        for (std::size_t s = 0; s < barSeries; ++s) {
            double v = t.values[s][c];
            if (!shown(s) || std::isnan(v) || (logY && v <= 0)) {
                lo[s][c] = hi[s][c] = nan;
                continue;
            }
            if (stack == Display::Stack::Percent) v = total > 0 ? v / total : 0;
            if (stack == Display::Stack::None) {
                lo[s][c] = 0;
                hi[s][c] = v;
            } else {
                double& acc = v >= 0 ? posAcc : negAcc;
                lo[s][c] = acc;
                acc += v;
                hi[s][c] = acc;
            }
            extend(hi[s][c]);
            if (!lineOnly && !logY) extend(lo[s][c]);
        }
    }
    if (lineOf2 && !twoAxes)
        for (double v : t.values[1]) extend(v);
    const bool band = !bars && stack == Display::Stack::None && shown(0) && t.bandLo.size() == nc;
    if (band)
        for (std::size_t c = 0; c < nc; ++c) extend(t.bandLo[c]), extend(t.bandHi[c]);
    for (const auto& r : format_.refLines)
        if (r.kind == ChartFormat::RefLine::Kind::Constant || r.kind == ChartFormat::RefLine::Kind::Target) extend(r.value);
    if (!std::isfinite(vmin)) return;
    double a0 = 0, a1 = 1;
    if (logY) {
        a0 = std::pow(10.0, std::floor(std::log10(vminPos)));
        a1 = std::pow(10.0, std::ceil(std::log10(vmax)));
        if (!(a1 > a0)) a1 = a0 * 10;
    } else {
        std::tie(a0, a1) = niceRange(vmin, vmax, !lineOnly);
    }
    if (format_.yMin && (!logY || *format_.yMin > 0)) a0 = *format_.yMin;
    if (format_.yMax) a1 = *format_.yMax;
    if (!(a1 > a0)) a1 = logY ? a0 * 10 : a0 + 1;
    // second axis (combo: the line)
    double b0 = 0, b1 = 1;
    if (twoAxes) {
        double m0 = std::numeric_limits<double>::infinity(), m1 = -m0;
        for (double v : t.values[1])
            if (!std::isnan(v)) m0 = std::min(m0, v), m1 = std::max(m1, v);
        if (std::isfinite(m0)) std::tie(b0, b1) = niceRange(m0, m1, false);
        if (pareto) b0 = 0, b1 = 100;  // the running share in %
    }
    const QFontMetricsF fm(p.font());
    const auto& tk = look().tokens;
    const auto catText = [&](std::size_t c) { return categoryText(c); };
    // room for labels and axis titles
    const double angle = horizontal ? 0 : format_.xLabelAngle;
    const double rad = qDegreesToRadians(angle);
    double catLabelH = fm.height() * 2 + 8, rotatedW = 0;
    if (angle > 0) {
        for (std::size_t c = 0; c < nc; ++c) rotatedW = std::max(rotatedW, fm.horizontalAdvance(catText(c)));
        rotatedW = std::min(rotatedW, area.height() * 0.3 / std::max(0.5, std::sin(rad)));
        catLabelH = rotatedW * std::sin(rad) + fm.height() * std::cos(rad) + 8;
    }
    const double titleH = fm.height() + 4;
    const QString bottomTitle = horizontal ? format_.yTitle : format_.xTitle;
    const QString leftTitle = horizontal ? format_.xTitle : format_.yTitle;
    const double labelW = horizontal ? std::min(area.width() * 0.3, 160.0)
                          : stack == Display::Stack::Percent ? 56
                                                             : tickRoom(fm, logY ? std::vector<double>{a0, a1} : niceTicks(a0, a1, 5));
    const double leftReserve = labelW + (leftTitle.isEmpty() ? 0 : titleH);
    const double y2W = twoAxes && !pareto ? tickRoom(fm, niceTicks(b0, b1, 5)) : 56;
    const double rightReserve = twoAxes ? y2W + (format_.y2Title.isEmpty() ? 0 : titleH) : 12;
    const double bottomReserve = (horizontal ? 24 : catLabelH) + (bottomTitle.isEmpty() ? 0 : titleH);
    const QRectF plot = area.adjusted(leftReserve, 6, -rightReserve, -bottomReserve);
    if (plot.width() < 20 || plot.height() < 20) return;
    const double l0 = logY ? std::log10(a0) : 0, l1 = logY ? std::log10(a1) : 1;
    const auto valuePos = [&](double v) {
        const double f = logY ? (std::log10(std::max(v, a0 * 1e-6)) - l0) / (l1 - l0) : (v - a0) / (a1 - a0);
        return horizontal ? plot.left() + f * plot.width() : plot.bottom() - f * plot.height();
    };
    const double base = logY ? a0 : std::clamp(0.0, a0, a1);
    const double step = (horizontal ? plot.height() : plot.width()) / double(nc);
    const auto catStart = [&](std::size_t c) { return (horizontal ? plot.top() : plot.left()) + double(c) * step; };
    const auto catCenter = [&](std::size_t c) { return catStart(c) + step / 2; };
    plot_ = plot;  // v1.1 I: a drag of dx pixels pans dx / plot width of the window
    const int every = std::max(1, static_cast<int>(std::ceil(double(nc) / std::max(1.0, horizontal ? plot.height() / (fm.height() + 2)
                                                                                         : angle > 0 ? plot.width() / (fm.height() + 2)
                                                                                                     : plot.width() / 70))));

    // shading behind the marks: highlighted x-ranges, then thresholds
    const auto catIndex = [&](const QString& name) -> int {
        for (std::size_t c = 0; c < nc; ++c)
            if (qs(t.categories[c]) == name || catText(c) == name) return static_cast<int>(c);
        return -1;
    };
    if (!picked_.empty()) {  // v1.1 I: the categories picked on this chart
        QColor c = tk.selection;
        c.setAlphaF(0.35f);
        for (std::size_t k = 0; k < nc; ++k) {
            if (dimmed(k)) continue;
            const double a = catStart(k);
            p.fillRect(horizontal ? QRectF(plot.left(), a, plot.width(), step) : QRectF(a, plot.top(), step, plot.height()), c);
        }
    }
    for (const auto& r : format_.xRanges) {
        int i = catIndex(r.from), j = r.to.isEmpty() ? i : catIndex(r.to);
        if (i < 0 || j < 0) continue;
        if (i > j) std::swap(i, j);
        const double a = catStart(static_cast<std::size_t>(i)), b = catStart(static_cast<std::size_t>(j)) + step;
        QColor c = tk.selection;
        c.setAlphaF(0.5f);
        const QRectF rr = horizontal ? QRectF(plot.left(), a, plot.width(), b - a) : QRectF(a, plot.top(), b - a, plot.height());
        p.fillRect(rr, c);
        if (!r.label.isEmpty()) {
            p.setPen(tk.text);
            p.drawText(rr.adjusted(4, 2, -2, 0), Qt::AlignLeft | Qt::AlignTop, fm.elidedText(r.label, Qt::ElideRight, rr.width() - 6));
        }
        hits_.push_back({rr, r.label.isEmpty() ? tr("Highlighted: %1 to %2").arg(catText(static_cast<std::size_t>(i)), catText(static_cast<std::size_t>(j))) : r.label});
    }
    for (const auto& th : format_.thresholds) {
        if (logY && th.value <= 0) continue;
        QColor c = th.color.isValid() ? th.color : tk.warning;
        const double at = horizontal ? std::clamp(valuePos(th.value), plot.left(), plot.right()) : std::clamp(valuePos(th.value), plot.top(), plot.bottom());
        QRectF rr;
        if (horizontal) rr = th.above ? QRectF(at, plot.top(), plot.right() - at, plot.height()) : QRectF(plot.left(), plot.top(), at - plot.left(), plot.height());
        else rr = th.above ? QRectF(plot.left(), plot.top(), plot.width(), at - plot.top()) : QRectF(plot.left(), at, plot.width(), plot.bottom() - at);
        QColor fill = c;
        fill.setAlphaF(0.12f);
        p.fillRect(rr, fill);
        p.setPen(QPen(c, 1));
        if (horizontal) p.drawLine(QPointF(at, plot.top()), QPointF(at, plot.bottom()));
        else p.drawLine(QPointF(plot.left(), at), QPointF(plot.right(), at));
    }

    // grid, value ticks and their labels
    std::vector<double> ticks, minor;
    if (logY) {
        for (double v = a0; v <= a1 * 1.0001; v *= 10) {
            ticks.push_back(v);
            if (v * 10 <= a1 * 1.0001)
                for (int k = 2; k < 10; ++k) minor.push_back(v * k);
        }
    } else {
        ticks = niceTicks(a0, a1, 5);
        for (std::size_t i = 0; i + 1 < ticks.size(); ++i) minor.push_back((ticks[i] + ticks[i + 1]) / 2);
    }
    const auto valueLine = [&](double v) {
        const double y = valuePos(v);
        if (horizontal) p.drawLine(QPointF(y, plot.top()), QPointF(y, plot.bottom()));
        else p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    };
    const auto catLine = [&](std::size_t c) {
        const double x = catCenter(c);
        if (horizontal) p.drawLine(QPointF(plot.left(), x), QPointF(plot.right(), x));
        else p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
    };
    if (format_.gridYMinor) {
        p.setPen(gridPen(true));
        for (double v : minor) valueLine(v);
    }
    if (format_.gridXMinor) {
        p.setPen(gridPen(true));
        for (std::size_t c = 0; c < nc; ++c) catLine(c);
    }
    if (format_.gridXMajor) {
        p.setPen(gridPen(false));
        for (std::size_t c = 0; c < nc; c += static_cast<std::size_t>(every)) catLine(c);
    }
    for (double v : ticks) {
        if (look().grid && format_.gridYMajor) {
            p.setPen(gridPen(false));
            valueLine(v);
        }
        const double y = valuePos(v);
        p.setPen(tk.muted);
        const QString s = stack == Display::Stack::Percent ? percent(v) : fmtNum(v);
        if (horizontal) p.drawText(QRectF(y - 40, plot.bottom() + 2, 80, fm.height()), Qt::AlignCenter, s);
        else p.drawText(QRectF(plot.left() - labelW, y - fm.height() / 2, labelW - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter, s);
    }
    if (twoAxes) {
        p.setPen(tk.muted);
        for (double v : niceTicks(b0, b1, 5)) {
            const double y = plot.bottom() - (v - b0) / (b1 - b0) * plot.height();
            p.drawText(QRectF(plot.right() + 6, y - fm.height() / 2, y2W - 6, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                       pareto ? QLocale().toString(v, 'f', 0) + QStringLiteral(" %") : fmtNum(v));
        }
    }
    // axis titles
    p.setPen(tk.muted);
    if (!bottomTitle.isEmpty())
        p.drawText(QRectF(plot.left(), area.bottom() - fm.height(), plot.width(), fm.height()), Qt::AlignCenter, fm.elidedText(bottomTitle, Qt::ElideRight, plot.width()));
    const auto sideTitle = [&](const QString& s, double x, double rot) {
        p.save();
        p.translate(x, plot.center().y());
        p.rotate(rot);
        p.drawText(QRectF(-plot.height() / 2, -fm.height() / 2, plot.height(), fm.height()), Qt::AlignCenter, fm.elidedText(s, Qt::ElideRight, plot.height()));
        p.restore();
    };
    if (!leftTitle.isEmpty()) sideTitle(leftTitle, area.left() + fm.height() / 2 + 1, -90);
    if (twoAxes && !format_.y2Title.isEmpty()) sideTitle(format_.y2Title, area.right() - fm.height() / 2 - 1, 90);
    // category axis
    p.setPen(tk.text);
    for (std::size_t c = 0; c < nc; c += static_cast<std::size_t>(every)) {
        const QString s = catText(c);
        if (horizontal) {
            p.drawText(QRectF(plot.left() - labelW, catStart(c), labelW - 8, step), Qt::AlignRight | Qt::AlignVCenter, fm.elidedText(s, Qt::ElideRight, labelW - 8));
        } else if (angle > 0) {
            p.save();
            p.translate(catCenter(c), plot.bottom() + 4);
            p.rotate(-angle);
            p.drawText(QRectF(-rotatedW, -fm.height() / 2, rotatedW, fm.height()), Qt::AlignRight | Qt::AlignVCenter, fm.elidedText(s, Qt::ElideRight, rotatedW));
            p.restore();
        } else {
            p.drawText(QRectF(catCenter(c) - step * every / 2, plot.bottom() + 4, step * every, fm.height() * 2), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                       fm.elidedText(s, Qt::ElideRight, step * every - 4));
        }
    }
    p.setPen(QPen(tk.border, 1));
    if (horizontal) p.drawLine(QPointF(valuePos(base), plot.top()), QPointF(valuePos(base), plot.bottom()));
    else p.drawLine(QPointF(plot.left(), valuePos(base)), QPointF(plot.right(), valuePos(base)));

    // marks, clipped to the plot (a fixed axis range may cut them), labels may stand just above it
    p.save();
    p.setClipRect(plot.adjusted(-2, -fm.height() - 6, horizontal ? 80 : 2, 2));
    // v1.1 I: share of the series' total over all categories (no negative values), for one-series charts and lines
    const auto ofAll = [&](std::size_t s, double v) -> QString {
        if (stack == Display::Stack::Percent || std::isnan(v)) return {};
        double sum = 0;
        for (double x : t.values[s]) {
            if (x < 0) return {};
            if (!std::isnan(x)) sum += x;
        }
        return sum > 0 ? tr(" (%1 of the total)").arg(percent(v / sum)) : QString();
    };
    const auto tip = [&](std::size_t s, std::size_t c) {
        QString text = catText(c);
        if (!bars || s >= barSeries) {  // a line: every shown line at this point (the crosshair's values)
            for (std::size_t k = bars ? barSeries : 0; k < t.series.size(); ++k)
                if (shown(k) && !std::isnan(t.values[k][c]))
                    text += QStringLiteral("\n") + qs(t.series[k]) + QStringLiteral(": ") + fmtNum(t.values[k][c]) + ofAll(k, t.values[k][c]);
            return text;
        }
        text += QStringLiteral("\n") + qs(t.series[s]) + QStringLiteral(": ") + fmtNum(t.values[s][c]);
        double total = 0;
        for (std::size_t k = 0; k < barSeries; ++k)
            if (shown(k) && !std::isnan(t.values[k][c])) total += t.values[k][c];
        if (barSeries > 1 && total != 0 && s < barSeries) text += QStringLiteral(" (") + percent(t.values[s][c] / total) + QStringLiteral(")");
        else if (barSeries == 1) text += ofAll(s, t.values[s][c]);
        if (band && s == 0 && !std::isnan(t.bandLo[c]))
            text += QStringLiteral("\n") + (format_.band == ChartFormat::Band::MinMax ? tr("rows from %1 to %2") : tr("p10 %1, p90 %2")).arg(fmtNum(t.bandLo[c]), fmtNum(t.bandHi[c]));
        return text;
    };
    // data labels: all, or only the N largest values shown
    double labelMin = -std::numeric_limits<double>::infinity();
    if (display_.labels && format_.labelTop > 0) {
        std::vector<double> all;
        for (std::size_t s = 0; s < t.series.size(); ++s)
            if (shown(s))
                for (double v : t.values[s])
                    if (!std::isnan(v)) all.push_back(std::fabs(v));
        std::sort(all.begin(), all.end(), std::greater<>());
        if (all.size() > static_cast<std::size_t>(format_.labelTop)) labelMin = all[static_cast<std::size_t>(format_.labelTop) - 1];
    }
    const auto labelled = [&](double v) { return display_.labels && !std::isnan(v) && std::fabs(v) >= labelMin; };
    const auto onFill = [&](const QColor& fill) { return theme::contrastRatio(tk.text, fill) >= theme::contrastRatio(tk.surface, fill) ? tk.text : tk.surface; };
    if (bars) {
        std::vector<std::size_t> shownBars;
        for (std::size_t s = 0; s < barSeries; ++s)
            if (shown(s)) shownBars.push_back(s);
        const std::size_t groups = stack == Display::Stack::None ? std::max<std::size_t>(1, shownBars.size()) : 1;
        const double width = hist ? 0.96 : 0.72;  // a histogram's bins touch
        const double thick = std::max(1.0, step * width / double(groups));
        for (std::size_t k = 0; k < shownBars.size(); ++k) {
            const std::size_t s = shownBars[k];
            for (std::size_t c = 0; c < nc; ++c) {
                if (std::isnan(hi[s][c])) continue;
                const double off = catCenter(c) - step * width / 2 + (groups > 1 ? double(k) * thick : 0);
                const auto grown = [&](double v) { return base + (v - base) * grow_; };  // entry animation
                const double v0 = valuePos(stack == Display::Stack::None ? base : grown(lo[s][c])), v1 = valuePos(grown(hi[s][c]));
                const QRectF r = horizontal ? QRectF(std::min(v0, v1), off, std::max(1.0, std::fabs(v1 - v0)), thick - 1)
                                            : QRectF(off, std::min(v0, v1), thick - 1, std::max(1.0, std::fabs(v1 - v0)));
                QColor fill = static_cast<int>(c) == t.otherIndex ? tk.muted : seriesColor(static_cast<int>(s));
                if (dimmed(c)) fill.setAlphaF(fill.alphaF() * 0.3f);
                QPainterPath bar;
                bar.addRoundedRect(r, format_.barRadius, format_.barRadius);
                fillShape(p, bar, static_cast<int>(s), fill);
                if (labelled(t.values[s][c]) && grow_ >= 1.0) {
                    const QString s2 = stack == Display::Stack::Percent ? percent(hi[s][c] - lo[s][c]) : fmtNum(t.values[s][c]);
                    const double need = horizontal ? fm.horizontalAdvance(s2) + 6 : fm.height() + 4;
                    const bool fits = (horizontal ? r.width() : r.height()) >= need;
                    const auto where = fits ? format_.labelAt : ChartFormat::LabelAt::Outside;
                    p.setPen(where == ChartFormat::LabelAt::Outside ? tk.text : onFill(fill));
                    if (where == ChartFormat::LabelAt::Center) p.drawText(r.adjusted(-30, 0, 30, 0), Qt::AlignCenter, s2);
                    else if (horizontal)
                        p.drawText(where == ChartFormat::LabelAt::Inside ? QRectF(r.right() - 74, r.top(), 70, r.height()) : QRectF(r.right() + 4, r.top(), 70, r.height()),
                                   (where == ChartFormat::LabelAt::Inside ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter, s2);
                    else
                        p.drawText(where == ChartFormat::LabelAt::Inside ? QRectF(r.center().x() - 40, r.top() + 2, 80, fm.height())
                                                                         : QRectF(r.center().x() - 40, r.top() - fm.height() - 1, 80, fm.height()),
                                   Qt::AlignCenter, s2);
                }
                hits_.push_back({r, tip(s, c), static_cast<int>(c)});
            }
        }
    }
    // the band around the first line: min-max or p10-p90 of the rows behind each point
    if (band) {
        QPolygonF poly;
        for (std::size_t c = 0; c < nc; ++c)
            if (!std::isnan(t.bandHi[c])) poly << QPointF(catCenter(c), valuePos(t.bandHi[c]));
        for (std::size_t c = nc; c-- > 0;)
            if (!std::isnan(t.bandLo[c])) poly << QPointF(catCenter(c), valuePos(t.bandLo[c]));
        QColor c = seriesColor(0);
        c.setAlphaF(0.18f);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPolygon(poly);
    }
    // lines: line and area charts, and the line of a combo
    const auto drawSeriesLine = [&](std::size_t s, const std::function<double(std::size_t)>& yOf, bool fill, const std::function<double(std::size_t)>& baseOf) {
        QPainterPath path;
        std::vector<QPointF> pts;
        std::vector<std::size_t> idx;
        for (std::size_t c = 0; c < nc; ++c) {
            const double y = yOf(c);
            if (std::isnan(y)) continue;
            pts.push_back(horizontal ? QPointF(y, catCenter(c)) : QPointF(catCenter(c), y));
            idx.push_back(c);
        }
        if (pts.empty()) return;
        path.moveTo(pts[0]);
        for (std::size_t i = 1; i < pts.size(); ++i) {
            if (display_.curve == Display::Curve::Step || spec_.kind == GalleryKind::StepLine) {
                path.lineTo(QPointF(pts[i].x(), pts[i - 1].y()));
                path.lineTo(pts[i]);
            } else if (display_.curve == Display::Curve::Smooth) {
                const QPointF a = pts[i - 1], b = pts[i];
                const double dx = (b.x() - a.x()) / 2;
                path.cubicTo(QPointF(a.x() + dx, a.y()), QPointF(b.x() - dx, b.y()), b);
            } else {
                path.lineTo(pts[i]);
            }
        }
        // v1.4 S1: an overlay (moving average: dashed; the earlier period: faint and dotted) has the first series' colour
        // (a histogram's density: a solid line in the text colour; a Pareto's running share: the second series' own line)
        const int overlay = s < overlay_.size() && overlay_[s] != 4 ? overlay_[s] : 0;
        QColor col = overlay == 3 ? tk.text : seriesColor(overlay ? 0 : static_cast<int>(s));
        if (overlay == 2) col.setAlphaF(0.55f);
        const auto fit = format_.series.find(static_cast<int>(s));
        ChartFormat::Series sf = fit == format_.series.end() || overlay ? ChartFormat::Series{} : fit->second;
        if (overlay) sf.marker = ChartFormat::Series::Marker::None;
        if (overlay == 1) sf.dash = ChartFormat::Dash::Dash;
        if (overlay == 2) sf.dash = ChartFormat::Dash::Dot;
        if (overlay == 3) sf.width = 2;
        fill = fill && !overlay;
        if (fill) {
            QPainterPath f = path;
            for (std::size_t i = pts.size(); i-- > 0;) f.lineTo(QPointF(pts[i].x(), baseOf(idx[i])));
            f.closeSubpath();
            QColor fc = col;
            const double alpha = format_.fillOpacity >= 0 ? format_.fillOpacity : stack == Display::Stack::None ? 0.25 : 0.55;
            fc.setAlphaF(float(alpha));
            p.setPen(Qt::NoPen);
            if (format_.gradient) {
                const QRectF bb = f.boundingRect();
                QLinearGradient g(bb.topLeft(), bb.bottomLeft());
                QColor end = col;
                end.setAlphaF(float(alpha * 0.08));
                g.setColorAt(0, fc);
                g.setColorAt(1, end);
                p.setBrush(g);
            } else {
                p.setBrush(look().patterns ? QBrush(col, look().pattern(static_cast<int>(s))) : QBrush(fc));
            }
            p.drawPath(f);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(col, sf.width > 0 ? sf.width : look().lineWidth, penStyle(sf.dash), Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        const double ms = sf.markerSize > 0 ? sf.markerSize : look().markerSize;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            if (display_.markers && pts.size() <= 120 && sf.marker != ChartFormat::Series::Marker::None) {
                p.setPen(Qt::NoPen);
                p.setBrush(col);
                drawMarker(p, sf.marker, pts[i], ms);
            }
            const double v = t.values[s][idx[i]];
            if (labelled(v) && pts.size() <= 40 && !overlay) {
                p.setPen(tk.text);
                const double dy = format_.labelAt == ChartFormat::LabelAt::Outside ? -fm.height() - 4 : format_.labelAt == ChartFormat::LabelAt::Inside ? 4 : -fm.height() / 2;
                p.drawText(QRectF(pts[i].x() - 40, pts[i].y() + dy, 80, fm.height()), Qt::AlignCenter, fmtNum(v));
            }
            hits_.push_back({QRectF(pts[i].x() - step / 2, plot.top(), step, plot.height()), tip(s, idx[i]), static_cast<int>(idx[i])});
        }
    };
    p.save();
    if (grow_ < 1.0) {  // entry animation: the lines draw from the left
        const QRectF shown = horizontal ? QRectF(plot.left() - 4, plot.top() - fm.height() - 6, plot.width() + 8, (plot.height() + fm.height() + 10) * grow_)
                                        : QRectF(plot.left() - 4, plot.top() - fm.height() - 6, (plot.width() + 8) * grow_, plot.height() + fm.height() + 10);
        p.setClipRect(shown, Qt::IntersectClip);
    }
    if (hist && t.series.size() > 1)  // the density over the bins
        drawSeriesLine(1, [&](std::size_t c) { return std::isnan(t.values[1][c]) ? t.values[1][c] : valuePos(t.values[1][c]); }, false, {});
    if (lineOf2) {
        if (dual && shown(0))
            drawSeriesLine(0, [&](std::size_t c) { return std::isnan(hi[0][c]) ? hi[0][c] : valuePos(hi[0][c]); }, false, {});
        drawSeriesLine(
            1,
            [&](std::size_t c) {
                const double v = t.values[1][c];
                if (std::isnan(v)) return v;
                return twoAxes ? plot.bottom() - (v - b0) / (b1 - b0) * plot.height() : valuePos(v);
            },
            false, {});
    } else if (!bars) {
        const bool fill = spec_.kind == GalleryKind::Area;
        for (std::size_t s = t.series.size(); s-- > 0;)  // the first series on top
            if (shown(s))
                drawSeriesLine(s, [&](std::size_t c) { return std::isnan(hi[s][c]) ? hi[s][c] : valuePos(hi[s][c]); }, fill,
                               [&](std::size_t c) { return valuePos(std::isnan(lo[s][c]) || stack == Display::Stack::None ? base : lo[s][c]); });
    }
    // v1.4 S1: points of the first series outside their expected range get a ring; change points a dashed line
    if (format_.expectedRange && hasTrendTools() && band && !horizontal) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(tk.warning, 2));
        for (std::size_t c = 0; c < nc; ++c) {
            const double v = hi[0][c];
            if (std::isnan(v) || std::isnan(t.bandLo[c]) || (v >= t.bandLo[c] && v <= t.bandHi[c])) continue;
            const QPointF at(catCenter(c), valuePos(v));
            p.drawEllipse(at, 6.0, 6.0);
            hits_.push_back({QRectF(at.x() - 7, at.y() - 7, 14, 14),
                             tr("%1: %2 is outside its expected range (%3 to %4)").arg(catText(c), fmtNum(t.values[0][c]), fmtNum(t.bandLo[c]), fmtNum(t.bandHi[c])),
                             static_cast<int>(c)});
        }
    }
    if (!horizontal) {
        std::vector<std::size_t> cps = changePts_;
        std::sort(cps.begin(), cps.end());
        double labelEnd = -1e9;  // a label only where it does not run into the one before
        for (std::size_t c : cps) {
            if (c >= nc) continue;
            const double x = catStart(c);
            p.setPen(QPen(tk.warning, 1.5, Qt::DashLine));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            p.setPen(tk.text);
            const QString label = tr("new level");
            if (x + 3 > labelEnd) {
                p.drawText(QRectF(x + 3, plot.top(), 120, fm.height()), Qt::AlignLeft | Qt::AlignTop, label);
                labelEnd = x + 3 + fm.horizontalAdvance(label) + fm.averageCharWidth();
            }
            hits_.push_back({QRectF(x - 3, plot.top(), 6, plot.height()), tr("The level changes from %1 (change point)").arg(catText(c))});
        }
    }
    p.restore();
    // v1.1 I: the crosshair of line, area and combo charts at the category under the mouse
    if (hoverCat_ >= 0 && static_cast<std::size_t>(hoverCat_) < nc && spec_.kind != GalleryKind::Column && grow_ >= 1.0) {
        const double at = catCenter(static_cast<std::size_t>(hoverCat_));
        p.setPen(QPen(tk.muted, 1, Qt::DashLine));
        if (horizontal) p.drawLine(QPointF(plot.left(), at), QPointF(plot.right(), at));
        else p.drawLine(QPointF(at, plot.top()), QPointF(at, plot.bottom()));
    }
    // trend line (and its confidence band)
    if (!trend_.fit.empty() && shown(0)) {
        const auto pt = [&](std::size_t c, double v) { return horizontal ? QPointF(valuePos(v), catCenter(c)) : QPointF(catCenter(c), valuePos(v)); };
        if (format_.trendBand && !trend_.lo.empty()) {
            QPolygonF poly;
            for (std::size_t c = 0; c < nc; ++c) poly << pt(c, trend_.hi[c]);
            for (std::size_t c = nc; c-- > 0;) poly << pt(c, trend_.lo[c]);
            QColor fc = tk.text;
            fc.setAlphaF(0.08f);
            p.setPen(Qt::NoPen);
            p.setBrush(fc);
            p.drawPolygon(poly);
        }
        QPainterPath path;
        bool started = false;
        for (std::size_t c = 0; c < nc; ++c) {
            if (std::isnan(trend_.fit[c]) || (logY && trend_.fit[c] <= 0)) continue;
            if (!started) path.moveTo(pt(c, trend_.fit[c]));
            else path.lineTo(pt(c, trend_.fit[c]));
            started = true;
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(tk.text, 1.5, Qt::DashLine, Qt::RoundCap));
        p.drawPath(path);
    }
    p.restore();
    // reference lines: mean and median of the first series shown, a constant, a target
    std::vector<double> vals;
    for (std::size_t s = 0; s < t.series.size() && vals.empty(); ++s)
        if (shown(s))
            for (std::size_t c = 0; c < nc; ++c)
                if (!std::isnan(t.values[s][c]) && static_cast<int>(c) != t.otherIndex) vals.push_back(t.values[s][c]);
    for (const auto& r : format_.refLines) {
        double v = r.value;
        QString name;
        using K = ChartFormat::RefLine::Kind;
        if (r.kind == K::Mean || r.kind == K::Median) {
            if (vals.empty() || stack == Display::Stack::Percent) continue;
            if (r.kind == K::Mean) {
                v = 0;
                for (double x : vals) v += x;
                v /= double(vals.size());
                name = tr("mean %1");
            } else {
                std::vector<double> sorted = vals;
                std::sort(sorted.begin(), sorted.end());
                const std::size_t m = sorted.size() / 2;
                v = sorted.size() % 2 ? sorted[m] : (sorted[m - 1] + sorted[m]) / 2;
                name = tr("median %1");
            }
        } else {
            name = r.kind == K::Target ? tr("target %1") : QStringLiteral("%1");
        }
        if (logY && v <= 0) continue;
        const double at = valuePos(v);
        if (horizontal ? (at < plot.left() - 0.5 || at > plot.right() + 0.5) : (at < plot.top() - 0.5 || at > plot.bottom() + 0.5)) continue;
        const QString label = r.label.isEmpty() ? name.arg(fmtNum(v)) : r.label;
        p.setPen(r.kind == K::Target ? QPen(tk.text, 1.5, Qt::DashLine) : QPen(tk.muted, 1, r.kind == K::Constant ? Qt::SolidLine : Qt::DashLine));
        QRectF hit;
        if (horizontal) {
            p.drawLine(QPointF(at, plot.top()), QPointF(at, plot.bottom()));
            p.setPen(tk.text);
            p.drawText(QRectF(at + 3, plot.top(), 160, fm.height()), Qt::AlignLeft | Qt::AlignTop, label);
            hit = QRectF(at - 3, plot.top(), 6, plot.height());
        } else {
            p.drawLine(QPointF(plot.left(), at), QPointF(plot.right(), at));
            p.setPen(tk.text);
            p.drawText(QRectF(plot.right() - 200, at - fm.height() - 1, 200, fm.height()), Qt::AlignRight | Qt::AlignBottom, label);
            hit = QRectF(plot.left(), at - 3, plot.width(), 6);
        }
        hits_.push_back({hit, label});
    }
}

// ---- pie and donut
void GalleryChart::paintPie(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    if (t.values.empty()) return;
    double total = 0;
    for (double v : t.values[0])
        if (!std::isnan(v) && v > 0) total += v;
    if (total <= 0) return;
    const double d = std::min(area.width() * 0.6, area.height()) - 16;
    const QRectF pie(area.left() + 8, area.center().y() - d / 2, d, d);
    const bool donut = spec_.kind == GalleryKind::Donut;
    double angle = 90 * 16;  // from 12 o'clock, clockwise
    const QFontMetricsF fm(p.font());
    double ly = area.top() + 8;
    for (std::size_t c = 0; c < t.categories.size(); ++c) {
        const double v = t.values[0][c];
        if (std::isnan(v) || v <= 0) continue;
        const double span = -v / total * 360 * 16 * grow_;  // entry animation: the pie sweeps round
        QColor col = static_cast<int>(c) == t.otherIndex ? look().tokens.muted : seriesColor(static_cast<int>(c));
        if (dimmed(c)) col.setAlphaF(col.alphaF() * 0.3f);
        QPainterPath slice(pie.center());
        slice.arcTo(pie, angle / 16.0, span / 16.0);
        slice.closeSubpath();
        fillShape(p, slice, static_cast<int>(c), col);
        p.setPen(QPen(look().background.alpha() ? look().background : look().tokens.surface, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawPath(slice);
        p.setBrush(col);
        // label column on the right: name, share, value
        const QString text = tr("%1  %2  (%3)").arg(qs(t.categories[c]), percent(v / total), fmtNum(v));
        const QRectF lr(pie.right() + 16, ly, area.right() - pie.right() - 16, fm.height() + 2);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(QRectF(lr.left(), lr.center().y() - 5, 10, 10), 2, 2);
        p.setPen(look().tokens.text);
        p.drawText(lr.adjusted(16, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(text, Qt::ElideRight, lr.width() - 16));
        ly += fm.height() + 6;
        const QString tip = qs(t.categories[c]) + QStringLiteral("\n") + fmtNum(v) + QStringLiteral(" (") + percent(v / total) + QStringLiteral(")");
        // the slice's hit: its bounding box around the mid angle (good enough for a tooltip) and the label
        const double mid = (angle + span / 2) / 16.0 * std::numbers::pi / 180.0;
        const QPointF m(pie.center().x() + std::cos(mid) * d * 0.35, pie.center().y() - std::sin(mid) * d * 0.35);
        hits_.push_back({QRectF(m.x() - d * 0.12, m.y() - d * 0.12, d * 0.24, d * 0.24), tip, static_cast<int>(c)});
        hits_.push_back({lr, tip, static_cast<int>(c)});
        angle += span;
    }
    if (donut) {
        const double hole = d * 0.55;
        const QRectF h(pie.center().x() - hole / 2, pie.center().y() - hole / 2, hole, hole);
        p.setPen(Qt::NoPen);
        p.setBrush(look().background.alpha() ? look().background : look().tokens.surface);
        p.drawEllipse(h);
        p.setPen(look().tokens.text);
        QFont f = p.font();
        f.setPointSizeF(f.pointSizeF() * 1.6);
        f.setBold(true);
        p.save();
        p.setFont(f);
        p.drawText(h.adjusted(0, 0, 0, -hole * 0.15), Qt::AlignCenter, fmtNum(total));
        p.restore();
        p.setPen(look().tokens.muted);
        p.drawText(h.adjusted(0, hole * 0.3, 0, 0), Qt::AlignCenter, tr("total"));
    }
}

// v1.4 S1 ---- treemap: positive values as rectangles of their share (squarified: rows of near-square cells)
void GalleryChart::paintTreemap(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    if (t.values.empty()) return;
    std::vector<std::pair<double, std::size_t>> items;
    double total = 0;
    for (std::size_t c = 0; c < t.categories.size(); ++c)
        if (!std::isnan(t.values[0][c]) && t.values[0][c] > 0) items.push_back({t.values[0][c], c}), total += t.values[0][c];
    if (total <= 0) return;
    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const QRectF box = area.adjusted(2, 2, -2, -2);
    const double scale = box.width() * box.height() / total;  // px² per unit
    const QFontMetricsF fm(p.font());
    const auto& tk = look().tokens;
    QRectF free = box;
    const auto worst = [](const std::vector<double>& row, double side) {
        double sum = 0, mx = 0, mn = std::numeric_limits<double>::infinity();
        for (double a : row) sum += a, mx = std::max(mx, a), mn = std::min(mn, a);
        return std::max(side * side * mx / (sum * sum), (sum * sum) / (side * side * mn));
    };
    std::size_t i = 0;
    while (i < items.size()) {
        const double side = std::min(free.width(), free.height());
        std::vector<double> row;
        std::size_t j = i;
        while (j < items.size()) {
            std::vector<double> next = row;
            next.push_back(items[j].first * scale);
            if (!row.empty() && worst(next, side) > worst(row, side)) break;
            row = std::move(next);
            ++j;
        }
        double sum = 0;
        for (double a : row) sum += a;
        const bool alongWidth = free.width() >= free.height();  // the row stands along the shorter side
        const double thick = sum / side;
        double pos = 0;
        for (std::size_t k = i; k < j; ++k) {
            const double len = row[k - i] / thick;
            const QRectF r = alongWidth ? QRectF(free.left(), free.top() + pos, thick, len) : QRectF(free.left() + pos, free.top(), len, thick);
            pos += len;
            const std::size_t c = items[k].second;
            QColor col = static_cast<int>(c) == t.otherIndex ? tk.muted : seriesColor(static_cast<int>(c));
            if (dimmed(c)) col.setAlphaF(col.alphaF() * 0.3f);
            QPainterPath cell;
            const QRectF inner = r.adjusted(1, 1, -1, -1);
            cell.addRoundedRect(QRectF(inner.topLeft(), inner.size() * grow_), 2, 2);
            fillShape(p, cell, static_cast<int>(c), col);
            const QString share = percent(items[k].first / total);
            if (grow_ >= 1.0 && inner.width() > 40 && inner.height() > fm.height() * 2 + 4) {
                p.setPen(theme::contrastRatio(tk.text, col) >= theme::contrastRatio(tk.surface, col) ? tk.text : tk.surface);
                const QRectF tr2 = inner.adjusted(4, 2, -4, -2);
                p.drawText(QRectF(tr2.left(), tr2.top(), tr2.width(), fm.height()), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(qs(t.categories[c]), Qt::ElideRight, tr2.width()));
                p.drawText(QRectF(tr2.left(), tr2.top() + fm.height(), tr2.width(), fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                           fm.elidedText(fmtNum(items[k].first) + QStringLiteral("  ") + share, Qt::ElideRight, tr2.width()));
            }
            hits_.push_back({r, qs(t.categories[c]) + QStringLiteral("\n") + fmtNum(items[k].first) + QStringLiteral(" (") + share + QStringLiteral(")"), static_cast<int>(c)});
        }
        free = alongWidth ? free.adjusted(thick, 0, 0, 0) : free.adjusted(0, thick, 0, 0);
        i = j;
    }
}

// v1.4 S1 ---- funnel: one centred bar per stage, as wide as its value, with the share kept from the first stage
void GalleryChart::paintFunnel(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    if (t.values.empty() || t.categories.empty()) return;
    double mx = 0, first = std::numeric_limits<double>::quiet_NaN();
    for (std::size_t c = 0; c < t.categories.size(); ++c) {
        const double v = t.values[0][c];
        if (std::isnan(v) || v <= 0) continue;
        mx = std::max(mx, v);
        if (std::isnan(first)) first = v;
    }
    if (mx <= 0) return;
    const QFontMetricsF fm(p.font());
    const auto& tk = look().tokens;
    const double labelW = std::min(area.width() * 0.28, 180.0);
    const QRectF plot = area.adjusted(labelW, 4, -std::min(area.width() * 0.22, 150.0), -4);
    const std::size_t n = t.categories.size();
    const double step = plot.height() / double(n);
    for (std::size_t c = 0; c < n; ++c) {
        const double v = t.values[0][c];
        const double y = plot.top() + double(c) * step;
        p.setPen(tk.text);
        p.drawText(QRectF(area.left(), y, labelW - 8, step), Qt::AlignRight | Qt::AlignVCenter, fm.elidedText(qs(t.categories[c]), Qt::ElideRight, labelW - 8));
        if (std::isnan(v) || v <= 0) continue;
        const double w = plot.width() * v / mx * grow_;
        const QRectF r(plot.center().x() - w / 2, y + step * 0.08, std::max(1.0, w), step * 0.84);
        QColor col = static_cast<int>(c) == t.otherIndex ? tk.muted : seriesColor(0);
        if (dimmed(c)) col.setAlphaF(col.alphaF() * 0.3f);
        QPainterPath bar;
        bar.addRoundedRect(r, format_.barRadius, format_.barRadius);
        fillShape(p, bar, 0, col);
        const QString kept = percent(v / first);
        p.setPen(tk.text);
        p.drawText(QRectF(plot.right() + 8, y, area.right() - plot.right() - 8, step), Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(fmtNum(v) + QStringLiteral("  ") + kept, Qt::ElideRight, area.right() - plot.right() - 8));
        hits_.push_back({QRectF(plot.left(), y, plot.width(), step), tr("%1\n%2 (%3 of the first stage)").arg(qs(t.categories[c]), fmtNum(v), kept), static_cast<int>(c)});
    }
}

// v1.4 S1 ---- slope: each series from the first to the last category (period) that has values, on one scale
void GalleryChart::paintSlope(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    const std::size_t nc = t.categories.size();
    if (t.values.empty() || nc < 2) return;
    std::size_t c0 = nc, c1 = 0;
    for (const auto& s : t.values)
        for (std::size_t c = 0; c < nc; ++c)
            if (!std::isnan(s[c])) c0 = std::min(c0, c), c1 = std::max(c1, c);
    if (c0 >= c1) return;
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    for (std::size_t s = 0; s < t.series.size(); ++s)
        if (shown(s))
            for (std::size_t c : {c0, c1})
                if (!std::isnan(t.values[s][c])) lo = std::min(lo, t.values[s][c]), hi = std::max(hi, t.values[s][c]);
    if (!std::isfinite(lo)) return;
    const auto [a0, a1] = niceRange(lo, hi, false);
    const QFontMetricsF fm(p.font());
    const auto& tk = look().tokens;
    const double side = std::min(area.width() * 0.3, 200.0);
    const QRectF plot = area.adjusted(side, fm.height() + 8, -side, -4);
    const auto y = [&](double v) { return plot.bottom() - (v - a0) / (a1 - a0) * plot.height(); };
    p.setPen(tk.text);
    p.drawText(QRectF(plot.left() - 80, area.top(), 160, fm.height()), Qt::AlignCenter, categoryText(c0));
    p.drawText(QRectF(plot.right() - 80, area.top(), 160, fm.height()), Qt::AlignCenter, categoryText(c1));
    p.setPen(QPen(tk.border, 1));
    p.drawLine(QPointF(plot.left(), plot.top()), QPointF(plot.left(), plot.bottom()));
    p.drawLine(QPointF(plot.right(), plot.top()), QPointF(plot.right(), plot.bottom()));
    for (std::size_t s = 0; s < t.series.size(); ++s) {
        const double v0 = t.values[s][c0], v1 = t.values[s][c1];
        if (!shown(s) || std::isnan(v0) || std::isnan(v1)) continue;
        const QColor col = seriesColor(static_cast<int>(s));
        const QPointF p0(plot.left(), y(v0)), p1(plot.left() + (plot.right() - plot.left()) * grow_, y(v0 + (v1 - v0) * grow_));
        p.setPen(QPen(col, look().lineWidth + 0.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(p0, p1);
        p.setPen(Qt::NoPen);
        p.setBrush(col);
        p.drawEllipse(p0, 3.5, 3.5);
        p.drawEllipse(p1, 3.5, 3.5);
        const QString name = qs(t.series[s]);
        p.setPen(tk.text);
        p.drawText(QRectF(area.left(), p0.y() - fm.height() / 2, side - 8, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                   fm.elidedText(name + QStringLiteral("  ") + fmtNum(v0), Qt::ElideLeft, side - 8));
        if (grow_ >= 1.0)
            p.drawText(QRectF(plot.right() + 8, p1.y() - fm.height() / 2, side - 8, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                       fm.elidedText(fmtNum(v1) + QStringLiteral("  ") + name, Qt::ElideRight, side - 8));
        const double change = v0 != 0 ? (v1 - v0) / std::fabs(v0) : std::numeric_limits<double>::quiet_NaN();
        hits_.push_back({QRectF(QPointF(plot.left(), std::min(p0.y(), p1.y()) - 4), QPointF(plot.right(), std::max(p0.y(), p1.y()) + 4)),
                         tr("%1\n%2: %3\n%4: %5%6").arg(name, categoryText(c0), fmtNum(v0), categoryText(c1), fmtNum(v1),
                                                         std::isnan(change) ? QString() : QStringLiteral(" (") + (change >= 0 ? QStringLiteral("+") : QString()) + percent(change) + QStringLiteral(")"))});
    }
}

// ---- rose: stacked petals per sector, north up, clockwise
void GalleryChart::paintRose(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    const std::size_t n = t.categories.size();
    if (n == 0) return;
    std::vector<double> stackTop(n, 0);
    for (const auto& s : t.values)
        for (std::size_t i = 0; i < n; ++i) stackTop[i] += s[i];
    const double all = t.total > 0 ? t.total : 1;
    double maxV = *std::max_element(stackTop.begin(), stackTop.end());
    if (display_.percent) maxV /= all;
    if (!(maxV > 0)) return;
    const QFontMetricsF fm(p.font());
    const double r = std::min(area.width(), area.height()) / 2 - fm.height() * 1.6;
    const QPointF c = area.center();
    const auto& tk = look().tokens;
    // rings with their labels
    const int rings = std::clamp(display_.rings, 1, 8);
    for (int k = 1; k <= rings; ++k) {
        const double rr = r * k / rings;
        p.setPen(QPen(tk.border, 1, Qt::DotLine));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, rr, rr);
    }
    const double width = 360.0 / double(n);
    for (std::size_t i = 0; i < n; ++i) {
        // sector i is centred on i * width degrees from north, clockwise; Qt angles are counter-clockwise from 3 o'clock
        const double start = 90 - (double(i) * width + width / 2);
        double inner = 0;
        for (std::size_t s = 0; s < t.series.size(); ++s) {
            double v = t.values[s][i];
            if (display_.percent) v /= all;
            if (!(v > 0)) continue;
            const double r0 = r * inner / maxV * grow_, r1 = r * (inner + v) / maxV * grow_;
            QPainterPath path;
            path.arcMoveTo(QRectF(c.x() - r1, c.y() - r1, 2 * r1, 2 * r1), start);
            path.arcTo(QRectF(c.x() - r1, c.y() - r1, 2 * r1, 2 * r1), start, width * 0.92);
            path.arcTo(QRectF(c.x() - r0, c.y() - r0, 2 * r0, 2 * r0), start + width * 0.92, -width * 0.92);
            path.closeSubpath();
            QColor petal = seriesColor(static_cast<int>(s));
            if (dimmed(i)) petal.setAlphaF(petal.alphaF() * 0.3f);
            fillShape(p, path, static_cast<int>(s), petal);
            p.setPen(QPen(look().background.alpha() ? look().background : tk.surface, 0.8));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            const QString tip = tr("%1: %2\n%3 rows (%4)").arg(qs(t.categories[i]), qs(t.series[s]), fmtNum(t.values[s][i]), percent(t.values[s][i] / all));
            hits_.push_back({path.boundingRect(), tip, static_cast<int>(i)});
            inner += v;
        }
    }
    // sector labels (every one up to 16, else the main ones)
    p.setPen(tk.text);
    const std::size_t every = n <= 16 ? 1 : n / 8;
    for (std::size_t i = 0; i < n; i += every) {
        const double a = (double(i) * width) * std::numbers::pi / 180.0;
        const QPointF at(c.x() + std::sin(a) * (r + fm.height() * 0.9), c.y() - std::cos(a) * (r + fm.height() * 0.9));
        p.drawText(QRectF(at.x() - 30, at.y() - fm.height() / 2, 60, fm.height()), Qt::AlignCenter, qs(t.categories[i]));
    }
    if (t.calmRows > 0) {
        p.setPen(tk.muted);
        p.drawText(QRectF(area.left(), area.bottom() - fm.height(), area.width(), fm.height()), Qt::AlignLeft,
                   tr("Calm (below %1): %2 rows (%3), not in the petals").arg(fmtNum(spec_.calm), fmtNum(t.calmRows), percent(t.calmRows / (t.total + t.calmRows))));
    }
    // ring labels last (petals never hide them), on the bearing between N and NNE (off the compass labels)
    p.setPen(tk.muted);
    const double bearing = qDegreesToRadians(11.25);
    for (int k = 1; k <= rings; ++k) {
        const double rr = r * k / rings;
        const double v = maxV * k / rings;
        const QPointF at(c.x() + rr * std::sin(bearing), c.y() - rr * std::cos(bearing));
        p.drawText(QRectF(at.x() + 2, at.y() - fm.height(), 80, fm.height()), Qt::AlignLeft | Qt::AlignBottom,
                   display_.percent ? percent(v) : fmtNum(v));
    }
}

// ---- radar: one axis per measure (normalised 0..1 over the categories), one polygon per category
void GalleryChart::paintRadar(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    const std::size_t axes = t.series.size(), polys = std::min<std::size_t>(t.categories.size(), 8);
    if (axes < 3 || polys == 0) {
        p.setPen(look().tokens.muted);
        p.drawText(area, Qt::AlignCenter, tr("A radar chart needs at least 3 measures."));
        return;
    }
    const QFontMetricsF fm(p.font());
    const double r = std::min(area.width(), area.height()) / 2 - fm.height() * 2;
    const QPointF c = area.center();
    const auto pointAt = [&](std::size_t axis, double f) {
        const double a = 2 * std::numbers::pi * double(axis) / double(axes);
        return QPointF(c.x() + std::sin(a) * r * f, c.y() - std::cos(a) * r * f);
    };
    const auto& tk = look().tokens;
    for (int k = 1; k <= std::clamp(display_.rings, 1, 8); ++k) {
        QPolygonF ring;
        for (std::size_t a = 0; a < axes; ++a) ring << pointAt(a, double(k) / display_.rings);
        p.setPen(QPen(tk.border, 1, Qt::DotLine));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(ring);
    }
    std::vector<double> lo(axes, std::numeric_limits<double>::infinity()), hi(axes, -std::numeric_limits<double>::infinity());
    for (std::size_t a = 0; a < axes; ++a)
        for (std::size_t k = 0; k < polys; ++k)
            if (!std::isnan(t.values[a][k])) lo[a] = std::min(lo[a], t.values[a][k]), hi[a] = std::max(hi[a], t.values[a][k]);
    for (std::size_t a = 0; a < axes; ++a) {
        p.setPen(QPen(tk.border, 1));
        p.drawLine(c, pointAt(a, 1));
        p.setPen(tk.text);
        const QPointF at = pointAt(a, 1.12);
        p.drawText(QRectF(at.x() - 60, at.y() - fm.height() / 2, 120, fm.height()), Qt::AlignCenter, fm.elidedText(qs(t.series[a]), Qt::ElideRight, 118));
    }
    for (std::size_t k = 0; k < polys; ++k) {
        QPolygonF poly;
        QString tip = qs(t.categories[k]);
        for (std::size_t a = 0; a < axes; ++a) {
            const double v = t.values[a][k];
            const double f = std::isnan(v) ? 0 : hi[a] > lo[a] ? 0.1 + 0.9 * (v - lo[a]) / (hi[a] - lo[a]) : 1.0;
            poly << pointAt(a, f);
            tip += QStringLiteral("\n") + qs(t.series[a]) + QStringLiteral(": ") + fmtNum(v);
        }
        QColor fill = seriesColor(static_cast<int>(k));
        fill.setAlphaF(0.15f);
        p.setBrush(fill);
        p.setPen(QPen(seriesColor(static_cast<int>(k)), look().lineWidth));
        p.drawPolygon(poly);
        hits_.push_back({poly.boundingRect(), tip});
    }
}

// ---- bubble: one bubble per category at (measure 1, measure 2), sized by measure 3 or the rows
void GalleryChart::paintBubble(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    if (t.series.size() < 2) {
        p.setPen(look().tokens.muted);
        p.drawText(area, Qt::AlignCenter, tr("A bubble chart needs a value and a y column."));
        return;
    }
    double x0 = std::numeric_limits<double>::infinity(), x1 = -x0, y0 = x0, y1 = -x0, s1 = 0;
    for (std::size_t c = 0; c < t.categories.size(); ++c) {
        const double x = t.values[0][c], y = t.values[1][c];
        if (std::isnan(x) || std::isnan(y)) continue;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        if (t.series.size() > 2 && !std::isnan(t.values[2][c])) s1 = std::max(s1, std::fabs(t.values[2][c]));
    }
    if (!std::isfinite(x0)) return;
    std::tie(x0, x1) = niceRange(x0, x1, false);
    std::tie(y0, y1) = niceRange(y0, y1, false);
    const QFontMetricsF fm(p.font());
    const double labelW = tickRoom(fm, niceTicks(y0, y1, 5));
    const QRectF plot = area.adjusted(labelW, 8, -16, -fm.height() * 2 - 6);
    const auto& tk = look().tokens;
    for (double v : niceTicks(y0, y1, 5)) {
        const double y = plot.bottom() - (v - y0) / (y1 - y0) * plot.height();
        p.setPen(gridPen(false));
        if (look().grid && format_.gridYMajor) p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(tk.muted);
        p.drawText(QRectF(area.left(), y - fm.height() / 2, labelW - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter, fmtNum(v));
    }
    for (double v : niceTicks(x0, x1, 5)) {
        const double x = plot.left() + (v - x0) / (x1 - x0) * plot.width();
        p.setPen(tk.muted);
        p.drawText(QRectF(x - 40, plot.bottom() + 2, 80, fm.height()), Qt::AlignCenter, fmtNum(v));
    }
    p.drawText(QRectF(plot.left(), plot.bottom() + fm.height() + 2, plot.width(), fm.height()), Qt::AlignCenter, qs(t.series[0]));
    const double maxR = std::min(plot.width(), plot.height()) / 10;
    for (std::size_t c = 0; c < t.categories.size(); ++c) {
        const double x = t.values[0][c], y = t.values[1][c];
        if (std::isnan(x) || std::isnan(y)) continue;
        const double sz = t.series.size() > 2 && s1 > 0 && !std::isnan(t.values[2][c]) ? std::sqrt(std::fabs(t.values[2][c]) / s1) : 0.5;
        const double rr = std::max(3.0, maxR * sz);
        const QPointF at(plot.left() + (x - x0) / (x1 - x0) * plot.width(), plot.bottom() - (y - y0) / (y1 - y0) * plot.height());
        QColor col = seriesColor(static_cast<int>(c));
        col.setAlphaF(dimmed(c) ? 0.2f : 0.7f);
        p.setPen(QPen(seriesColor(static_cast<int>(c)), 1));
        p.setBrush(col);
        p.drawEllipse(at, rr, rr);
        QString tip = qs(t.categories[c]);
        for (std::size_t s = 0; s < t.series.size(); ++s) tip += QStringLiteral("\n") + qs(t.series[s]) + QStringLiteral(": ") + fmtNum(t.values[s][c]);
        hits_.push_back({QRectF(at.x() - rr, at.y() - rr, 2 * rr, 2 * rr), tip, static_cast<int>(c)});
        if (display_.labels || t.categories.size() <= 12) {
            p.setPen(tk.text);
            p.drawText(QRectF(at.x() + rr + 2, at.y() - fm.height() / 2, 120, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, qs(t.categories[c]));
        }
    }
}

// ---- waterfall: each category adds its value to the running total; the last bar is the total
void GalleryChart::paintWaterfall(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    if (t.values.empty()) return;
    const std::size_t n = t.categories.size();
    std::vector<double> from(n + 1), to(n + 1);
    double run = 0, lo = 0, hi = 0;
    for (std::size_t c = 0; c < n; ++c) {
        const double v = std::isnan(t.values[0][c]) ? 0 : t.values[0][c];
        from[c] = run;
        run += v;
        to[c] = run;
        lo = std::min({lo, from[c], to[c]});
        hi = std::max({hi, from[c], to[c]});
    }
    from[n] = 0;
    to[n] = run;
    const auto [a0, a1] = niceRange(lo, hi, true);
    const QFontMetricsF fm(p.font());
    const double labelW = tickRoom(fm, niceTicks(a0, a1, 5));
    const QRectF plot = area.adjusted(labelW, 6, -12, -(fm.height() * 2 + 8));
    const auto& tk = look().tokens;
    const auto yOf = [&](double v) { return plot.bottom() - (v - a0) / (a1 - a0) * plot.height(); };
    for (double v : niceTicks(a0, a1, 5)) {
        p.setPen(gridPen(false));
        if (look().grid && format_.gridYMajor) p.drawLine(QPointF(plot.left(), yOf(v)), QPointF(plot.right(), yOf(v)));
        p.setPen(tk.muted);
        p.drawText(QRectF(area.left(), yOf(v) - fm.height() / 2, labelW - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter, fmtNum(v));
    }
    const double band = plot.width() / double(n + 1);
    for (std::size_t c = 0; c <= n; ++c) {
        const bool total = c == n;
        const double y0 = yOf(from[c]), y1 = yOf(to[c]);
        const QRectF r(plot.left() + double(c) * band + band * 0.15, std::min(y0, y1), band * 0.7, std::max(1.0, std::fabs(y1 - y0)));
        QColor col = total ? seriesColor(0) : to[c] >= from[c] ? tk.success : tk.danger;
        if (!total && dimmed(c)) col.setAlphaF(col.alphaF() * 0.3f);
        QPainterPath bar;
        bar.addRoundedRect(r, format_.barRadius, format_.barRadius);
        fillShape(p, bar, total ? 0 : to[c] >= from[c] ? 1 : 2, col);
        if (c + 1 <= n && !total) {
            p.setPen(QPen(tk.muted, 1, Qt::DashLine));
            p.drawLine(QPointF(r.right(), y1), QPointF(r.right() + band * 0.3, y1));
        }
        p.setPen(tk.text);
        const QString name = total ? tr("Total") : qs(t.categories[c]);
        p.drawText(QRectF(r.center().x() - band / 2, plot.bottom() + 4, band, fm.height() * 2), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                   fm.elidedText(name, Qt::ElideRight, band * 2 - 4));
        const double change = to[c] - from[c];
        hits_.push_back({r, total ? tr("Total: %1").arg(fmtNum(run)) : tr("%1: %2%3 (running total %4)").arg(name, change >= 0 ? QStringLiteral("+") : QString(), fmtNum(change), fmtNum(to[c])),
                         total ? -1 : static_cast<int>(c)});
        if (display_.labels) p.drawText(QRectF(r.center().x() - 40, r.top() - fm.height() - 1, 80, fm.height()), Qt::AlignCenter, fmtNum(total ? run : change));
    }
}

// ---- KPI card: the value, the change of the last period and a sparkline
void GalleryChart::paintKpi(QPainter& p, const QRectF& area) {
    const auto& t = table_;
    const auto& tk = look().tokens;
    // Final night O2: the number grows with the card (3.2x the text at least, up to 6x): a third of the
    // card's height with a trend line under it, half of it without; never wider than the card.
    const QFontMetricsF fm(p.font());
    const bool trend = !t.values.empty() && t.values[0].size() >= 2;
    const double room = std::max(0.0, area.height() - fm.height() - 12 - (trend ? fm.height() + 36 : 0));
    double scale = std::clamp(room * (trend ? 0.55 : 0.8) / fm.height(), 3.2, 6.0);
    QFont big = p.font();
    big.setBold(true);
    const QString number = fmtNum(t.total);
    const bool pixels = p.font().pointSizeF() <= 0;  // the plot style's fonts may be set in pixels (pointSizeF() is then -1)
    for (;; scale -= 0.2) {
        if (pixels) big.setPixelSize(std::max(1, static_cast<int>(std::lround(p.font().pixelSize() * scale))));
        else big.setPointSizeF(p.font().pointSizeF() * scale);
        if (scale <= 3.2 || QFontMetricsF(big).horizontalAdvance(number) <= area.width() - 16) break;
    }
    const QFontMetricsF fb(big);
    p.setPen(tk.muted);
    p.drawText(QRectF(area.left() + 8, area.top() + 4, area.width() - 16, fm.height()), Qt::AlignLeft, title());
    p.save();
    p.setFont(big);
    p.setPen(tk.text);
    const QRectF vr(area.left() + 8, area.top() + fm.height() + 8, area.width() - 16, fb.height());
    p.drawText(vr, Qt::AlignLeft | Qt::AlignVCenter, number);
    p.restore();
    hits_.push_back({vr, tr("%1 over %2 rows").arg(fmtNum(t.total), QLocale().toString(qulonglong(t.info.rowsIn)))});
    if (t.values.empty() || t.values[0].size() < 2) return;
    const auto& s = t.values[0];
    std::size_t last = s.size() - 1;
    while (last > 0 && std::isnan(s[last])) --last;
    std::size_t prev = last > 0 ? last - 1 : 0;
    while (prev > 0 && std::isnan(s[prev])) --prev;
    if (last > 0 && !std::isnan(s[prev]) && s[prev] != 0) {
        const double ch = (s[last] - s[prev]) / std::fabs(s[prev]);
        p.setPen(ch >= 0 ? tk.successText : tk.dangerText);
        p.drawText(QRectF(vr.left(), vr.bottom() + 2, vr.width(), fm.height()), Qt::AlignLeft,
                   tr("%1%2 against the previous %3 (%4 → %5)")
                       .arg(ch >= 0 ? QStringLiteral("▲ +") : QStringLiteral("▼ "), percent(ch), qs(t.bucket), qs(t.categories[prev]), qs(t.categories[last])));
    }
    // sparkline
    const QRectF sp(area.left() + 8, vr.bottom() + fm.height() + 10, area.width() - 16, std::max(24.0, area.bottom() - vr.bottom() - fm.height() - 16));
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    for (double v : s)
        if (!std::isnan(v)) lo = std::min(lo, v), hi = std::max(hi, v);
    if (!std::isfinite(lo)) return;
    if (!(hi > lo)) hi = lo + 1;
    QPainterPath path;
    bool started = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (std::isnan(s[i])) continue;
        const QPointF at(sp.left() + double(i) / double(s.size() - 1) * sp.width(), sp.bottom() - (s[i] - lo) / (hi - lo) * sp.height());
        if (!started) path.moveTo(at);
        else path.lineTo(at);
        started = true;
    }
    p.setPen(QPen(seriesColor(0), look().lineWidth));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    hits_.push_back({sp, tr("%1 to %2, per %3").arg(qs(t.categories.front()), qs(t.categories.back()), qs(t.bucket))});
}

}  // namespace eda::ui
