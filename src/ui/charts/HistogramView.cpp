#include "ui/charts/HistogramView.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QTextStream>

#include <qwt_date.h>
#include <qwt_date_scale_draw.h>
#include <qwt_date_scale_engine.h>
#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_histogram.h>
#include <qwt_plot_zoneitem.h>
#include <qwt_scale_map.h>

#include "ui/charts/ChartStyle.h"

namespace eda::ui {

namespace {
constexpr int kBins = 40;
}

HistogramView::HistogramView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& column,
                             QWidget* parent)
    : ChartView(std::move(services), selection, dataset, tr("HISTOGRAM"), parent) {
    setObjectName("histogramView");
    const auto cols = numericColumns(true);
    column_ = column.empty() && !cols.empty() ? cols.front() : column;
    for (const auto& c : cols) {
        if (column.empty() && !isTime(c)) {
            column_ = c;  // prefer a value column over the time column by default
            break;
        }
    }
    columnBox_ = new QComboBox(this);
    columnBox_->setObjectName("histColumn");
    for (const auto& c : cols) columnBox_->addItem(QString::fromStdString(c));
    columnBox_->setCurrentText(QString::fromStdString(column_));
    connect(columnBox_, &QComboBox::currentTextChanged, this, [this](const QString& c) { setColumn(c.toStdString()); });
    controls()->addWidget(new QLabel(tr("Column:"), this));
    controls()->addWidget(columnBox_);
    auto* hint = new QLabel(tr("Drag across bars: select a range · double-click: clear"), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);

    plot_ = new QwtPlot(this);
    plot_->setObjectName("histPlot");
    plot_->setAutoReplot(false);
    chartstyle::apply(plot_, look());
    plot_->canvas()->installEventFilter(this);
    plot_->canvas()->setCursor(Qt::IBeamCursor);
    all_ = new QwtPlotHistogram;
    QColor base = look().mark();
    base.setAlpha(140);
    all_->setBrush(base);
    all_->setPen(Qt::NoPen);
    all_->attach(plot_);
    sel_ = new QwtPlotHistogram;
    sel_->setBrush(look().selection());
    sel_->setPen(Qt::NoPen);
    sel_->attach(plot_);
    rubber_ = new QwtPlotZoneItem;
    rubber_->setOrientation(Qt::Vertical);
    QColor rc = look().selection();
    rc.setAlpha(40);
    rubber_->setBrush(rc);
    rubber_->setVisible(false);
    rubber_->attach(plot_);
    setContent(plot_);
    connect(selection_, &SelectionModel::changed, this, &HistogramView::reload);
    reload();
}

void HistogramView::restyle() {
    ChartView::restyle();
    sel_->setBrush(look().selection());
    QColor rc = look().selection();
    rc.setAlpha(40);
    rubber_->setBrush(rc);
    apply();
}

void HistogramView::setColumn(const std::string& column) {
    column_ = column;
    const bool time = isTime(column_);
    if (time) {
        plot_->setAxisScaleDraw(QwtAxis::XBottom, new QwtDateScaleDraw(Qt::UTC));
        plot_->setAxisScaleEngine(QwtAxis::XBottom, new QwtDateScaleEngine(Qt::UTC));
    } else {
        plot_->setAxisScaleDraw(QwtAxis::XBottom, new QwtScaleDraw);
        plot_->setAxisScaleEngine(QwtAxis::XBottom, new QwtLinearScaleEngine);
    }
    reload();
}

