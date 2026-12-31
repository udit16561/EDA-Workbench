#include "ui/charts/TimeSeriesExplorer.h"
#include "core/SafeText.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <qwt_date.h>
#include <qwt_date_scale_draw.h>
#include <qwt_date_scale_engine.h>
#include <qwt_interval.h>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_item.h>
#include <qwt_plot_marker.h>
#include <qwt_plot_zoneitem.h>
#include <qwt_samples.h>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cmath>

#include "ui/Theme.h"
#include "ui/charts/ChartStyle.h"
#include "ui/charts/EventDialog.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

static data::charts::Filter entityFilter(const std::string& col, QComboBox* box);

// The min/max envelope as one vertical line per bucket (buckets are about one pixel wide). Drawn
// as a single batch of lines: a filled tube polygon cost 20-66 ms per plot at 1,200 buckets on the
// software rasterizer, the lines cost about a millisecond.
class EnvelopeItem : public QwtPlotItem {
public:
    QVector<QwtIntervalSample> samples;
    QColor color;
    int rtti() const override { return QwtPlotItem::Rtti_PlotUserItem + 2; }
    void draw(QPainter* p, const QwtScaleMap& xMap, const QwtScaleMap& yMap, const QRectF&) const override {
        if (samples.isEmpty()) return;
        QVector<QLineF> lines;
        lines.reserve(samples.size());
        for (const auto& s : samples) {
            const double x = xMap.transform(s.value);
            double y0 = yMap.transform(s.interval.minValue()), y1 = yMap.transform(s.interval.maxValue());
            if (std::abs(y1 - y0) < 1.0) y1 = y0 + 1.0;  // a flat bucket still shows one pixel
            lines.append(QLineF(x, y0, x, y1));
        }
        p->setRenderHint(QPainter::Antialiasing, false);
        p->setPen(QPen(color, 1.0));
        p->drawLines(lines);
    }
};

// Events: a band for a period and a line at the start, dotted when no row of the series matches.
class EventItem : public QwtPlotItem {
public:
    const data::charts::EventMarkers* events = nullptr;
    QColor color;
    int rtti() const override { return QwtPlotItem::Rtti_PlotUserItem + 3; }
    void draw(QPainter* p, const QwtScaleMap& xMap, const QwtScaleMap&, const QRectF& canvas) const override {
        if (!events) return;
        QColor fill = color;
        fill.setAlpha(45);
        p->setRenderHint(QPainter::Antialiasing, false);
        for (const auto& m : events->markers) {
            // clipped: far outside the canvas, pixel positions are too large to draw
            const double x = xMap.transform(m.t * 1000.0);
            if (!std::isnan(m.end)) {
                const double a = std::max(x, canvas.left()), b = std::min(xMap.transform(m.end * 1000.0), canvas.right());
                if (b >= a) p->fillRect(QRectF(a, canvas.top(), std::max(1.0, b - a), canvas.height()), fill);
            }
            if (x < canvas.left() || x > canvas.right()) continue;
            p->setPen(QPen(color, m.count > 1 ? 2.0 : 1.0, m.matched > 0 ? Qt::SolidLine : Qt::DotLine));
            p->drawLine(QPointF(x, canvas.top()), QPointF(x, canvas.bottom()));
        }
    }
};

