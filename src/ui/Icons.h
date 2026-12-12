#pragma once

// One icon set (Lucide 1.71.0, ISC/MIT; see icons/README.md), rendered from SVG and tinted with the
// theme's text colour, so icons stay legible in light and dark mode and sharp at any DPI.
//
// Widgets declare their icon by name with the `edaIcon` dynamic property on a QAction or a
// QAbstractButton; applyIcons() (called at start and after every theme change) sets the QIcon.

#include <QColor>
#include <QIcon>
#include <QString>
#include <QStringList>

class QObject;

namespace eda::ui::icons {

inline constexpr const char* kProperty = "edaIcon";
// Set to true on a button of the app frame (header, status bar): its icon then takes the frame's colour.
inline constexpr const char* kFrameProperty = "edaFrameIcon";

// Icon `name` (file `:/icons/<name>.svg`) tinted with `color` (default: palette WindowText).
// Returns a null icon if the name is unknown.
QIcon get(const QString& name, const QColor& color = QColor());
QStringList available();
// Sets `edaIcon` on `object` (QAction or QAbstractButton) and its icon now.
void set(QObject* object, const QString& name);
// Re-applies every `edaIcon` under `root` (actions and buttons, recursively).
void applyIcons(QObject* root);

}  // namespace eda::ui::icons