void HistogramView::reload() {
    if (column_.empty()) return;
    auto out = std::make_shared<data::charts::HistogramData>();
    const std::string rel = dataset_.relation, col = column_;
    const bool time = isTime(col);
    std::optional<data::charts::Filter> sel;
    if (selection_->datasetId() == dataset_.id) sel = selection_->selection();
    const auto cached = base_.find(col);
    const bool haveBase = cached != base_.end();
    if (haveBase) *out = cached->second;
    runQuery(
        QStringLiteral("Histogram %1").arg(QString::fromStdString(col)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            // the base counts do not change with the selection: computed once per column
            if (!haveBase) {
                EDA_ASSIGN_OR_RETURN(*out, data::charts::histogram(conn, rel, col, time, kBins, {}, std::nullopt, ex));
            }
            out->selected.clear();
            if (sel) {
                EDA_ASSIGN_OR_RETURN(out->selected, data::charts::binCounts(conn, rel, col, time, kBins, out->lo, out->hi, *sel, ex));
            }
            return Status::ok();
        },
        [this, out, col, haveBase] {
            if (!haveBase) {
                auto b = *out;
                b.selected.clear();
                base_[col] = b;
            }
            data_ = *out;
            setBadge(data_.info);
            apply();
        });
}

void HistogramView::apply() {
    const double scale = isTime(column_) ? 1000.0 : 1.0;  // time axis in ms
    const double w = (data_.hi - data_.lo) / std::max<std::size_t>(1, data_.counts.size());
    QVector<QwtIntervalSample> all, sel;
    for (std::size_t i = 0; i < data_.counts.size(); ++i) {
        const double a = (data_.lo + i * w) * scale, b = (data_.lo + (i + 1) * w) * scale;
        all << QwtIntervalSample(double(data_.counts[i]), a, b);
        if (!data_.selected.empty()) sel << QwtIntervalSample(double(data_.selected[i]), a, b);
    }
    all_->setSamples(all);
    sel_->setSamples(sel);
    sel_->setVisible(!sel.isEmpty());
    // the dimmed "all" bars only stay strong when nothing is selected
    QColor base = look().mark();
    base.setAlpha(sel.isEmpty() ? 200 : 70);
    all_->setBrush(base);
    rubber_->setVisible(false);
    plot_->replot();
}

void HistogramView::brush(double a, double b) {
    if (b < a) std::swap(a, b);
    selection_->setRange(dataset_.id, {column_, isTime(column_), a, b});
}

bool HistogramView::eventFilter(QObject* o, QEvent* e) {
    if (o != plot_->canvas()) return ChartView::eventFilter(o, e);
    const double scale = isTime(column_) ? 1000.0 : 1.0;
    const QwtScaleMap map = plot_->canvasMap(QwtAxis::XBottom);
    auto at = [&](const QMouseEvent* me) { return map.invTransform(me->position().x()) / scale; };
    switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto* me = static_cast<QMouseEvent*>(e);
            if (me->button() != Qt::LeftButton) break;
            dragging_ = true;
            dragFrom_ = at(me);
            return true;
        }
        case QEvent::MouseMove: {
            if (!dragging_) break;
            auto* me = static_cast<QMouseEvent*>(e);
            const double a = std::min(dragFrom_, at(me)), b = std::max(dragFrom_, at(me));
            rubber_->setInterval(a * scale, b * scale);
            rubber_->setVisible(true);
            plot_->replot();
            return true;
        }
        case QEvent::MouseButtonRelease: {
            if (!dragging_) break;
            dragging_ = false;
            auto* me = static_cast<QMouseEvent*>(e);
            const double to = at(me);
            if (std::abs(to - dragFrom_) > 0) brush(dragFrom_, to);
            return true;
        }
        case QEvent::MouseButtonDblClick:
            selection_->clear();
            return true;
        default: break;
    }
    return ChartView::eventFilter(o, e);
}

bool HistogramView::writeCsv(QTextStream& out) const {
    out << "bin_from,bin_to,count" << (data_.selected.empty() ? "" : ",selected") << "\n";
    const double w = (data_.hi - data_.lo) / std::max<std::size_t>(1, data_.counts.size());
    for (std::size_t i = 0; i < data_.counts.size(); ++i) {
        out << data_.lo + i * w << ',' << data_.lo + (i + 1) * w << ',' << data_.counts[i];
        if (!data_.selected.empty()) out << ',' << data_.selected[i];
        out << '\n';
    }
    return true;
}

}  // namespace eda::ui
