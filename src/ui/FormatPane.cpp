#include "ui/FormatPane.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QFileDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

#include "ui/FlowLayout.h"
#include "ui/Theme.h"
#include "ui/charts/ChartStyles.h"
#include "ui/charts/GalleryChart.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
using K = data::charts::GalleryKind;
bool cartesian(K k) {
    return k == K::Line || k == K::Area || k == K::Column || k == K::Combo || k == K::StepLine || k == K::RangeArea || k == K::Histogram ||
           k == K::Pareto || k == K::DualLine;
}
std::optional<double> numberIn(const QLineEdit* e) {
    bool ok = false;
    const double v = QLocale().toDouble(e->text().trimmed(), &ok);
    if (ok && std::isfinite(v)) return v;
    return std::nullopt;
}
QString numberText(double v) { return QLocale().toString(v, 'g', 12); }
template <typename E>
void addItems(QComboBox* b, std::initializer_list<std::pair<QString, E>> items) {
    for (const auto& [text, e] : items) b->addItem(text, int(e));
}
template <typename E>
E itemOf(const QComboBox* b) {
    return E(b->currentData().toInt());
}
template <typename E>
void select(QComboBox* b, E e) {
    b->setCurrentIndex(std::max(0, b->findData(int(e))));
}
}  // namespace

