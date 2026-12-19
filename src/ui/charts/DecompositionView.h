#pragma once
// v1.4 S1: classical seasonal decomposition of a chart's first series, as three panels (trend, seasonal,
// remainder) over the chart's own categories. Opened from the Trends menu of a line or area chart.

#include <QDialog>
#include <QStringList>

#include "data/charts/Trends.h"
#include "ui/theme/PlotStyle.h"

namespace eda::ui {

class DecompositionDialog : public QDialog {
    Q_OBJECT
public:
    DecompositionDialog(const QString& title, const QStringList& categories, data::charts::Decomposition d, const plotstyle::Look& look,
                        QWidget* parent = nullptr);
};

}  // namespace eda::ui
