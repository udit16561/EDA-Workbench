#include "ui/theme/Tokens.h"

#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// fonts.qrc lives in the static eda_ui library: initialise it explicitly (as icons.qrc is).
static void initFontResources() { Q_INIT_RESOURCE(fonts); }

namespace eda::ui::theme {

namespace {

QColor blend(const QColor& top, const QColor& bottom, double alpha) {
    return QColor::fromRgbF(float(top.redF() * alpha + bottom.redF() * (1 - alpha)),
                            float(top.greenF() * alpha + bottom.greenF() * (1 - alpha)),
                            float(top.blueF() * alpha + bottom.blueF() * (1 - alpha)));
}

ColorTokens makeDark() {
    ColorTokens t;
    t.bg = QColor("#0E0B1A");
    t.surface = QColor("#17132A");
    t.elevated = QColor("#211B3A");
    t.border = QColor("#2E2750");
    t.text = QColor("#ECEAF5");
    t.muted = QColor("#A19DB8");
    t.primary = QColor("#A78BFA");
    t.primaryHover = QColor("#C4B5FD");
    t.primaryTint = QColor("#2A2150");
    t.onPrimary = t.bg;
    t.accentFill = QColor("#38BDF8");
    t.accentText = QColor("#38BDF8");
    t.onAccent = t.bg;
    t.selection = blend(t.accentFill, t.bg, 0.25);
    t.success = t.successText = QColor("#4ADE80");
    t.warning = t.warningText = QColor("#FBBF24");
    t.danger = t.dangerText = QColor("#F87171");
    return t;
}

ColorTokens makeLight() {
    ColorTokens t;
    t.bg = QColor("#F5F3FF");       // canvas
    t.surface = QColor("#FFFFFF");  // cards, panels, inputs, tables
    t.elevated = QColor("#FFFFFF");
    t.border = QColor("#E4E2F0");
    t.text = QColor("#1E1B2E");
    t.muted = QColor("#625E78");
    t.primary = QColor("#6D28D9");
    t.primaryHover = QColor("#5B21B6");
    t.primaryTint = QColor("#EDE9FE");
    t.onPrimary = QColor("#FFFFFF");
    t.accentFill = QColor("#0EA5E9");  // sky 500: fills only, never text
    t.accentText = QColor("#0369A1");
    t.onAccent = t.text;               // white on sky 500 is 2.8:1
    t.selection = blend(t.accentFill, t.bg, 0.25);
    t.success = QColor("#16A34A");
    t.warning = QColor("#B45309");
    t.danger = QColor("#DC2626");
    // Text variants: #16A34A is 3.3:1 on white and #DC2626 4.49:1 on the surface (both < 4.5).
    t.successText = QColor("#15803D");
    t.warningText = QColor("#B45309");
    t.dangerText = QColor("#B91C1C");
    return t;
}

FrameTokens makeVioletSky() {
    FrameTokens f;
    f.header = QColor("#2E1065");
    f.rail = QColor("#3B1A80");
    f.hover = QColor("#5535A0");
    f.border = QColor("#4F2F9A");
    f.text = QColor("#F5F3FF");
    f.muted = QColor("#CFC4F8");
    f.active = QColor("#0EA5E9");
    f.onActive = QColor("#1B0A3D");  // white on sky 500 is only 2.8:1
    f.focus = QColor("#0EA5E9");
    f.success = QColor("#4ADE80");
    f.warning = QColor("#FBBF24");
    return f;
}

FrameTokens makeLightFrame() {
    const ColorTokens t = makeLight();
    FrameTokens f;
    f.header = QColor("#FFFFFF");
    f.rail = t.bg;
    f.hover = t.primaryTint;
    f.border = t.border;
    f.text = t.text;
    f.muted = t.muted;
    f.active = t.accentFill;
    f.onActive = t.onAccent;
    f.focus = t.accentText;  // sky 500 is below 3:1 on white
    f.success = t.success;
    f.warning = t.warning;
    return f;
}

FrameTokens makeDarkFrame() {
    const ColorTokens t = makeDark();
    FrameTokens f;
    f.header = t.bg;
    f.rail = t.surface;
    f.hover = t.primaryTint;
    f.border = t.border;
    f.text = t.text;
    f.muted = t.muted;
    f.active = QColor("#0EA5E9");
    f.onActive = t.bg;
    f.focus = t.accentFill;
    f.success = t.success;
    f.warning = t.warning;
    return f;
}

double channel(double c) { return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double luminance(const QColor& c) { return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) + 0.0722 * channel(c.blueF()); }

int g_motionOverride = -1;
Appearance g_current;

const ColorTokens& baseColors(bool dark) {
    static const ColorTokens d = makeDark(), l = makeLight();
    return dark ? d : l;
}

// `c` moved toward `toward` in 5 % steps until it reads (>= 4.5:1) on every one of `backs`.
QColor readableOn(const QColor& c, const std::vector<QColor>& backs, const QColor& toward) {
    for (int i = 0; i <= 20; ++i) {
        const QColor x = blend(toward, c, i / 20.0);
        if (std::all_of(backs.begin(), backs.end(), [&](const QColor& b) { return contrastRatio(x, b) >= 4.5; })) return x;
    }
    return toward;
}

QColor best(const QColor& on, std::initializer_list<QColor> candidates) {
    QColor out = *candidates.begin();
    for (const QColor& c : candidates)
        if (contrastRatio(c, on) > contrastRatio(out, on)) out = c;
    return out;
}

// The text colours checked on every surface.
std::vector<std::pair<const char*, QColor>> foregrounds(const ColorTokens& t) {
    return {{"text", t.text},           {"muted", t.muted},
            {"primary", t.primary},     {"accentText", t.accentText},
            {"successText", t.successText}, {"warningText", t.warningText},
            {"dangerText", t.dangerText}};
}

// The gradient's two ends: the accent and the second colour over the background, as strong as they may be
// (at most 10 %, 16 % in dark) while every text keeps 4.5:1 on them and on the cards over them.
std::array<QColor, 2> gradientStops(const ColorTokens& t, bool dark, double cardOpacity) {
    const auto fores = foregrounds(t);
    for (int pct = dark ? 16 : 10; pct > 0; --pct) {
        const std::array<QColor, 2> stops = {blend(t.primary, t.bg, pct / 100.0), blend(t.accentFill, t.bg, pct / 100.0)};
        bool ok = true;
        for (const QColor& s : stops)
            for (const auto& [name, fg] : fores)
                ok = ok && contrastRatio(fg, s) >= 4.5 && contrastRatio(fg, blend(t.elevated, s, cardOpacity)) >= 4.5;
        if (ok) return stops;
    }
    return {t.bg, t.bg};
}

ColorTokens g_colors[2];
bool g_colorsReady = false;

void refreshColors() {
    for (int d = 0; d < 2; ++d) {
        Appearance a = g_current;
        a.workspaceDark = d == 1;
        g_colors[d] = colorsFor(a);
    }
    g_colorsReady = true;
}

}  // namespace

ColorTokens colorsFor(const Appearance& a) {
    const bool dark = a.workspaceDark;
    ColorTokens t = baseColors(dark);
    const QColor white = baseColors(false).surface, deep = baseColors(true).bg;
    if (a.look.accent.isValid()) {
        const QColor accent = a.look.accent.toRgb();
        t.primary = accent;
        t.primaryHover = dark ? accent.lighter(115) : accent.darker(115);
        // the strongest tint (at most 12 %, 22 % in dark) on which the accent and the text still read at 4.5:1
        t.primaryTint = t.bg;
        for (int pct = dark ? 22 : 12; pct > 0; --pct) {
            const QColor tint = blend(accent, t.bg, pct / 100.0);
            if (contrastRatio(accent, tint) >= 4.5 && contrastRatio(t.text, tint) >= 4.5) {
                t.primaryTint = tint;
                break;
            }
        }
        t.onPrimary = best(accent, {white, deep});
    }
    if (a.look.second.isValid()) {
        const QColor second = a.look.second.toRgb();
        t.accentFill = second;
        t.accentText = readableOn(second, {t.bg, t.surface, t.elevated}, t.text);
        t.onAccent = best(second, {t.text, white, deep});
        t.selection = blend(second, t.bg, 0.25);
    }
    return t;
}

const ColorTokens& colors(bool dark) {
    if (!g_colorsReady) refreshColors();
    return g_colors[dark ? 1 : 0];
}

const Appearance& current() { return g_current; }
void setCurrent(const Appearance& appearance) {
    g_current = appearance;
    refreshColors();
}

Appearance glassPreset(const Appearance& from, bool dark) {
    Appearance a = from;
    a.frame = dark ? FrameTheme::Dark : FrameTheme::Light;
    a.workspaceDark = dark;
    a.look.backdrop = Backdrop::Glass;
    a.look.cardOpacity = 82;
    a.look.cardRadius = 12;
    return a;
}

bool isHexColor(const QString& text) {
    static const QRegularExpression hex(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
    return hex.match(text).hasMatch();
}

namespace {
template <class E>
struct Name {
    E value;
    const char* name;
};
constexpr Name<FrameTheme> kFrameNames[] = {{FrameTheme::VioletSky, "violet-sky"}, {FrameTheme::Light, "light"}, {FrameTheme::Dark, "dark"}};
constexpr Name<UiFont> kFontNames[] = {{UiFont::Inter, "inter"}, {UiFont::SegoeUi, "segoe-ui"}, {UiFont::Roboto, "roboto"}, {UiFont::SourceSans3, "source-sans-3"}};
constexpr Name<Backdrop> kBackdropNames[] = {{Backdrop::Solid, "solid"}, {Backdrop::Gradient, "gradient"}, {Backdrop::Glass, "glass"}};
template <class E, std::size_t N>
const char* nameOf(const Name<E> (&names)[N], E v) {
    for (const auto& n : names)
        if (n.value == v) return n.name;
    return names[0].name;
}
template <class E, std::size_t N>
std::optional<E> valueOf(const Name<E> (&names)[N], const QString& text) {
    for (const auto& n : names)
        if (text == QLatin1String(n.name)) return n.value;
    return std::nullopt;
}
}  // namespace

QByteArray toThemeFile(const Appearance& a, const QString& name) {
    QJsonObject o{{"eda_theme", 1},
                  {"name", name},
                  {"workspace", a.workspaceDark ? "dark" : "light"},
                  {"frame", nameOf(kFrameNames, a.frame)},
                  {"backdrop", nameOf(kBackdropNames, a.look.backdrop)},
                  {"accent", a.look.accent.isValid() ? a.look.accent.name() : QString()},
                  {"second", a.look.second.isValid() ? a.look.second.name() : QString()},
                  {"card_opacity", a.look.cardOpacity},
                  {"card_radius", a.look.cardRadius},
                  {"font", nameOf(kFontNames, a.font)},
                  {"size_pt", a.basePt},
                  {"chart_preset", a.look.chartPreset}};
    return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

std::optional<Appearance> fromThemeFile(const QByteArray& bytes, const Appearance& base, QString* error, QString* name) {
    const auto fail = [error](const QString& why) -> std::optional<Appearance> {
        if (error) *error = why;
        return std::nullopt;
    };
    if (bytes.size() > 64 * 1024) return fail(QStringLiteral("the file is larger than 64 KB"));
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) return fail(QStringLiteral("this is not a theme file (JSON object expected)"));
    const QJsonObject o = doc.object();
    static const QStringList known = {"eda_theme", "name", "workspace", "frame", "backdrop", "accent", "second",
                                      "card_opacity", "card_radius", "font", "size_pt", "chart_preset"};
    for (const QString& k : o.keys())
        if (!known.contains(k)) return fail(QStringLiteral("unknown key \"%1\"").arg(k));
    if (o.value("eda_theme") != QJsonValue(1)) return fail(QStringLiteral("\"eda_theme\": 1 is missing (version 1 files only)"));
    Appearance a = base;
    const auto text = [&](const char* key, QString* out) {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined()) return true;
        if (!v.isString()) return false;
        *out = v.toString();
        return true;
    };
    const auto integer = [&](const char* key, int lo, int hi, int* out) {
        const QJsonValue v = o.value(QLatin1String(key));
        if (v.isUndefined()) return true;
        if (!v.isDouble() || v.toDouble() != std::floor(v.toDouble()) || v.toDouble() < lo || v.toDouble() > hi) return false;
        *out = v.toInt();
        return true;
    };
    QString t;
    if (!text("name", &t) || t.size() > 100) return fail(QStringLiteral("\"name\" must be text of at most 100 characters"));
    if (name) *name = t;
    t.clear();
    if (!text("workspace", &t) || !(t.isEmpty() || t == "light" || t == "dark")) return fail(QStringLiteral("\"workspace\" must be light or dark"));
    if (!t.isEmpty()) a.workspaceDark = t == "dark";
    t.clear();
    if (!text("frame", &t) || (!t.isEmpty() && !valueOf(kFrameNames, t))) return fail(QStringLiteral("\"frame\" must be violet-sky, light or dark"));
    if (!t.isEmpty()) a.frame = *valueOf(kFrameNames, t);
    t.clear();
    if (!text("backdrop", &t) || (!t.isEmpty() && !valueOf(kBackdropNames, t))) return fail(QStringLiteral("\"backdrop\" must be solid, gradient or glass"));
    if (!t.isEmpty()) a.look.backdrop = *valueOf(kBackdropNames, t);
    for (auto [key, color] : {std::pair{"accent", &a.look.accent}, std::pair{"second", &a.look.second}}) {
        t.clear();
        if (!text(key, &t) || !(t.isEmpty() || isHexColor(t))) return fail(QStringLiteral("\"%1\" must be a colour #RRGGBB or empty").arg(QLatin1String(key)));
        if (o.contains(QLatin1String(key))) *color = t.isEmpty() ? QColor() : QColor(t);
    }
    if (!integer("card_opacity", kMinCardOpacity, 100, &a.look.cardOpacity))
        return fail(QStringLiteral("\"card_opacity\" must be a whole number from %1 to 100").arg(kMinCardOpacity));
    if (!integer("card_radius", kMinCardRadius, kMaxCardRadius, &a.look.cardRadius))
        return fail(QStringLiteral("\"card_radius\" must be a whole number from %1 to %2").arg(kMinCardRadius).arg(kMaxCardRadius));
    t.clear();
    if (!text("font", &t) || (!t.isEmpty() && !valueOf(kFontNames, t))) return fail(QStringLiteral("\"font\" must be inter, segoe-ui, roboto or source-sans-3"));
    if (!t.isEmpty()) a.font = *valueOf(kFontNames, t);
    if (!integer("size_pt", kMinPt, kMaxPt, &a.basePt)) return fail(QStringLiteral("\"size_pt\" must be a whole number from %1 to %2").arg(kMinPt).arg(kMaxPt));
    if (!integer("chart_preset", -1, 4, &a.look.chartPreset)) return fail(QStringLiteral("\"chart_preset\" must be a whole number from -1 to 4"));
    return a;
}

double glassTint(const Appearance& a) {
    const ColorTokens t = colorsFor(a);
    const auto fores = foregrounds(t);
    const QColor black(Qt::black), white(Qt::white);
    const double opacity = std::clamp(a.look.cardOpacity, kMinCardOpacity, 100) / 100.0;
    for (int step = 25; step <= 50; ++step) {  // 0.50 .. 1.00
        const double tint = step / 50.0;
        bool ok = true;
        for (const QColor& behind : {black, white}) {
            const QColor page = blend(t.bg, behind, tint), card = blend(t.elevated, page, opacity);
            for (const auto& [name, fg] : fores)
                ok = ok && contrastRatio(fg, page) >= 4.5 && contrastRatio(fg, card) >= 4.5;
        }
        if (ok) return tint;
    }
    return 1.0;
}

Surfaces surfacesFor(const Appearance& a) {
    const ColorTokens t = colorsFor(a);
    const double opacity = std::clamp(a.look.cardOpacity, kMinCardOpacity, 100) / 100.0;
    Surfaces out;
    switch (a.look.backdrop) {
        case Backdrop::Solid:
            out.page = {{QStringLiteral("bg"), t.bg}};
            out.card = {{QStringLiteral("elevated"), t.elevated}};
            break;
        case Backdrop::Gradient: {
            const auto stops = gradientStops(t, a.workspaceDark, opacity);
            out.page = {{QStringLiteral("gradient start"), stops[0]}, {QStringLiteral("gradient end"), stops[1]}};
            out.card = {{QStringLiteral("card on gradient start"), blend(t.elevated, stops[0], opacity)},
                        {QStringLiteral("card on gradient end"), blend(t.elevated, stops[1], opacity)}};
            break;
        }
        case Backdrop::Glass: {
            const double tint = glassTint(a);
            const QColor overBlack = blend(t.bg, QColor(Qt::black), tint), overWhite = blend(t.bg, QColor(Qt::white), tint);
            out.page = {{QStringLiteral("glass, black behind"), overBlack}, {QStringLiteral("glass, white behind"), overWhite}};
            out.card = {{QStringLiteral("card, black behind"), blend(t.elevated, overBlack, opacity)},
                        {QStringLiteral("card, white behind"), blend(t.elevated, overWhite, opacity)}};
            break;
        }
    }
    return out;
}

const std::vector<UiFont>& allUiFonts() {
    static const std::vector<UiFont> all = {UiFont::Inter, UiFont::SegoeUi, UiFont::Roboto, UiFont::SourceSans3};
    return all;
}

QString familyOf(UiFont f) {
    switch (f) {
        case UiFont::SegoeUi: return QStringLiteral("Segoe UI");
        case UiFont::Roboto: return QStringLiteral("Roboto");
        case UiFont::SourceSans3: return QStringLiteral("Source Sans 3");
        case UiFont::Inter: break;
    }
    return QString::fromLatin1(font::ui);
}

Sizes sizes(const Appearance& a) {
    Sizes s{};
    s.body = qRound(std::clamp(a.basePt, kMinPt, kMaxPt) * 96.0 / 72.0);
    s.small = s.body - 1;
    s.tiny = s.body - 4;
    s.brand = s.cardTitle = s.body + 1;
    s.title = s.body + 9;
    s.display = s.body + 13;
    s.hero = s.body + 17;
    s.row = qRound(s.small * 4 / 3.0) + (a.density == Density::Compact ? 2 : 6);
    return s;
}

Sizes sizes() { return sizes(g_current); }

const FrameTokens& frameColors(FrameTheme frame) {
    static const FrameTokens violet = makeVioletSky(), light = makeLightFrame(), dark = makeDarkFrame();
    return frame == FrameTheme::VioletSky ? violet : frame == FrameTheme::Light ? light : dark;
}

bool isFrameDark(FrameTheme frame) { return frame != FrameTheme::Light; }

std::vector<TextPair> frameTextPairs(FrameTheme frame) {
    const FrameTokens& f = frameColors(frame);
    std::vector<TextPair> out;
    const std::pair<const char*, QColor> backs[] = {{"header", f.header}, {"rail", f.rail}, {"hover", f.hover}};
    for (const auto& [name, color] : backs) {
        out.push_back({"text", name, f.text, color});
        out.push_back({"muted", name, f.muted, color});
    }
    out.push_back({"onActive", "active", f.onActive, f.active});
    return out;
}

std::vector<TextPair> frameMarkPairs(FrameTheme frame) {
    const FrameTokens& f = frameColors(frame);
    return {{"focus", "header", f.focus, f.header}, {"focus", "rail", f.focus, f.rail}, {"success", "rail", f.success, f.rail},
            {"warning", "rail", f.warning, f.rail}};
}

double contrastRatio(const QColor& a, const QColor& b) {
    double la = luminance(a), lb = luminance(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

namespace {
std::vector<TextPair> pairsOf(const ColorTokens& t) {
    std::vector<TextPair> out;
    const std::pair<const char*, QColor> backs[] = {{"bg", t.bg}, {"surface", t.surface}, {"elevated", t.elevated}};
    const std::pair<const char*, QColor> fores[] = {{"text", t.text},           {"muted", t.muted},
                                                    {"primary", t.primary},     {"accentText", t.accentText},
                                                    {"successText", t.successText}, {"warningText", t.warningText},
                                                    {"dangerText", t.dangerText}};
    for (const auto& [bn, bc] : backs) {
        for (const auto& [fn, fc] : fores) out.push_back({fn, bn, fc, bc});
    }
    out.push_back({"text", "selection", t.text, t.selection});
    out.push_back({"text", "primaryTint", t.text, t.primaryTint});
    out.push_back({"primary", "primaryTint", t.primary, t.primaryTint});
    out.push_back({"onPrimary", "primary", t.onPrimary, t.primary});
    out.push_back({"onPrimary", "primaryHover", t.onPrimary, t.primaryHover});
    out.push_back({"onAccent", "accentFill", t.onAccent, t.accentFill});
    return out;
}
}  // namespace

std::vector<TextPair> textPairs(bool dark) { return pairsOf(colors(dark)); }

std::vector<TextPair> textPairs(const Appearance& a) {
    const ColorTokens t = colorsFor(a);
    std::vector<TextPair> out = pairsOf(t);
    if (a.look.backdrop == Backdrop::Solid) return out;
    static const char* kGlass[] = {"page, black behind the glass", "page, white behind the glass", "card, black behind the glass",
                                   "card, white behind the glass"};
    static const char* kGradient[] = {"page, gradient start", "page, gradient end", "card, gradient start", "card, gradient end"};
    const char* const* names = a.look.backdrop == Backdrop::Glass ? kGlass : kGradient;
    const Surfaces s = surfacesFor(a);
    for (const auto* list : {&s.page, &s.card}) {
        for (std::size_t j = 0; j < list->size() && j < 2; ++j) {
            const char* name = names[(list == &s.page ? 0 : 2) + j];
            for (const auto& [fn, fc] : foregrounds(t)) out.push_back({fn, name, fc, (*list)[j].second});
        }
    }
    return out;
}

TextPair worstPair(const Appearance& a) {
    const auto pairs = textPairs(a);
    return *std::min_element(pairs.begin(), pairs.end(),
                             [](const TextPair& x, const TextPair& y) { return contrastRatio(x.fgColor, x.bgColor) < contrastRatio(y.fgColor, y.bgColor); });
}

const std::array<QColor, 7>& chartPalette(bool dark) {
    // Okabe-Ito: orange, sky blue, bluish green, yellow, blue, vermillion, reddish purple.
    static const std::array<QColor, 7> light = {QColor("#E69F00"), QColor("#56B4E9"), QColor("#009E73"), QColor("#F0E442"),
                                                QColor("#0072B2"), QColor("#D55E00"), QColor("#CC79A7")};
    // On the dark background the deep blue is lifted so every series stays visible (>= 3:1).
    static const std::array<QColor, 7> darkP = {QColor("#E69F00"), QColor("#56B4E9"), QColor("#009E73"), QColor("#F0E442"),
                                                QColor("#3D9BE9"), QColor("#D55E00"), QColor("#CC79A7")};
    return dark ? darkP : light;
}

QStringList loadFonts() {
    static const QStringList families = [] {
        initFontResources();
        QStringList out;
        for (const char* f : {"Inter-Regular", "Inter-Medium", "Inter-SemiBold", "Inter-Bold", "JetBrainsMono-Regular",
                              "JetBrainsMono-Bold", "SpaceGrotesk-Regular", "SpaceGrotesk-Medium", "SpaceGrotesk-Bold", "Roboto-Regular",
                              "Roboto-Medium", "Roboto-Bold", "SourceSans3-Regular", "SourceSans3-Semibold", "SourceSans3-Bold"}) {
            const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/%1.ttf").arg(QLatin1String(f)));
            for (const QString& fam : QFontDatabase::applicationFontFamilies(id)) {
                if (!out.contains(fam)) out << fam;
            }
        }
        return out;
    }();
    return families;
}

QStringList missingFonts() {
    const QStringList have = QFontDatabase::families();
    QStringList out;
    QStringList want{QString::fromLatin1(font::brand), QString::fromLatin1(font::mono)};
    for (UiFont f : allUiFonts())
        if (f != UiFont::SegoeUi) want << familyOf(f);  // part of Windows, not bundled
    for (const QString& f : want)
        if (!have.contains(f)) out << f;
    return out;
}

QFont uiFont() {
    QFont f(familyOf(g_current.font));
    f.setPixelSize(sizes().body);
    f.setFeature(QFont::Tag("tnum"), 1);  // tabular numerals: digits line up in tables and tiles
    f.setStyleHint(QFont::SansSerif);
    return f;
}

QFont monoFont() {
    QFont f(QString::fromLatin1(font::mono));
    f.setPixelSize(sizes().small);
    f.setStyleHint(QFont::Monospace);
    return f;
}

bool motionEnabled() {
    if (g_motionOverride >= 0) return g_motionOverride == 1;
    if (current().reduceMotion) return false;
#ifdef _WIN32
    BOOL on = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) return on != FALSE;
#endif
    return true;
}

void setMotionOverride(int enabled) { g_motionOverride = enabled; }

QString styleSheet(const Appearance& appearance) {
    const ColorTokens t = colorsFor(appearance);
    const FrameTokens& f = frameColors(appearance.frame);
    // v1.4 S4: the window background and the cards of Gradient and Glass
    const ThemeLook& look = appearance.look;
    const bool dark = appearance.workspaceDark, solid = look.backdrop == Backdrop::Solid;
    const auto rgba = [](const QColor& col, double alpha) {
        return QStringLiteral("rgba(%1, %2, %3, %4%)").arg(col.red()).arg(col.green()).arg(col.blue()).arg(QString::number(100 * alpha, 'f', 1));
    };
    QString windowBg = t.bg.name();
    if (look.backdrop == Backdrop::Gradient) {
        const auto stops = gradientStops(t, dark, std::clamp(look.cardOpacity, kMinCardOpacity, 100) / 100.0);
        windowBg = QStringLiteral("qlineargradient(x1: 0, y1: 0, x2: 1, y2: 1, stop: 0 %1, stop: 1 %2)").arg(stops[0].name(), stops[1].name());
    } else if (look.backdrop == Backdrop::Glass) {
        windowBg = rgba(t.bg, glassTint(appearance));
    }
    const double opacity = std::clamp(look.cardOpacity, kMinCardOpacity, 100) / 100.0;
    const QString cardBg = solid ? t.elevated.name() : rgba(t.elevated, opacity);
    const QString cardBorder = solid ? t.border.name() : rgba(QColor(Qt::white), dark ? 0.14 : 0.80);
    const QString cardShadow = solid ? t.border.name() : rgba(QColor(Qt::black), dark ? 0.40 : 0.10);  // a 1 px line under the card
    const int radiusL = look.cardRadius == ThemeLook{}.cardRadius ? radius::large : std::clamp(look.cardRadius, kMinCardRadius, kMaxCardRadius);
    const int radiusM = look.cardRadius == ThemeLook{}.cardRadius ? radius::medium : radiusL;
    const Sizes z = sizes(appearance);
    const bool compact = appearance.density == Density::Compact;
    const auto px = [](int n) { return QString::number(n); };
    const auto c = [](const QColor& col) { return col.name(); };
    QString s = QStringLiteral(R"(
        QWidget { font-family: "%F_UI"; font-size: %FS_BODYpx; color: %TEXT; }
        QMainWindow { background: %WINBG; }
        QDialog { background: %BG; }
        QDockWidget { color: %FTEXT; font-size: %FS_SMALLpx; }
        QDockWidget::title { background: %FRAIL; padding: 4px 8px; text-align: left; font-size: %FS_SMALLpx; }
        QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: %FHOVER; border-radius: 4px; }
        QListWidget, QTreeWidget, QTreeView, QListView, QTableView, QTableWidget, QPlainTextEdit, QTextEdit {
            background: %SURFACE; border: 1px solid %BORDER; border-radius: %R_Spx; alternate-background-color: %ELEVATED; }
        QTableView, QTableWidget { gridline-color: %BORDER; selection-background-color: %SELECTION; selection-color: %TEXT; }
        QTableView { font-family: "%F_NUM"; font-size: %FS_SMALLpx; }
        QHeaderView::section { background: %ELEVATED; color: %MUTED; border: none; border-right: 1px solid %BORDER;
                               border-bottom: 1px solid %BORDER; padding: %P_HEAD; font-weight: 600; font-family: "%F_UI"; }
        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: %SURFACE; border: 1px solid %BORDER;
                               border-radius: %R_Spx; padding: %P_INPUT; min-height: %H_INPUTpx; selection-background-color: %SELECTION; }
        QListWidget::indicator, QCheckBox::indicator { width: 12px; height: 12px; border: 1px solid %MUTED; border-radius: 3px; }
        QListWidget::indicator:checked, QCheckBox::indicator:checked { background: %PRIMARY; border-color: %PRIMARY; }
        QComboBox QAbstractItemView { background: %ELEVATED; border: 1px solid %BORDER; selection-background-color: %SELECTION; }
        QPushButton { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Spx; padding: %P_BUTTON; }
        QPushButton:hover { border-color: %MUTED; }
        QPushButton:default, QPushButton[primary="true"] { background: %PRIMARY; color: %ONPRIMARY; border-color: %PRIMARY; font-weight: 600; }
        QPushButton:default:hover, QPushButton[primary="true"]:hover { background: %PRIMARYHOVER; border-color: %PRIMARYHOVER; }
        QPushButton[ghost="true"] { background: transparent; border: 1px solid transparent; color: %ACCENTTEXT; padding: 4px 8px; }
        QPushButton[ghost="true"]:hover { background: %SELECTION; }
        QPushButton[viewSwitch="true"] { background: transparent; padding: 4px 12px; }
        QPushButton[viewSwitch="true"]:checked { background: %SELECTION; border-color: %PRIMARY; color: %ACCENTTEXT; font-weight: 600; }
        QToolButton[galleryTile="true"] { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Spx; padding: %P_BUTTON; }
        QToolButton[galleryTile="true"]:hover { border-color: %MUTED; background: %SELECTION; }
        QToolButton[galleryTile="true"]:disabled { background: transparent; border-style: dashed; }
        QPushButton:disabled { color: %MUTED; background: %SURFACE; border-color: %BORDER; }
        QGroupBox { border: 1px solid %BORDER; border-radius: %R_Mpx; margin-top: 18px; padding: 12px 8px 8px 8px; background: %SURFACE; }
        QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: %MUTED; font-weight: 600; }
        QMenu { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Spx; padding: 4px; }
        QMenu::item { padding: %P_MENU; border-radius: 4px; }
        QMenu::item:selected { background: %SELECTION; }
        QMenuBar { background: %FHEADER; color: %FTEXT; border-bottom: 1px solid %FBORDER; padding: 4px 8px; }
        QMenuBar::item { background: transparent; color: %FTEXT; }
        QMenuBar::item:selected { background: %FHOVER; border-radius: 4px; }
        QMenuBar::item:disabled { color: %FMUTED; }
        QLabel#appName { font-family: "%F_BRAND"; font-size: %FS_BRANDpx; font-weight: 600; padding: 0 16px 0 8px; color: %FTEXT; }
        QLabel#projectChip { background: %FRAIL; color: %FMUTED; border: 1px solid %FBORDER; border-radius: 10px; padding: 2px 10px; }
        QPushButton#commandField { background: %FRAIL; color: %FMUTED; border: 1px solid %FBORDER; border-radius: %R_Spx;
                                   padding: 4px 10px; text-align: left; font-weight: normal; }
        QPushButton#commandField:hover { border-color: %FMUTED; }
        QPushButton#commandField QLabel { color: %FMUTED; }
        QToolTip { background: %ELEVATED; color: %TEXT; border: 1px solid %BORDER; border-radius: %R_Spx; padding: 4px 8px; }
        QTabBar::tab { background: transparent; padding: %P_TAB; border: none; border-bottom: 2px solid transparent; color: %MUTED; }
        QTabBar::tab:selected { color: %TEXT; border-bottom: 2px solid %PRIMARY; }
        QTabWidget::pane { border: none; border-top: 1px solid %BORDER; }
        QToolBar#railBar { background: %FRAIL; border: none; border-right: 1px solid %FBORDER; padding: 0; spacing: 0; }
        QWidget#workflowRail { background: %FRAIL; }
        QToolButton[railItem="true"] { font-size: %FS_TINYpx; color: %FTEXT; border-radius: %R_Mpx; padding: 6px 0 4px 0; margin: 2px 3px; }
        QToolButton[railItem="true"][locked="true"] { color: %FMUTED; }
        QToolButton[railItem="true"]:hover { background: %FHOVER; }
        QToolButton[railItem="true"]:checked { background: %FACTIVE; color: %FONACTIVE; font-weight: 600; }
        QLabel#railBadge[severity="success"] { color: %FSUCCESS; font-size: 10px; }
        QLabel#railBadge[severity="warning"] { color: %FWARNING; font-size: 10px; }
        QLabel#sectionHeader { color: %MUTED; font-size: %FS_SMALLpx; font-weight: 600; letter-spacing: 1px; padding: 4px 0px; qproperty-indent: 0; }
        QLabel#dashboardTileTitle { font-weight: 600; border: 1px solid transparent; border-radius: %R_Spx; padding: 0 4px; }
        QLabel#dashboardTileTitle:focus { border-color: %ACCENT; }
        QLabel#dashboardTileNote { color: %MUTED; font-size: %FS_SMALLpx; padding: 0 4px; }
        QWidget#dashboardUndoBar { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Spx; }
        QLabel#galleryDrillHint { color: %MUTED; font-size: %FS_SMALLpx; }
        QLabel#pageTitle { font-family: "%F_BRAND"; font-size: %FS_TITLEpx; font-weight: 600; }
        QLabel#heroTitle { font-family: "%F_BRAND"; font-size: %FS_HEROpx; font-weight: 600; }
        QLabel#heroSubtitle { color: %MUTED; }
        QFrame#actionCard, QFrame#projectCard { background: %CARDBG; border: 1px solid %CARDBORDER; border-bottom-color: %CARDSHADOW; border-radius: %R_CARDLpx; }
        QFrame#projectCard:hover { border-color: %ACCENT; }
        QLabel#cardTitle { font-weight: 600; font-size: %FS_CARDpx; }
        QLabel#cardText, QLabel#emptyText, QLabel#muted, QLabel#aiCostMeter { color: %MUTED; }
        QLabel#bigNumber { font-size: %FS_DISPLAYpx; font-weight: %W_NUM; }
        QLabel#datasetInfo { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Mpx; padding: 8px; }
        QFrame#card { background: %CARDBG; border: 1px solid %CARDBORDER; border-bottom-color: %CARDSHADOW; border-radius: %R_CARDLpx; }
        QFrame#suggestionCard, QFrame#auditCard { background: %CARDBG; border: 1px solid %CARDBORDER; border-bottom-color: %CARDSHADOW; border-radius: %R_CARDMpx; }
        QLabel#suggestionMeta { color: %MUTED; font-size: %FS_SMALLpx; }
        QWidget[chartCard="true"] { border: 1px solid %BORDER; border-radius: %R_Mpx; }
        QWidget[chartCard="true"]:hover { border-color: %MUTED; }
        QFrame#recommendationCard { background: %CARDBG; border: 1px solid %CARDBORDER; border-bottom-color: %CARDSHADOW; border-radius: %R_CARDMpx; }
        QLabel#assistantCited, QLabel#assistantNote { color: %MUTED; font-size: %FS_SMALLpx; }
        QLabel#betaBadge { color: %ACCENTTEXT; border: 1px solid %ACCENT; border-radius: %R_Spx; padding: 0px 6px; font-size: %FS_SMALLpx; font-weight: 600; }
        QPlainTextEdit#askSql { font-family: "%F_MONO"; }
        QPlainTextEdit#logView { font-family: "%F_MONO"; font-size: %FS_SMALLpx; }
        QStatusBar { background: %FHEADER; border-top: 1px solid %FBORDER; }
        QStatusBar::item { border: none; }
        QStatusBar QLabel { padding: 0 8px; color: %FMUTED; }
        QToolButton[panelToggle="true"] { color: %FMUTED; padding: 1px 8px; font-size: %FS_SMALLpx; }
        QToolButton[panelToggle="true"]:hover { background: %FHOVER; color: %FTEXT; }
        QToolButton[panelToggle="true"]:checked { color: %FONACTIVE; background: %FACTIVE; }
        QMainWindow > QTabBar { background: %FRAIL; }
        QMainWindow > QTabBar::tab { background: %FRAIL; color: %FMUTED; }
        QMainWindow > QTabBar::tab:selected { color: %FTEXT; border-bottom: 2px solid %FACTIVE; }
        QToolBar { border: none; spacing: 4px; background: transparent; }
        QToolBar::handle { image: none; width: 0; height: 0; }
        QToolButton { border-radius: %R_Spx; padding: 4px 6px; }
        QToolButton:hover { background: %SELECTION; }
        QToolButton[popupMode="2"] { padding-right: 18px; }
        QToolButton[popupMode="2"]::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 4px; }
        QSplitter::handle { background: transparent; }
        QSplitter::handle:hover { background: %BORDER; }
        QMainWindow::separator { background: transparent; width: 4px; height: 4px; }
        QMainWindow::separator:hover { background: %BORDER; }
        QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
        QScrollBar::handle:vertical { background: %BORDER; border-radius: 5px; min-height: 24px; }
        QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
        QScrollBar::handle:horizontal { background: %BORDER; border-radius: 5px; min-width: 24px; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QPushButton:focus, QToolButton:focus, QLineEdit:focus, QComboBox:focus, QSpinBox:focus,
        QListView:focus, QTreeView:focus, QTableView:focus { outline: none; border: 1px solid %ACCENT; }
        QMenuBar QPushButton:focus, QToolBar#railBar QToolButton:focus, QStatusBar QToolButton:focus { outline: none; border: 1px solid %FFOCUS; }
        QPushButton[featureTile="true"] { background: %CARDBG; border: 1px solid %CARDBORDER; border-bottom-color: %CARDSHADOW; border-radius: %R_CARDMpx; padding: 0; text-align: left; }
        QPushButton[featureTile="true"]:hover, QPushButton[featureTile="true"]:focus { border: 1px solid %ACCENT; }
        QLabel[severity="warning"] { color: %WARNTEXT; }
        QLabel[severity="danger"] { color: %DANGERTEXT; }
        QLabel[severity="success"] { color: %SUCCESSTEXT; }
        QLabel[severity="info"] { color: %ACCENTTEXT; }
        QTabBar QToolButton#tabClose { border: none; padding: 2px; border-radius: 4px; }
        QTabBar QToolButton#tabClose:hover { background: %SELECTION; }
    )");
    const std::pair<const char*, QString> vars[] = {
        {"%F_UI", familyOf(appearance.font)}, {"%F_MONO", font::mono},   {"%F_BRAND", font::brand},
        {"%F_NUM", appearance.monoNumbers ? QString::fromLatin1(font::mono) : familyOf(appearance.font)},
        {"%FS_BODY", px(z.body)},      {"%FS_SMALL", px(z.small)},       {"%FS_TINY", px(z.tiny)},
        {"%FS_BRAND", px(z.brand)},    {"%FS_CARD", px(z.cardTitle)},    {"%FS_TITLE", px(z.title)},
        {"%FS_DISPLAY", px(z.display)}, {"%FS_HERO", px(z.hero)},
        // Segoe UI Semibold has a narrower tabular 7 (1098 units, the other digits 1137); Bold has not.
        {"%W_NUM", appearance.font == UiFont::SegoeUi ? "700" : "600"},
        {"%P_BUTTON", compact ? "3px 12px" : "6px 16px"}, {"%P_INPUT", compact ? "2px 6px" : "4px 8px"},
        {"%H_INPUT", compact ? "18" : "22"},              {"%P_HEAD", compact ? "2px 6px" : "4px 8px"},
        {"%P_TAB", compact ? "3px 12px" : "6px 16px"},    {"%P_MENU", compact ? "3px 20px 3px 10px" : "6px 24px 6px 12px"},
        {"%R_CARDL", QString::number(radiusL)}, {"%R_CARDM", QString::number(radiusM)},
        {"%WINBG", windowBg}, {"%CARDBG", cardBg}, {"%CARDBORDER", cardBorder}, {"%CARDSHADOW", cardShadow},
        {"%R_S", QString::number(radius::small)},  {"%R_M", QString::number(radius::medium)}, {"%R_L", QString::number(radius::large)},
        {"%BG", c(t.bg)},              {"%SURFACE", c(t.surface)},       {"%ELEVATED", c(t.elevated)},
        {"%BORDER", c(t.border)},      {"%TEXT", c(t.text)},             {"%MUTED", c(t.muted)},
        {"%PRIMARYHOVER", c(t.primaryHover)}, {"%PRIMARYTINT", c(t.primaryTint)}, {"%PRIMARY", c(t.primary)},
        {"%ONPRIMARY", c(t.onPrimary)}, {"%ACCENTTEXT", c(t.accentText)}, {"%ACCENT", c(t.accentFill)}, {"%SELECTION", c(t.selection)},
        {"%FHEADER", c(f.header)},     {"%FRAIL", c(f.rail)},           {"%FHOVER", c(f.hover)},
        {"%FBORDER", c(f.border)},     {"%FTEXT", c(f.text)},           {"%FMUTED", c(f.muted)},
        {"%FACTIVE", c(f.active)},     {"%FONACTIVE", c(f.onActive)},   {"%FFOCUS", c(f.focus)},
        {"%FSUCCESS", c(f.success)},   {"%FWARNING", c(f.warning)},
        {"%WARNTEXT", c(t.warningText)}, {"%DANGERTEXT", c(t.dangerText)}, {"%SUCCESSTEXT", c(t.successText)},
    };
    for (const auto& [k, v] : vars) s.replace(QLatin1String(k), v);
    if (!solid)  // the pages let the gradient or the glass through; panels, tables and cards keep their own colour
        s += QStringLiteral(R"(
        QStackedWidget, QScrollArea, QScrollArea > QWidget > QWidget, QTabWidget > QStackedWidget > QWidget { background: transparent; }
    )");
    return s;
}

}  // namespace eda::ui::theme
