#include "ui/theme/PlotStyle.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QSettings>

#include <algorithm>
#include <cmath>

namespace eda::ui::plotstyle {

namespace {

QString tr(const char* s) { return QCoreApplication::translate("PlotStyle", s); }

struct PaletteInfo {
    Palette id;
    const char* key;
    const char* name;
};
// Sources (docs/DEPENDENCIES.md): Okabe & Ito 2008; viridis (CC0, 8 even samples); ColorBrewer Set2, Dark2,
// Paired (Apache-2.0); d3 category10 (ISC); violet steps of the design tokens.
const PaletteInfo kPalettes[] = {
    {Palette::OkabeIto, "okabe_ito", QT_TRANSLATE_NOOP("PlotStyle", "Okabe-Ito (colour-blind safe)")},
    {Palette::Viridis, "viridis", QT_TRANSLATE_NOOP("PlotStyle", "Viridis")},
    {Palette::Set2, "set2", QT_TRANSLATE_NOOP("PlotStyle", "ColorBrewer Set2")},
    {Palette::Dark2, "dark2", QT_TRANSLATE_NOOP("PlotStyle", "ColorBrewer Dark2")},
    {Palette::Paired, "paired", QT_TRANSLATE_NOOP("PlotStyle", "ColorBrewer Paired")},
    {Palette::Classic10, "classic10", QT_TRANSLATE_NOOP("PlotStyle", "Classic 10")},
    {Palette::MonoViolet, "mono_violet", QT_TRANSLATE_NOOP("PlotStyle", "Monochrome violet")},
    {Palette::Ocean, "ocean", QT_TRANSLATE_NOOP("PlotStyle", "Ocean (blues and teals)")},
    {Palette::Candy, "candy", QT_TRANSLATE_NOOP("PlotStyle", "Candy (bright)")},
    {Palette::Slate, "slate", QT_TRANSLATE_NOOP("PlotStyle", "Slate (light on dark)")},
    {Palette::Print, "print", QT_TRANSLATE_NOOP("PlotStyle", "Print (greys)")},
};
const std::pair<Preset, const char*> kPresets[] = {{Preset::Aurora, "aurora"}, {Preset::Ocean, "ocean"}, {Preset::Candy, "candy"},
                                                   {Preset::Slate, "slate"},   {Preset::Print, "print"},  {Preset::Custom, "custom"}};
const std::pair<Background, const char*> kBackgrounds[] = {{Background::Workspace, "workspace"}, {Background::White, "white"},
                                                           {Background::LightGrey, "light_grey"}, {Background::Transparent, "transparent"},
                                                           {Background::Dark, "dark"}};
const std::pair<Legend, const char*> kLegends[] = {{Legend::Top, "top"}, {Legend::Bottom, "bottom"}, {Legend::Right, "right"}, {Legend::Hidden, "hidden"}};

std::vector<QColor> colorsOf(std::initializer_list<const char*> hex) {
    std::vector<QColor> out;
    for (const char* h : hex) out.emplace_back(QString::fromLatin1(h));
    return out;
}

template <class E, std::size_t N>
E read(const QJsonObject& o, const char* key, const std::pair<E, const char*> (&table)[N], E fallback) {
    const QString v = o.value(QLatin1String(key)).toString();
    for (const auto& [e, k] : table)
        if (v == QLatin1String(k)) return e;
    return fallback;
}
template <class E, std::size_t N>
const char* keyOf(E e, const std::pair<E, const char*> (&table)[N]) {
    for (const auto& [x, k] : table)
        if (x == e) return k;
    return table[0].second;
}

double clampOr(const QJsonValue& v, double lo, double hi, double fallback) {
    const double d = v.toDouble(std::nan(""));
    return std::isfinite(d) && d >= lo && d <= hi ? d : fallback;
}
int sizeOr(const QJsonValue& v) {
    const int pt = v.toInt(0);
    return pt >= kMinPt && pt <= kMaxPt ? pt : 0;
}

QColor mix(const QColor& a, const QColor& b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(float(a.redF() * (1 - t) + b.redF() * t), float(a.greenF() * (1 - t) + b.greenF() * t),
                            float(a.blueF() * (1 - t) + b.blueF() * t));
}

}  // namespace

const std::vector<Palette>& allPalettes() {
    static const std::vector<Palette> all = [] {
        std::vector<Palette> v;
        for (const auto& p : kPalettes) v.push_back(p.id);
        return v;
    }();
    return all;
}

QString paletteName(Palette p) {
    for (const auto& i : kPalettes)
        if (i.id == p) return tr(i.name);
    return {};
}

const std::vector<QColor>& paletteColors(Palette p, bool dark) {
    static const std::vector<QColor> okabeLight(theme::chartPalette(false).begin(), theme::chartPalette(false).end());
    static const std::vector<QColor> okabeDark(theme::chartPalette(true).begin(), theme::chartPalette(true).end());
    static const std::vector<QColor> viridis = colorsOf({"#440154", "#46327E", "#365C8D", "#277F8E", "#1FA187", "#4AC16D", "#A0DA39", "#FDE725"});
    static const std::vector<QColor> set2 = colorsOf({"#66C2A5", "#FC8D62", "#8DA0CB", "#E78AC3", "#A6D854", "#FFD92F", "#E5C494", "#B3B3B3"});
    static const std::vector<QColor> dark2 = colorsOf({"#1B9E77", "#D95F02", "#7570B3", "#E7298A", "#66A61E", "#E6AB02", "#A6761D", "#666666"});
    static const std::vector<QColor> paired = colorsOf({"#A6CEE3", "#1F78B4", "#B2DF8A", "#33A02C", "#FB9A99", "#E31A1C", "#FDBF6F", "#FF7F00",
                                                        "#CAB2D6", "#6A3D9A", "#FFFF99", "#B15928"});
    static const std::vector<QColor> classic = colorsOf({"#1F77B4", "#FF7F0E", "#2CA02C", "#D62728", "#9467BD", "#8C564B", "#E377C2", "#7F7F7F",
                                                         "#BCBD22", "#17BECF"});
    // light and dark steps alternate, so neighbouring series differ; lifted on a dark background
    static const std::vector<QColor> violetLight = colorsOf({"#6D28D9", "#A78BFA", "#2E1065", "#C4B5FD", "#8B5CF6", "#4C1D95"});
    static const std::vector<QColor> violetDark = colorsOf({"#A78BFA", "#DDD6FE", "#8B5CF6", "#EDE9FE", "#C4B5FD", "#7C3AED"});
    // v1.1 T (each colour >= 3:1 against the chart background it is drawn on: white, light grey or #17132A)
    static const std::vector<QColor> oceanLight = colorsOf({"#0369A1", "#0F766E", "#1E3A8A", "#0891B2", "#4338CA", "#047857"});
    static const std::vector<QColor> oceanDark = colorsOf({"#38BDF8", "#2DD4BF", "#93C5FD", "#67E8F9", "#A5B4FC", "#6EE7B7"});
    static const std::vector<QColor> candyLight = colorsOf({"#DB2777", "#7C3AED", "#EA580C", "#0D9488", "#C026D3", "#2563EB"});
    static const std::vector<QColor> candyDark = colorsOf({"#F472B6", "#C4B5FD", "#FB923C", "#5EEAD4", "#F0ABFC", "#93C5FD"});
    static const std::vector<QColor> slate = colorsOf({"#7DD3FC", "#FCD34D", "#86EFAC", "#FCA5A5", "#C4B5FD", "#F9A8D4"});
    static const std::vector<QColor> printLight = colorsOf({"#000000", "#525252", "#262626", "#737373", "#404040", "#171717"});
    static const std::vector<QColor> printDark = colorsOf({"#FFFFFF", "#D4D4D4", "#A3A3A3", "#E5E5E5", "#BDBDBD", "#F5F5F5"});
    switch (p) {
    case Palette::Ocean: return dark ? oceanDark : oceanLight;
    case Palette::Candy: return dark ? candyDark : candyLight;
    case Palette::Slate: return slate;
    case Palette::Print: return dark ? printDark : printLight;
    case Palette::OkabeIto: return dark ? okabeDark : okabeLight;
    case Palette::Viridis: return viridis;
    case Palette::Set2: return set2;
    case Palette::Dark2: return dark2;
    case Palette::Paired: return paired;
    case Palette::Classic10: return classic;
    case Palette::MonoViolet: return dark ? violetDark : violetLight;
    }
    return okabeLight;
}

QString backgroundName(Background b) {
    switch (b) {
    case Background::Workspace: return tr("Same as the workspace");
    case Background::White: return tr("White");
    case Background::LightGrey: return tr("Light grey");
    case Background::Transparent: return tr("Transparent");
    case Background::Dark: return tr("Dark");
    }
    return {};
}

QString legendName(Legend l) {
    switch (l) {
    case Legend::Top: return tr("Above the chart");
    case Legend::Bottom: return tr("Below the chart");
    case Legend::Right: return tr("Right of the chart");
    case Legend::Hidden: return tr("Hidden");
    }
    return {};
}

const std::vector<Preset>& allPresets() {
    static const std::vector<Preset> all = {Preset::Aurora, Preset::Ocean, Preset::Candy, Preset::Slate, Preset::Print};
    return all;
}

QString presetName(Preset p) {
    switch (p) {
    case Preset::Aurora: return tr("Aurora (soft, colour-blind safe)");
    case Preset::Ocean: return tr("Ocean (blues and teals)");
    case Preset::Candy: return tr("Candy (bright, with values)");
    case Preset::Slate: return tr("Slate (dark cards)");
    case Preset::Print: return tr("Print (black and white, patterns)");
    case Preset::Custom: return tr("Custom");
    }
    return {};
}

PlotStyle presetStyle(Preset p) {
    PlotStyle s;  // Aurora: the defaults
    s.preset = p;
    switch (p) {
    case Preset::Aurora:
    case Preset::Custom: break;
    case Preset::Ocean:
        s.palette = Palette::Ocean;
        s.lineWidth = 2.0;
        break;
    case Preset::Candy:
        s.palette = Palette::Candy;
        s.grid = false;
        s.lineWidth = 2.5;
        s.markerSize = 4.0;
        s.labels = true;
        break;
    case Preset::Slate:
        s.palette = Palette::Slate;
        s.background = Background::Dark;
        s.lineWidth = 2.0;
        break;
    case Preset::Print:
        s.palette = Palette::Print;
        s.background = Background::White;
        s.labels = true;
        s.patterns = true;
        s.animate = false;
        break;
    }
    if (p == Preset::Custom) s.preset = Preset::Custom;
    return s;
}

Preset matchingPreset(const PlotStyle& s) {
    if (s.preset == Preset::Custom) return Preset::Custom;
    PlotStyle want = presetStyle(s.preset);
    if (s.palette == Palette::OkabeIto) want.palette = Palette::OkabeIto;  // the colour-blind safe palette fits every preset
    want.seriesColors = s.seriesColors;  // colours picked per series keep the preset
    return s == want ? s.preset : Preset::Custom;
}

QJsonObject toJson(const PlotStyle& s) {
    QJsonObject o;
    o.insert("preset", QLatin1String(keyOf(s.preset, kPresets)));
    o.insert("labels", s.labels);
    o.insert("patterns", s.patterns);
    o.insert("animate", s.animate);
    for (const auto& p : kPalettes)
        if (p.id == s.palette) o.insert("palette", QLatin1String(p.key));
    QJsonObject series;
    for (const auto& [i, c] : s.seriesColors) series.insert(QString::number(i), c.name(QColor::HexRgb));
    if (!series.isEmpty()) o.insert("series_colors", series);
    o.insert("background", QLatin1String(keyOf(s.background, kBackgrounds)));
    o.insert("grid", s.grid);
    o.insert("line_width", s.lineWidth);
    o.insert("marker_size", s.markerSize);
    if (!s.fontFamily.isEmpty()) o.insert("font", s.fontFamily);
    o.insert("title_pt", s.titlePt);
    o.insert("axis_pt", s.axisPt);
    o.insert("legend_pt", s.legendPt);
    o.insert("legend", QLatin1String(keyOf(s.legend, kLegends)));
    return o;
}

PlotStyle fromJson(const QJsonObject& o) {
    PlotStyle s;
    const QString pal = o.value("palette").toString();
    for (const auto& p : kPalettes)
        if (pal == QLatin1String(p.key)) s.palette = p.id;
    const QJsonObject series = o.value("series_colors").toObject();
    for (auto it = series.begin(); it != series.end(); ++it) {
        bool ok = false;
        const int i = it.key().toInt(&ok);
        const QColor c = QColor::fromString(it.value().toString());
        if (ok && i >= 0 && i < 64 && c.isValid()) s.seriesColors[i] = c;
    }
    s.background = read(o, "background", kBackgrounds, s.background);
    s.grid = o.value("grid").toBool(s.grid);
    s.lineWidth = clampOr(o.value("line_width"), kMinLine, kMaxLine, s.lineWidth);
    s.markerSize = clampOr(o.value("marker_size"), kMinMarker, kMaxMarker, s.markerSize);
    s.fontFamily = o.value("font").toString().left(100);
    s.titlePt = sizeOr(o.value("title_pt"));
    s.axisPt = sizeOr(o.value("axis_pt"));
    s.legendPt = sizeOr(o.value("legend_pt"));
    s.legend = read(o, "legend", kLegends, s.legend);
    // v1.1 T: a style saved before the presets reads as Custom unless it is the default (Aurora)
    s.preset = o.contains("preset") ? read(o, "preset", kPresets, Preset::Custom) : Preset::Aurora;
    s.labels = o.value("labels").toBool(false);
    s.patterns = o.value("patterns").toBool(false);
    s.animate = o.value("animate").toBool(true);
    if (!o.contains("preset") && matchingPreset(s) != Preset::Aurora) s.preset = Preset::Custom;
    return s;
}

std::optional<PlotStyle> fromJsonText(const std::string& text) {
    if (text.empty()) return std::nullopt;
    const QJsonDocument d = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (!d.isObject()) return std::nullopt;
    return fromJson(d.object());
}

std::string toJsonText(const PlotStyle& s) { return QJsonDocument(toJson(s)).toJson(QJsonDocument::Compact).toStdString(); }

QColor Look::series(int index) const {
    if (const auto it = overrides.find(index); it != overrides.end()) return it->second;
    return palette.empty() ? tokens.primary : palette[std::size_t(std::max(0, index)) % palette.size()];
}

Qt::BrushStyle Look::pattern(int index) const {
    if (!patterns) return Qt::SolidPattern;
    static const Qt::BrushStyle kHatch[] = {Qt::SolidPattern, Qt::BDiagPattern, Qt::Dense5Pattern, Qt::CrossPattern, Qt::FDiagPattern, Qt::HorPattern, Qt::DiagCrossPattern, Qt::VerPattern};
    return kHatch[std::size_t(std::max(0, index)) % std::size(kHatch)];
}

QColor Look::sequential(double t) const {
    if (viridis) {  // the colour map itself, light to dark reads as more on a light background
        const auto& v = paletteColors(Palette::Viridis, false);
        const double x = std::clamp(dark ? t : 1.0 - t, 0.0, 1.0) * double(v.size() - 1);
        const std::size_t i = std::min(v.size() - 2, std::size_t(x));
        return mix(v[i], v[i + 1], x - double(i));
    }
    return mix(tokens.border, tokens.primary, t);
}

QColor Look::diverging(double t) const {
    const auto& cat = theme::chartPalette(dark);  // Okabe-Ito: [4] blue, [0] orange
    if (t < 0) return mix(tokens.surface, cat[4], -t);
    return mix(tokens.surface, cat[0], t);
}

Look resolve(const PlotStyle& s, bool workspaceDark) {
    Look l;
    switch (s.background) {
    case Background::Workspace:
    case Background::Transparent: l.dark = workspaceDark; break;
    case Background::White:
    case Background::LightGrey: l.dark = false; break;
    case Background::Dark: l.dark = true; break;
    }
    l.tokens = theme::colors(l.dark);
    if (s.background == Background::LightGrey) l.tokens.surface = QColor(QStringLiteral("#F1F0F5"));
    l.background = l.tokens.surface;
    if (s.background == Background::Transparent) l.background.setAlpha(0);
    l.grid = s.grid;
    l.palette = paletteColors(s.palette, l.dark);
    l.viridis = s.palette == Palette::Viridis;
    l.overrides = s.seriesColors;
    l.labels = s.labels;
    l.patterns = s.patterns;
    l.animate = s.animate;
    l.lineWidth = s.lineWidth;
    l.markerSize = s.markerSize;
    QFont base = theme::uiFont();
    if (!s.fontFamily.isEmpty()) base.setFamily(s.fontFamily);
    const auto sz = theme::sizes();
    const auto sized = [&](int pt, int autoPx) {
        QFont f = base;
        if (pt > 0) f.setPointSize(pt);
        else f.setPixelSize(autoPx);
        return f;
    };
    l.titleFont = sized(s.titlePt, sz.small);
    l.titleFont.setWeight(QFont::DemiBold);
    l.axisFont = sized(s.axisPt, sz.tiny);
    l.legendFont = sized(s.legendPt, sz.small);
    l.legend = s.legend;
    return l;
}

Styles& Styles::instance() {
    static Styles s;
    return s;
}

std::optional<PlotStyle> Styles::chart(const QString& key) const {
    const auto it = charts_.find(key);
    if (key.isEmpty() || it == charts_.end()) return std::nullopt;
    return it->second;
}

PlotStyle Styles::effective(const QString& key) const {
    if (auto c = chart(key)) return *c;
    return project_ ? *project_ : user_;
}

Look Styles::currentLook(const QString& key) const { return resolve(effective(key), theme::current().workspaceDark); }

void Styles::setUser(const PlotStyle& s) {
    user_ = s;
    emit changed();
}

void Styles::setProject(const std::optional<PlotStyle>& s) {
    project_ = s;
    emit projectEdited();
    emit changed();
}

void Styles::setChart(const QString& key, const std::optional<PlotStyle>& s) {
    if (key.isEmpty()) return;
    if (s) charts_[key] = *s;
    else charts_.erase(key);
    emit projectEdited();
    emit changed();
}

std::string Styles::projectJson() const { return project_ ? toJsonText(*project_) : std::string(); }

std::string Styles::chartsJson() const {
    if (charts_.empty()) return {};
    QJsonObject o;
    for (const auto& [k, s] : charts_) o.insert(k, toJson(s));
    return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

void Styles::loadProject(const std::string& projectJson, const std::string& chartsJson) {
    project_ = fromJsonText(projectJson);
    charts_.clear();
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(chartsJson)).object();
    for (auto it = o.begin(); it != o.end() && charts_.size() < 1000; ++it)
        if (it.value().isObject()) charts_[it.key().left(300)] = fromJson(it.value().toObject());
    emit changed();
}

PlotStyle Styles::loadUser(const QSettings& settings) {
    return fromJsonText(settings.value("plot_style/json").toString().toStdString()).value_or(PlotStyle{});
}

void Styles::saveUser(QSettings& settings, const PlotStyle& s) { settings.setValue("plot_style/json", QString::fromStdString(toJsonText(s))); }

}  // namespace eda::ui::plotstyle
