#pragma once

// Chart properties (v0.1.1, Explore page dock): what the current chart shows (dataset, rows, the
// sampling badge), the shared selection with Show rows / Clear, Export (image, data) and the plot
// style (docs/STYLE_AND_DS.md B): every change applies at once to the current chart as its own style.

#include <QPointer>
#include <QWidget>

#include <map>
#include <vector>

#include "ui/theme/PlotStyle.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QVBoxLayout;

namespace eda::ui {

class ChartView;
class FormatPane;
class EmptyState;
class SelectionModel;

class ChartPanel : public QWidget {
    Q_OBJECT
public:
    ChartPanel(SelectionModel* selection, QWidget* parent = nullptr);
    void setChart(ChartView* chart);  // nullptr: empty state
    ChartView* chart() const { return chart_; }
    QString summaryText() const;
    void showStyle();  // scrolls to the style section
    QScrollArea* scrollArea() const { return scroll_; }
    FormatPane* formatPane() const {  // v1.1 F: gallery charts only
        const_cast<ChartPanel*>(this)->buildBody();
        return format_;
    }
    int seriesButtonCount() const { return int(seriesButtons_.size()); }
    void setProjectOpen(bool open);  // "Use in this project" needs a project
    // The style the controls show (for tests).
    plotstyle::PlotStyle styleFromControls() const;

signals:
    void showSelectionInGrid();
    void saveAsUserDefault(const eda::ui::plotstyle::PlotStyle& style);
    void useInProject(const eda::ui::plotstyle::PlotStyle& style);

private:
    void buildBody();  // the settings, made for the first chart
    void refresh();
    void refreshStyle();
    void styleEdited();
    void buildStyle(QVBoxLayout* layout);
    SelectionModel* selection_;
    QPointer<ChartView> chart_;
    EmptyState* empty_ = nullptr;
    QWidget* body_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* dataset_ = nullptr;
    QLabel* shows_ = nullptr;
    QLabel* selected_ = nullptr;
    QPushButton* showRows_ = nullptr;
    QPushButton* clear_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QLabel* styleHeader_ = nullptr;
    QLabel* styleSource_ = nullptr;
    QComboBox* preset_ = nullptr;  // v1.1 T: chart theme
    QComboBox* palette_ = nullptr;
    QLayout* seriesRow_ = nullptr;
    std::vector<QPushButton*> seriesButtons_;
    std::map<int, QColor> seriesColors_;
    QComboBox* background_ = nullptr;
    QCheckBox* grid_ = nullptr;
    QDoubleSpinBox* lineWidth_ = nullptr;
    QDoubleSpinBox* markerSize_ = nullptr;
    QComboBox* font_ = nullptr;
    QSpinBox* titlePt_ = nullptr;
    QSpinBox* axisPt_ = nullptr;
    QSpinBox* legendPt_ = nullptr;
    QComboBox* legend_ = nullptr;
    QPushButton* reset_ = nullptr;
    QPushButton* saveDefault_ = nullptr;
    QPushButton* useProject_ = nullptr;
    bool loading_ = false;
    bool projectOpen_ = false;
    FormatPane* format_ = nullptr;
};

}  // namespace eda::ui