FormatPane::FormatPane(QWidget* parent) : QWidget(parent) {
    setObjectName("formatPane");
    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(0, 0, 0, 0);
    layout_->setSpacing(theme::space::xs);
    auto* head = new QLabel(tr("FORMAT"), this);
    head->setObjectName("sectionHeader");
    layout_->addWidget(head);
    auto* intro = new QLabel(tr("Changes show at once and are saved with the chart."), this);
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    layout_->addWidget(intro);

    const auto line = [this](const char* name, const QString& placeholder = {}) {
        auto* e = new QLineEdit(this);
        e->setObjectName(name);
        e->setPlaceholderText(placeholder);
        e->setClearButtonEnabled(true);
        connect(e, &QLineEdit::textEdited, this, &FormatPane::edited);
        return e;
    };
    const auto numberLine = [line](const char* name, const QString& placeholder) {
        QLineEdit* e = line(name, placeholder);
        e->setValidator(new QDoubleValidator(e));
        return e;
    };
    const auto check = [this](const QString& text, const char* name) {
        auto* c = new QCheckBox(text, this);
        c->setObjectName(name);
        connect(c, &QCheckBox::toggled, this, &FormatPane::edited);
        return c;
    };
    const auto combo = [this](const char* name) {
        auto* b = new QComboBox(this);
        b->setObjectName(name);
        b->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        b->setMinimumContentsLength(8);
        connect(b, &QComboBox::currentIndexChanged, this, &FormatPane::edited);
        return b;
    };
    const auto spin = [this](const char* name, int lo, int hi, const QString& suffix = {}) {
        auto* b = new QSpinBox(this);
        b->setObjectName(name);
        b->setRange(lo, hi);
        b->setSuffix(suffix);
        connect(b, &QSpinBox::valueChanged, this, &FormatPane::edited);
        return b;
    };
    const auto dspin = [this](const char* name, double lo, double hi, double step) {
        auto* b = new QDoubleSpinBox(this);
        b->setObjectName(name);
        b->setRange(lo, hi);
        b->setSingleStep(step);
        b->setDecimals(1);
        b->setSuffix(tr(" px"));
        connect(b, &QDoubleSpinBox::valueChanged, this, &FormatPane::edited);
        return b;
    };
    // a colour: the button opens the colour dialog, the ghost button next to it goes back to the theme's
    // (no menu: the command palette lists the window's menus, and these act on one chart only)
    const auto colorRow = [this](QPushButton** out, const char* name, const QString& title, const QString& resetTip, const std::function<void()>& reset) {
        auto* row = new QWidget(this);
        auto* l = new QHBoxLayout(row);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(theme::space::xs);
        auto* b = new QPushButton(row);
        b->setObjectName(name);
        b->setToolTip(title);
        auto* back = new QPushButton(tr("Reset"), row);
        back->setObjectName(QString::fromLatin1(name) + QStringLiteral(".reset"));
        back->setProperty("ghost", true);
        back->setToolTip(resetTip);
        l->addWidget(b, 1);
        l->addWidget(back);
        *out = b;
        connect(b, &QPushButton::clicked, this, [this, b, title] { pickColor(b, title); });
        connect(back, &QPushButton::clicked, this, [this, b, reset] {
            reset();
            paintSwatch(b, QColor());
            edited();
        });
        return row;
    };

    // Title
    section(tr("Title"), "format.section.title", [=, this](QFormLayout* f) {
        title_ = line("format.title", tr("The chart's own title"));
        subtitle_ = line("format.subtitle", tr("None"));
        titleFont_ = combo("format.titleFont");
        titleFont_->addItem(tr("Same as the chart"), QString());
        for (theme::UiFont font : theme::allUiFonts()) titleFont_->addItem(theme::familyOf(font), theme::familyOf(font));
        titlePt_ = spin("format.titlePt", 5, 36, tr(" pt"));
        titlePt_->setSpecialValueText(tr("Automatic"));
        titleAlign_ = combo("format.titleAlign");
        addItems(titleAlign_, {std::pair{tr("Left"), ChartFormat::Align::Left}, {tr("Centre"), ChartFormat::Align::Center}, {tr("Right"), ChartFormat::Align::Right}});
        f->addRow(tr("Title"), title_);
        f->addRow(tr("Subtitle"), subtitle_);
        f->addRow(tr("Font"), titleFont_);
        f->addRow(tr("Size"), titlePt_);
        f->addRow(tr("Alignment"), titleAlign_);
    }, 0);

    // Axes
    section(tr("Axes"), "format.section.axes", [=, this](QFormLayout* f) {
        xTitle_ = line("format.xTitle", tr("None"));
        yTitle_ = line("format.yTitle", tr("None"));
        y2Title_ = line("format.y2Title", tr("None"));
        yMin_ = numberLine("format.yMin", tr("Automatic"));
        yMax_ = numberLine("format.yMax", tr("Automatic"));
        yLog_ = check(tr("Log scale"), "format.yLog");
        yLog_->setToolTip(tr("Only positive values are drawn on a log scale"));
        number_ = combo("format.number");
        addItems(number_, {std::pair{tr("Automatic"), ChartFormat::Number::Auto},
                           {tr("Thousands separator"), ChartFormat::Number::Thousands},
                           {tr("Fixed decimals"), ChartFormat::Number::Fixed},
                           {tr("Percent (0.25 → 25 %)"), ChartFormat::Number::Percent},
                           {tr("Short (k, M, G)"), ChartFormat::Number::SI}});
        decimals_ = spin("format.decimals", 0, 6);
        dateFormat_ = combo("format.dateFormat");
        dateFormat_->addItem(tr("As the time step says"), QString());
        for (const char* fmt : {"dd MMM", "MMM yyyy", "yyyy-MM-dd", "dd.MM.yyyy", "ddd dd MMM", "HH:mm"})
            dateFormat_->addItem(QLocale().toString(QDateTime(QDate(2026, 3, 9), QTime(14, 30)), QString::fromLatin1(fmt)), QString::fromLatin1(fmt));
        angle_ = combo("format.angle");
        angle_->addItem(tr("Level"), 0);
        angle_->addItem(tr("45°"), 45);
        angle_->addItem(tr("Upright (90°)"), 90);
        secondAxis_ = check(tr("Right axis for the line"), "format.secondAxis");
        f->addRow(tr("x title"), xTitle_);
        f->addRow(tr("y title"), yTitle_);
        f->addRow(tr("Right y title"), y2Title_);
        f->addRow(tr("y from"), yMin_);
        f->addRow(tr("y to"), yMax_);
        f->addRow(yLog_);
        f->addRow(tr("Numbers"), number_);
        f->addRow(tr("Decimals"), decimals_);
        f->addRow(tr("Dates"), dateFormat_);
        f->addRow(tr("x labels"), angle_);
        f->addRow(secondAxis_);
    }, 1);

    // Gridlines
    section(tr("Gridlines"), "format.section.grid", [=, this](QFormLayout* f) {
        gridY_ = check(tr("y lines (values)"), "format.gridY");
        gridYMinor_ = check(tr("y minor lines"), "format.gridYMinor");
        gridX_ = check(tr("x lines (categories)"), "format.gridX");
        gridXMinor_ = check(tr("x minor lines"), "format.gridXMinor");
        QWidget* gridColorRow = colorRow(&gridColor_, "format.gridColor", tr("Colour of the gridlines"), tr("Use the theme's colour"), [this] { gridColorValue_ = QColor(); });
        gridWidth_ = dspin("format.gridWidth", 0.5, 4, 0.5);
        gridDash_ = combo("format.gridDash");
        addItems(gridDash_, {std::pair{tr("Solid"), ChartFormat::Dash::Solid}, {tr("Dashed"), ChartFormat::Dash::Dash}, {tr("Dotted"), ChartFormat::Dash::Dot}});
        gridOpacity_ = spin("format.gridOpacity", 10, 100, tr(" %"));
        f->addRow(gridY_);
        f->addRow(gridYMinor_);
        f->addRow(gridX_);
        f->addRow(gridXMinor_);
        f->addRow(tr("Colour"), gridColorRow);
        f->addRow(tr("Width"), gridWidth_);
        f->addRow(tr("Style"), gridDash_);
        f->addRow(tr("Opacity"), gridOpacity_);
    }, 1);

    // Legend
    section(tr("Legend"), "format.section.legend", [=, this](QFormLayout* f) {
        legend_ = check(tr("Show the legend"), "format.legend");
        legendAt_ = combo("format.legendAt");
        addItems(legendAt_, {std::pair{tr("Top"), ChartFormat::LegendAt::Top},
                             {tr("Right"), ChartFormat::LegendAt::Right},
                             {tr("Bottom"), ChartFormat::LegendAt::Bottom},
                             {tr("Left"), ChartFormat::LegendAt::Left},
                             {tr("Inside the plot"), ChartFormat::LegendAt::Inside}});
        auto* hint = new QLabel(tr("Click a series in the legend to hide or show it."), this);
        hint->setObjectName("muted");
        hint->setWordWrap(true);
        showAll_ = new QPushButton(tr("Show all series"), this);
        showAll_->setObjectName("format.showAll");
        connect(showAll_, &QPushButton::clicked, this, [this] {
            if (!chart_) return;
            ChartFormat fm = chart_->format();
            fm.hidden.clear();
            chart_->setFormat(fm);
            refresh();
        });
        f->addRow(legend_);
        f->addRow(tr("Position"), legendAt_);
        f->addRow(hint);
        f->addRow(showAll_);
    });

    // Data labels
    section(tr("Data labels"), "format.section.labels", [=, this](QFormLayout* f) {
        labels_ = check(tr("Show values"), "format.labels");
        labelAt_ = combo("format.labelAt");
        addItems(labelAt_, {std::pair{tr("Outside the end"), ChartFormat::LabelAt::Outside}, {tr("Inside the end"), ChartFormat::LabelAt::Inside},
                            {tr("Centre"), ChartFormat::LabelAt::Center}});
        labelTop_ = spin("format.labelTop", 0, 100);
        labelTop_->setSpecialValueText(tr("All"));
        labelTop_->setToolTip(tr("Only the largest values get a label"));
        f->addRow(labels_);
        f->addRow(tr("Position"), labelAt_);
        f->addRow(tr("Only the top"), labelTop_);
    });

    // Shading
    section(tr("Shading"), "format.section.shading", [=, this](QFormLayout* f) {
        fillOpacity_ = spin("format.fillOpacity", -1, 100, tr(" %"));
        fillOpacity_->setSpecialValueText(tr("Automatic"));
        gradient_ = check(tr("Fade towards the axis"), "format.gradient");
        band_ = combo("format.band");
        addItems(band_, {std::pair{tr("None"), ChartFormat::Band::None}, {tr("Min–max of the rows"), ChartFormat::Band::MinMax},
                         {tr("p10–p90 of the rows"), ChartFormat::Band::P10P90}});
        band_->setToolTip(tr("The spread of the rows behind each point of the first line, computed with the chart"));
        trendBand_ = check(tr("Trend confidence band"), "format.trendBand");
        trendBand_->setToolTip(tr("The 95 % confidence band of a linear trend line"));
        above_ = numberLine("format.above", tr("None"));
        below_ = numberLine("format.below", tr("None"));
        rangeFrom_ = combo("format.rangeFrom");
        rangeTo_ = combo("format.rangeTo");
        rangeLabel_ = line("format.rangeLabel", tr("None"));
        f->addRow(tr("Area fill"), fillOpacity_);
        f->addRow(gradient_);
        f->addRow(tr("Band"), band_);
        f->addRow(trendBand_);
        f->addRow(tr("Shade above"), above_);
        f->addRow(tr("Shade below"), below_);
        f->addRow(tr("Highlight from"), rangeFrom_);
        f->addRow(tr("to"), rangeTo_);
        f->addRow(tr("Its label"), rangeLabel_);
    });

    // Reference lines
    section(tr("Reference lines"), "format.section.refs", [=, this](QFormLayout* f) {
        mean_ = check(tr("Mean"), "format.mean");
        median_ = check(tr("Median"), "format.median");
        constant_ = numberLine("format.constant", tr("None"));
        constantLabel_ = line("format.constantLabel", tr("Its value"));
        target_ = numberLine("format.target", tr("None"));
        targetLabel_ = line("format.targetLabel", tr("\"target\" and its value"));
        f->addRow(mean_);
        f->addRow(median_);
        f->addRow(tr("Line at"), constant_);
        f->addRow(tr("Its label"), constantLabel_);
        f->addRow(tr("Target"), target_);
        f->addRow(tr("Its label"), targetLabel_);
    }, 1);

    // Trend line
    section(tr("Trend line"), "format.section.trend", [=, this](QFormLayout* f) {
        trend_ = combo("format.trend");
        addItems(trend_, {std::pair{tr("None"), ChartFormat::Trend::None}, {tr("Linear"), ChartFormat::Trend::Linear}, {tr("LOESS (local)"), ChartFormat::Trend::Loess}});
        trend_->setToolTip(tr("Of the first series; R² is shown in the legend"));
        f->addRow(tr("Trend"), trend_);
    });

    // Series
    section(tr("Series"), "format.section.series", [=, this](QFormLayout* f) {
        series_ = new QComboBox(this);
        series_->setObjectName("format.series");
        series_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        series_->setMinimumContentsLength(8);
        connect(series_, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (loading_) return;
            seriesIndex_ = std::max(0, i);
            refresh();
        });
        QWidget* seriesColorRow = colorRow(&seriesColor_, "format.seriesColor", tr("Colour of the series"), tr("Use the palette's colour"),
                                           [this] { seriesValues_[seriesIndex_].color = QColor(); });
        seriesWidth_ = dspin("format.seriesWidth", 0, 8, 0.5);
        seriesWidth_->setSpecialValueText(tr("Automatic"));
        seriesDash_ = combo("format.seriesDash");
        addItems(seriesDash_, {std::pair{tr("Solid"), ChartFormat::Dash::Solid}, {tr("Dashed"), ChartFormat::Dash::Dash}, {tr("Dotted"), ChartFormat::Dash::Dot}});
        marker_ = combo("format.marker");
        addItems(marker_, {std::pair{tr("Circle"), ChartFormat::Series::Marker::Circle},
                           {tr("Square"), ChartFormat::Series::Marker::Square},
                           {tr("Diamond"), ChartFormat::Series::Marker::Diamond},
                           {tr("Triangle"), ChartFormat::Series::Marker::Triangle},
                           {tr("None"), ChartFormat::Series::Marker::None}});
        markerSize_ = dspin("format.markerSize", 0, 16, 0.5);
        markerSize_->setSpecialValueText(tr("Automatic"));
        barRadius_ = dspin("format.barRadius", 0, 16, 1);
        f->addRow(tr("Series"), series_);
        f->addRow(tr("Colour"), seriesColorRow);
        f->addRow(tr("Line width"), seriesWidth_);
        f->addRow(tr("Line"), seriesDash_);
        f->addRow(tr("Marker"), marker_);
        f->addRow(tr("Marker size"), markerSize_);
        f->addRow(tr("Bar corners"), barRadius_);
    });

    // Background and border
    section(tr("Background and border"), "format.section.background", [=, this](QFormLayout* f) {
        QWidget* backgroundRow = colorRow(&background_, "format.background", tr("Background of the chart"), tr("Use the theme's background"), [this] { backgroundValue_ = QColor(); });
        border_ = check(tr("Border"), "format.border");
        corner_ = dspin("format.corner", 0, 24, 1);
        f->addRow(tr("Background"), backgroundRow);
        f->addRow(border_);
        f->addRow(tr("Rounded corners"), corner_);
    });

    // My styles (v1.4 S1): the look of this chart under a name, for any chart
    section(tr("My styles"), "format.section.styles", [=, this](QFormLayout* f) {
        styles_ = new QComboBox(this);
        styles_->setObjectName("format.styles");
        styles_->setAccessibleName(tr("My styles"));
        styles_->setPlaceholderText(tr("No styles yet: Save as style…"));
        styleApply_ = new QPushButton(tr("Apply"), this);
        styleApply_->setObjectName("format.styleApply");
        styleApply_->setToolTip(tr("Give this chart the style's look; its titles stay"));
        styleSave_ = new QPushButton(tr("Save as style…"), this);
        styleSave_->setObjectName("format.styleSave");
        styleSave_->setToolTip(tr("Keep this chart's look (not its titles) under a name"));
        styleDelete_ = new QPushButton(tr("Delete"), this);
        styleDelete_->setObjectName("format.styleDelete");
        styleDelete_->setProperty("ghost", true);
        styleDefault_ = check(tr("New charts of this kind start with it"), "format.styleDefault");
        auto* importB = new QPushButton(tr("Import…"), this);
        importB->setObjectName("format.styleImport");
        importB->setToolTip(tr("Add styles from a chart styles file (.json)"));
        auto* exportB = new QPushButton(tr("Export…"), this);
        exportB->setObjectName("format.styleExport");
        exportB->setToolTip(tr("Save all your styles to a file to share them"));
        auto* buttons = new FlowLayout(theme::space::s);
        for (QPushButton* b : {styleApply_, styleSave_, styleDelete_, importB, exportB}) buttons->addWidget(b);
        f->addRow(tr("Style"), styles_);
        f->addRow(styleDefault_);
        f->addRow(buttons);
        connect(styles_, &QComboBox::currentIndexChanged, this, [this] { refreshStyles(); });
        connect(styleApply_, &QPushButton::clicked, this, [this] {
            const auto st = ChartStyles::instance().style(styles_->currentText());
            if (!chart_ || !st) return;
            chart_->setFormat(ChartStyles::applied(*st, chart_->format()));
            refresh();
        });
        connect(styleSave_, &QPushButton::clicked, this, [this] {
            if (!chart_) return;
            bool ok = false;
            const QString name = QInputDialog::getText(this, tr("Save as style"), tr("Name of the style:"), QLineEdit::Normal, styles_->currentText(), &ok).trimmed();
            if (!ok || name.isEmpty()) return;
            ChartStyles::instance().save(name, chart_->format());
            refreshStyles();
            styles_->setCurrentText(name.left(80));
        });
        connect(styleDelete_, &QPushButton::clicked, this, [this] {
            ChartStyles::instance().remove(styles_->currentText());
            refreshStyles();
        });
        connect(styleDefault_, &QCheckBox::toggled, this, [this](bool on) {
            if (loading_ || !chart_) return;
            ChartStyles::instance().setDefault(chart_->formatKind(), on ? styles_->currentText() : QString());
        });
        connect(importB, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getOpenFileName(this, tr("Import chart styles"), {}, tr("Chart styles (*.json)"));
            if (path.isEmpty()) return;
            QString error;
            int n = 0;
            if (!ChartStyles::instance().importFile(path, &error, &n))
                QMessageBox::warning(this, tr("Import chart styles"), tr("Nothing was imported. %1").arg(error));
            refreshStyles();
        });
        connect(exportB, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getSaveFileName(this, tr("Export chart styles"), tr("chart-styles.json"), tr("Chart styles (*.json)"));
            if (path.isEmpty()) return;
            QString error;
            if (!ChartStyles::instance().exportFile(path, {}, &error)) QMessageBox::warning(this, tr("Export chart styles"), error);
        });
        refreshStyles();
    }, 0);

    // Copy / Paste / Reset
    auto* row = new FlowLayout(theme::space::s);  // wraps: the dock never needs to scroll sideways
    copy_ = new QPushButton(tr("Copy format"), this);
    copy_->setObjectName("format.copy");
    copy_->setToolTip(tr("Remember this chart's format (not its titles, hidden series or highlighted range)"));
    paste_ = new QPushButton(tr("Paste format"), this);
    paste_->setObjectName("format.paste");
    paste_->setToolTip(tr("Give this chart the copied format"));
    reset_ = new QPushButton(tr("Reset to theme"), this);
    reset_->setObjectName("format.reset");
    reset_->setProperty("ghost", true);
    reset_->setToolTip(tr("Remove this chart's format: it follows the theme and the plot style again"));
    row->addWidget(copy_);
    row->addWidget(paste_);
    row->addWidget(reset_);
    layout_->addSpacing(theme::space::s);
    layout_->addLayout(row);
    connect(copy_, &QPushButton::clicked, this, [this] {
        if (!chart_) return;
        copied_ = chart_->format();
        paste_->setEnabled(true);
    });
    connect(paste_, &QPushButton::clicked, this, [this] {
        if (!chart_ || !copied_) return;
        const ChartFormat own = chart_->format();
        ChartFormat f2 = *copied_;
        f2.title = own.title, f2.subtitle = own.subtitle, f2.xTitle = own.xTitle, f2.yTitle = own.yTitle, f2.y2Title = own.y2Title;
        f2.hidden = own.hidden, f2.xRanges = own.xRanges;
        chart_->setFormat(f2);
        refresh();
    });
    connect(reset_, &QPushButton::clicked, this, [this] {
        if (!chart_) return;
        chart_->setFormat(ChartFormat{});
        refresh();
    });
    paste_->setEnabled(false);
    openSection(tr("Title"));
    setChart(nullptr);
}

