#include "ui/ChartPanel.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QVBoxLayout>

#include "ui/EmptyState.h"
#include "ui/FormatPane.h"
#include "ui/charts/GalleryChart.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/charts/ChartView.h"
#include "ui/charts/SelectionModel.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
QLabel* section(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName("sectionHeader");
    return l;
}
QLabel* value(QWidget* parent) {
    auto* l = new QLabel(parent);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}
}  // namespace

ChartPanel::ChartPanel(SelectionModel* selection, QWidget* parent) : QWidget(parent), selection_(selection) {
    setObjectName("chartPanel");
    empty_ = new EmptyState("sliders-horizontal", tr("Add a chart to see its settings and export it."), this);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(empty_);
    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    l->addWidget(scroll_);
    connect(selection_, &SelectionModel::changed, this, &ChartPanel::refresh);
    connect(&plotstyle::Styles::instance(), &plotstyle::Styles::changed, this, &ChartPanel::refreshStyle);
    setChart(nullptr);
}

// The settings are made for the first chart: until then the dock is its empty state alone, so a theme
// switch (every widget restyled) stays within its budget.
void ChartPanel::buildBody() {
    if (body_) return;
    body_ = new QWidget(this);
    auto* bl = new QVBoxLayout(body_);
    bl->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    bl->setSpacing(theme::space::xs);
    title_ = new QLabel(body_);
    title_->setObjectName("cardTitle");
    bl->addWidget(title_);
    bl->addSpacing(theme::space::s);
    bl->addWidget(section(tr("DATA"), body_));
    dataset_ = value(body_);
    bl->addWidget(dataset_);
    bl->addWidget(section(tr("SHOWS"), body_));
    shows_ = value(body_);
    bl->addWidget(shows_);
    bl->addWidget(section(tr("SELECTION"), body_));
    selected_ = value(body_);
    bl->addWidget(selected_);
    auto* selRow = new FlowLayout(theme::space::s);  // wraps: the dock never needs to scroll sideways
    showRows_ = new QPushButton(tr("Show rows in Data"), body_);
    showRows_->setObjectName("chartPanel.showRows");
    clear_ = new QPushButton(tr("Clear selection"), body_);
    clear_->setObjectName("chartPanel.clear");
    clear_->setProperty("ghost", true);
    selRow->addWidget(showRows_);
    selRow->addWidget(clear_);
    bl->addLayout(selRow);
    connect(showRows_, &QPushButton::clicked, this, &ChartPanel::showSelectionInGrid);
    connect(clear_, &QPushButton::clicked, selection_, &SelectionModel::clear);
    bl->addSpacing(theme::space::s);
    bl->addWidget(section(tr("EXPORT"), body_));
    auto* exRow = new FlowLayout(theme::space::s);  // wraps: the dock never needs to scroll sideways
    auto* image = new QPushButton(tr("Image…"), body_);
    image->setObjectName("chartPanel.exportImage");
    image->setToolTip(tr("Save the chart as PNG or SVG"));
    icons::set(image, "image");
    auto* dataBtn = new QPushButton(tr("Data…"), body_);
    dataBtn->setObjectName("chartPanel.exportData");
    dataBtn->setToolTip(tr("Save the numbers behind the chart as CSV"));
    icons::set(dataBtn, "download");
    exRow->addWidget(image);
    exRow->addWidget(dataBtn);
    bl->addLayout(exRow);
    bl->addSpacing(theme::space::s);
    // v1.1 F / v1.4 S1: the chart's Format pane comes first (its Customize button opens it), then the plot style
    format_ = new FormatPane(body_);
    bl->addWidget(format_);
    bl->addSpacing(theme::space::s);
    buildStyle(bl);
    bl->addStretch(1);
    connect(image, &QPushButton::clicked, this, [this] {
        if (!chart_) return;
        const QString path = QFileDialog::getSaveFileName(this, tr("Export chart"), QString(), tr("PNG image (*.png);;SVG image (*.svg)"));
        if (!path.isEmpty() && !chart_->exportImage(path)) QMessageBox::warning(this, tr("Export"), tr("The chart could not be saved."));
    });
    connect(dataBtn, &QPushButton::clicked, this, [this] {
        if (!chart_) return;
        const QString path = QFileDialog::getSaveFileName(this, tr("Export chart data"), QString(), tr("CSV file (*.csv)"));
        if (!path.isEmpty() && !chart_->exportData(path)) QMessageBox::warning(this, tr("Export"), tr("The data could not be saved."));
    });
    useProject_->setEnabled(projectOpen_);
    scroll_->setWidget(body_);
}