namespace {
constexpr int kMaxSeries = 6;
constexpr int kMaxEvents = 400;  // more events in the visible range are grouped
constexpr int kEventColor = 6;   // the palette colour after the last series
// two summary levels over the full time range: coarse for wide windows, fine (about 5 rows per
// bucket at 5M rows) for narrow ones; both sorted by bucket so a window reads few row groups
// Summary levels, finest first: the finest is built from the rows, each coarser one from the
// previous (4 buckets merged). A zoom reads the coarsest level that still has at least one
// bucket per pixel, so it touches at most ~4 summary rows per pixel.
constexpr int kLevels[5] = {1048576, 262144, 65536, 16384, 4096};
constexpr std::uint64_t kSummariesFirstRows = 5'000'000;  // v1.5 Z3: from this size the first view waits for the summaries
double toMs(double epochSec) { return epochSec * 1000.0; }
double toSec(double ms) { return ms / 1000.0; }
QString timeText(double epochSec) { return QwtDate::toDateTime(toMs(epochSec), Qt::UTC).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")); }
QString csvQuoted(const std::string& v) { return QString::fromStdString(eda::csvText(v, true)); }

QwtPlot* makePlot(QWidget* parent, bool withDateAxis, const plotstyle::Look& look) {
    auto* p = new QwtPlot(parent);
    p->setAxisScaleDraw(QwtAxis::XBottom, new QwtDateScaleDraw(Qt::UTC));
    p->setAxisScaleEngine(QwtAxis::XBottom, new QwtDateScaleEngine(Qt::UTC));
    p->setAxisVisible(QwtAxis::XBottom, withDateAxis);
    p->setAutoReplot(false);
    p->canvas()->setMouseTracking(true);
    p->canvas()->setCursor(Qt::CrossCursor);
    chartstyle::apply(p, look);
    return p;
}

}  // namespace

TimeSeriesExplorer::TimeSeriesExplorer(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent)
    : ChartView(std::move(services), selection, dataset, tr("TIME SERIES"), parent) {
    setObjectName("timeSeriesExplorer");
    const auto roles = rolesOf(services_, dataset_);
    timeColumn_ = roles.time;
    entityColumn_ = roles.entity;
    for (const auto& c : numericColumns(false)) {
        if (c == entityColumn_) continue;
        if (int(columns_.size()) < 3) columns_.push_back(c);
    }

    seriesBtn_ = new QToolButton(this);
    seriesBtn_->setObjectName("tsSeries");
    seriesBtn_->setText(tr("Series…"));
    seriesBtn_->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(seriesBtn_);
    for (const auto& c : numericColumns(false)) {
        QAction* a = menu->addAction(QString::fromStdString(c));
        a->setCheckable(true);
        a->setChecked(std::find(columns_.begin(), columns_.end(), c) != columns_.end());
        connect(a, &QAction::toggled, this, [this, c](bool on) {
            auto cols = columns_;
            if (on && int(cols.size()) < kMaxSeries) cols.push_back(c);
            if (!on) cols.erase(std::remove(cols.begin(), cols.end(), c), cols.end());
            setSeries(cols);
        });
    }
    seriesBtn_->setMenu(menu);
    controls()->addWidget(seriesBtn_);
    if (!entityColumn_.empty()) {
        controls()->addWidget(new QLabel(QString::fromStdString(entityColumn_) + QStringLiteral(":"), this));
        entity_ = new QComboBox(this);
        entity_->setObjectName("tsEntity");
        entity_->addItem(tr("All"));
        controls()->addWidget(entity_);
        connect(entity_, &QComboBox::currentIndexChanged, this, [this] { requery(); loadOverview(); buildPyramids(); matchEvents(); });
    }
    auto* eventsBtn = new QPushButton(tr("Events…"), this);
    eventsBtn->setObjectName("tsEvents");
    eventsBtn->setToolTip(tr("Mark the events of another dataset on this chart"));
    connect(eventsBtn, &QPushButton::clicked, this, [this] {
        EventDialog dialog(services_, dataset_, timeColumn_, entityColumn_, eventSpec_, this);
        if (dialog.exec() == QDialog::Accepted) setEvents(dialog.spec(), dialog.tableName());
    });
    controls()->addWidget(eventsBtn);
    auto* trendsBtn = new QPushButton(tr("Trends…"), this);
    trendsBtn->setObjectName("tsTrends");
    trendsBtn->setToolTip(tr("Open the first series as a line chart with the trend tools: moving average, trend line and slope, "
                             "% change, the earlier period, the expected range, change points and the seasonal pattern"));
    connect(trendsBtn, &QPushButton::clicked, this, [this] {
        if (!columns_.empty()) emit trendsRequested(QString::fromStdString(timeColumn_), QString::fromStdString(columns_.front()));
    });
    controls()->addWidget(trendsBtn);
    auto* reset = new QPushButton(tr("Whole range"), this);
    reset->setObjectName("tsReset");
    connect(reset, &QPushButton::clicked, this, [this] { setRange(full0_, full1_); });
    controls()->addWidget(reset);
    auto* hint = new QLabel(tr("Wheel: zoom · drag: pan · Shift+drag: select a period"), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);

    plotArea_ = new QWidget(this);
    auto* pl = new QVBoxLayout(plotArea_);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(2);
    eventCaption_ = new QLabel(plotArea_);  // between the plots and the overview
    eventCaption_->setObjectName("tsEventCaption");
    eventCaption_->setTextFormat(Qt::PlainText);
    eventCaption_->setVisible(false);
    pl->addWidget(eventCaption_);
    setContent(plotArea_);

    debounce_ = new QTimer(this);
    debounce_->setSingleShot(true);
    debounce_->setInterval(20);
    connect(debounce_, &QTimer::timeout, this, &TimeSeriesExplorer::requery);
    connect(selection_, &SelectionModel::changed, this, &TimeSeriesExplorer::applySelection);
    rebuildPlots();
    reload();
}

void TimeSeriesExplorer::rebuildPlots() {
    auto* pl = static_cast<QVBoxLayout*>(plotArea_->layout());
    for (QwtPlot* p : plots_) {  // deferred: this may run inside a signal that a plot is still handling
        p->hide();
        p->setParent(nullptr);
        p->deleteLater();
    }
    plots_.clear();
    items_.clear();
    if (overviewPlot_) {
        overviewPlot_->hide();
        overviewPlot_->setParent(nullptr);
        overviewPlot_->deleteLater();
    }
    overviewPlot_ = nullptr;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        QwtPlot* p = makePlot(plotArea_, i + 1 == columns_.size(), look());
        p->setAxisTitle(QwtAxis::YLeft, QString());
        p->setTitle(QString());
        p->setObjectName(QStringLiteral("tsPlot%1").arg(i));
        p->canvas()->installEventFilter(this);
        PlotItems it;
        const QColor c = look().series(int(i));
        it.sel = new QwtPlotZoneItem;
        it.sel->setOrientation(Qt::Vertical);
        QColor sc = look().selection();
        sc.setAlpha(50);
        it.sel->setBrush(sc);
        it.sel->setVisible(false);
        it.sel->attach(p);
        it.events = new EventItem;
        it.events->events = &events_;
        it.events->color = look().series(kEventColor);
        it.events->attach(p);
        it.band = new EnvelopeItem;
        QColor fill = c;
        fill.setAlpha(90);
        it.band->color = fill;
        it.band->attach(p);
        it.mean = new QwtPlotCurve(QString::fromStdString(columns_[i]));
        it.mean->setPen(c, look().lineWidth);
        it.mean->setRenderHint(QwtPlotItem::RenderAntialiased, false);  // ~1 point per pixel: AA costs more than it shows
        it.mean->attach(p);
        it.cross = new QwtPlotMarker;
        it.cross->setLineStyle(QwtPlotMarker::VLine);
        it.cross->setLinePen(look().tokens.muted, 0, Qt::DashLine);
        it.cross->setVisible(false);
        it.cross->attach(p);
        auto* label = new QLabel(QString::fromStdString(columns_[i]), p);
        label->setObjectName("sectionHeader");
        label->move(56, 2);
        pl->insertWidget(int(i), p, 1);
        plots_.push_back(p);
        items_.push_back(it);
    }
    overviewPlot_ = makePlot(plotArea_, true, look());
    overviewPlot_->setObjectName("tsOverview");
    overviewPlot_->setFixedHeight(72);
    overviewPlot_->setAxisVisible(QwtAxis::YLeft, false);
    overviewPlot_->canvas()->installEventFilter(this);
    overviewCurve_ = new QwtPlotCurve;
    overviewCurve_->setPen(look().tokens.muted, 1.0);
    overviewCurve_->attach(overviewPlot_);
    overviewWindow_ = new QwtPlotZoneItem;
    overviewWindow_->setOrientation(Qt::Vertical);
    QColor w = look().tokens.primary;
    w.setAlpha(60);
    overviewWindow_->setBrush(w);
    overviewWindow_->setPen(look().tokens.primary, 1);
    overviewWindow_->attach(overviewPlot_);
    pl->addWidget(overviewPlot_);
    std::vector<std::pair<QString, QColor>> legend;
    for (std::size_t i = 0; i < columns_.size(); ++i) legend.emplace_back(QString::fromStdString(columns_[i]), look().series(int(i)));
    setLegend(legend);
}

