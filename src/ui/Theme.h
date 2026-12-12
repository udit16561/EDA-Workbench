#pragma once

// Applies the appearance (docs/DESIGN_SYSTEM.md) to the whole application: Fusion style; the palette and
// the style sheet are built from ui/theme/Tokens.h only. The app frame and the workspace have separate
// themes; by default a violet frame around a light workspace.

#include <QObject>
#include <QString>

#include "ui/theme/Tokens.h"

class QApplication;
class QSettings;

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
