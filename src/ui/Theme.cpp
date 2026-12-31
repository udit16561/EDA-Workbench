#include "ui/Theme.h"

#include <QApplication>
#include <QLayout>
#include <QPalette>
#include <QPointer>
#include <QProxyStyle>
#include <QSettings>
#include <QStyleFactory>
#include <QStyleHints>
#include <QWidget>

#include <algorithm>
#include <utility>
#include <vector>

#include "ui/Icons.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {

// The buttons of dock titles in the text colour of the frame (Fusion's own would be dark on violet), and the
// height of table rows from the font size and the density.
class AppStyle : public QProxyStyle {
public:
    AppStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}
    QIcon standardIcon(StandardPixmap icon, const QStyleOption* option, const QWidget* widget) const override {
        const QColor text = theme::frameColors(theme::current().frame).text;
        if (icon == SP_TitleBarCloseButton || icon == SP_DockWidgetCloseButton) return icons::get(QStringLiteral("x"), text);
        if (icon == SP_TitleBarNormalButton) return icons::get(QStringLiteral("square"), text);
        return QProxyStyle::standardIcon(icon, option, widget);
    }
    int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override {
        if (metric == PM_HeaderDefaultSectionSizeVertical) return theme::sizes().row + (theme::current().density == theme::Density::Compact ? 1 : 5);
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

QPalette paletteFor(const theme::ColorTokens& t) {
    QPalette p;
    p.setColor(QPalette::Window, t.bg);
    p.setColor(QPalette::WindowText, t.text);
    p.setColor(QPalette::Base, t.surface);
    p.setColor(QPalette::AlternateBase, t.elevated);
    p.setColor(QPalette::Text, t.text);
    p.setColor(QPalette::Button, t.elevated);
    p.setColor(QPalette::ButtonText, t.text);
    p.setColor(QPalette::BrightText, t.dangerText);
    p.setColor(QPalette::Highlight, t.selection);
    p.setColor(QPalette::HighlightedText, t.text);
    // Colour roles (DESIGN_SYSTEM.md): violet = primary actions; sky = the active item of the frame,
    // selection, focus rings, links and chart highlights; amber only for real warnings.
    p.setColor(QPalette::Link, t.accentText);
    p.setColor(QPalette::LinkVisited, t.accentText);
    p.setColor(QPalette::ToolTipBase, t.elevated);
    p.setColor(QPalette::ToolTipText, t.text);
    p.setColor(QPalette::PlaceholderText, t.muted);
    p.setColor(QPalette::Accent, t.accentFill);
    p.setColor(QPalette::Light, t.elevated.lighter(115));
    p.setColor(QPalette::Midlight, t.elevated);
    p.setColor(QPalette::Mid, t.border);
    p.setColor(QPalette::Dark, t.border.darker(130));
    p.setColor(QPalette::Shadow, Qt::black);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, t.muted);
    return p;
}

}  // namespace

namespace {
bool g_glassWindow = false;
}  // namespace

bool glassAvailable() {
#ifdef _WIN32
    // DWMWA_SYSTEMBACKDROP_TYPE came with Windows 11 22H2 (build 22621); RtlGetVersion is not shimmed.
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    static const bool available = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
        OSVERSIONINFOW v{};
        v.dwOSVersionInfoSize = sizeof v;
        return fn && fn(&v) == 0 && v.dwMajorVersion >= 10 && v.dwBuildNumber >= 22621;
    }();
    return available;
#else
    return false;
#endif
}

void setGlassWindow(bool translucent) { g_glassWindow = translucent; }
bool glassWindow() { return g_glassWindow; }

theme::Backdrop shownBackdrop(const theme::Appearance& a) {
    return a.look.backdrop == theme::Backdrop::Glass && !g_glassWindow ? theme::Backdrop::Gradient : a.look.backdrop;
}