void ChartPanel::setChart(ChartView* chart) {
    if (chart_) disconnect(chart_, nullptr, this, nullptr);
    chart_ = chart;
    if (chart_) connect(chart_, &ChartView::rendered, this, &ChartPanel::refresh);
    if (chart_) buildBody();
    if (format_) format_->setChart(chart);  // v1.4 S1: every chart
    refresh();
    refreshStyle();
}

void ChartPanel::buildStyle(QVBoxLayout* bl) {
    styleHeader_ = section(tr("STYLE"), body_);
    bl->addWidget(styleHeader_);
    styleSource_ = value(body_);
    styleSource_->setObjectName("chartPanel.styleSource");
    bl->addWidget(styleSource_);
    auto* form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    preset_ = new QComboBox(body_);
    preset_->setObjectName("chartPanel.preset");
    for (plotstyle::Preset p : plotstyle::allPresets()) preset_->addItem(plotstyle::presetName(p), int(p));
    preset_->addItem(plotstyle::presetName(plotstyle::Preset::Custom), int(plotstyle::Preset::Custom));
    preset_->setToolTip(tr("One click sets the colours, background, grid, lines, values on the marks, patterns and the entry animation"));
    form->addRow(tr("Chart theme"), preset_);
    palette_ = new QComboBox(body_);
    palette_->setObjectName("chartPanel.palette");
    for (plotstyle::Palette p : plotstyle::allPalettes()) palette_->addItem(plotstyle::paletteName(p), int(p));
    form->addRow(tr("Colours"), palette_);
    seriesRow_ = new FlowLayout(theme::space::xs);
    form->addRow(tr("Series"), seriesRow_);
    background_ = new QComboBox(body_);
    background_->setObjectName("chartPanel.background");
    for (auto b : {plotstyle::Background::Workspace, plotstyle::Background::White, plotstyle::Background::LightGrey,
                   plotstyle::Background::Transparent, plotstyle::Background::Dark})
        background_->addItem(plotstyle::backgroundName(b), int(b));
    form->addRow(tr("Background"), background_);
    grid_ = new QCheckBox(tr("Grid lines"), body_);
    grid_->setObjectName("chartPanel.grid");
    form->addRow(QString(), grid_);
    const auto pxBox = [&](const char* name, double lo, double hi) {
        auto* b = new QDoubleSpinBox(body_);
        b->setObjectName(name);
        b->setRange(lo, hi);
        b->setSingleStep(0.5);
        b->setDecimals(1);
        b->setSuffix(tr(" px"));
        return b;
    };
    lineWidth_ = pxBox("chartPanel.lineWidth", plotstyle::kMinLine, plotstyle::kMaxLine);
    form->addRow(tr("Line width"), lineWidth_);
    markerSize_ = pxBox("chartPanel.markerSize", plotstyle::kMinMarker, plotstyle::kMaxMarker);
    form->addRow(tr("Point size"), markerSize_);
    font_ = new QComboBox(body_);
    font_->setObjectName("chartPanel.font");
    font_->addItem(tr("Same as the app"), QString());
    for (theme::UiFont f : theme::allUiFonts()) font_->addItem(theme::familyOf(f), theme::familyOf(f));
    form->addRow(tr("Font"), font_);
    const auto sizeBox = [&](const char* name) {
        auto* b = new QSpinBox(body_);
        b->setObjectName(name);
        b->setRange(plotstyle::kMinPt - 1, plotstyle::kMaxPt);  // the lowest value means "automatic"
        b->setSpecialValueText(tr("Automatic"));
        b->setSuffix(tr(" pt"));
        return b;
    };
    titlePt_ = sizeBox("chartPanel.titlePt");
    axisPt_ = sizeBox("chartPanel.axisPt");
    legendPt_ = sizeBox("chartPanel.legendPt");
    form->addRow(tr("Title size"), titlePt_);
    form->addRow(tr("Axis size"), axisPt_);
    form->addRow(tr("Legend size"), legendPt_);
    legend_ = new QComboBox(body_);
    legend_->setObjectName("chartPanel.legend");
    for (auto g : {plotstyle::Legend::Top, plotstyle::Legend::Bottom, plotstyle::Legend::Right, plotstyle::Legend::Hidden})
        legend_->addItem(plotstyle::legendName(g), int(g));
    form->addRow(tr("Legend"), legend_);
    for (QComboBox* b : {preset_, palette_, background_, font_, legend_}) {
        b->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        b->setMinimumContentsLength(8);
    }
    bl->addLayout(form);
    auto* row = new FlowLayout(theme::space::s);  // wraps: the dock never needs to scroll sideways
    saveDefault_ = new QPushButton(tr("Save as my default"), body_);
    saveDefault_->setObjectName("chartPanel.styleSaveDefault");
    saveDefault_->setToolTip(tr("Charts without their own style use it, in every project without a project style"));
    reset_ = new QPushButton(tr("Reset to default"), body_);
    reset_->setObjectName("chartPanel.styleReset");
    reset_->setToolTip(tr("This chart uses the project's style, or your default, again"));
    reset_->setProperty("ghost", true);
    row->addWidget(saveDefault_);
    row->addWidget(reset_);
    bl->addLayout(row);
    useProject_ = new QPushButton(tr("Use in this project"), body_);
    useProject_->setObjectName("chartPanel.styleProject");
    useProject_->setToolTip(tr("Every chart of this project without its own style uses this style; it is saved in the project"));
    useProject_->setEnabled(false);
    auto* row2 = new FlowLayout(theme::space::s);  // wraps: the dock never needs to scroll sideways
    row2->addWidget(useProject_);
    bl->addLayout(row2);

    connect(preset_, &QComboBox::currentIndexChanged, this, [this] {
        if (loading_ || !chart_) return;
        const auto p = plotstyle::Preset(preset_->currentData().toInt());
        if (p != plotstyle::Preset::Custom) chart_->setPlotStyle(plotstyle::presetStyle(p));
    });
    connect(palette_, &QComboBox::currentIndexChanged, this, [this] {
        seriesColors_.clear();  // a new palette starts without the colours picked for the old one
        styleEdited();
    });
    for (QComboBox* b : {background_, font_, legend_}) connect(b, &QComboBox::currentIndexChanged, this, &ChartPanel::styleEdited);
    connect(grid_, &QCheckBox::toggled, this, &ChartPanel::styleEdited);
    for (QDoubleSpinBox* b : {lineWidth_, markerSize_}) connect(b, &QDoubleSpinBox::valueChanged, this, &ChartPanel::styleEdited);
    for (QSpinBox* b : {titlePt_, axisPt_, legendPt_}) connect(b, &QSpinBox::valueChanged, this, &ChartPanel::styleEdited);
    connect(reset_, &QPushButton::clicked, this, [this] {
        if (chart_) chart_->setPlotStyle(std::nullopt);
    });
    connect(saveDefault_, &QPushButton::clicked, this, [this] { emit saveAsUserDefault(styleFromControls()); });
    connect(useProject_, &QPushButton::clicked, this, [this] { emit useInProject(styleFromControls()); });
}