// A section is a header; its controls are made the first time it opens (fewer widgets: a theme switch
// repolishes every widget, shown or not, and stays within 150 ms).
void FormatPane::section(const QString& title, const char* name, std::function<void(QFormLayout*)> build, int scope) {
    auto* head = new QToolButton(this);
    head->setObjectName(name);
    head->setText(title);
    head->setCheckable(true);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setArrowType(Qt::RightArrow);
    head->setAutoRaise(true);
    head->setAccessibleName(tr("%1 section").arg(title));
    head->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    layout_->addWidget(head);
    const std::size_t index = sections_.size();
    sections_.push_back({head, nullptr, std::move(build), scope});
    connect(head, &QToolButton::toggled, this, [this, index](bool open) {
        Section& sec = sections_[index];
        sec.head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        if (open && !sec.body) {
            sec.body = new QWidget(this);
            auto* form = new QFormLayout(sec.body);
            form->setContentsMargins(theme::space::m, 0, 0, theme::space::s);
            form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            const bool was = loading_;
            loading_ = true;
            sec.build(form);
            loading_ = was;
            layout_->insertWidget(layout_->indexOf(sec.head) + 1, sec.body);
            refresh();
        }
        if (sec.body) sec.body->setVisible(open);
    });
}

void FormatPane::openSection(const QString& title) {
    for (const Section& sec : sections_) sec.head->setChecked(sec.head->text() == title);
}

