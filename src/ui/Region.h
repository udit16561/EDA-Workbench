#pragma once

#include <QLocale>

namespace eda::ui {

// The notation for numbers and dates shown and typed in the app: the region's decimal and group signs,
// but always the digits 0 to 9, because the app is in English.
QLocale regionLocale(const QLocale& system);

}  // namespace eda::ui
