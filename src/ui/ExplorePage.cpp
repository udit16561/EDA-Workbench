#include "ui/ExplorePage.h"
#include "ui/charts/GalleryChart.h"
#include "ui/charts/SlicerView.h"
#include "ui/ChartGallery.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QPointer>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/AnswerPage.h"
#include "ui/DashboardView.h"
#include "ui/EmptyState.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/charts/CategoryViews.h"
#include "ui/charts/CorrelationView.h"
#include "ui/charts/TimeSeriesExplorer.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

ExplorePage::ExplorePage(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection), backend_(makeQwtBackend()) {
    setObjectName("explorePage");
    auto* title = new QLabel(tr("Explore"), this);
    title->setObjectName("pageTitle");
    auto* bar = new FlowLayout(theme::space::s);  // wraps in a narrow window or with a large font
    bar->addWidget(title);
    // v1.1 D: two views of the page, Charts (tabs) and Dashboard (tiles on a grid)
    chartsView_ = new QPushButton(tr("Charts"), this);
    chartsView_->setObjectName("explore.view.charts");
    chartsView_->setToolTip(tr("Every chart in its own tab"));
    dashView_ = new QPushButton(tr("Dashboard"), this);
    dashView_->setObjectName("explore.view.dashboard");
    dashView_->setToolTip(tr("Pages of charts, cards and slicers on a grid, saved with the project"));
    answerView_ = new QPushButton(tr("Answer"), this);
    answerView_->setObjectName("explore.view.answer");
    answerView_->setToolTip(tr("Ask a question in words: the answer runs analyses on all rows and cites them, with a chart each"));
    for (QPushButton* b : {chartsView_, dashView_, answerView_}) {
        b->setCheckable(true);
        b->setProperty("viewSwitch", true);
        bar->addWidget(b);
    }
    chartsView_->setChecked(true);
    connect(chartsView_, &QPushButton::clicked, this, [this] { showDashboard(false); });
    connect(dashView_, &QPushButton::clicked, this, [this] { showDashboard(true); });
    connect(answerView_, &QPushButton::clicked, this, [this] { showAnswer(true); });
    // v1.1 C: the chart gallery, every chart grouped by the question it answers
    gallery_ = new QPushButton(tr("+ Chart"), this);
    gallery_->setObjectName("explore.gallery");
    gallery_->setToolTip(tr("Choose from every chart: compare, trend, part-to-whole, distribution, relationship, direction"));
    connect(gallery_, &QPushButton::clicked, this, &ExplorePage::openGallery);
    bar->addWidget(gallery_);
    const std::pair<ChartKind, QString> kinds[] = {{ChartKind::TimeSeries, tr("Time series")},
                                                   {ChartKind::Histogram, tr("Histogram")},
                                                   {ChartKind::Density, tr("Scatter / density")},
                                                   {ChartKind::Correlation, tr("Correlation")}};
    for (const auto& [kind, label] : kinds) {
        auto* b = new QPushButton(QStringLiteral("+ ") + label, this);
        b->setObjectName(QStringLiteral("explore.add.%1").arg(int(kind)));
        b->setToolTip(tr("Add a %1 of the current dataset").arg(QString::fromLatin1(toString(kind))));
        connect(b, &QPushButton::clicked, this, [this, k = kind] { addChart(k); });
        bar->addWidget(b);
        addButtons_[kind] = b;
    }
    more_ = new QToolButton(this);
    more_->setObjectName("explore.more");
    more_->setText(tr("More charts"));
    more_->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more_);
    const std::pair<ChartKind, QString> others[] = {{ChartKind::Bars, tr("Bars per category")},
                                                    {ChartKind::Box, tr("Box / violin per group")},
                                                    {ChartKind::Crosstab, tr("Crosstab of two categories")},
                                                    {ChartKind::ScatterMatrix, tr("Scatter matrix")},
                                                    {ChartKind::Missing, tr("Missing values")},
                                                {ChartKind::SmallMultiples, tr("Small multiples per group")},
                                                    {ChartKind::Calendar, tr("Calendar heatmap")},
                                                    {ChartKind::Polar, tr("Polar chart of an angle")}};
    for (const auto& [kind, label] : others) {
        QAction* a = menu->addAction(label, this, [this, k = kind] { addChart(k); });
        a->setObjectName(QStringLiteral("action.chart.%1").arg(int(kind)));
        icons::set(a, "chart-line");
        moreActions_[kind] = a;
    }
    menu->addSeparator();
    slicerAction_ = menu->addAction(tr("Slicer (filter the page by a column)"), this, [this] { addSlicer(); });
    slicerAction_->setObjectName(QStringLiteral("action.chart.slicer"));
    icons::set(slicerAction_, "sliders-horizontal");
    more_->setMenu(menu);
    bar->addWidget(more_);

    banner_ = new QWidget(this);
    banner_->setObjectName("selectionBanner");
    auto* bl = new QHBoxLayout(banner_);
    bl->setContentsMargins(0, 0, 0, 0);
    selLabel_ = new QLabel(banner_);
    selLabel_->setObjectName("selectionLabel");
    auto* show = new QPushButton(tr("Show rows in Data"), banner_);
    show->setObjectName("selectionShow");
    connect(show, &QPushButton::clicked, this, &ExplorePage::showSelectionInGrid);
    auto* clear = new QPushButton(tr("Clear filters"), banner_);
    clear->setObjectName("selectionClear");
    clear->setToolTip(tr("Remove the selection and the picked categories from every chart (Esc)"));
    connect(clear, &QPushButton::clicked, selection_, &SelectionModel::clear);

    bl->addWidget(selLabel_, 1);
    bl->addWidget(show);
    bl->addWidget(clear);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName("exploreTabs");
    tabs_->setTabsClosable(false);  // our own close button per tab (addChart)
    tabs_->setDocumentMode(true);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &ExplorePage::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        // T audit P3 (final night O2): a maximised chart that is no longer shown gives the panels back
        for (int i = 0; i < tabs_->count(); ++i)
            if (ChartView* c = chart(i); c && c != currentChart() && c->isMaximised()) c->setMaximised(false);
        emit currentChartChanged(currentChart());
    });
    empty_ = new EmptyState("chart-line", QString(), this);
    empty_->setObjectName("exploreEmpty");
    connect(empty_, &EmptyState::actionTriggered, this, &ExplorePage::sampleRequested);
    adviceBox_ = new QWidget(this);
    adviceBox_->setObjectName("exploreAdvice");
    auto* advice = new QVBoxLayout(adviceBox_);
    advice->setSpacing(theme::space::s);

    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    l->setSpacing(theme::space::s);
    l->addLayout(bar);
    l->addWidget(banner_);
    auto* start = new QWidget;
    auto* sl = new QVBoxLayout(start);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->addWidget(empty_, 1);
    sl->addWidget(adviceBox_, 1);
    startView_ = new QScrollArea(this);  // shown while no chart is open
    startView_->setWidgetResizable(true);
    startView_->setFrameShape(QFrame::NoFrame);
    startView_->setWidget(start);
    l->addWidget(startView_, 1);
    l->addWidget(tabs_, 1);
    dashboard_ = new DashboardView(services_, selection_, this);
    dashboard_->hide();
    connect(dashboard_, &DashboardView::chartStyleRequested, this, &ExplorePage::chartStyleRequested);
    l->addWidget(dashboard_, 1);
    connect(selection_, &SelectionModel::changed, this, &ExplorePage::updateBanner);
    setDataset(std::nullopt);
}