plotstyle::PlotStyle ChartPanel::styleFromControls() const {
    const_cast<ChartPanel*>(this)->buildBody();
    plotstyle::PlotStyle s;
    s.palette = plotstyle::Palette(palette_->currentData().toInt());
    s.seriesColors = seriesColors_;
    s.background = plotstyle::Background(background_->currentData().toInt());
    s.grid = grid_->isChecked();
    s.lineWidth = lineWidth_->value();
    s.markerSize = markerSize_->value();
    s.fontFamily = font_->currentData().toString();
    const auto pt = [](const QSpinBox* b) { return b->value() < plotstyle::kMinPt ? 0 : b->value(); };
    s.titlePt = pt(titlePt_);
    s.axisPt = pt(axisPt_);
    s.legendPt = pt(legendPt_);
    s.legend = plotstyle::Legend(legend_->currentData().toInt());
    // the chart theme's own settings (values, patterns, animation) stay; an edit away from it makes it Custom
    const plotstyle::PlotStyle cur = chart_ ? chart_->plotStyle() : plotstyle::PlotStyle{};
    s.preset = cur.preset;
    s.labels = cur.labels;
    s.patterns = cur.patterns;
    s.animate = cur.animate;
    s.preset = plotstyle::matchingPreset(s);
    return s;
}

void ChartPanel::styleEdited() {
    if (loading_ || !chart_) return;
    chart_->setPlotStyle(styleFromControls());
}

