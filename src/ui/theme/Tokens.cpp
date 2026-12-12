#include "ui/theme/Tokens.h"

#include <QFontDatabase>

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

}  // namespace

const ColorTokens& colors(bool dark) {
    static const ColorTokens d = makeDark(), l = makeLight();
    return dark ? d : l;
}

const Appearance& current() { return g_current; }
void setCurrent(const Appearance& appearance) { g_current = appearance; }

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

std::vector<TextPair> textPairs(bool dark) {
    const ColorTokens& t = colors(dark);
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
    const ColorTokens& t = colors(appearance.workspaceDark);
    const FrameTokens& f = frameColors(appearance.frame);
    const Sizes z = sizes(appearance);
    const bool compact = appearance.density == Density::Compact;
    const auto px = [](int n) { return QString::number(n); };
    const auto c = [](const QColor& col) { return col.name(); };
    QString s = QStringLiteral(R"(
        QWidget { font-family: "%F_UI"; font-size: %FS_BODYpx; color: %TEXT; }
        QMainWindow, QDialog { background: %BG; }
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
        QFrame#actionCard, QFrame#projectCard { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Lpx; }
        QFrame#projectCard:hover { border-color: %ACCENT; }
        QLabel#cardTitle { font-weight: 600; font-size: %FS_CARDpx; }
        QLabel#cardText, QLabel#emptyText, QLabel#muted { color: %MUTED; }
        QLabel#bigNumber { font-size: %FS_DISPLAYpx; font-weight: %W_NUM; }
        QLabel#datasetInfo { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Mpx; padding: 8px; }
        QFrame#card { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Lpx; }
        QFrame#suggestionCard, QFrame#auditCard { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Mpx; }
        QLabel#suggestionMeta { color: %MUTED; font-size: %FS_SMALLpx; }
        QWidget[chartCard="true"] { border: 1px solid %BORDER; border-radius: %R_Mpx; }
        QWidget[chartCard="true"]:hover { border-color: %MUTED; }
        QFrame#recommendationCard { background: %ELEVATED; border: 1px solid %BORDER; border-radius: %R_Mpx; }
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
    return s;
}

}  // namespace eda::ui::theme
