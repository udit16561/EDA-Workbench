#include "ui/charts/CategoryViews.h"
#include "core/SafeText.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTextStream>
#include <QTimeZone>
#include <QToolTip>

#include <algorithm>
#include <cmath>

#include "ui/Theme.h"
#include "ui/charts/ChartBackend.h"
#include "ui/charts/ChartStyle.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace charts = data::charts;

namespace {

constexpr int kScatterColumns = 5;
constexpr std::size_t kMissingColumns = 60;

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(double v) { return std::isnan(v) ? QStringLiteral("–") : QLocale().toString(v, 'g', 4); }
QString count(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString percent(double share) { return QLocale().toString(100.0 * share, 'f', share > 0 && share < 0.001 ? 2 : 1) + QStringLiteral(" %"); }
QString groupName(const std::string& s) { return s.empty() ? PaintedChart::tr("(blank)") : qs(s); }

// The look of the chart being painted (set by PaintedCanvas for the duration of a paint event).
const plotstyle::Look* gLook = nullptr;
const plotstyle::Look& look() {
    static plotstyle::Look fallback;
    if (!gLook) fallback = plotstyle::Styles::instance().currentLook();
    return gLook ? *gLook : fallback;
}
const theme::ColorTokens& colors() { return look().tokens; }

// About `n` round tick values between lo and hi.
std::vector<double> ticks(double lo, double hi, int n) {
    std::vector<double> out;
    if (!(hi > lo) || n < 1) return out;
    const double raw = (hi - lo) / n, base = std::pow(10.0, std::floor(std::log10(raw)));
    double step = base;
    for (double m : {1.0, 2.0, 5.0, 10.0})
        if (base * m >= raw) {
            step = base * m;
            break;
        }
    for (double v = std::ceil(lo / step) * step; v <= hi + step * 1e-9; v += step) out.push_back(std::abs(v) < step * 1e-9 ? 0.0 : v);
    return out;
}

void drawLabel(QPainter& p, const QRectF& r, const QString& s, Qt::Alignment align = Qt::AlignRight | Qt::AlignVCenter) {
    p.drawText(r, int(align), p.fontMetrics().elidedText(s, Qt::ElideRight, int(r.width())));
}

// Vertical grid lines with numbers below `plot`.
void drawValueAxis(QPainter& p, const QRectF& plot, double lo, double hi, const QString& name) {
    for (double v : ticks(lo, hi, std::max(2, int(plot.width() / 110)))) {
        const double x = plot.left() + (v - lo) / (hi - lo) * plot.width();
        p.setPen(QPen(colors().border, 1));
        if (look().grid) p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        p.setPen(colors().muted);
        p.drawText(QRectF(x - 50, plot.bottom() + 2, 100, 16), Qt::AlignCenter, number(v));
    }
    p.setPen(colors().muted);
    drawLabel(p, QRectF(plot.left(), plot.bottom() + 18, plot.width(), 16), name, Qt::AlignCenter);
}

QString csv(const std::string& s) { return qs(csvText(s, true)); }

std::string firstOr(const std::vector<std::string>& v, std::size_t i, const std::string& wanted) {
    if (!wanted.empty()) return wanted;
    return i < v.size() ? v[i] : std::string();
}

// Columns to group by: the group column, categories, then everything else except measures,
// timestamps, texts and ids.
std::vector<std::string> groupColumns(const data::rules::Roles& r) {
    std::vector<std::string> out;
    if (!r.entity.empty()) out.push_back(r.entity);
    for (const auto& c : r.categories)
        if (std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    return out;
}

}  // namespace

// ---------------------------------------------------------------- base

class PaintedCanvas : public QWidget {
public:
    explicit PaintedCanvas(PaintedChart* owner) : QWidget(owner), owner_(owner) {
        setObjectName("chartCanvas");
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);  // v1.1 I: Tab into the chart, then through its marks
        setMinimumSize(320, 240);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const plotstyle::Look* before = gLook;
        gLook = &owner_->look();
        struct Restore {
            const plotstyle::Look* look;
            ~Restore() { gLook = look; }
        } restore{before};
        p.fillRect(rect(), look().background);
        owner_->hits_.clear();
        QFont f = look().axisFont;
        if (owner_->plotStyle().axisPt == 0) f.setPixelSize(theme::sizes().tiny + 1);
        p.setFont(f);
        const QRectF area = QRectF(rect()).adjusted(8, 8, -12, -8);
        if (!owner_->hasData()) {
            p.setPen(colors().muted);
            p.drawText(area, Qt::AlignCenter, owner_->renders() ? PaintedChart::tr("There are no values to show. Choose another column.") : QString());
            return;
        }
        p.setRenderHint(QPainter::Antialiasing);
        owner_->paintChart(p, area);
    }
    void leaveEvent(QEvent*) override { owner_->hovered(QPointF(-1, -1)); }
    void mouseDoubleClickEvent(QMouseEvent* e) override { owner_->doubleClicked(e->position()); }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (pressed_ && (e->buttons() & Qt::LeftButton)) {  // a drag pans (charts that can)
            if (!dragging_ && (e->position() - press_).manhattanLength() > 4) dragging_ = true;
            if (dragging_) {
                owner_->dragged(e->position().x() - last_.x());
                last_ = e->position();
                return;
            }
        }
        owner_->hovered(e->position());
        const QString text = owner_->tooltipAt(e->position());
        if (text.isEmpty()) QToolTip::hideText();
        else QToolTip::showText(e->globalPosition().toPoint(), text, this);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return;
        pressed_ = true;
        dragging_ = false;
        press_ = last_ = e->position();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {  // a click is a press and a release without a drag
        if (!pressed_ || e->button() != Qt::LeftButton) return;
        pressed_ = false;
        if (dragging_) {
            dragging_ = false;
            owner_->dragEnded();
            return;
        }
        owner_->clickModifiers_ = e->modifiers();
        owner_->clicked(e->position());
    }
    bool event(QEvent* e) override {
        if (e->type() == QEvent::KeyPress) {  // Tab moves between marks first, then on to the next control
            auto* k = static_cast<QKeyEvent*>(e);
            if ((k->key() == Qt::Key_Tab || k->key() == Qt::Key_Backtab) && !(k->modifiers() & Qt::ControlModifier)) {
                const bool back = k->key() == Qt::Key_Backtab || (k->modifiers() & Qt::ShiftModifier);
                if (owner_->stepMark(back ? -1 : 1, true)) return true;
            }
        }
        return QWidget::event(e);
    }
    void keyPressEvent(QKeyEvent* e) override {
        switch (e->key()) {
            case Qt::Key_Left:
            case Qt::Key_Up: owner_->stepMark(-1, false); return;
            case Qt::Key_Right:
            case Qt::Key_Down: owner_->stepMark(1, false); return;
            case Qt::Key_Return:
            case Qt::Key_Enter:
            case Qt::Key_Space:
                owner_->clickModifiers_ = e->modifiers();
                owner_->activateMark();
                return;
            default: QWidget::keyPressEvent(e);  // Esc reaches the page: it clears the filters
        }
    }
    void focusOutEvent(QFocusEvent* e) override {
        owner_->focusLeft();
        QWidget::focusOutEvent(e);
    }
    void wheelEvent(QWheelEvent* e) override {
        if (owner_->wheeled(e->position(), e->angleDelta().y())) e->accept();
        else e->ignore();  // the page scrolls
    }

private:
    PaintedChart* owner_;
    QPointF press_, last_;
    bool pressed_ = false, dragging_ = false;
};

PaintedChart::PaintedChart(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const QString& title, QWidget* parent)
    : ChartView(std::move(services), selection, dataset, title, parent) {
    canvas_ = new PaintedCanvas(this);
    setContent(canvas_);
}

QString PaintedChart::tooltipAt(const QPointF& pos) const {
    for (const auto& h : hits_)
        if (h.rect.contains(pos)) return h.text;
    return {};
}

QComboBox* PaintedChart::columnBox(const QString& label, const char* objectName, const std::vector<std::string>& columns,
                                   const std::string& current, const QString& none) {
    auto* box = new QComboBox(this);
    box->setObjectName(objectName);
    if (!none.isEmpty()) box->addItem(none, QString());
    for (const auto& c : columns) box->addItem(qs(c), qs(c));
    if (!current.empty() && box->findData(qs(current)) < 0) box->addItem(qs(current), qs(current));
    box->setCurrentIndex(std::max(0, box->findData(qs(current))));
    controls()->addWidget(new QLabel(label, this));
    controls()->addWidget(box);
    connect(box, &QComboBox::currentIndexChanged, this, [this] { reload(); });
    return box;
}


void PaintedChart::refresh(const charts::SamplingInfo& info) {
    setBadge(info);
    hits_.clear();
    canvas_->update();
}

std::string PaintedChart::columnOf(const QComboBox* box) { return box->currentData().toString().toStdString(); }

// ---------------------------------------------------------------- bars

BarView::BarView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& category,
                 const std::string& value, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("BARS"), parent) {
    setObjectName("barView");
    const auto roles = rolesOf(services_, dataset_);
    auto categories = groupColumns(roles);
    if (categories.empty()) categories = !roles.ids.empty() ? roles.ids : roles.values;
    category_ = columnBox(tr("category:"), "barCategory", categories, firstOr(categories, 0, category));
    value_ = columnBox(tr("show:"), "barValue", numericColumns(false), value, tr("number of rows"));
    for (int i = 1; i < value_->count(); ++i) value_->setItemText(i, tr("mean of %1").arg(value_->itemText(i)));
    reload();
}

