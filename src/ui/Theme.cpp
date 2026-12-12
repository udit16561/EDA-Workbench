#include "ui/Theme.h"

#include <QApplication>
#include <QPalette>
#include <QProxyStyle>
#include <QSettings>
#include <QStyleFactory>
#include <QStyleHints>

#include "ui/Icons.h"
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
    app.setFont(theme::uiFont());
    // Native title bars follow the frame where Windows supports it. Before the palette: Qt may reset it.
    QGuiApplication::styleHints()->setColorScheme(theme::isFrameDark(appearance.frame) ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    app.setPalette(paletteFor(theme::colors(appearance.workspaceDark)));
    app.setStyleSheet(theme::styleSheet(appearance));
    emit ThemeNotifier::instance().changed(appearance.workspaceDark);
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
}

}  // namespace eda::ui