GalleryChart* FormatPane::gallery() const { return qobject_cast<GalleryChart*>(chart_.data()); }

void FormatPane::setChart(ChartView* chart) {
    if (chart_) disconnect(chart_, nullptr, this, nullptr);
    chart_ = chart;
    setVisible(chart_ != nullptr);
    if (!chart_) return;
    const int scope = gallery() ? 2 : chart_->formatScope() == ChartView::FormatScope::Plot ? 1 : 0;
    for (const Section& sec : sections_) {
        const bool on = sec.scope <= scope;
        sec.head->setVisible(on);
        if (sec.body) sec.body->setVisible(on && sec.head->isChecked());
    }
    seriesIndex_ = 0;
    connect(chart_, &ChartView::rendered, this, &FormatPane::refresh);  // new data: new categories and series
    refresh();
}

void FormatPane::paintSwatch(QPushButton* b, const QColor& c) {
    if (!c.isValid()) {
        b->setIcon(QIcon());
        b->setText(b == seriesColor_ ? tr("Palette") : tr("Theme"));
        return;
    }
    QPixmap px(14, 14);
    px.fill(c);
    b->setIcon(QIcon(px));
    b->setText(c.name());
}

void FormatPane::pickColor(QPushButton* b, const QString& title) {
    if (!chart_) return;
    QColor start = b == gridColor_ ? gridColorValue_ : b == background_ ? backgroundValue_ : seriesValues_[seriesIndex_].color;
    if (!start.isValid()) start = b == seriesColor_ ? chart_->look().series(seriesIndex_) : chart_->look().tokens.border;
    const QColor c = QColorDialog::getColor(start, this, title);
    if (!c.isValid()) return;
    if (b == gridColor_) gridColorValue_ = c;
    else if (b == background_) backgroundValue_ = c;
    else seriesValues_[seriesIndex_].color = c;
    paintSwatch(b, c);
    edited();
}

