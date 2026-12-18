#include "ui/charts/DensityView.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QWheelEvent>
#include <QPainter>
#include <QTextStream>

#include <qwt_plot.h>
#include <qwt_plot_canvas.h>
#include <qwt_plot_item.h>
#include <qwt_scale_map.h>

#include <algorithm>
#include <cctype>
#include <cmath>

#include "ui/charts/ChartStyle.h"

namespace eda::ui {

namespace {
constexpr int kNx = 120, kNy = 80;

std::string pick(const std::vector<std::string>& cols, const char* key, const std::string& fallback) {
    for (const auto& c : cols) {
        std::string l = c;
        std::transform(l.begin(), l.end(), l.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        if (l.find(key) != std::string::npos) return c;
    }
    return fallback;
}
}  // namespace

// Paints the bins as rectangles in plot coordinates.
class DensityItem : public QwtPlotItem {
public:
    const data::charts::DensityData* data = nullptr;
    const plotstyle::Look* look = nullptr;
    int rtti() const override { return QwtPlotItem::Rtti_PlotUserItem + 1; }
    void draw(QPainter* p, const QwtScaleMap& xMap, const QwtScaleMap& yMap, const QRectF&) const override {
        if (!data || data->bins.empty()) return;
        const double wx = (data->x1 - data->x0) / data->nx, wy = (data->y1 - data->y0) / data->ny;
        std::uint64_t peak = 1;
        for (const auto& b : data->bins) peak = std::max(peak, b.count);
        const double lp = std::log1p(double(peak));
        p->setPen(Qt::NoPen);
        const bool anySel = std::any_of(data->bins.begin(), data->bins.end(), [](const auto& b) { return b.selected > 0; });
        for (const auto& b : data->bins) {
            const double x0 = xMap.transform(data->x0 + b.ix * wx), x1 = xMap.transform(data->x0 + (b.ix + 1) * wx);
            const double y0 = yMap.transform(data->y0 + b.iy * wy), y1 = yMap.transform(data->y0 + (b.iy + 1) * wy);
            QRectF r(QPointF(std::min(x0, x1), std::min(y0, y1)), QPointF(std::max(x0, x1), std::max(y0, y1)));
            r.adjust(0, 0, 0.6, 0.6);  // no hairline gaps
            QColor c;
            if (!data->categories.empty()) {  // v1.2 U3: the bin's most common value; "Other" and no value muted
                const bool named = b.category >= 0 && std::size_t(b.category) < data->categories.size() &&
                                   !(data->categories.back() == "Other" && std::size_t(b.category) == data->categories.size() - 1);
                c = named ? look->series(b.category) : look->tokens.muted;
            } else if (data->hasColor && data->colorMax > data->colorMin) {
                const double t = (b.colorMean - data->colorMin) / (data->colorMax - data->colorMin);
                c = look->diverging(t * 2 - 1);
            } else {
                c = look->sequential(0.25 + 0.75 * std::log1p(double(b.count)) / lp);
            }
            if (anySel && b.selected == 0) c.setAlpha(70);
            p->fillRect(r, c);
            if (b.selected > 0) {
                p->setPen(QPen(look->selection(), 1));
                p->drawRect(r);
                p->setPen(Qt::NoPen);
            }
        }
    }
};

DensityView::DensityView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& x,
                         const std::string& y, QWidget* parent)
    : ChartView(std::move(services), selection, dataset, tr("SCATTER / DENSITY"), parent) {
    setObjectName("densityView");
    const auto cols = numericColumns(true);
    std::vector<std::string> values;
    for (const auto& c : cols) {
        if (!isTime(c)) values.push_back(c);
    }
    // the first two measures, or the pair of a domain pack that is on
    const auto measures = rolesOf(services_, dataset_).values;
    const auto pack = services_.analysis ? data::rules::energy::columns(dataset_, services_.analysis->energy) : data::rules::energy::Columns{};
    const auto fallback = [&](std::size_t i) {
        return i < measures.size() ? measures[i] : i < values.size() ? values[i] : values.empty() ? std::string() : values.front();
    };
    x_ = !x.empty() ? x : !pack.wind.empty() ? pack.wind : fallback(0);
    y_ = !y.empty() ? y : !pack.power.empty() ? pack.power : fallback(1);
    xBox_ = new QComboBox(this);
    xBox_->setObjectName("densX");
    yBox_ = new QComboBox(this);
    yBox_->setObjectName("densY");
    colorBox_ = new QComboBox(this);
    colorBox_->setObjectName("densColor");
    colorBox_->addItem(tr("point count"), QString());
    for (const auto& c : cols) {
        xBox_->addItem(QString::fromStdString(c));
        yBox_->addItem(QString::fromStdString(c));
        colorBox_->addItem(QString::fromStdString(c), QString::fromStdString(c));
    }
    // v1.2 U3: text columns colour by their most common value per bin, yes/no columns by their share of yes
    for (const auto& c : dataset_.columns)
        if (c.type == "VARCHAR" || c.type == "BOOLEAN") colorBox_->addItem(QString::fromStdString(c.name), QString::fromStdString(c.name));
    xBox_->setCurrentText(QString::fromStdString(x_));
    yBox_->setCurrentText(QString::fromStdString(y_));
    controls()->addWidget(new QLabel(tr("x:"), this));
    controls()->addWidget(xBox_);
    controls()->addWidget(new QLabel(tr("y:"), this));
    controls()->addWidget(yBox_);
    controls()->addWidget(new QLabel(tr("colour:"), this));
    controls()->addWidget(colorBox_);
    auto* hint = new QLabel(tr("Click a bin or drag a box: select those rows · wheel: zoom · Ctrl+drag: pan"), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    legend_ = new QLabel(this);
    legend_->setObjectName("densLegend");
    legend_->setTextFormat(Qt::RichText);
    legend_->hide();
    controls()->addWidget(legend_);
    connect(xBox_, &QComboBox::currentTextChanged, this, [this](const QString& v) { setAxes(v.toStdString(), y_); });
    connect(yBox_, &QComboBox::currentTextChanged, this, [this](const QString& v) { setAxes(x_, v.toStdString()); });
    connect(colorBox_, &QComboBox::currentIndexChanged, this, [this] { setColorColumn(colorBox_->currentData().toString().toStdString()); });

    plot_ = new QwtPlot(this);
    plot_->setObjectName("densPlot");
    plot_->setAutoReplot(false);
    chartstyle::apply(plot_, look());
    plot_->canvas()->installEventFilter(this);
    plot_->canvas()->setCursor(Qt::PointingHandCursor);
    item_ = new DensityItem;
    item_->data = &data_;
    item_->look = &look();
    item_->attach(plot_);
    setContent(plot_);
    connect(selection_, &SelectionModel::changed, this, &DensityView::reload);
    reload();
}

void DensityView::setView(std::optional<Window> w) {
    if (w && !((*w)[1] > (*w)[0] && (*w)[3] > (*w)[2])) w.reset();
    if (w == view_) return;
    view_ = w;
    if (!resetView_) {
        resetView_ = new QPushButton(tr("Whole range"), this);
        resetView_->setObjectName("densZoomReset");
        resetView_->setToolTip(tr("Show every row again"));
        connect(resetView_, &QPushButton::clicked, this, [this] { setView(std::nullopt); });
        controls()->addWidget(resetView_);
    }
    resetView_->setVisible(view_.has_value());
    reload();
}

QWidget* DensityView::plotCanvas() const { return plot_->canvas(); }

void DensityView::zoomAt(double x, double y, double factor) {
    const Window cur = view_ ? *view_ : Window{data_.x0, data_.x1, data_.y0, data_.y1};
    setView(Window{x - (x - cur[0]) * factor, x + (cur[1] - x) * factor, y - (y - cur[2]) * factor, y + (cur[3] - y) * factor});
}

void DensityView::setAxes(const std::string& x, const std::string& y) {
    view_.reset();
    if (resetView_) resetView_->hide();
    x_ = x;
    y_ = y;
    reload();
}

void DensityView::setColorColumn(const std::string& c) {
    color_ = c;
    if (const int i = colorBox_->findData(QString::fromStdString(c)); i >= 0 && i != colorBox_->currentIndex()) {
        const QSignalBlocker block(colorBox_);
        colorBox_->setCurrentIndex(i);
    }
    emit colorColumnChanged();
    reload();
}

void DensityView::updateLegend() {
    QStringList parts;
    for (std::size_t i = 0; i < data_.categories.size(); ++i) {
        const bool other = data_.categories[i] == "Other" && i + 1 == data_.categories.size();
        const QColor c = other ? look().tokens.muted : look().series(int(i));
        parts << QStringLiteral("<span style=\"color:%1\">&#9632;</span>&nbsp;%2").arg(c.name(), QString::fromStdString(data_.categories[i]).toHtmlEscaped());
    }
    legend_->setText(parts.join(QStringLiteral("&nbsp;&nbsp; ")));
    legend_->setToolTip(tr("Each bin takes the colour of its most common %1").arg(QString::fromStdString(color_)));
    legend_->setVisible(!parts.isEmpty());
}

void DensityView::reload() {
    if (x_.empty() || y_.empty()) return;
    auto out = std::make_shared<data::charts::DensityData>();
    const std::string rel = dataset_.relation, x = x_, y = y_, color = color_;
    const bool xt = isTime(x), yt = isTime(y);
    std::optional<data::charts::Filter> sel;
    if (selection_->datasetId() == dataset_.id) sel = selection_->selection();
    std::string key = x + "|" + y + "|" + color;
    data::charts::Filter window;  // v1.1 I: the zoomed window
    if (view_) {
        window.ranges = {{x, xt, (*view_)[0], (*view_)[1]}, {y, yt, (*view_)[2], (*view_)[3]}};
        key += "|" + data::charts::whereSql(window);
        if (sel)  // rows outside the window must not count in the edge bins
            for (const auto& r : window.ranges) sel->ranges.push_back(r);
    }
    const auto cached = base_.find(key);
    const bool haveBase = cached != base_.end();
    if (haveBase) *out = cached->second;
    runQuery(
        QStringLiteral("Density %1 x %2").arg(QString::fromStdString(x), QString::fromStdString(y)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            if (!haveBase) {
                EDA_ASSIGN_OR_RETURN(*out, data::charts::density(conn, rel, x, xt, y, yt, kNx, kNy, color, window, std::nullopt, ex));
            }
            for (auto& b : out->bins) b.selected = 0;
            if (sel) {
                EDA_ASSIGN_OR_RETURN(auto selBins, data::charts::densitySelected(conn, rel, *out, x, xt, y, yt, *sel, ex));
                std::map<std::pair<int, int>, std::uint64_t> m;
                for (const auto& s : selBins) m[{s.ix, s.iy}] = s.selected;
                for (auto& b : out->bins) {
                    const auto it = m.find({b.ix, b.iy});
                    if (it != m.end()) b.selected = it->second;
                }
            }
            return Status::ok();
        },
        [this, out, key, haveBase] {
            if (!haveBase) base_[key] = *out;
            data_ = *out;
            setBadge(data_.info);
            updateLegend();
            plot_->setAxisTitle(QwtAxis::XBottom, QString::fromStdString(x_));
            plot_->setAxisTitle(QwtAxis::YLeft, QString::fromStdString(y_));
            plot_->setAxisScale(QwtAxis::XBottom, data_.x0, data_.x1);
            plot_->setAxisScale(QwtAxis::YLeft, data_.y0, data_.y1);
            plot_->replot();
        });
}

void DensityView::selectBin(int ix, int iy) {
    const double wx = (data_.x1 - data_.x0) / std::max(1, data_.nx), wy = (data_.y1 - data_.y0) / std::max(1, data_.ny);
    selection_->setRanges(dataset_.id, {{x_, isTime(x_), data_.x0 + ix * wx, data_.x0 + (ix + 1) * wx},
                                        {y_, isTime(y_), data_.y0 + iy * wy, data_.y0 + (iy + 1) * wy}});
}

bool DensityView::eventFilter(QObject* o, QEvent* e) {
    if (o != plot_->canvas()) return ChartView::eventFilter(o, e);
    const QwtScaleMap xm = plot_->canvasMap(QwtAxis::XBottom), ym = plot_->canvasMap(QwtAxis::YLeft);
    if (e->type() == QEvent::Wheel) {  // v1.1 I: zoom around the cursor
        auto* we = static_cast<QWheelEvent*>(e);
        if (we->angleDelta().y() == 0) return false;
        zoomAt(xm.invTransform(we->position().x()), ym.invTransform(we->position().y()), we->angleDelta().y() > 0 ? 0.7 : 1 / 0.7);
        return true;
    }
    if (e->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(e);
        if (me->button() == Qt::LeftButton) {
            press_ = me->position();
            pressed_ = true;
            panning_ = me->modifiers() & Qt::ControlModifier;
            return true;
        }
    } else if (e->type() == QEvent::MouseButtonRelease && pressed_ && panning_) {  // Ctrl+drag: pan the window
        pressed_ = panning_ = false;
        auto* me = static_cast<QMouseEvent*>(e);
        const double dx = xm.invTransform(press_.x()) - xm.invTransform(me->position().x());
        const double dy = ym.invTransform(press_.y()) - ym.invTransform(me->position().y());
        const Window cur = view_ ? *view_ : Window{data_.x0, data_.x1, data_.y0, data_.y1};
        setView(Window{cur[0] + dx, cur[1] + dx, cur[2] + dy, cur[3] + dy});
        return true;
    } else if (e->type() == QEvent::MouseButtonRelease && pressed_) {
        pressed_ = false;
        auto* me = static_cast<QMouseEvent*>(e);
        const QPointF a = press_, b = me->position();
        const double vx0 = xm.invTransform(std::min(a.x(), b.x())), vx1 = xm.invTransform(std::max(a.x(), b.x()));
        const double vy0 = ym.invTransform(std::max(a.y(), b.y())), vy1 = ym.invTransform(std::min(a.y(), b.y()));
        if ((b - a).manhattanLength() < 4) {  // a click: the bin under the cursor
            const double wx = (data_.x1 - data_.x0) / std::max(1, data_.nx), wy = (data_.y1 - data_.y0) / std::max(1, data_.ny);
            const int ix = std::clamp(int(std::floor((vx0 - data_.x0) / wx)), 0, data_.nx - 1);
            const int iy = std::clamp(int(std::floor((vy0 - data_.y0) / wy)), 0, data_.ny - 1);
            selectBin(ix, iy);
        } else {
            selection_->setRanges(dataset_.id, {{x_, isTime(x_), vx0, vx1}, {y_, isTime(y_), vy0, vy1}});
        }
        return true;
    } else if (e->type() == QEvent::MouseButtonDblClick) {
        selection_->clear();
        return true;
    }
    return ChartView::eventFilter(o, e);
}

bool DensityView::writeCsv(QTextStream& out) const {
    const double wx = (data_.x1 - data_.x0) / std::max(1, data_.nx), wy = (data_.y1 - data_.y0) / std::max(1, data_.ny);
    const bool categories = !data_.categories.empty();
    out << "x_from,x_to,y_from,y_to,count" << (categories ? ",most_common" : data_.hasColor ? ",colour_mean" : "") << ",selected\n";
    for (const auto& b : data_.bins) {
        out << data_.x0 + b.ix * wx << ',' << data_.x0 + (b.ix + 1) * wx << ',' << data_.y0 + b.iy * wy << ','
            << data_.y0 + (b.iy + 1) * wy << ',' << b.count;
        if (categories) {
            QString v = b.category >= 0 && std::size_t(b.category) < data_.categories.size() ? QString::fromStdString(data_.categories[std::size_t(b.category)]) : QString();
            out << ",\"" << v.replace(QLatin1Char('"'), QStringLiteral("\"\"")) << '"';  // a value may hold a comma
        } else if (data_.hasColor) {
            out << ',' << b.colorMean;
        }
        out << ',' << b.selected << '\n';
    }
    return true;
}

}  // namespace eda::ui
