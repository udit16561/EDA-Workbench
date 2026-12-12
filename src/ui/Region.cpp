#include "ui/Region.h"

namespace eda::ui {

QLocale regionLocale(const QLocale& system) {
    if (system.zeroDigit() == QLatin1String("0")) return system;
    // The same country in English, e.g. en_IN for hi_IN: its digits are 0 to 9 and it keeps the country's
    // grouping (12,34,567).
    const QLocale english(QLocale::English, system.territory());
    if (english.territory() == system.territory() && english.zeroDigit() == QLatin1String("0")) return english;
    return QLocale(QLocale::English, QLocale::UnitedStates);
}

}  // namespace eda::ui