// A control this chart does not use is disabled and says why (its own tooltip is kept).
void FormatPane::setUsable(QWidget* w, bool on) {
    if (!w->property("baseTip").isValid()) w->setProperty("baseTip", w->toolTip());
    const QString base = w->property("baseTip").toString();
    const QString why = w == decimals_ ? tr("Choose a number format other than Automatic to set the decimals.")
                        : w == dateFormat_ ? tr("Used when the x axis shows dates.")
                        : w == trendBand_ ? tr("Used with a linear trend line.")
                        : gallery()       ? tr("Not used by a %1 chart.").arg(tr(galleryKindTitle(gallery()->spec().kind)).toLower())
                                          : tr("Not used by this chart.");
    w->setEnabled(on);
    w->setToolTip(on ? base : base.isEmpty() ? why : why + QLatin1Char('\n') + base);
}

void FormatPane::refresh() {
    if (!chart_) return;
    loading_ = true;
    const ChartFormat& f = chart_->format();
    GalleryChart* g = gallery();  // else a Qwt or painted chart: Title, Axes, Gridlines, Reference lines
    const K kind = g ? g->spec().kind : K::Line;
    const bool cart = g ? cartesian(kind) : true;
    static const data::charts::GalleryTable noTable;
    const auto& table = g ? g->table() : noTable;
    const auto enable = [this](QWidget* w, bool on) { setUsable(w, on); };
    // Title
    if (title_) {
        title_->setText(f.title);
        title_->setPlaceholderText(chart_->title());
        subtitle_->setText(f.subtitle);
        titleFont_->setCurrentIndex(std::max(0, titleFont_->findData(f.titleFamily)));
        titlePt_->setValue(f.titlePt > 0 ? f.titlePt : titlePt_->minimum());
        select(titleAlign_, f.titleAlign);
    }
    // Axes
    if (xTitle_) {
        xTitle_->setText(f.xTitle);
        yTitle_->setText(f.yTitle);
        y2Title_->setText(f.y2Title);
        yMin_->setText(f.yMin ? numberText(*f.yMin) : QString());
        yMax_->setText(f.yMax ? numberText(*f.yMax) : QString());
        yLog_->setChecked(f.yLog);
        select(number_, f.number);
        decimals_->setValue(f.decimals);
        dateFormat_->setCurrentIndex(std::max(0, dateFormat_->findData(f.dateFormat)));
        angle_->setCurrentIndex(std::max(0, angle_->findData(f.xLabelAngle)));
        secondAxis_->setChecked(f.secondAxis);
        for (QWidget* w : std::initializer_list<QWidget*>{xTitle_, yTitle_, yMin_, yMax_, yLog_, angle_}) enable(w, cart);
        enable(y2Title_, g && (kind == K::Combo || kind == K::DualLine || kind == K::Pareto));
        enable(secondAxis_, g && (kind == K::Combo || kind == K::DualLine));
        enable(dateFormat_, g && cart && table.xKind == data::charts::GalleryTable::XKind::Time);
        enable(decimals_, g && f.number != ChartFormat::Number::Auto);
        enable(number_, g != nullptr);  // a Qwt chart writes its own numbers
        if (!g) enable(angle_, false);
    }
    // Gridlines
    if (gridY_) {
        gridY_->setChecked(f.gridYMajor);
        gridYMinor_->setChecked(f.gridYMinor);
        gridX_->setChecked(f.gridXMajor);
        gridXMinor_->setChecked(f.gridXMinor);
        gridColorValue_ = f.gridColor;
        paintSwatch(gridColor_, f.gridColor);
        gridWidth_->setValue(f.gridWidth);
        select(gridDash_, f.gridDash);
        gridOpacity_->setValue(int(std::lround(f.gridOpacity * 100)));
        for (QWidget* w : std::initializer_list<QWidget*>{gridYMinor_, gridX_, gridXMinor_}) enable(w, cart);
    }
    // Legend
    if (g && legend_) {
        legend_->setChecked(f.legend);
        select(legendAt_, f.legendAt);
        showAll_->setEnabled(!f.hidden.empty());
    }
    // Data labels
    if (g && labels_) {
        labels_->setChecked(g->display().labels);
        select(labelAt_, f.labelAt);
        labelTop_->setValue(f.labelTop);
        enable(labelAt_, cart);
        enable(labelTop_, cart);
    }
    // Shading
    if (g && fillOpacity_) {
        fillOpacity_->setValue(f.fillOpacity < 0 ? -1 : int(std::lround(f.fillOpacity * 100)));
        gradient_->setChecked(f.gradient);
        select(band_, f.band);
        trendBand_->setChecked(f.trendBand);
        above_->clear();
        below_->clear();
        for (const auto& t : f.thresholds) (t.above ? above_ : below_)->setText(numberText(t.value));
        const QString from = f.xRanges.empty() ? QString() : f.xRanges.front().from, to = f.xRanges.empty() ? QString() : f.xRanges.front().to;
        for (QComboBox* b : {rangeFrom_, rangeTo_}) {
            b->clear();
            b->addItem(tr("None"), QString());
            // F audit P3 (final night O2): the names as the chart shows them, the bucket's own value as the data
            for (std::size_t c = 0; c < table.categories.size(); ++c) b->addItem(g->categoryText(c), QString::fromStdString(table.categories[c]));
        }
        rangeFrom_->setCurrentIndex(std::max(0, rangeFrom_->findData(from)));
        rangeTo_->setCurrentIndex(std::max(0, rangeTo_->findData(to)));
        rangeLabel_->setText(f.xRanges.empty() ? QString() : f.xRanges.front().label);
        enable(fillOpacity_, kind == K::Area);
        enable(gradient_, kind == K::Area);
        enable(band_, kind == K::Line || kind == K::Area);
        enable(trendBand_, cart && f.trend == ChartFormat::Trend::Linear);
        for (QWidget* w : std::initializer_list<QWidget*>{above_, below_, rangeFrom_, rangeTo_, rangeLabel_}) enable(w, cart);
    }
    // Reference lines
    if (mean_) {
        mean_->setChecked(false);
        median_->setChecked(false);
        constant_->clear(), constantLabel_->clear(), target_->clear(), targetLabel_->clear();
        for (const auto& r : f.refLines) {
            using RK = ChartFormat::RefLine::Kind;
            if (r.kind == RK::Mean) mean_->setChecked(true);
            if (r.kind == RK::Median) median_->setChecked(true);
            if (r.kind == RK::Constant) constant_->setText(numberText(r.value)), constantLabel_->setText(r.label);
            if (r.kind == RK::Target) target_->setText(numberText(r.value)), targetLabel_->setText(r.label);
        }
        for (QWidget* w : std::initializer_list<QWidget*>{mean_, median_, constant_, constantLabel_, target_, targetLabel_}) enable(w, cart);
        if (!g) enable(mean_, false), enable(median_, false);  // they need the chart's own values
    }
    // Trend line
    if (g && trend_) {
        select(trend_, f.trend);
        enable(trend_, cart);
    }
    // Series: the series, or the categories of a chart that colours them (pie, donut, radar, bubble)
    if (g && series_) {
        const bool perCategory = kind == K::Pie || kind == K::Donut || kind == K::Radar || kind == K::Bubble || kind == K::Treemap;
        series_->clear();
        if (perCategory)
            for (const auto& c : table.categories) series_->addItem(QString::fromStdString(c));
        else
            for (const auto& s : table.series) series_->addItem(QString::fromStdString(s));
        seriesIndex_ = std::clamp(seriesIndex_, 0, std::max(0, series_->count() - 1));
        series_->setCurrentIndex(seriesIndex_);
        seriesValues_ = f.series;
        const auto it = f.series.find(seriesIndex_);
        const ChartFormat::Series sf = it == f.series.end() ? ChartFormat::Series{} : it->second;
        paintSwatch(seriesColor_, sf.color);
        seriesWidth_->setValue(sf.width);
        select(seriesDash_, sf.dash);
        select(marker_, sf.marker);
        markerSize_->setValue(sf.markerSize);
        barRadius_->setValue(f.barRadius);
        const bool lines = kind == K::Line || kind == K::Area || kind == K::Combo || kind == K::StepLine || kind == K::RangeArea || kind == K::DualLine ||
                           kind == K::Slope;
        for (QWidget* w : std::initializer_list<QWidget*>{seriesWidth_, seriesDash_, marker_, markerSize_}) enable(w, lines);
        enable(barRadius_, kind == K::Column || kind == K::Combo || kind == K::Waterfall || kind == K::Pareto || kind == K::Funnel);
    }
    // Background and border
    if (g && border_) {
        backgroundValue_ = f.plotBackground;
        paintSwatch(background_, f.plotBackground);
        border_->setChecked(f.border);
        corner_->setValue(f.cornerRadius);
    }
    reset_->setEnabled(!f.isDefault());
    loading_ = false;
    refreshStyles();
}