QString BarView::title() const {
    const QString c = category_->currentText(), v = value_->currentData().toString();
    return v.isEmpty() ? tr("Rows per %1").arg(c) : tr("Mean of %1 per %2").arg(v, c);
}

void BarView::reload() {
    auto out = std::make_shared<charts::BarData>();
    const std::string rel = dataset_.relation, category = columnOf(category_), value = columnOf(value_);
    if (category.empty()) return;
    runQuery(
        QStringLiteral("Bars %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::categoryBars(conn, rel, category, value, 20, ex));
            return Status::ok();
        },
        [this, out, value] {
            data_ = *out;
            mean_ = !value.empty();
            refresh(data_.info);
        });
}

void BarView::paintChart(QPainter& p, const QRectF& area) {
    struct Item {
        QString name, value, tip;
        double v;
        bool other;
    };
    std::vector<Item> items;
    const double total = double(std::max<std::uint64_t>(1, data_.info.rowsIn));
    double lo = 0, hi = 0;
    for (const auto& b : data_.bars) {
        const QString name = b.missing ? tr("(empty)") : groupName(b.name);
        const double v = mean_ ? b.mean : double(b.rows);
        const QString rows = tr("%1 rows (%2)").arg(count(b.rows), percent(double(b.rows) / total));
        items.push_back({name, mean_ ? number(v) : count(b.rows), name + QStringLiteral("\n") + (mean_ ? tr("mean %1, ").arg(number(v)) : QString()) + rows, v, false});
        if (std::isnan(v)) continue;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    if (!mean_ && data_.otherRows > 0) {
        const QString name = tr("%1 other categories").arg(count(data_.otherCategories));
        items.push_back({name, count(data_.otherRows), name + QStringLiteral("\n") + tr("%1 rows (%2)").arg(count(data_.otherRows), percent(double(data_.otherRows) / total)),
                         double(data_.otherRows), true});
        hi = std::max(hi, double(data_.otherRows));
    }
    if (!(hi > lo)) hi = lo + 1;
    const double label = std::min(220.0, area.width() * 0.3);
    const QRectF plot = area.adjusted(label, 0, -64, -38);
    drawValueAxis(p, plot, lo, hi, mean_ ? tr("mean of %1").arg(value_->currentData().toString()) : tr("rows"));
    const double step = std::min(34.0, plot.height() / double(items.size()));
    const double zero = plot.left() + (0 - lo) / (hi - lo) * plot.width();
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        const QRectF line(area.left(), plot.top() + double(i) * step, area.width(), step);
        p.setPen(colors().text);
        drawLabel(p, QRectF(line.left(), line.top(), label - 8, step), it.name);
        if (!std::isnan(it.v)) {
            const double x = plot.left() + (it.v - lo) / (hi - lo) * plot.width();
            const double thick = std::max(2.0, std::min(20.0, step - 4));
            const QRectF bar(std::min(zero, x), line.center().y() - thick / 2, std::max(1.0, std::abs(x - zero)), thick);
            p.setPen(Qt::NoPen);
            p.setBrush(it.other ? colors().muted : look().mark());
            p.drawRoundedRect(bar, 2, 2);
            p.setPen(colors().text);
            p.drawText(QRectF(std::max(zero, x) + 6, line.top(), 80, step), Qt::AlignLeft | Qt::AlignVCenter, it.value);
        }
        hits_.push_back({line, it.tip});
    }
}

