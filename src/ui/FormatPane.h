#pragma once
// v1.1 F: the Format pane of a gallery chart, in the Chart dock under the style: collapsible sections
// (Title, Axes, Gridlines, Legend, Data labels, Shading, Reference lines, Trend line, Series,
// Background and border) that change the chart at once; Copy format / Paste format between charts and
// Reset to theme. The chart saves its format with the project (ChartFormats).

#include <QPointer>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

#include "ui/charts/ChartFormat.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;
class QFormLayout;

namespace eda::ui {

class ChartView;
class GalleryChart;

class FormatPane : public QWidget {
    Q_OBJECT
public:
    explicit FormatPane(QWidget* parent = nullptr);
    // v1.4 S1: any chart. A gallery chart shows every section; a chart drawn with Qwt: Title, Axes, Gridlines and
    // Reference lines; other charts: Title. nullptr: hidden.
    void setChart(ChartView* chart);
    ChartView* chart() const { return chart_; }
    GalleryChart* gallery() const;
    // What the controls say (for tests); the chart gets it on every change.
    ChartFormat formatFromControls() const;
    bool hasCopiedFormat() const { return copied_.has_value(); }
    // Opens a section by its title ("Axes"...) and closes the others; for tests and the chart's Format button.
    void openSection(const QString& title);

private:
    // scope: 0 every chart, 1 also Qwt charts, 2 gallery charts only
    void section(const QString& title, const char* name, std::function<void(QFormLayout*)> build, int scope = 2);
    void refresh();  // the chart's format into the controls
    void edited();
    void setUsable(QWidget* w, bool on);
    void pickColor(QPushButton* b, const QString& title);
    void paintSwatch(QPushButton* b, const QColor& c);

    QPointer<ChartView> chart_;
    QVBoxLayout* layout_ = nullptr;
    struct Section {
        QToolButton* head;
        QWidget* body;  // made at the first open
        std::function<void(QFormLayout*)> build;
        int scope = 2;
    };
    std::vector<Section> sections_;
    bool loading_ = false;
    std::optional<ChartFormat> copied_;  // Copy format
    int seriesIndex_ = 0;                // the series the Series section edits

    // Title
    QLineEdit *title_ = nullptr, *subtitle_ = nullptr;
    QComboBox *titleFont_ = nullptr, *titleAlign_ = nullptr;
    QSpinBox* titlePt_ = nullptr;
    // Axes
    QLineEdit *xTitle_ = nullptr, *yTitle_ = nullptr, *y2Title_ = nullptr, *yMin_ = nullptr, *yMax_ = nullptr;
    QCheckBox *yLog_ = nullptr, *secondAxis_ = nullptr;
    QComboBox *number_ = nullptr, *dateFormat_ = nullptr, *angle_ = nullptr;
    QSpinBox* decimals_ = nullptr;
    // Gridlines
    QCheckBox *gridX_ = nullptr, *gridY_ = nullptr, *gridXMinor_ = nullptr, *gridYMinor_ = nullptr;
    QPushButton* gridColor_ = nullptr;
    QDoubleSpinBox* gridWidth_ = nullptr;
    QComboBox* gridDash_ = nullptr;
    QSpinBox* gridOpacity_ = nullptr;
    // Legend
    QCheckBox* legend_ = nullptr;
    QComboBox* legendAt_ = nullptr;
    QPushButton* showAll_ = nullptr;
    // Data labels
    QCheckBox* labels_ = nullptr;
    QComboBox* labelAt_ = nullptr;
    QSpinBox* labelTop_ = nullptr;
    // Shading
    QSpinBox* fillOpacity_ = nullptr;
    QCheckBox *gradient_ = nullptr, *trendBand_ = nullptr;
    QComboBox* band_ = nullptr;
    QLineEdit *above_ = nullptr, *below_ = nullptr;
    QComboBox *rangeFrom_ = nullptr, *rangeTo_ = nullptr;
    QLineEdit* rangeLabel_ = nullptr;
    // Reference lines
    QCheckBox *mean_ = nullptr, *median_ = nullptr;
    QLineEdit *constant_ = nullptr, *constantLabel_ = nullptr, *target_ = nullptr, *targetLabel_ = nullptr;
    // Trend line
    QComboBox* trend_ = nullptr;
    // Series
    QComboBox* series_ = nullptr;
    QPushButton* seriesColor_ = nullptr;
    QDoubleSpinBox *seriesWidth_ = nullptr, *markerSize_ = nullptr, *barRadius_ = nullptr;
    QComboBox *seriesDash_ = nullptr, *marker_ = nullptr;
    // Background and border
    QPushButton* background_ = nullptr;
    QCheckBox* border_ = nullptr;
    QDoubleSpinBox* corner_ = nullptr;
    // colours the controls hold (invalid: the theme's)
    QColor gridColorValue_, backgroundValue_;
    std::map<int, ChartFormat::Series> seriesValues_;
    // My styles (v1.4 S1)
    QComboBox* styles_ = nullptr;
    QPushButton *styleApply_ = nullptr, *styleSave_ = nullptr, *styleDelete_ = nullptr;
    QCheckBox* styleDefault_ = nullptr;
    void refreshStyles();
    // Copy / Paste / Reset
    QPushButton *copy_ = nullptr, *paste_ = nullptr, *reset_ = nullptr;
};

}  // namespace eda::ui
