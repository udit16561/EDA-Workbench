#pragma once
// Qwt styling from the design tokens (docs/DESIGN_SYSTEM.md) and the plot style (theme/PlotStyle.h):
// flat canvas, optional thin grid, muted axes, the palette of the style, sequential (single hue) and
// diverging (blue/orange) colour scales.

#include <QColor>

#include "ui/theme/PlotStyle.h"

class QwtPlot;

namespace eda::ui::chartstyle {

void apply(QwtPlot* plot, const plotstyle::Look& look);  // canvas, axes, grid
// With the default style (user or project) for the current workspace: for plots outside a chart view.
void apply(QwtPlot* plot);
QColor series(int index);                  // categorical
QColor sequential(double t);               // 0..1
QColor diverging(double t);                // -1..1, Okabe-Ito blue <- surface -> Okabe-Ito orange
QColor selection();                        // highlight of selected marks (accent)

}  // namespace eda::ui::chartstyle