void TimeSeriesExplorer::reload() {
    if (timeColumn_.empty()) {
        data::charts::SamplingInfo none;
        none.method = "this dataset has no time column";
        setBadge(none);
        return;
    }
    auto range = std::make_shared<data::charts::ColumnRange>();
    auto entities = std::make_shared<std::vector<std::string>>();
    const std::string rel = dataset_.relation, tc = timeColumn_, ec = entityColumn_;
    runQuery(
        QStringLiteral("Time range of %1").arg(QString::fromStdString(dataset_.name)),
        [rel, tc, ec, range, entities](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*range, data::charts::columnRange(conn, rel, tc, true, {}, ex));
            if (!ec.empty()) {
                EDA_ASSIGN_OR_RETURN(data::QueryResult qr, data::execute(conn, "SELECT DISTINCT CAST(" + data::quoteIdentifier(ec) +
                                                                                     " AS VARCHAR) AS e FROM " + rel + " ORDER BY e LIMIT 500",
                                                                         ex));
                for (;;) {
                    EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
                    if (!c.valid()) break;
                    auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
                    for (std::uint64_t r = 0; r < c.size(); ++r) entities->emplace_back(duckdb_string_t_data(&d[r]), duckdb_string_t_length(d[r]));
                }
            }
            return Status::ok();
        },
        [this, range, entities] {
            full0_ = range->lo;
            full1_ = range->hi > range->lo ? range->hi : range->lo + 1;
            if (entity_) {
                entity_->blockSignals(true);
                for (const auto& e : *entities) entity_->addItem(QString::fromStdString(e));
                entity_->blockSignals(false);
            }
            waitForSummaries_ = dataset_.rowCount >= kSummariesFirstRows;
            if (!waitForSummaries_) loadOverview();
            buildPyramids();
            if (waitForSummaries_ && !buildingPyramids_) {  // the summaries exist already
                waitForSummaries_ = false;
                loadOverview();
            }
            setRange(full0_, full1_);
        });
}