void ExplorePage::setDataset(std::optional<data::DatasetInfo> dataset) {
    const bool same = dataset && dataset_ && dataset->id == dataset_->id && dataset->relation == dataset_->relation;
    if (same) return;
    dataset_ = std::move(dataset);
    while (tabs_->count() > 0) {
        QWidget* w = tabs_->widget(0);
        tabs_->removeTab(0);
        w->deleteLater();
    }
    empty_->setText(dataset_ ? tr("Charts of %1. A selection in a time series, histogram or scatter chart highlights the same rows in the others.")
                                  .arg(QString::fromStdString(dataset_->name))
                             : tr("No data to chart yet."));
    empty_->setAction(dataset_ ? QString() : tr("Try it with the sensors sample"));  // v1.4 S6: the Explore tile
    dashboard_->setDataset(dataset_);  // before the clear: it applies the page's own filters
    if (answer_) answer_->setDataset(dataset_);
    updateRoles();
    emit currentChartChanged(nullptr);
    if (dataset_ && selection_->datasetId() != dataset_->id) selection_->clear();
    updateBanner();
}

bool ExplorePage::canAdd(ChartKind kind) const { return dataset_ && chartPossible(kind, rolesOf(services_, *dataset_)); }

void ExplorePage::closeTab(int index) {
    QWidget* w = tabs_->widget(index);
    tabs_->removeTab(index);
    w->deleteLater();
    updateEmpty();
}

