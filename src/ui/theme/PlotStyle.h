#pragma once
// Plot style (docs/STYLE_AND_DS.md part B): how every chart draws its marks, in the app, in exports and
// in reports. A style is chosen per user ("Save as my default"), per project ("Use in this project")
// and per chart; the most specific one that is set is used as a whole (chart, else project, else user,
// else the built-in default). Stored as JSON; unknown or out-of-range values fall back to the default.

#include <QColor>
#include <QFont>
#include <QJsonObject>
#include <QObject>
#include <QString>

#include <map>
#include <optional>
#include <vector>

#include "ui/theme/Tokens.h"

class QSettings;

namespace eda::ui::plotstyle {

enum class Palette { OkabeIto, Viridis, Set2, Dark2, Paired, Classic10, MonoViolet, Ocean, Candy, Slate, Print };
// v1.1 T: chart themes, one click sets palette, background, grid, lines, data labels, patterns and the entry
// animation together. Aurora is the default (Okabe-Ito: colour-blind safe). Custom: edited after the choice.
enum class Preset { Aurora, Ocean, Candy, Slate, Print, Custom };
enum class Background { Workspace, White, LightGrey, Transparent, Dark };
enum class Legend { Top, Bottom, Right, Hidden };
inline constexpr double kMinLine = 0.5, kMaxLine = 6.0, kMinMarker = 1.0, kMaxMarker = 16.0;
inline constexpr int kMinPt = 6, kMaxPt = 28;  // a size of 0 means "follow the app's font size"

struct PlotStyle {
    Palette palette = Palette::OkabeIto;
    std::map<int, QColor> seriesColors;  // per series index, over the palette
    Background background = Background::Workspace;
    bool grid = true;
    double lineWidth = 1.5;   // px
    double markerSize = 3.0;  // px, diameter of a point
    QString fontFamily;       // empty: the app font
    int titlePt = 0, axisPt = 0, legendPt = 0;
    Legend legend = Legend::Top;
    Preset preset = Preset::Aurora;
    bool labels = false;    // new gallery charts start with data labels
    bool patterns = false;  // fills with hatching per series (black and white print)
    bool animate = true;    // gallery charts grow in when they first draw (never with Reduce motion)
    bool operator==(const PlotStyle&) const = default;
};

const std::vector<Palette>& allPalettes();
QString paletteName(Palette p);                                 // shown in the panel
const std::vector<QColor>& paletteColors(Palette p, bool dark);  // dark: on a dark background
QString backgroundName(Background b);
QString legendName(Legend l);
const std::vector<Preset>& allPresets();  // without Custom
QString presetName(Preset p);
PlotStyle presetStyle(Preset p);  // Custom: the default
// The preset a style still matches (its palette may be Okabe-Ito in any preset), else Custom.
Preset matchingPreset(const PlotStyle& s);

QJsonObject toJson(const PlotStyle& s);
PlotStyle fromJson(const QJsonObject& o);
std::optional<PlotStyle> fromJsonText(const std::string& text);  // empty or broken text: nothing
std::string toJsonText(const PlotStyle& s);

// The colours and fonts a chart draws with: the style resolved against the workspace theme.
struct Look {
    bool dark = false;             // dark chart background: light text
    QColor background;             // alpha 0 when transparent
    theme::ColorTokens tokens;     // the workspace tokens for this background (surface = background)
    bool grid = true;
    std::vector<QColor> palette;   // with the per-series colours applied up to the palette size
    std::map<int, QColor> overrides;
    bool viridis = false;          // sequential scales use the viridis map
    double lineWidth = 1.5, markerSize = 3.0;
    QFont titleFont, axisFont, legendFont;
    Legend legend = Legend::Top;
    bool labels = false, patterns = false, animate = true;

    QColor series(int index) const;
    Qt::BrushStyle pattern(int index) const;  // the hatching of series `index` (solid without patterns)   // categorical
    QColor mark() const { return series(0); }  // charts with one kind of mark
    QColor sequential(double t) const;  // 0..1: border → primary (viridis with the Viridis palette)
    QColor diverging(double t) const;   // -1..1: blue ← background → orange (Okabe-Ito, whatever the palette)
    QColor selection() const { return tokens.accentFill; }
};
Look resolve(const PlotStyle& style, bool workspaceDark);

// The defaults in use and the per-chart styles of the open project. Charts listen to changed().
class Styles : public QObject {
    Q_OBJECT
public:
    static Styles& instance();
    const PlotStyle& user() const { return user_; }
    const std::optional<PlotStyle>& project() const { return project_; }
    // A chart's own style (key: ChartView::styleKey()), if any.
    std::optional<PlotStyle> chart(const QString& key) const;
    PlotStyle effective(const QString& key = {}) const;  // chart, else project, else user
    Look currentLook(const QString& key = {}) const;     // effective(key) for the current workspace

    void setUser(const PlotStyle& s);
    void setProject(const std::optional<PlotStyle>& s);
    void setChart(const QString& key, const std::optional<PlotStyle>& s);  // nullopt: back to the defaults
    // The project's part, for project.json (empty text: not set).
    std::string projectJson() const;
    std::string chartsJson() const;
    void loadProject(const std::string& projectJson, const std::string& chartsJson);  // both empty: no project

    static PlotStyle loadUser(const QSettings& settings);
    static void saveUser(QSettings& settings, const PlotStyle& s);

signals:
    void changed();
    void projectEdited();  // the project's part changed: save it

private:
    PlotStyle user_;
    std::optional<PlotStyle> project_;
    std::map<QString, PlotStyle> charts_;
};

}  // namespace eda::ui::plotstyle