void FormatPane::refreshStyles() {
    if (!styles_) return;
    const bool wasLoading = loading_;
    loading_ = true;
    const QString current = styles_->currentText();
    const QStringList names = ChartStyles::instance().names();
    {
        const QSignalBlocker block(styles_);
        styles_->clear();
        styles_->addItems(names);
        const QString def = chart_ ? ChartStyles::instance().defaultName(chart_->formatKind()) : QString();
        styles_->setCurrentText(names.contains(current) ? current : !def.isEmpty() ? def : names.value(0));
    }
    const bool any = !names.isEmpty();
    styles_->setEnabled(any);
    styleApply_->setEnabled(any && chart_);
    styleDelete_->setEnabled(any);
    styleDefault_->setEnabled(any && chart_);
    styleDefault_->setChecked(chart_ && any && ChartStyles::instance().defaultName(chart_->formatKind()) == styles_->currentText());
    loading_ = wasLoading;
}

ChartFormat FormatPane::formatFromControls() const {
    if (!chart_) return {};
    const bool g = gallery() != nullptr;  // other charts: Title, Axes, Gridlines and Reference lines only
    const ChartFormat& own = chart_->format();
    ChartFormat f = own;  // sections never opened keep the chart's values
    if (title_) {
        f.title = title_->text();
        f.subtitle = subtitle_->text();
        f.titleFamily = titleFont_->currentData().toString();
        f.titlePt = titlePt_->value() > titlePt_->minimum() ? titlePt_->value() : 0;
        f.titleAlign = itemOf<ChartFormat::Align>(titleAlign_);
    }
    if (xTitle_) {
        f.xTitle = xTitle_->text();
        f.yTitle = yTitle_->text();
        f.y2Title = y2Title_->text();
        f.yMin = numberIn(yMin_);
        f.yMax = numberIn(yMax_);
        if (f.yMin && f.yMax && !(*f.yMax > *f.yMin)) f.yMin = f.yMax = std::nullopt;
        f.yLog = yLog_->isChecked();
        f.number = itemOf<ChartFormat::Number>(number_);
        f.decimals = decimals_->value();
        f.dateFormat = dateFormat_->currentData().toString();
        f.xLabelAngle = angle_->currentData().toInt();
        f.secondAxis = secondAxis_->isChecked();
    }
    if (gridY_) {
        f.gridYMajor = gridY_->isChecked();
        f.gridYMinor = gridYMinor_->isChecked();
        f.gridXMajor = gridX_->isChecked();
        f.gridXMinor = gridXMinor_->isChecked();
        f.gridColor = gridColorValue_;
        f.gridWidth = gridWidth_->value();
        f.gridDash = itemOf<ChartFormat::Dash>(gridDash_);
        f.gridOpacity = gridOpacity_->value() / 100.0;
    }
    if (g && legend_) {
        f.legend = legend_->isChecked();
        f.legendAt = itemOf<ChartFormat::LegendAt>(legendAt_);
    }
    if (g && labelAt_) {
        f.labelAt = itemOf<ChartFormat::LabelAt>(labelAt_);
        f.labelTop = labelTop_->value();
    }
    if (g && fillOpacity_) {
        f.fillOpacity = fillOpacity_->value() < 0 ? -1 : fillOpacity_->value() / 100.0;
        f.gradient = gradient_->isChecked();
        f.band = itemOf<ChartFormat::Band>(band_);
        f.trendBand = trendBand_->isChecked();
        // the pane edits one threshold each way and one range; more (from a file) are kept as they are
        f.thresholds.clear();
        const auto colourOf = [&](bool above) {
            for (const auto& t : own.thresholds)
                if (t.above == above) return t.color;
            return QColor();
        };
        if (const auto v = numberIn(above_)) f.thresholds.push_back({*v, true, colourOf(true)});
        if (const auto v = numberIn(below_)) f.thresholds.push_back({*v, false, colourOf(false)});
        f.xRanges.clear();
        if (const QString from = rangeFrom_->currentData().toString(); !from.isEmpty())
            f.xRanges.push_back({from, rangeTo_->currentData().toString(), rangeLabel_->text()});
        for (std::size_t i = 1; i < own.xRanges.size(); ++i) f.xRanges.push_back(own.xRanges[i]);
    }
    if (mean_) {
        using RK = ChartFormat::RefLine::Kind;
        f.refLines.clear();
        if (mean_->isChecked()) f.refLines.push_back({RK::Mean, 0, {}});
        if (median_->isChecked()) f.refLines.push_back({RK::Median, 0, {}});
        if (const auto v = numberIn(constant_)) f.refLines.push_back({RK::Constant, *v, constantLabel_->text()});
        if (const auto v = numberIn(target_)) f.refLines.push_back({RK::Target, *v, targetLabel_->text()});
    }
    if (g && trend_) f.trend = itemOf<ChartFormat::Trend>(trend_);
    if (g && series_) {
        f.series = seriesValues_;
        ChartFormat::Series& sf = f.series[seriesIndex_];
        sf.width = seriesWidth_->value();
        sf.dash = itemOf<ChartFormat::Dash>(seriesDash_);
        sf.marker = itemOf<ChartFormat::Series::Marker>(marker_);
        sf.markerSize = markerSize_->value();
        for (auto it = f.series.begin(); it != f.series.end();) it = it->second == ChartFormat::Series{} ? f.series.erase(it) : std::next(it);
        f.barRadius = barRadius_->value();
    }
    if (g && border_) {
        f.plotBackground = backgroundValue_;
        f.border = border_->isChecked();
        f.cornerRadius = corner_->value();
    }
    return f;
}

void FormatPane::edited() {
    if (loading_ || !chart_) return;
    GalleryChart* g = gallery();
    if (g && labels_ && g->display().labels != labels_->isChecked()) {
        GalleryDisplay d = g->display();
        d.labels = labels_->isChecked();
        g->setDisplay(d);
    }
    chart_->setFormat(formatFromControls());
    if (decimals_) setUsable(decimals_, g && chart_->format().number != ChartFormat::Number::Auto);
    if (trendBand_ && g) setUsable(trendBand_, cartesian(g->spec().kind) && chart_->format().trend == ChartFormat::Trend::Linear);
    reset_->setEnabled(!chart_->format().isDefault());
    if (showAll_) showAll_->setEnabled(!chart_->format().hidden.empty());
}

}  // namespace eda::ui