bool TimeSeriesExplorer::summariesReady() const {
    for (const auto& c : columns_) {
        if (!pyramids_.count(pyramidKey(c) + "|" + std::to_string(kLevels[4]))) return false;
    }
    return !columns_.empty();
}

std::string TimeSeriesExplorer::pyramidKey(const std::string& column) const {
    return column + "|" + (entity_ && entity_->currentIndex() > 0 ? entity_->currentText().toStdString() : std::string("*"));
}

void TimeSeriesExplorer::buildPyramids() {
    if (timeColumn_.empty() || !(full1_ > full0_) || buildingPyramids_) return;
    std::vector<std::string> missing;  // columns without their summaries
    for (const auto& c : columns_) {
        if (!pyramids_.count(pyramidKey(c) + "|" + std::to_string(kLevels[4]))) missing.push_back(c);
    }
    if (missing.empty()) return;
    buildingPyramids_ = true;
    auto out = std::make_shared<std::vector<data::charts::Pyramid>>();
    const std::string rel = dataset_.relation, tc = timeColumn_;
    const double a = full0_, b = full1_;
    const auto filter = entityFilter(entityColumn_, entity_);
    std::vector<std::string> keys;
    for (const auto& c : missing) {
        for (int lv : kLevels) keys.push_back(pyramidKey(c) + "|" + std::to_string(lv));
    }
    runQuery(
        QStringLiteral("Time-series summary %1").arg(QString::fromStdString(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            for (const auto& c : missing) {
                EDA_ASSIGN_OR_RETURN(auto p, data::charts::buildPyramid(conn, rel, tc, c, a, b, kLevels[0], filter, ex));
                out->push_back(p);
                for (std::size_t k = 1; k < std::size(kLevels); ++k) {
                    EDA_ASSIGN_OR_RETURN(p, data::charts::coarsenPyramid(conn, p, kLevels[k - 1] / kLevels[k], ex));
                    out->push_back(p);
                }
            }
            return Status::ok();
        },
        [this, out, keys] {
            for (std::size_t i = 0; i < out->size() && i < keys.size(); ++i) pyramids_[keys[i]] = (*out)[i];
            buildingPyramids_ = false;
            buildPyramids();  // series may have changed meanwhile
            if (waitForSummaries_ && summariesReady()) {
                waitForSummaries_ = false;
                loadOverview();
                requery();
            }
        },
        [this](const QString&) {  // no summaries: read the rows instead
            buildingPyramids_ = false;
            if (!waitForSummaries_) return;
            waitForSummaries_ = false;
            loadOverview();
            requery();
        });
}

QStringList TimeSeriesExplorer::seriesNames() const {
    QStringList out;
    for (const auto& c : columns_) out << QString::fromStdString(c);
    return out;
}

void TimeSeriesExplorer::restyle() {
    rebuildPlots();  // pens and fills come from the theme
    applyAxes();
    applyData();
    QVector<double> x, y;
    if (!overview_.series.empty()) {
        for (std::size_t i = 0; i < overview_.series[0].t.size(); ++i) {
            x << toMs(overview_.series[0].t[i]);
            y << overview_.series[0].mean[i];
        }
    }
    overviewCurve_->setSamples(x, y);
    overviewPlot_->replot();
}

void TimeSeriesExplorer::setSeries(const std::vector<std::string>& columns) {
    columns_ = columns;
    rebuildPlots();
    applyAxes();
    applySelection();
    loadOverview();
    buildPyramids();
    requery();
    matchEvents();
}

void TimeSeriesExplorer::setEvents(const data::charts::EventSpec& spec, const QString& name) {
    eventSpec_ = spec;
    eventName_ = name;
    matchEvents();
}

QString TimeSeriesExplorer::eventCaption() const { return eventCaption_->text(); }

void TimeSeriesExplorer::matchEvents() {
    const int generation = ++eventGeneration_;
    eventMatches_ = {};
    events_ = {};
    applyEvents();
    const bool on = !eventSpec_.relation.empty() && !timeColumn_.empty();
    eventCaption_->setVisible(on);
    eventCaption_->setText(on ? tr("Events from %1: matching them to the rows…").arg(eventName_) : QString());
    if (!on) return;
    auto out = std::make_shared<data::charts::EventMatches>();
    const std::string rel = dataset_.relation, tc = timeColumn_, ec = entityColumn_;
    const auto spec = eventSpec_;
    const auto cols = columns_;
    const auto filter = entityFilter(entityColumn_, entity_);
    runQuery(
        QStringLiteral("Match events to %1").arg(QString::fromStdString(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, data::charts::buildEventMatches(conn, spec, rel, tc, ec, cols, filter, ex));
            return Status::ok();
        },
        [this, out, generation] {
            if (generation != eventGeneration_) return;
            eventMatches_ = *out;
            queryEvents();
        },
        [this, generation](const QString& error) {
            if (generation == eventGeneration_) eventCaption_->setText(tr("Events from %1 could not be shown: %2").arg(eventName_, error));
        });
}

void TimeSeriesExplorer::queryEvents() {
    if (eventMatches_.table.empty() || !(t1_ > t0_)) return;
    auto out = std::make_shared<data::charts::EventMarkers>();
    const auto matches = eventMatches_;
    const double a = t0_, b = t1_;
    const int generation = eventGeneration_;
    runQuery(
        QStringLiteral("Events on %1").arg(QString::fromStdString(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, data::charts::eventMarkers(conn, matches, a, b, kMaxEvents, ex));
            return Status::ok();
        },
        [this, out, generation] {
            if (generation != eventGeneration_) return;
            events_ = *out;
            const QLocale en(QLocale::English);
            QString text = tr("Events from %1: %2 in view, %3 with a row of this chart's data")
                               .arg(eventName_, en.toString(qulonglong(events_.events)), en.toString(qulonglong(events_.matched)));
            if (events_.matched < events_.events) text += tr(" (the others are dotted)");
            if (events_.grouped) text += tr(". Grouped into %1 lines; zoom in to see each event").arg(events_.markers.size());
            eventCaption_->setText(text);
            applyEvents();
        },
        [this, generation](const QString& error) {
            if (generation == eventGeneration_) eventCaption_->setText(tr("Events from %1 could not be shown: %2").arg(eventName_, error));
        });
}

void TimeSeriesExplorer::applyEvents() {
    for (QwtPlot* p : plots_) p->replot();  // the plot items read events_
}

QString TimeSeriesExplorer::eventTooltip(double t, double tolerance) const {
    QStringList parts;
    int more = 0;
    for (const auto& m : events_.markers) {
        const bool lasting = !std::isnan(m.end) && m.t <= t && t <= m.end;
        if (!lasting && std::abs(m.t - t) > tolerance) continue;
        if (parts.size() == 5) {
            ++more;
            continue;
        }
        if (m.count > 1) {
            parts << tr("%1 events from %2, %3 with a row").arg(m.count).arg(timeText(m.t)).arg(m.matched);
            continue;
        }
        QString s = QStringLiteral("<b>") + (m.label.empty() ? tr("Event") : QString::fromStdString(m.label).toHtmlEscaped()) + QStringLiteral("</b><br>") + timeText(m.t);
        if (!std::isnan(m.end)) s += tr(" to %1").arg(timeText(m.end));
        if (!m.entity.empty()) s += QStringLiteral("<br>") + QString::fromStdString(m.entity).toHtmlEscaped();
        if (std::isnan(m.rowTime)) {
            s += QStringLiteral("<br>") + tr("No row close enough before it");
        } else {
            s += QStringLiteral("<br>") + tr("Row at %1").arg(timeText(m.rowTime));
            for (std::size_t i = 0; i < m.values.size() && i < eventMatches_.columns.size(); ++i)
                s += QStringLiteral("<br>") + QString::fromStdString(eventMatches_.columns[i]).toHtmlEscaped() + QStringLiteral(": ") +
                     (std::isnan(m.values[i]) ? tr("missing") : QString::number(m.values[i], 'g', 6));
        }
        parts << s;
    }
    if (parts.isEmpty()) return {};
    if (more > 0) parts << tr("and %1 more").arg(more);
    return QStringLiteral("<qt>") + parts.join(QStringLiteral("<hr>")) + QStringLiteral("</qt>");
}

void TimeSeriesExplorer::setRange(double t0, double t1) {
    if (!(t1 > t0)) return;
    const double minSpan = 60.0;  // one minute
    if (t1 - t0 < minSpan) {
        const double mid = (t0 + t1) / 2;
        t0 = mid - minSpan / 2;
        t1 = mid + minSpan / 2;
    }
    t0_ = std::max(t0, full0_ - (full1_ - full0_));
    t1_ = std::min(t1, full1_ + (full1_ - full0_));
    applyAxes();
    debounce_->start();
}

void TimeSeriesExplorer::applyAxes() {
    for (QwtPlot* p : plots_) {
        p->setAxisScale(QwtAxis::XBottom, toMs(t0_), toMs(t1_));
        p->replot();
    }
    if (overviewPlot_) {
        overviewPlot_->setAxisScale(QwtAxis::XBottom, toMs(full0_), toMs(full1_));
        overviewWindow_->setInterval(toMs(t0_), toMs(t1_));
        overviewPlot_->replot();
    }
}

static data::charts::Filter entityFilter(const std::string& col, QComboBox* box) {
    data::charts::Filter f;
    if (box && box->currentIndex() > 0) {
        f.entityColumn = col;
        f.entityValue = box->currentText().toStdString();
    }
    return f;
}

void TimeSeriesExplorer::requery() {
    if (timeColumn_.empty() || columns_.empty() || !(t1_ > t0_)) return;
    if (waitForSummaries_ && buildingPyramids_) return;  // the summaries' completion queries the view
    queryEvents();
    const int buckets = std::clamp(plots_.empty() ? 800 : plots_.front()->canvas()->width(), 200, 2400);
    auto out = std::make_shared<data::charts::TimeSeriesData>();
    const std::string rel = dataset_.relation, tc = timeColumn_;
    const auto cols = columns_;
    const double a = t0_, b = t1_;
    const auto filter = entityFilter(entityColumn_, entity_);
    // Coarse windows aggregate the per-column summaries; fine windows read the raw rows (few, thanks
    // to the time filter and DuckDB's zone maps).
    // the coarse level when its buckets are at most one pixel wide, else the fine level
    std::vector<data::charts::Pyramid> pyr;
    int level = kLevels[0];
    for (int lv : {kLevels[4], kLevels[3], kLevels[2], kLevels[1], kLevels[0]}) {  // coarsest first
        if ((full1_ - full0_) / lv <= (b - a) / buckets) {
            level = lv;
            break;
        }
    }
    for (const auto& c : cols) {
        const auto it = pyramids_.find(pyramidKey(c) + "|" + std::to_string(level));
        if (it == pyramids_.end()) {
            pyr.clear();  // summaries still building: query the rows meanwhile
            break;
        }
        pyr.push_back(it->second);
    }
    runQuery(
        QStringLiteral("Time series %1").arg(QString::fromStdString(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            if (!pyr.empty()) {
                EDA_ASSIGN_OR_RETURN(*out, data::charts::timeSeriesFromPyramids(conn, pyr, a, b, buckets, ex));
            } else {
                EDA_ASSIGN_OR_RETURN(*out, data::charts::timeSeries(conn, rel, tc, cols, a, b, buckets, filter, ex));
            }
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            setBadge(data_.info);
            applyData();
        });
}

void TimeSeriesExplorer::loadOverview() {
    if (timeColumn_.empty() || columns_.empty() || !(full1_ > full0_)) return;
    auto out = std::make_shared<data::charts::TimeSeriesData>();
    const std::string rel = dataset_.relation, tc = timeColumn_, col = columns_.front();
    const double a = full0_, b = full1_;
    const auto filter = entityFilter(entityColumn_, entity_);
    // v1.5 Z3: from the coarsest summary when it exists (no scan of the rows)
    std::optional<data::charts::Pyramid> pyr;
    if (const auto it = pyramids_.find(pyramidKey(col) + "|" + std::to_string(kLevels[4])); it != pyramids_.end()) pyr = it->second;
    runQuery(
        QStringLiteral("Overview strip %1").arg(QString::fromStdString(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            if (pyr) {
                EDA_ASSIGN_OR_RETURN(*out, data::charts::timeSeriesFromPyramids(conn, {*pyr}, a, b, 600, ex));
            } else {
                EDA_ASSIGN_OR_RETURN(*out, data::charts::timeSeries(conn, rel, tc, {col}, a, b, 600, filter, ex));
            }
            return Status::ok();
        },
        [this, out] {
            overview_ = *out;
            QVector<double> x, y;
            if (!overview_.series.empty()) {
                for (std::size_t i = 0; i < overview_.series[0].t.size(); ++i) {
                    x << toMs(overview_.series[0].t[i]);
                    y << overview_.series[0].mean[i];
                }
            }
            overviewCurve_->setSamples(x, y);
            overviewPlot_->replot();
        });
}

void TimeSeriesExplorer::applyData() {
    for (std::size_t i = 0; i < items_.size() && i < data_.series.size(); ++i) {
        const auto& s = data_.series[i];
        QVector<QwtIntervalSample> band;
        QVector<double> x, y;
        band.reserve(int(s.t.size()));
        for (std::size_t k = 0; k < s.t.size(); ++k) {
            const double t = toMs(s.t[k]);
            band << QwtIntervalSample(t, s.min[k], s.max[k]);
            x << t;
            y << s.mean[k];
        }
        items_[i].band->samples = band;
        items_[i].mean->setSamples(x, y);
        plots_[i]->setAxisAutoScale(QwtAxis::YLeft, true);
        plots_[i]->replot();
    }
    applySelection();
}

void TimeSeriesExplorer::applySelection() {
    std::optional<data::charts::Range> r;
    if (selection_->datasetId() == dataset_.id) {
        for (const auto& x : selection_->filter().ranges) {
            if (x.column == timeColumn_) r = x;
        }
    }
    for (std::size_t i = 0; i < items_.size(); ++i) {
        items_[i].sel->setVisible(r.has_value());
        if (r) items_[i].sel->setInterval(toMs(r->lo), toMs(r->hi));
        plots_[i]->replot();
    }
}

QwtPlot* TimeSeriesExplorer::plotOf(QObject* canvas) const {
    for (QwtPlot* p : plots_) {
        if (p->canvas() == canvas) return p;
    }
    return nullptr;
}

bool TimeSeriesExplorer::eventFilter(QObject* o, QEvent* e) {
    const bool overview = overviewPlot_ && o == overviewPlot_->canvas();
    QwtPlot* plot = overview ? overviewPlot_ : plotOf(o);
    if (!plot) return ChartView::eventFilter(o, e);
    const QwtScaleMap map = plot->canvasMap(QwtAxis::XBottom);
    auto timeAt = [&](double px) { return toSec(map.invTransform(px)); };

    switch (e->type()) {
        case QEvent::Wheel: {
            if (overview) break;
            auto* we = static_cast<QWheelEvent*>(e);
            const double at = timeAt(we->position().x());
            const double f = we->angleDelta().y() > 0 ? 0.8 : 1.25;
            setRange(at - (at - t0_) * f, at + (t1_ - at) * f);
            return true;
        }
        case QEvent::MouseButtonPress: {
            auto* me = static_cast<QMouseEvent*>(e);
            if (me->button() != Qt::LeftButton) break;
            dragX0_ = me->position().x();
            dragT0_ = t0_;
            dragT1_ = t1_;
            if (overview) {
                drag_ = Drag::Overview;
                const double c = timeAt(dragX0_), half = (t1_ - t0_) / 2;
                setRange(c - half, c + half);
                dragT0_ = t0_;
                dragT1_ = t1_;
            } else {
                drag_ = (me->modifiers() & Qt::ShiftModifier) ? Drag::Brush : Drag::Pan;
            }
            return true;
        }
        case QEvent::MouseMove: {
            auto* me = static_cast<QMouseEvent*>(e);
            const double x = me->position().x();
            if (!overview) {  // synced crosshair
                const double t = map.invTransform(x);
                for (auto& it : items_) {
                    it.cross->setXValue(t);
                    it.cross->setVisible(true);
                }
                const double at = timeAt(x);
                const QString tip = drag_ == Drag::None ? eventTooltip(at, std::abs(timeAt(x + 4) - at)) : QString();
                if (!tip.isEmpty()) QToolTip::showText(me->globalPosition().toPoint(), tip, plot->canvas());
                else QToolTip::hideText();
            }
            if (drag_ == Drag::Pan) {
                const double dt = timeAt(dragX0_) - timeAt(x);
                t0_ = dragT0_ + dt;
                t1_ = dragT1_ + dt;
                applyAxes();
                debounce_->start();
            } else if (drag_ == Drag::Overview) {
                const double dt = timeAt(x) - timeAt(dragX0_);
                t0_ = dragT0_ + dt;
                t1_ = dragT1_ + dt;
                applyAxes();
                debounce_->start();
            } else if (drag_ == Drag::Brush) {
                const double a = std::min(timeAt(dragX0_), timeAt(x)), b = std::max(timeAt(dragX0_), timeAt(x));
                for (std::size_t i = 0; i < items_.size(); ++i) {
                    items_[i].sel->setInterval(toMs(a), toMs(b));
                    items_[i].sel->setVisible(true);
                }
            }
            for (QwtPlot* p : plots_) p->replot();
            return true;
        }
        case QEvent::MouseButtonRelease: {
            auto* me = static_cast<QMouseEvent*>(e);
            if (drag_ == Drag::Brush) {
                const double a = std::min(timeAt(dragX0_), timeAt(me->position().x()));
                const double b = std::max(timeAt(dragX0_), timeAt(me->position().x()));
                if (b - a > 0) selection_->setRange(dataset_.id, {timeColumn_, true, a, b});
            }
            drag_ = Drag::None;
            return true;
        }
        case QEvent::Leave:
            for (auto& it : items_) it.cross->setVisible(false);
            for (QwtPlot* p : plots_) p->replot();
            break;
        default: break;
    }
    return ChartView::eventFilter(o, e);
}

bool TimeSeriesExplorer::writeCsv(QTextStream& out) const {
    out << "series,bucket_start_utc,min,max,mean\n";
    for (const auto& s : data_.series) {
        for (std::size_t k = 0; k < s.t.size(); ++k) {
            out << QString::fromStdString(eda::csvText(s.name)) << ',' << QwtDate::toDateTime(toMs(s.t[k]), Qt::UTC).toString(Qt::ISODate) << ','
                << s.min[k] << ',' << s.max[k] << ',' << s.mean[k] << '\n';
        }
    }
    if (!events_.markers.empty()) {  // a second table after an empty line
        const auto iso = [](double t) { return std::isnan(t) ? QString() : QwtDate::toDateTime(toMs(t), Qt::UTC).toString(Qt::ISODate); };
        out << "\nevent_start_utc,event_end_utc,events,events_with_row,text,group,row_utc\n";
        for (const auto& m : events_.markers)
            out << iso(m.t) << ',' << iso(m.end) << ',' << m.count << ',' << m.matched << ',' << csvQuoted(m.label) << ',' << csvQuoted(m.entity) << ','
                << iso(m.rowTime) << '\n';
    }
    return true;
}

}  // namespace eda::ui
