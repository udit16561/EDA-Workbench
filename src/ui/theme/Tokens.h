#pragma once
// Design tokens: the single source of truth for colour, type, spacing, radius, motion and chart
// colours (docs/DESIGN_SYSTEM.md). Theme.cpp builds the QPalette and the style sheet from these;
// charts take their colours from chartPalette(); nothing else in src/ui hard-codes a colour.
// Two parts have their own colours (owner decision 2026-12-01): the app frame (header, rail, dock titles,
// status bar) and the workspace (pages, charts, tables, dialogs).

#include <QColor>
#include <QFont>
#include <QString>
#include <QStringList>

#include <array>
#include <utility>
#include <vector>

namespace eda::ui::theme {

// What the user chose in Settings > Appearance.
enum class FrameTheme { VioletSky, Light, Dark };
enum class UiFont { Inter, SegoeUi, Roboto, SourceSans3 };
enum class Density { Comfortable, Compact };
inline constexpr int kMinPt = 11, kMaxPt = 16;
struct Appearance {
    FrameTheme frame = FrameTheme::VioletSky;
    bool workspaceDark = false;
    UiFont font = UiFont::Inter;
    int basePt = kMinPt;      // kMinPt to kMaxPt
    bool monoNumbers = true;  // numbers in tables: JetBrains Mono, else the UI font
    Density density = Density::Comfortable;
    bool reduceMotion = false;  // v1.1: Settings > Appearance > Motion: Reduced turns every animation off
    bool operator==(const Appearance&) const = default;
};

// The appearance in use (set by applyAppearance); fonts and sizes below follow it.
const Appearance& current();
void setCurrent(const Appearance& appearance);

const std::vector<UiFont>& allUiFonts();
QString familyOf(UiFont font);

// Text sizes and heights in px. They all follow the base font size (and the density); at 11 pt (15 px)
// titles and the rail have the sizes of the design.
struct Sizes {
    int body, small, tiny;  // tiny: rail labels, chart axes, details
    int brand, cardTitle, title, display, hero;
    int row;                // a row of a data table
};
Sizes sizes(const Appearance& appearance);
Sizes sizes();  // of the current appearance

// The app frame.
struct FrameTokens {
    QColor header;    // header and status bar
    QColor rail;      // rail, dock titles, fields in the header
    QColor hover;
    QColor border;
    QColor text;
    QColor muted;     // secondary text and locked items
    QColor active;    // the active item
    QColor onActive;  // text and icon on it
    QColor focus;     // focus ring, at least 3:1 on header and rail
    QColor success, warning;  // the small state dots
};
const FrameTokens& frameColors(FrameTheme frame);
bool isFrameDark(FrameTheme frame);  // dark surfaces, light text

// The workspace.
struct ColorTokens {
    QColor bg;             // window background
    QColor surface;        // panels, docks, inputs
    QColor elevated;       // cards, popups, menus (elevation by lightness, no shadows)
    QColor border;         // 1 px borders and grid lines
    QColor text;
    QColor muted;          // secondary text, placeholders, disabled
    QColor primary;        // brand; links and primary text accents
    QColor primaryHover;
    QColor primaryTint;    // subtle primary background (selected rail item, chips)
    QColor onPrimary;      // text on a primary fill
    QColor accentFill;     // accent backgrounds, focus rings, chart highlight (never text in light)
    QColor accentText;     // accent used as text
    QColor onAccent;       // text on an accent fill
    QColor selection;      // selection background (accent at 25 % over bg)
    QColor success, warning, danger;              // fills and icons
    QColor successText, warningText, dangerText;  // the same, readable as text on bg/surface/elevated
};

const ColorTokens& colors(bool dark);

// Pairs (foreground, background) that are used for text; each must reach WCAG 4.5:1.
struct TextPair {
    const char* fg;
    const char* bg;
    QColor fgColor, bgColor;
};
std::vector<TextPair> textPairs(bool dark);
std::vector<TextPair> frameTextPairs(FrameTheme frame);
// Focus rings and state dots: not text, so 3:1 is enough.
std::vector<TextPair> frameMarkPairs(FrameTheme frame);
double contrastRatio(const QColor& a, const QColor& b);  // WCAG 2.x

// Colour-blind-safe categorical palette for charts (Okabe & Ito 2008 order, without black),
// adjusted per theme only in lightness where needed for 3:1 against the chart background.
const std::array<QColor, 7>& chartPalette(bool dark);

// 8-point spacing grid and corner radii (px).
namespace space {
inline constexpr int xs = 4, s = 8, m = 16, l = 24, xl = 32;
}
namespace radius {
inline constexpr int small = 6, medium = 10, large = 14;
}

// Typography: bundled OFL families (third_party/fonts); system fallbacks if missing.
namespace font {
inline constexpr const char* brand = "Space Grotesk";   // only the app name and page titles
inline constexpr const char* ui = "Inter";              // everything else by default (tabular numerals)
inline constexpr const char* mono = "JetBrains Mono";   // grid values, SQL, logs
}

// Registers the bundled fonts (once). Returns the font families that are now available.
QStringList loadFonts();
// The bundled families that are not available (empty when all of them loaded). The app logs it at start; a test fails if anything is missing.
QStringList missingFonts();
// The chosen UI font (tabular numerals on) at the body size.
QFont uiFont();
// The monospace font for grid values, SQL and logs.
QFont monoFont();

// Motion (ms, ease-out). Data points are never animated. All motion is off when Windows
// "Show animations in Windows" is off (motionEnabled()).
namespace motion {
inline constexpr int fast = 120, normal = 160, slow = 200;
}
bool motionEnabled();
void setMotionOverride(int enabled);  // tests and screenshots: -1 = follow Windows, 0 off, 1 on

// The application style sheet (QSS); built only from the tokens above.
QString styleSheet(const Appearance& appearance);

}  // namespace eda::ui::theme