bool BarView::writeCsv(QTextStream& out) const {
    out << "category,rows" << (mean_ ? ",mean" : "") << '\n';
    for (const auto& b : data_.bars) {
        out << (b.missing ? QString() : csv(b.name)) << ',' << b.rows;
        if (mean_) out << ',' << (std::isnan(b.mean) ? QString() : QString::number(b.mean, 'g', 12));
        out << '\n';
    }
    if (data_.otherRows) out << "\"(other)\"," << data_.otherRows << (mean_ ? "," : "") << '\n';
    return true;
}

// ---------------------------------------------------------------- box / violin

BoxView::BoxView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& value,
                 const std::string& group, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("BOX / VIOLIN"), parent) {
    setObjectName("boxView");
    const auto roles = rolesOf(services_, dataset_);
    const auto groups = groupColumns(roles);
    value_ = columnBox(tr("value:"), "boxValue", numericColumns(false), firstOr(roles.values, 0, value));
    group_ = columnBox(tr("per:"), "boxGroup", groups, firstOr(groups, 0, group), tr("all rows together"));
    violin_ = new QCheckBox(tr("Violin"), this);
    violin_->setObjectName("boxViolin");
    violin_->setToolTip(tr("Shows the shape of the values instead of the box"));
    connect(violin_, &QCheckBox::toggled, this, [this] { refresh(data_.info); });
    controls()->addWidget(violin_);
    reload();
}

QString BoxView::title() const {
    const QString g = group_->currentData().toString();
    return g.isEmpty() ? tr("Spread of %1").arg(value_->currentText()) : tr("%1 per %2").arg(value_->currentText(), g);
}