void ChartPanel::refreshStyle() {
    if (!chart_) return;
    loading_ = true;
    const plotstyle::PlotStyle s = chart_->plotStyle();
    const auto& styles = plotstyle::Styles::instance();
    styleSource_->setText(chart_->hasOwnStyle() ? tr("This chart has its own style.")
                          : styles.project()  ? tr("This chart uses the project's style. A change gives it its own style.")
                                              : tr("This chart uses your default style. A change gives it its own style."));
    reset_->setEnabled(chart_->hasOwnStyle());
    preset_->setCurrentIndex(preset_->findData(int(plotstyle::matchingPreset(s))));
    palette_->setCurrentIndex(palette_->findData(int(s.palette)));
    seriesColors_ = s.seriesColors;
    background_->setCurrentIndex(background_->findData(int(s.background)));
    grid_->setChecked(s.grid);
    lineWidth_->setValue(s.lineWidth);
    markerSize_->setValue(s.markerSize);
    const int f = font_->findData(s.fontFamily);
    font_->setCurrentIndex(f < 0 ? 0 : f);
    titlePt_->setValue(s.titlePt > 0 ? s.titlePt : titlePt_->minimum());
    axisPt_->setValue(s.axisPt > 0 ? s.axisPt : axisPt_->minimum());
    legendPt_->setValue(s.legendPt > 0 ? s.legendPt : legendPt_->minimum());
    legend_->setCurrentIndex(legend_->findData(int(s.legend)));
    // one button per series the chart colours: click to pick its colour
    for (QPushButton* b : seriesButtons_) {  // later: this may run inside the click of one of them
        seriesRow_->removeWidget(b);
        b->hide();
        b->deleteLater();
    }
    seriesButtons_.clear();
    const plotstyle::Look look = plotstyle::resolve(s, isDarkTheme());
    const QStringList names = chart_->seriesNames();
    for (int i = 0; i < names.size() && i < 12; ++i) {
        auto* b = new QPushButton(body_);
        b->setObjectName(QStringLiteral("chartPanel.series%1").arg(i));
        b->setFixedSize(22, 22);
        b->setToolTip(tr("%1: click to choose its colour").arg(names[i]));
        b->setAccessibleName(names[i]);
        b->setStyleSheet(QStringLiteral("background: %1; border: 1px solid %2; border-radius: 4px;")
                             .arg(look.series(i).name(), theme::colors(isDarkTheme()).border.name()));
        connect(b, &QPushButton::clicked, this, [this, i, name = names[i]] {
            if (!chart_) return;
            const QColor c = QColorDialog::getColor(chart_->look().series(i), this, tr("Colour of %1").arg(name));
            if (!c.isValid()) return;
            seriesColors_[i] = c;
            styleEdited();
        });
        seriesRow_->addWidget(b);
        seriesButtons_.push_back(b);
    }
    loading_ = false;
}

void ChartPanel::showStyle() {
    buildBody();
    body_->adjustSize();
    if (format_->isVisible()) {  // a gallery chart: its Format pane
        scroll_->verticalScrollBar()->setValue(format_->y());
        format_->setFocus();
        return;
    }
    scroll_->verticalScrollBar()->setValue(styleHeader_->y());  // vertically only: the panel never scrolls sideways
    palette_->setFocus();
}

void ChartPanel::setProjectOpen(bool open) {
    projectOpen_ = open;
    if (useProject_) useProject_->setEnabled(open);
}

void ChartPanel::refresh() {
    empty_->setVisible(!chart_);
    scroll_->setVisible(chart_ != nullptr);
    if (body_) body_->setVisible(chart_ != nullptr);
    if (!chart_) return;
    title_->setText(chart_->windowTitle().isEmpty() ? chart_->accessibleName() : chart_->windowTitle());
    const auto& ds = chart_->dataset();
    dataset_->setText(tr("%1 · %2 rows").arg(QString::fromStdString(ds.name), QLocale().toString(qulonglong(ds.rowCount))));
    const QString badge = chart_->badgeText();
    shows_->setText(badge.isEmpty() ? tr("Loading…") : badge);
    const bool on = !selection_->isEmpty() && selection_->datasetId() == ds.id;
    selected_->setText(on ? selection_->describe() : tr("Nothing selected. Drag on a chart to select."));
    showRows_->setEnabled(on);
    clear_->setEnabled(on);
}

QString ChartPanel::summaryText() const {
    return chart_ ? title_->text() + QLatin1Char('\n') + dataset_->text() + QLatin1Char('\n') + shows_->text() : QString();
}

}  // namespace eda::ui
