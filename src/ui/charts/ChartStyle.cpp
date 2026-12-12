#include "ui/charts/ChartStyle.h"

#include <QPalette>
#include <QPen>

#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_grid.h>
#include <qwt_plot_item.h>
#include <qwt_scale_widget.h>

namespace eda::ui::chartstyle {

void apply(QwtPlot* plot, const plotstyle::Look& look) {
    const auto& t = look.tokens;
    plot->setAutoFillBackground(look.background.alpha() > 0);
    QPalette pal = plot->palette();
    pal.setColor(QPalette::Window, look.background);
    pal.setColor(QPalette::WindowText, t.muted);
    pal.setColor(QPalette::Text, t.muted);
    plot->setPalette(pal);
    plot->setCanvasBackground(look.background);
    if (auto* canvas = qobject_cast<QwtPlotCanvas*>(plot->canvas())) {
        canvas->setFrameStyle(QFrame::NoFrame);
        canvas->setBorderRadius(0);
    }
    for (int axis : {QwtAxis::YLeft, QwtAxis::XBottom, QwtAxis::YRight, QwtAxis::XTop}) {
        if (QwtScaleWidget* w = plot->axisWidget(axis)) {
            QPalette p = w->palette();
            p.setColor(QPalette::WindowText, t.muted);
            p.setColor(QPalette::Text, t.muted);
            w->setPalette(p);
            w->setFont(look.axisFont);
        }
    }
    // Qwt asks for room for every tick label: stacked lanes would make the window higher than the screen.
    if (plot->minimumWidth() == 0) plot->setMinimumWidth(200);
    if (plot->minimumHeight() == 0) plot->setMinimumHeight(48);
    const auto items = plot->itemList(QwtPlotItem::Rtti_PlotGrid);
    QwtPlotGrid* grid = items.isEmpty() ? nullptr : static_cast<QwtPlotGrid*>(items.first());
    if (!grid) {
        grid = new QwtPlotGrid;
        grid->attach(plot);
    }
    grid->setMajorPen(QPen(t.border, 0, Qt::SolidLine));
    grid->enableX(look.grid);
    grid->enableY(look.grid);
    plot->replot();
}

void apply(QwtPlot* plot) { apply(plot, plotstyle::Styles::instance().currentLook()); }
QColor series(int index) { return plotstyle::Styles::instance().currentLook().series(index); }
QColor sequential(double v) { return plotstyle::Styles::instance().currentLook().sequential(v); }
QColor diverging(double v) { return plotstyle::Styles::instance().currentLook().diverging(v); }
QColor selection() { return plotstyle::Styles::instance().currentLook().selection(); }

}  // namespace eda::ui::chartstyle