void BoxView::reload() {
    auto out = std::make_shared<charts::BoxData>();
    const std::string rel = dataset_.relation, value = columnOf(value_), group = columnOf(group_);
    const std::uint64_t rows = dataset_.rowCount;
    if (value.empty()) return;
    runQuery(
        QStringLiteral("Box plot %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::boxByGroup(conn, rel, value, group, 20, 48, ex, rows));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

void BoxView::paintChart(QPainter& p, const QRectF& area) {
    const bool grouped = !group_->currentData().toString().isEmpty();
    const double label = grouped ? std::min(220.0, area.width() * 0.3) : 8.0;
    const QRectF plot = area.adjusted(label, 0, -8, -38);
    const double pad = data_.hi > data_.lo ? (data_.hi - data_.lo) * 0.02 : 0.5;
    const double lo = data_.lo - pad, hi = data_.hi + pad;
    drawValueAxis(p, plot, lo, hi, value_->currentText());
    const auto x = [&](double v) { return plot.left() + (v - lo) / (hi - lo) * plot.width(); };
    const double step = std::min(64.0, plot.height() / double(data_.boxes.size()));
    const QColor line = look().mark();
    QColor fill = line;
    fill.setAlpha(70);
    for (std::size_t i = 0; i < data_.boxes.size(); ++i) {
        const auto& b = data_.boxes[i];
        const QRectF row(area.left(), plot.top() + double(i) * step, area.width(), step);
        const double y = row.center().y(), half = std::max(2.0, std::min(16.0, step / 2 - 3));
        if (grouped) {
            p.setPen(colors().text);
            drawLabel(p, QRectF(row.left(), row.top(), label - 8, step), groupName(b.group));
        }
        p.setPen(QPen(line, look().lineWidth));
        p.setBrush(fill);
        if (violin_->isChecked()) {
            const double top = *std::max_element(b.density.begin(), b.density.end());
            const double width = (data_.hi > data_.lo ? data_.hi - data_.lo : 1.0) / double(b.density.size());
            QPainterPath path;
            path.moveTo(x(b.min), y);
            const auto point = [&](std::size_t k, double side) {
                const double v = std::clamp(data_.lo + (double(k) + 0.5) * width, b.min, b.max);
                path.lineTo(x(v), y - side * half * (top > 0 ? b.density[k] / top : 0));
            };
            for (std::size_t k = 0; k < b.density.size(); ++k) point(k, 1);
            path.lineTo(x(b.max), y);
            for (std::size_t k = b.density.size(); k-- > 0;) point(k, -1);
            path.closeSubpath();
            p.drawPath(path);
        } else {
            p.drawLine(QPointF(x(b.whiskerLow), y), QPointF(x(b.q1), y));
            p.drawLine(QPointF(x(b.q3), y), QPointF(x(b.whiskerHigh), y));
            for (double w : {b.whiskerLow, b.whiskerHigh}) p.drawLine(QPointF(x(w), y - half / 2), QPointF(x(w), y + half / 2));
            p.drawRoundedRect(QRectF(x(b.q1), y - half, std::max(1.0, x(b.q3) - x(b.q1)), 2 * half), 2, 2);
            // the most extreme outliers; the tooltip has their number
            p.setBrush(Qt::NoBrush);
            const double r = std::max(2.0, look().markerSize + 1);
            if (b.min < b.whiskerLow) p.drawEllipse(QPointF(x(b.min), y), r, r);
            if (b.max > b.whiskerHigh) p.drawEllipse(QPointF(x(b.max), y), r, r);
        }
        p.setPen(QPen(colors().text, 2));
        p.drawLine(QPointF(x(b.median), y - half), QPointF(x(b.median), y + half));
        hits_.push_back({row, (grouped ? groupName(b.group) + QStringLiteral("\n") : QString()) +
                                  tr("%1 values, mean %2\nmedian %3, middle half %4 to %5\nsmallest %6, largest %7\n%8 outliers")
                                      .arg(count(b.rows), number(b.mean), number(b.median), number(b.q1), number(b.q3), number(b.min), number(b.max),
                                           count(b.outliers))});
    }
}

bool BoxView::writeCsv(QTextStream& out) const {
    out << "group,rows,mean,min,whisker_low,q1,median,q3,whisker_high,max,outliers\n";
    for (const auto& b : data_.boxes) {
        out << csv(b.group) << ',' << b.rows;
        for (double v : {b.mean, b.min, b.whiskerLow, b.q1, b.median, b.q3, b.whiskerHigh, b.max}) out << ',' << QString::number(v, 'g', 12);
        out << ',' << b.outliers << '\n';
    }
    return true;
}

// ---------------------------------------------------------------- crosstab

CrosstabView::CrosstabView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& rows,
                           const std::string& columns, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("CROSSTAB"), parent) {
    setObjectName("crosstabView");
    const auto groups = groupColumns(rolesOf(services_, dataset_));
    rows_ = columnBox(tr("rows:"), "crosstabRows", groups, firstOr(groups, 0, rows));
    columns_ = columnBox(tr("columns:"), "crosstabColumns", groups, firstOr(groups, groups.size() > 1 ? 1 : 0, columns));
    auto* hint = new QLabel(tr("Number of rows; a darker or stronger colour = a larger share of its row"), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    reload();
}

QString CrosstabView::title() const { return tr("%1 by %2").arg(rows_->currentText(), columns_->currentText()); }

void CrosstabView::reload() {
    auto out = std::make_shared<charts::CrosstabData>();
    const std::string rel = dataset_.relation, rows = columnOf(rows_), columns = columnOf(columns_);
    if (rows.empty() || columns.empty()) return;
    runQuery(
        QStringLiteral("Crosstab %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::crosstab(conn, rel, rows, columns, 20, ex));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

void CrosstabView::paintChart(QPainter& p, const QRectF& area) {
    const double label = std::min(200.0, area.width() * 0.28);
    const QRectF plot = area.adjusted(label, 24, 0, 0);
    const double nc = double(data_.columns.size()), nr = double(data_.rows.size());
    const double w = std::min(140.0, plot.width() / nc), h = std::min(36.0, plot.height() / nr);
    p.setPen(colors().muted);
    for (std::size_t j = 0; j < data_.columns.size(); ++j)
        drawLabel(p, QRectF(plot.left() + double(j) * w + 2, area.top(), w - 4, 20), groupName(data_.columns[j]), Qt::AlignCenter);
    for (std::size_t i = 0; i < data_.rows.size(); ++i) {
        p.setPen(colors().text);
        drawLabel(p, QRectF(area.left(), plot.top() + double(i) * h, label - 8, h), groupName(data_.rows[i]));
        for (std::size_t j = 0; j < data_.columns.size(); ++j) {
            const std::uint64_t n = data_.counts[i * data_.columns.size() + j];
            const double share = data_.rowTotals[i] ? double(n) / double(data_.rowTotals[i]) : 0;
            const QRectF cell(plot.left() + double(j) * w, plot.top() + double(i) * h, w - 2, h - 2);
            p.fillRect(cell, n ? look().sequential(share) : colors().elevated);
            if (n && w >= 34 && h >= 14) {
                p.setPen(share > 0.6 ? colors().bg : colors().text);
                drawLabel(p, cell, count(n), Qt::AlignCenter);
            }
            hits_.push_back({cell, tr("%1 and %2\n%3 rows, %4 of %1").arg(groupName(data_.rows[i]), groupName(data_.columns[j]), count(n), percent(share))});
        }
    }
}

bool CrosstabView::writeCsv(QTextStream& out) const {
    out << csv(columnOf(rows_));
    for (const auto& c : data_.columns) out << ',' << csv(c);
    out << ",total\n";
    for (std::size_t i = 0; i < data_.rows.size(); ++i) {
        out << csv(data_.rows[i]);
        for (std::size_t j = 0; j < data_.columns.size(); ++j) out << ',' << data_.counts[i * data_.columns.size() + j];
        out << ',' << data_.rowTotals[i] << '\n';
    }
    return true;
}

// ---------------------------------------------------------------- scatter matrix

ScatterMatrixView::ScatterMatrixView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("SCATTER MATRIX"), parent) {
    setObjectName("scatterMatrixView");
    auto* hint = new QLabel(tr("The first %1 measures. Click a panel: open its scatter chart.").arg(kScatterColumns), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    reload();
}

void ScatterMatrixView::reload() {
    auto columns = rolesOf(services_, dataset_).values;
    if (columns.size() > std::size_t(kScatterColumns)) columns.resize(kScatterColumns);
    auto out = std::make_shared<charts::ScatterMatrixData>();
    const std::string rel = dataset_.relation;
    runQuery(
        QStringLiteral("Scatter matrix %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::scatterMatrix(conn, rel, columns, 1500, ex));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

void ScatterMatrixView::paintChart(QPainter& p, const QRectF& area) {
    const std::size_t n = data_.columns.size();
    grid_ = area;
    const double w = area.width() / double(n), h = area.height() / double(n);
    QColor dot = look().mark();
    dot.setAlpha(110);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            const QRectF cell(area.left() + double(j) * w, area.top() + double(i) * h, w - 4, h - 4);
            p.setPen(QPen(colors().border, 1));
            p.setBrush(Qt::NoBrush);
            p.drawRect(cell);
            if (i == j) {
                p.setPen(colors().text);
                drawLabel(p, cell.adjusted(6, 0, -6, 0), qs(data_.columns[i]), Qt::AlignCenter);
                p.setPen(colors().muted);
                drawLabel(p, cell.adjusted(6, 0, -6, -4), tr("%1 to %2").arg(number(data_.lo[i]), number(data_.hi[i])), Qt::AlignHCenter | Qt::AlignBottom);
                hits_.push_back({cell, qs(data_.columns[i])});
                continue;
            }
            const QRectF inner = cell.adjusted(5, 5, -5, -5);
            const double xs = data_.hi[j] - data_.lo[j], ys = data_.hi[i] - data_.lo[i];
            p.setPen(Qt::NoPen);
            p.setBrush(dot);
            for (std::size_t k = 0; k < data_.values[i].size(); ++k) {
                const double x = data_.values[j][k], y = data_.values[i][k];
                if (std::isnan(x) || std::isnan(y)) continue;
                p.drawEllipse(QPointF(inner.left() + (xs > 0 ? (x - data_.lo[j]) / xs : 0.5) * inner.width(),
                                      inner.bottom() - (ys > 0 ? (y - data_.lo[i]) / ys : 0.5) * inner.height()),
                              look().markerSize / 2, look().markerSize / 2);
            }
            hits_.push_back({cell, tr("%1 against %2").arg(qs(data_.columns[i]), qs(data_.columns[j]))});
        }
    }
}

void ScatterMatrixView::clicked(const QPointF& pos) {
    const std::size_t n = data_.columns.size();
    if (!hasData() || !grid_.contains(pos)) return;
    const auto j = std::min(n - 1, std::size_t((pos.x() - grid_.left()) / grid_.width() * double(n)));
    const auto i = std::min(n - 1, std::size_t((pos.y() - grid_.top()) / grid_.height() * double(n)));
    if (i != j) emit openScatter(qs(data_.columns[j]), qs(data_.columns[i]));
}

bool ScatterMatrixView::writeCsv(QTextStream& out) const {
    for (std::size_t i = 0; i < data_.columns.size(); ++i) out << (i ? "," : "") << csv(data_.columns[i]);
    out << '\n';
    for (std::size_t k = 0; !data_.values.empty() && k < data_.values[0].size(); ++k) {
        for (std::size_t i = 0; i < data_.columns.size(); ++i) {
            const double v = data_.values[i][k];
            out << (i ? "," : "") << (std::isnan(v) ? QString() : QString::number(v, 'g', 12));
        }
        out << '\n';
    }
    return true;
}

// ---------------------------------------------------------------- missing values

MissingView::MissingView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("MISSING VALUES"), parent) {
    setObjectName("missingView");
    auto* hint = new QLabel(tr("Left to right: the rows in table order. Coloured = missing values. The number is the missing share of the column."), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    reload();
}

void MissingView::reload() {
    std::vector<std::pair<std::string, std::string>> columns;
    for (const auto& c : dataset_.columns)
        if (columns.size() < kMissingColumns) columns.push_back({c.name, c.type});
    const bool all = columns.size() == dataset_.columns.size();
    auto out = std::make_shared<charts::MissingData>();
    const std::string rel = dataset_.relation;
    runQuery(
        QStringLiteral("Missing values %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::missingMatrix(conn, rel, columns, 100, ex));
            if (!all) out->info.method += "; the first " + std::to_string(columns.size()) + " columns";
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

void MissingView::paintChart(QPainter& p, const QRectF& area) {
    const double label = std::min(200.0, area.width() * 0.28);
    const QRectF plot = area.adjusted(label, 0, -64, 0);
    const double h = std::min(26.0, plot.height() / double(data_.columns.size())), w = plot.width() / double(data_.buckets);
    if (h < 14) {
        QFont f = p.font();
        f.setPixelSize(std::max(7, int(h) - 1));
        p.setFont(f);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
    const std::uint64_t rows = data_.info.rowsIn;
    for (std::size_t i = 0; i < data_.columns.size(); ++i) {
        const double y = plot.top() + double(i) * h;
        p.setPen(colors().text);
        drawLabel(p, QRectF(area.left(), y, label - 8, h), qs(data_.columns[i]));
        p.fillRect(QRectF(plot.left(), y + 1, plot.width(), h - 2), colors().elevated);
        for (int b = 0; b < data_.buckets; ++b) {
            const double share = data_.share[i * std::size_t(data_.buckets) + std::size_t(b)];
            const QRectF cell(plot.left() + b * w, y + 1, w + 0.5, h - 2);
            if (share > 0) p.fillRect(cell, look().sequential(0.35 + 0.65 * share));  // even a few missing values are visible
            const auto first = std::uint64_t(std::ceil(double(b) * double(rows) / data_.buckets)) + 1;
            const auto last = std::uint64_t(std::ceil(double(b + 1) * double(rows) / data_.buckets));
            hits_.push_back({cell, tr("%1\nrows %2 to %3: %4 missing").arg(qs(data_.columns[i]), count(first), count(last), percent(share))});
        }
        p.setPen(data_.total[i] > 0 ? colors().text : colors().muted);
        p.drawText(QRectF(plot.right() + 6, y, 58, h), Qt::AlignLeft | Qt::AlignVCenter, percent(data_.total[i]));
    }
}

bool MissingView::writeCsv(QTextStream& out) const {
    out << "column,missing_share";
    for (int b = 0; b < data_.buckets; ++b) out << ",block_" << (b + 1);
    out << '\n';
    for (std::size_t i = 0; i < data_.columns.size(); ++i) {
        out << csv(data_.columns[i]) << ',' << data_.total[i];
        for (int b = 0; b < data_.buckets; ++b) out << ',' << data_.share[i * std::size_t(data_.buckets) + std::size_t(b)];
        out << '\n';
    }
    return true;
}

// ---------------------------------------------------------------- small multiples

SmallMultiplesView::SmallMultiplesView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& value,
                                       const std::string& group, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("SMALL MULTIPLES"), parent) {
    setObjectName("smallMultiplesView");
    const auto roles = rolesOf(services_, dataset_);
    time_ = roles.time;
    const auto groups = groupColumns(roles);
    value_ = columnBox(tr("value:"), "multiplesValue", numericColumns(false), firstOr(roles.values, 0, value));
    group_ = columnBox(tr("one panel per:"), "multiplesGroup", groups, firstOr(groups, 0, group));
    auto* hint = new QLabel(time_.empty() ? tr("Share of the group's rows per value") : tr("Mean over time (%1)").arg(qs(time_)), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    reload();
}

QString SmallMultiplesView::title() const { return tr("%1, one panel per %2").arg(value_->currentText(), group_->currentText()); }

void SmallMultiplesView::reload() {
    auto out = std::make_shared<charts::SmallMultiplesData>();
    const std::string rel = dataset_.relation, value = columnOf(value_), group = columnOf(group_), time = time_;
    if (value.empty() || group.empty()) return;
    runQuery(
        QStringLiteral("Small multiples %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::smallMultiples(conn, rel, value, group, time, 12, 60, ex));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

void SmallMultiplesView::paintChart(QPainter& p, const QRectF& area) {
    const int n = int(data_.panels.size());
    const int columns = std::min(n, std::max(1, int(area.width() / 260)));
    const int lines = (n + columns - 1) / columns;
    const double w = area.width() / columns, h = area.height() / lines;
    const QString unit = data_.time ? QString() : QStringLiteral(" %");
    const auto value = [&](double y) { return number(data_.time ? y : 100 * y) + unit; };
    const auto xText = [&](double x) {
        if (!data_.time) return number(x);
        return QLocale().toString(QDateTime::fromSecsSinceEpoch(qint64(x), QTimeZone::UTC),
                                  data_.x1 - data_.x0 > 2 * 86400 ? QStringLiteral("yyyy-MM-dd") : QStringLiteral("MM-dd HH:mm"));
    };
    for (int k = 0; k < n; ++k) {
        const auto& panel = data_.panels[std::size_t(k)];
        const QRectF cell(area.left() + (k % columns) * w, area.top() + (k / columns) * h, w - 12, h - 6);
        p.setPen(colors().text);
        drawLabel(p, QRectF(cell.left(), cell.top(), cell.width(), 16), groupName(panel.group), Qt::AlignLeft | Qt::AlignVCenter);
        const QRectF plot = cell.adjusted(54, 20, 0, -18);
        if (plot.height() < 8) continue;
        p.setPen(QPen(colors().border, 1));
        p.drawLine(plot.bottomLeft(), plot.bottomRight());
        p.drawLine(plot.topLeft(), plot.topRight());
        p.setPen(colors().muted);  // the same axes in every panel
        drawLabel(p, QRectF(cell.left(), plot.top() - 2, 50, 14), value(data_.y1));
        drawLabel(p, QRectF(cell.left(), plot.bottom() - 12, 50, 14), value(data_.y0));
        drawLabel(p, QRectF(plot.left(), plot.bottom() + 2, plot.width() / 2, 14), xText(data_.x0), Qt::AlignLeft | Qt::AlignVCenter);
        drawLabel(p, QRectF(plot.center().x(), plot.bottom() + 2, plot.width() / 2, 14), xText(data_.x1));
        const std::size_t bins = panel.y.size();
        const double bw = plot.width() / double(bins);
        const auto yOf = [&](double y) { return plot.bottom() - (y - data_.y0) / (data_.y1 - data_.y0) * plot.height(); };
        QPainterPath line;
        bool open = false;
        for (std::size_t b = 0; b < bins; ++b) {
            const double y = panel.y[b], x = plot.left() + (double(b) + 0.5) * bw;
            if (!data_.time && y > 0) p.fillRect(QRectF(plot.left() + double(b) * bw, yOf(y), std::max(1.0, bw - 1), plot.bottom() - yOf(y)), look().mark());
            if (data_.time && !std::isnan(y)) {
                if (open) line.lineTo(x, yOf(y));
                else line.moveTo(x, yOf(y));
                const bool alone = !open && (b + 1 == bins || std::isnan(panel.y[b + 1]));
                if (alone) line.addEllipse(QPointF(x, yOf(y)), 1, 1);  // a single step between two gaps
            }
            open = data_.time && !std::isnan(y);
            const double from = data_.x0 + double(b) * (data_.x1 - data_.x0) / double(bins), to = from + (data_.x1 - data_.x0) / double(bins);
            hits_.push_back({QRectF(plot.left() + double(b) * bw, plot.top(), bw, plot.height()),
                             groupName(panel.group) + QStringLiteral("\n") + tr("%1 to %2: %3").arg(xText(from), xText(to), std::isnan(y) ? tr("no data") : value(y))});
        }
        if (data_.time) {
            p.setPen(QPen(look().mark(), look().lineWidth));
            p.setBrush(Qt::NoBrush);
            p.drawPath(line);
        }
    }
}

bool SmallMultiplesView::writeCsv(QTextStream& out) const {
    out << "group," << (data_.time ? "time_utc,mean" : "value_from,share_of_group") << '\n';
    for (const auto& panel : data_.panels)
        for (std::size_t b = 0; b < panel.y.size(); ++b) {
            if (std::isnan(panel.y[b])) continue;
            const double x = data_.x0 + double(b) * (data_.x1 - data_.x0) / double(panel.y.size());
            out << csv(panel.group) << ','
                << (data_.time ? QDateTime::fromSecsSinceEpoch(qint64(x), QTimeZone::UTC).toString(Qt::ISODate) : QString::number(x, 'g', 12)) << ','
                << QString::number(panel.y[b], 'g', 12) << '\n';
        }
    return true;
}

// ---------------------------------------------------------------- calendar heatmap

CalendarView::CalendarView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& value, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("CALENDAR"), parent) {
    setObjectName("calendarView");
    const auto roles = rolesOf(services_, dataset_);
    time_ = roles.time;
    value_ = columnBox(tr("show:"), "calendarValue", numericColumns(false), value, tr("number of rows"));
    for (int i = 1; i < value_->count(); ++i) value_->setItemText(i, tr("mean of %1").arg(value_->itemText(i)));
    auto* hint = new QLabel(tr("One square per day (%1, UTC). Darker = higher. Empty = no rows that day.").arg(qs(time_)), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    reload();
}

QString CalendarView::title() const {
    const QString v = value_->currentData().toString();
    return v.isEmpty() ? tr("Rows per day") : tr("Mean of %1 per day").arg(v);
}

void CalendarView::reload() {
    auto out = std::make_shared<charts::CalendarData>();
    const std::string rel = dataset_.relation, value = columnOf(value_), time = time_;
    if (time.empty()) return;
    runQuery(
        QStringLiteral("Calendar %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::calendarHeatmap(conn, rel, time, value, ex));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

namespace {
constexpr qint64 kJulianDayOfEpoch = 2440588;                               // QDate::toJulianDay() of 1970-01-01
int mondayFirst(std::int64_t day) { return int(((day + 3) % 7 + 7) % 7); }  // 1970-01-01 was a Thursday
}  // namespace

void CalendarView::paintChart(QPainter& p, const QRectF& area) {
    const std::int64_t last = data_.firstDay + std::int64_t(data_.value.size()) - 1;
    const int y0 = QDate::fromJulianDay(data_.firstDay + kJulianDayOfEpoch).year(), y1 = QDate::fromJulianDay(last + kJulianDayOfEpoch).year();
    const int years = y1 - y0 + 1;
    const double left = 34, legend = 22;
    const double cell = std::clamp(std::min((area.width() - left) / 54.0, (area.height() - legend) / (years * 10.0)), 6.0, 24.0);
    const double block = cell * 10;
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int y = y0; y <= y1; ++y) {
        const double top = area.top() + (y - y0) * block + cell * 1.6;
        p.setPen(colors().text);
        p.drawText(QRectF(area.left(), top - cell * 1.6, 60, cell * 1.5), Qt::AlignLeft | Qt::AlignVCenter, QString::number(y));
        const std::int64_t jan1 = QDate(y, 1, 1).toJulianDay() - kJulianDayOfEpoch;
        const int lead = mondayFirst(jan1);
        p.setPen(colors().muted);
        for (int d : {0, 2, 4})
            p.drawText(QRectF(area.left(), top + d * cell, left - 4, cell), Qt::AlignRight | Qt::AlignVCenter, QLocale().dayName(d + 1, QLocale::ShortFormat));
        const int days = int(QDate(y, 1, 1).daysInYear());
        for (int k = 0; k < days; ++k) {
            const std::int64_t day = jan1 + k;
            const int week = (k + lead) / 7, row = (k + lead) % 7;
            const QRectF r(area.left() + left + week * cell, top + row * cell, cell - 1, cell - 1);
            const QDate date = QDate::fromJulianDay(day + kJulianDayOfEpoch);
            if (date.day() == 1 && cell >= 8) {  // the month name above the week it starts in
                p.setPen(colors().muted);
                p.drawText(QRectF(r.left(), top - cell, cell * 4, cell), Qt::AlignLeft | Qt::AlignBottom, QLocale().monthName(date.month(), QLocale::ShortFormat));
            }
            const std::int64_t i = day - data_.firstDay;
            if (i < 0 || i >= std::int64_t(data_.value.size())) continue;  // before the first or after the last day of the data
            const double v = data_.value[std::size_t(i)];
            const std::uint64_t n = data_.rows[std::size_t(i)];
            const double t = data_.hi > data_.lo ? (v - data_.lo) / (data_.hi - data_.lo) : 1.0;
            p.fillRect(r, n == 0 || std::isnan(v) ? colors().elevated : look().sequential(0.15 + 0.85 * t));
            hits_.push_back({r, tr("%1\n%2: %3\n%4 rows")
                                    .arg(QLocale().toString(date, QLocale::LongFormat), data_.counts ? tr("rows") : value_->currentText(),
                                         std::isnan(v) ? tr("no value") : number(v), count(n))});
        }
    }
    p.setPen(colors().muted);
    p.drawText(QRectF(area.left(), area.bottom() - legend + 4, area.width(), 16), Qt::AlignRight | Qt::AlignVCenter,
               tr("lightest %1  to  darkest %2").arg(number(data_.lo), number(data_.hi)));
}

bool CalendarView::writeCsv(QTextStream& out) const {
    out << "date_utc," << (data_.counts ? "rows" : "mean") << ",rows\n";
    for (std::size_t i = 0; i < data_.value.size(); ++i) {
        if (data_.rows[i] == 0) continue;
        out << QDate::fromJulianDay(data_.firstDay + qint64(i) + kJulianDayOfEpoch).toString(Qt::ISODate) << ','
            << (std::isnan(data_.value[i]) ? QString() : QString::number(data_.value[i], 'g', 12)) << ',' << data_.rows[i] << '\n';
    }
    return true;
}

// ---------------------------------------------------------------- polar chart

PolarView::PolarView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& angle, QWidget* parent)
    : PaintedChart(std::move(services), selection, dataset, tr("POLAR"), parent) {
    setObjectName("polarView");
    const auto roles = rolesOf(services_, dataset_);
    angle_ = columnBox(tr("angle (degrees):"), "polarAngle", numericColumns(false), firstOr(angleColumns(roles), 0, angle));
    auto* hint = new QLabel(tr("North is up, clockwise. The length of a wedge is the share of the rows in that direction."), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    reload();
}

QString PolarView::title() const { return tr("Directions of %1").arg(angle_->currentText()); }

void PolarView::reload() {
    auto out = std::make_shared<charts::PolarData>();
    const std::string rel = dataset_.relation, angle = columnOf(angle_);
    if (angle.empty()) return;
    runQuery(
        QStringLiteral("Polar %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::polarRose(conn, rel, angle, 36, ex));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            refresh(data_.info);
        });
}

void PolarView::paintChart(QPainter& p, const QRectF& area) {
    const double outer = std::max(20.0, std::min(area.width(), area.height()) / 2 - 22);
    center_ = area.center();
    const double width = 360.0 / data_.sectors;
    const double topShare = double(*std::max_element(data_.counts.begin(), data_.counts.end())) / double(data_.used);
    // rings at round shares; the outer one is the largest wedge or the last ring, whichever is bigger
    const auto rings = ticks(0, topShare * 100, 3);
    const double ringMax = rings.empty() ? topShare * 100 : std::max(rings.back(), topShare * 100);
    radius_ = outer * topShare * 100 / ringMax;
    p.setBrush(Qt::NoBrush);
    for (double r : rings) {
        if (r <= 0) continue;
        const double rr = outer * r / ringMax;
        p.setPen(QPen(colors().border, 1));
        if (look().grid) p.drawEllipse(center_, rr, rr);
        p.setPen(colors().muted);
        p.drawText(QRectF(center_.x() + 3, center_.y() - rr - 14, 60, 14), Qt::AlignLeft | Qt::AlignVCenter, number(r) + QStringLiteral(" %"));
    }
    p.setPen(QPen(colors().border, 1));
    p.drawLine(center_ - QPointF(outer, 0), center_ + QPointF(outer, 0));
    p.drawLine(center_ - QPointF(0, outer), center_ + QPointF(0, outer));
    p.setPen(colors().text);
    const struct {
        const char* name;
        double dx, dy;
    } compass[] = {{"N", 0, -1}, {"E", 1, 0}, {"S", 0, 1}, {"W", -1, 0}};
    for (const auto& c : compass)
        p.drawText(QRectF(center_.x() + c.dx * (outer + 11) - 10, center_.y() + c.dy * (outer + 11) - 8, 20, 16), Qt::AlignCenter, tr(c.name));
    p.setPen(QPen(look().background, 1));
    p.setBrush(look().mark());
    for (int s = 0; s < data_.sectors; ++s) {
        const double share = double(data_.counts[std::size_t(s)]) / double(data_.used);
        if (share <= 0) continue;
        const double r = outer * share * 100 / ringMax, from = s * width;
        QPainterPath wedge;
        wedge.moveTo(center_);
        wedge.arcTo(QRectF(center_.x() - r, center_.y() - r, 2 * r, 2 * r), 90 - from, -width);  // Qt counts counter-clockwise from 3 o'clock
        wedge.closeSubpath();
        p.drawPath(wedge);
    }
}

QString PolarView::tooltipAt(const QPointF& pos) const {
    if (!hasData() || radius_ <= 0) return {};
    const QPointF d = pos - center_;
    const double dist = std::hypot(d.x(), d.y());
    if (dist < 1e-9) return {};
    double deg = std::atan2(d.x(), -d.y()) * 180.0 / 3.14159265358979323846;  // from north, clockwise
    if (deg < 0) deg += 360;
    const double width = 360.0 / data_.sectors;
    const int s = std::min(data_.sectors - 1, int(deg / width));
    const double share = double(data_.counts[std::size_t(s)]) / double(data_.used);
    const double top = double(*std::max_element(data_.counts.begin(), data_.counts.end())) / double(data_.used);
    if (dist > radius_ * share / top) return {};
    return tr("%1° to %2°\n%3 rows (%4)").arg(number(s * width), number((s + 1) * width), count(data_.counts[std::size_t(s)]), percent(share));
}

bool PolarView::writeCsv(QTextStream& out) const {
    out << "from_degrees,to_degrees,rows,share\n";
    const double width = 360.0 / data_.sectors;
    for (int s = 0; s < data_.sectors; ++s)
        out << QString::number(s * width, 'g', 6) << ',' << QString::number((s + 1) * width, 'g', 6) << ',' << data_.counts[std::size_t(s)] << ','
            << QString::number(double(data_.counts[std::size_t(s)]) / double(data_.used), 'g', 8) << '\n';
    return true;
}

}  // namespace eda::ui