void ExplorePage::showDashboard(bool on) {
    dashboardMode_ = on;
    answerMode_ = false;
    chartsView_->setChecked(!on);
    dashView_->setChecked(on);
    answerView_->setChecked(false);
    gallery_->setVisible(!on);  // the dashboard has its own + Chart
    more_->setVisible(!on);
    for (const auto& [kind, b] : addButtons_) b->setVisible(!on && (kind != ChartKind::TimeSeries || canAdd(kind)));
    if (on) dashboard_->activate();
    updateEmpty();
    emit currentChartChanged(on ? nullptr : currentChart());
}

AnswerPage* ExplorePage::answerPage() {
    if (!answer_) {
        answer_ = new AnswerPage(services_, selection_, this);
        answer_->hide();
        static_cast<QVBoxLayout*>(layout())->addWidget(answer_, 1);
        answer_->setDataset(dataset_);
        emit answerPageMade(answer_);
    }
    return answer_;
}

void ExplorePage::showAnswer(bool on) {
    if (!on) return showDashboard(false);
    dashboardMode_ = false;
    answerMode_ = true;
    chartsView_->setChecked(false);
    dashView_->setChecked(false);
    answerView_->setChecked(true);
    gallery_->setVisible(false);  // chart buttons belong to the Charts view
    more_->setVisible(false);
    for (const auto& [kind, b] : addButtons_) b->setVisible(false);
    answerPage();
    updateEmpty();
    answer_->questionEdit()->setFocus();
    emit currentChartChanged(nullptr);
}

void ExplorePage::updateEmpty() {
    dashboard_->setVisible(dashboardMode_);
    if (answer_) answer_->setVisible(answerMode_);
    if (dashboardMode_ || answerMode_) {
        startView_->hide();
        tabs_->hide();
        return;
    }
    const bool none = tabs_->count() == 0;
    startView_->setVisible(none);
    empty_->setVisible(none);
    adviceBox_->setVisible(none && !advice_.empty());
    tabs_->setVisible(!none);
}