bool setWindowBackdrop(QWidget* window, bool glass, bool dark) {
#ifdef _WIN32
    if (!window || !glassAvailable()) return false;
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    constexpr DWORD kBackdropType = 38;  // DWMWA_SYSTEMBACKDROP_TYPE
    constexpr DWORD kDarkMode = 20;      // DWMWA_USE_IMMERSIVE_DARK_MODE
    const int type = glass ? 2 : 1;      // DWMSBT_MAINWINDOW (Mica) or DWMSBT_NONE
    const BOOL useDark = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, kDarkMode, &useDark, sizeof useDark);
    const MARGINS margins = glass ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    return SUCCEEDED(DwmSetWindowAttribute(hwnd, kBackdropType, &type, sizeof type));
#else
    (void)window;
    (void)glass;
    (void)dark;
    return false;
#endif
}

QString toString(ThemeMode mode) { return mode == ThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light"); }

ThemeNotifier& ThemeNotifier::instance() {
    static ThemeNotifier n;
    return n;
}

void applyAppearance(QApplication& app, const theme::Appearance& appearance) {
    theme::setCurrent(appearance);
    // Once only: a new style makes Qt polish every widget a second time.
    if (!app.property("edaStyle").toBool()) {
        app.setStyle(new AppStyle);
        app.setProperty("edaStyle", true);
    }
    theme::loadFonts();
    // Replacing one style sheet by another makes Qt restyle every widget once for each of its parents (2,703 style
    // changes for 474 widgets). Without the old sheet first, each widget is restyled once per step.
    app.setStyleSheet({});
    app.setFont(theme::uiFont());
    // Native title bars follow the frame where Windows supports it. Before the palette: Qt may reset it.
    QGuiApplication::styleHints()->setColorScheme(theme::isFrameDark(appearance.frame) ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    app.setPalette(paletteFor(theme::colors(appearance.workspaceDark)));
    theme::Appearance shown = appearance;  // Glass outside a translucent window: the gradient (v1.4 S4)
    shown.look.backdrop = shownBackdrop(appearance);
    app.setStyleSheet(theme::styleSheet(shown));
    emit ThemeNotifier::instance().changed(appearance.workspaceDark);
    // Parents may have measured their children before those had the new font (the menu bar cut off the app's name):
    // tell every widget once more, children first.
    std::vector<std::pair<int, QPointer<QWidget>>> byDepth;
    for (QWidget* w : QApplication::allWidgets()) {
        int depth = 0;
        for (const QWidget* p = w->parentWidget(); p; p = p->parentWidget()) ++depth;
        byDepth.emplace_back(depth, w);
    }
    std::stable_sort(byDepth.begin(), byDepth.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [depth, w] : byDepth) {
        if (!w) continue;
        if (QLayout* l = w->layout()) {  // its size hint is asked for next, by the parent
            l->invalidate();
            QEvent relayout(QEvent::LayoutRequest);  // not activate(): the status bar sets its height on this event
            QCoreApplication::sendEvent(w, &relayout);
        }
        QEvent restyled(QEvent::StyleChange);
        QCoreApplication::sendEvent(w, &restyled);
    }
}

const theme::Appearance& currentAppearance() { return theme::current(); }

void applyTheme(QApplication& app, ThemeMode workspace) {
    theme::Appearance a = theme::current();
    a.workspaceDark = workspace == ThemeMode::Dark;
    applyAppearance(app, a);
}

ThemeMode currentThemeMode() { return theme::current().workspaceDark ? ThemeMode::Dark : ThemeMode::Light; }
bool isDarkTheme() { return theme::current().workspaceDark; }

namespace {

template <class E>
struct Choice {
    E value;
    const char* name;
};

constexpr Choice<theme::FrameTheme> kFrames[] = {
    {theme::FrameTheme::VioletSky, "violet-sky"}, {theme::FrameTheme::Light, "light"}, {theme::FrameTheme::Dark, "dark"}};

constexpr Choice<theme::UiFont> kFonts[] = {{theme::UiFont::Inter, "inter"},
                                            {theme::UiFont::SegoeUi, "segoe-ui"},
                                            {theme::UiFont::Roboto, "roboto"},
                                            {theme::UiFont::SourceSans3, "source-sans-3"}};
constexpr Choice<theme::Density> kDensities[] = {{theme::Density::Comfortable, "comfortable"}, {theme::Density::Compact, "compact"}};
constexpr Choice<bool> kNumbers[] = {{true, "mono"}, {false, "ui"}};
constexpr Choice<theme::Backdrop> kBackdrops[] = {
    {theme::Backdrop::Solid, "solid"}, {theme::Backdrop::Gradient, "gradient"}, {theme::Backdrop::Glass, "glass"}};

template <class E, std::size_t N>
E read(const QSettings& s, const char* key, const Choice<E> (&choices)[N], E fallback) {
    const QString v = s.value(QLatin1String(key)).toString();
    for (const auto& c : choices)
        if (v == QLatin1String(c.name)) return c.value;
    return fallback;
}

template <class E, std::size_t N>
void write(QSettings& s, const char* key, const Choice<E> (&choices)[N], E value) {
    for (const auto& c : choices)
        if (c.value == value) s.setValue(QLatin1String(key), QString::fromLatin1(c.name));
}

}  // namespace

// The key "ui/theme" of older versions is not read: dark was its default, so it does not show a choice.
theme::Appearance loadAppearance(const QSettings& s) {
    theme::Appearance a;
    a.frame = read(s, "appearance/frame", kFrames, a.frame);
    a.workspaceDark = s.value("appearance/workspace").toString() == QLatin1String("dark");
    a.font = read(s, "appearance/font", kFonts, a.font);
    if (const int pt = s.value("appearance/size_pt").toInt(); pt >= theme::kMinPt && pt <= theme::kMaxPt) a.basePt = pt;
    a.monoNumbers = read(s, "appearance/numbers", kNumbers, a.monoNumbers);
    a.density = read(s, "appearance/density", kDensities, a.density);
    a.reduceMotion = s.value("appearance/motion").toString() == QLatin1String("reduced");
    // v1.4 S4: the theme look; a colour that is not #RRGGBB, or a number out of range, gives the default
    a.look.backdrop = read(s, "appearance/backdrop", kBackdrops, a.look.backdrop);
    for (auto [key, color] : {std::pair{"appearance/accent", &a.look.accent}, std::pair{"appearance/second", &a.look.second}}) {
        const QString v = s.value(QLatin1String(key)).toString();
        if (theme::isHexColor(v)) *color = QColor(v);
    }
    if (const int o = s.value("appearance/card_opacity", 100).toInt(); o >= theme::kMinCardOpacity && o <= 100) a.look.cardOpacity = o;
    if (const int r = s.value("appearance/card_radius", a.look.cardRadius).toInt(); r >= theme::kMinCardRadius && r <= theme::kMaxCardRadius)
        a.look.cardRadius = r;
    if (const int c = s.value("appearance/chart_preset", -1).toInt(); c >= -1 && c < 5) a.look.chartPreset = c;
    return a;
}

void saveAppearance(QSettings& s, const theme::Appearance& a) {
    write(s, "appearance/frame", kFrames, a.frame);
    s.setValue("appearance/workspace", a.workspaceDark ? QStringLiteral("dark") : QStringLiteral("light"));
    write(s, "appearance/font", kFonts, a.font);
    s.setValue("appearance/size_pt", a.basePt);
    write(s, "appearance/numbers", kNumbers, a.monoNumbers);
    write(s, "appearance/density", kDensities, a.density);
    s.setValue("appearance/motion", a.reduceMotion ? QStringLiteral("reduced") : QStringLiteral("full"));
    write(s, "appearance/backdrop", kBackdrops, a.look.backdrop);
    s.setValue("appearance/accent", a.look.accent.isValid() ? a.look.accent.name() : QString());
    s.setValue("appearance/second", a.look.second.isValid() ? a.look.second.name() : QString());
    s.setValue("appearance/card_opacity", a.look.cardOpacity);
    s.setValue("appearance/card_radius", a.look.cardRadius);
    s.setValue("appearance/chart_preset", a.look.chartPreset);
}

}  // namespace eda::ui
