#pragma once

// Applies the appearance (docs/DESIGN_SYSTEM.md) to the whole application: Fusion style; the palette and
// the style sheet are built from ui/theme/Tokens.h only. The app frame and the workspace have separate
// themes; by default a violet frame around a light workspace.

#include <QObject>
#include <QString>

#include "ui/theme/Tokens.h"

class QApplication;
class QSettings;
class QWidget;

namespace eda::ui {

enum class ThemeMode { Light, Dark };  // of the workspace

QString toString(ThemeMode mode);

// Applies the appearance and notifies ThemeNotifier listeners.
void applyAppearance(QApplication& app, const theme::Appearance& appearance);
const theme::Appearance& currentAppearance();

// Changes only the workspace; the rest of the appearance stays.
void applyTheme(QApplication& app, ThemeMode workspace = ThemeMode::Light);
ThemeMode currentThemeMode();
bool isDarkTheme();  // the workspace

// v1.4 S4: Glass. Windows 11 draws the Mica material behind a window created translucent; Windows 10 has no
// such backdrop (DWMWA_SYSTEMBACKDROP_TYPE). The main window is created translucent when Glass is chosen at
// start and Windows has it (setGlassWindow(true)); otherwise Glass is drawn as the gradient.
bool glassAvailable();
void setGlassWindow(bool translucent);
bool glassWindow();
// Turns the Mica backdrop of a top-level window on or off (the window must be translucent). False: not available.
bool setWindowBackdrop(QWidget* window, bool glass, bool dark);
// The backdrop that is drawn now: Glass only in a translucent window, else the gradient.
theme::Backdrop shownBackdrop(const theme::Appearance& appearance);

// Saved per user. Missing or unknown values give the default of that setting.
theme::Appearance loadAppearance(const QSettings& settings);
void saveAppearance(QSettings& settings, const theme::Appearance& appearance);

// Emits changed() after every change, so icons and custom-drawn widgets can re-tint.
class ThemeNotifier : public QObject {
    Q_OBJECT
public:
    static ThemeNotifier& instance();
signals:
    void changed(bool dark);  // the workspace
};

}  // namespace eda::ui