void ExplorePage::updateRoles() {
    const data::rules::Roles roles = dataset_ ? rolesOf(services_, *dataset_) : data::rules::Roles{};
    for (const auto& [kind, b] : addButtons_) b->setEnabled(dataset_ && chartPossible(kind, roles));
    for (const auto& [kind, a] : moreActions_) a->setEnabled(dataset_ && chartPossible(kind, roles));
    slicerAction_->setEnabled(dataset_.has_value());
    more_->setEnabled(dataset_.has_value());
    gallery_->setEnabled(dataset_.has_value());
    addButtons_[ChartKind::TimeSeries]->setVisible(!dashboardMode_ && canAdd(ChartKind::TimeSeries));
    if (roles.time.empty()) {
        for (int i = tabs_->count() - 1; i >= 0; --i)
            if (qobject_cast<TimeSeriesExplorer*>(tabs_->widget(i))) closeTab(i);
    }
    advice_ = dataset_ ? adviseCharts(roles) : std::vector<ChartAdvice>{};
    auto* layout = static_cast<QVBoxLayout*>(adviceBox_->layout());
    qDeleteAll(adviceBox_->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly));
    while (QLayoutItem* item = layout->takeAt(0)) delete item;
    auto* head = new QLabel(tr("SUGGESTED CHARTS"), adviceBox_);
    head->setObjectName("sectionHeader");
    layout->addWidget(head);
    for (std::size_t i = 0; i < advice_.size(); ++i) {
        const ChartAdvice& a = advice_[i];
        auto* line = new QWidget(adviceBox_);
        auto* row = new QHBoxLayout(line);
        row->setContentsMargins(0, 0, 0, 0);
        QString label = QString::fromLatin1(toString(a.kind));
        label[0] = label[0].toUpper();
        auto* b = new QPushButton(label, line);
        b->setObjectName(QStringLiteral("explore.advice.%1").arg(i));
        b->setMinimumWidth(150);
        // queued: adding a chart may rebuild this list while the button still handles its click
        connect(b, &QPushButton::clicked, this, [this, a] { addChart(a.kind, a.x, a.y); }, Qt::QueuedConnection);
        auto* why = new QLabel(a.reason, line);
        why->setObjectName("muted");
        why->setWordWrap(true);
        row->addWidget(b);
        row->addWidget(why, 1);
        layout->addWidget(line);
    }
    layout->addStretch(1);
    updateEmpty();
    emit rolesUpdated();
}

ChartView* ExplorePage::addChart(ChartKind kind, const std::string& x, const std::string& y) {
    if (!canAdd(kind)) return nullptr;
    ChartView* v = backend_->create(kind, services_, selection_, *dataset_, x, y, tabs_);
    if (!v) return nullptr;
    if (auto* corr = qobject_cast<CorrelationView*>(v)) {
        connect(corr, &CorrelationView::openScatter, this,
                [this](const QString& a, const QString& b) { addChart(ChartKind::Density, a.toStdString(), b.toStdString()); });
    }
    if (auto* painted = qobject_cast<PaintedChart*>(v)) {
        connect(painted, &PaintedChart::openScatter, this,
                [this](const QString& a, const QString& b) { addChart(ChartKind::Density, a.toStdString(), b.toStdString()); });
    }
    if (auto* ts = qobject_cast<TimeSeriesExplorer*>(v)) {  // v1.4 S1: the trend tools live on the line chart
        connect(ts, &TimeSeriesExplorer::trendsRequested, this, [this](const QString& time, const QString& column) {
            if (!dataset_) return;
            auto spec = defaultGallerySpec(data::charts::GalleryKind::Line, rolesOf(services_, *dataset_));
            if (!spec) return;
            spec->x = time.toStdString(), spec->measures = {column.toStdString()}, spec->agg = "avg", spec->split.clear();
            addGallery(*spec);
        });
    }
    connect(v, &ChartView::styleRequested, this, [this, v] {
        tabs_->setCurrentWidget(v);
        emit chartStyleRequested(v);
    });
    QString label = QString::fromLatin1(toString(kind));
    if (!label.isEmpty()) label[0] = label[0].toUpper();
    if (kind == ChartKind::Density && !x.empty() && !y.empty()) label = QString::fromStdString(y + " vs " + x);
    return addView(v, label);
}

void ExplorePage::openGallery() {
    if (!dataset_) return;
    ChartGalleryDialog dlg(rolesOf(services_, *dataset_), this);
    if (dlg.exec() != QDialog::Accepted || !dlg.chosen()) return;
    if (std::holds_alternative<ChartKind>(*dlg.chosen())) addChart(std::get<ChartKind>(*dlg.chosen()));
    else if (dlg.spec()) addGallery(*dlg.spec());
}

ChartView* ExplorePage::addGallery(const data::charts::GallerySpec& spec) {
    if (!dataset_) return nullptr;
    auto* v = new GalleryChart(services_, selection_, *dataset_, spec, tabs_);
    connect(v, &ChartView::styleRequested, this, [this, v] {
        tabs_->setCurrentWidget(v);
        emit chartStyleRequested(v);
    });
    // v1.4 S1: the chart type box replaces this chart by one of the picked kind, in the same tab place
    v->setKindSwitchable(true);
    connect(v, &GalleryChart::kindSwitchRequested, this, [this, v](const data::charts::GallerySpec& s) {
        const int at = tabs_->indexOf(v);
        if (at < 0) return;
        QPointer<GalleryChart> old(v);
        ChartView* fresh = addGallery(s);
        if (!fresh) return;
        tabs_->tabBar()->moveTab(tabs_->indexOf(fresh), at);
        if (old) {
            tabs_->removeTab(tabs_->indexOf(old));
            old->deleteLater();
        }
        tabs_->setCurrentWidget(fresh);
        emit currentChartChanged(fresh);
    });
    return addView(v, tr(galleryKindTitle(spec.kind)));
}

ChartView* ExplorePage::addSlicer(const std::string& column) {
    if (!dataset_) return nullptr;
    auto* v = new SlicerView(services_, selection_, *dataset_, column, tabs_);
    return addView(v, tr("Slicer"));
}

ChartView* ExplorePage::addFixedGallery(const data::charts::GallerySpec& spec, const data::charts::GalleryTable& table, const QString& title) {
    if (!dataset_) return nullptr;
    auto* v = new GalleryChart(services_, selection_, *dataset_, spec, table, title, tabs_);
    connect(v, &ChartView::styleRequested, this, [this, v] {
        tabs_->setCurrentWidget(v);
        emit chartStyleRequested(v);
    });
    return addView(v, title);
}

ChartView* ExplorePage::addView(ChartView* v, const QString& label) {
    v->setWindowTitle(label);
    const int index = tabs_->addTab(v, label);
    if (answerMode_) showDashboard(false);  // a new chart is shown in the Charts view
    updateEmpty();
    // a muted close icon (Qt's default turns red on the current tab; red/amber are for warnings)
    auto* close = new QToolButton(tabs_);
    close->setObjectName("tabClose");
    close->setAutoRaise(true);
    close->setToolTip(tr("Close this chart"));
    close->setIconSize({12, 12});
    icons::set(close, "x");
    connect(close, &QToolButton::clicked, this, [this, v] {
        if (const int i = tabs_->indexOf(v); i >= 0) emit tabs_->tabCloseRequested(i);
    });
    tabs_->tabBar()->setTabButton(index, QTabBar::RightSide, close);
    tabs_->setCurrentWidget(v);
    emit currentChartChanged(v);
    return v;
}

int ExplorePage::chartCount() const { return tabs_->count(); }
ChartView* ExplorePage::currentChart() const { return qobject_cast<ChartView*>(tabs_->currentWidget()); }
ChartView* ExplorePage::chart(int index) const { return qobject_cast<ChartView*>(tabs_->widget(index)); }

// v1.1 I: Esc anywhere on the page (that a child does not use itself) clears the cross-filter.
void ExplorePage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape && !selection_->isEmpty()) {
        selection_->clear();
        e->accept();
        return;
    }
    QWidget::keyPressEvent(e);
}

void ExplorePage::updateBanner() {
    const bool on = dataset_ && !selection_->isEmpty() && selection_->datasetId() == dataset_->id;
    banner_->setVisible(on);
    selLabel_->setText(on ? tr("Selection: %1").arg(selection_->describe()) : QString());
}

}  // namespace eda::ui
