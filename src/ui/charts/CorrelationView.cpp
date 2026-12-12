#include "ui/charts/CorrelationView.h"
#include "core/SafeText.h"

#include <QFontInfo>
#include <QLabel>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QTextStream>
#include <QToolTip>

#include <cmath>

#include "ui/Theme.h"
#include "ui/charts/ChartStyle.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
constexpr int kMaxColumns = 24;
}

class HeatmapWidget : public QWidget {
public:
    explicit HeatmapWidget(CorrelationView* owner) : QWidget(owner), owner_(owner) {
        setObjectName("corrHeatmap");
        setMouseTracking(true);
        setMinimumSize(320, 280);
    }
    const data::charts::CorrelationData* data = nullptr;

    QRect gridRect() const {
        const int n = data ? int(data->columns.size()) : 0;
        const int label = 140;
        const int side = std::max(1, std::min(width() - label - 8, height() - label - 8));
        const int cell = n ? std::max(6, side / n) : 1;
        return QRect(label, 8, cell * n, cell * n);
    }
    std::pair<int, int> cellAt(const QPoint& p) const {
        const int n = data ? int(data->columns.size()) : 0;
        const QRect g = gridRect();
        if (!n || !g.contains(p)) return {-1, -1};
        const int cell = g.width() / n;
        return {(p.y() - g.top()) / cell, (p.x() - g.left()) / cell};
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const plotstyle::Look& look = owner_->look();
        const auto& t = look.tokens;
        QPainter p(this);
        p.fillRect(rect(), look.background);
        if (!data || data->columns.empty()) return;
        const int n = int(data->columns.size());
        const QRect g = gridRect();
        const int cell = g.width() / n;
        QFont f = look.axisFont;
        f.setPixelSize(std::clamp(cell / 3, 8, std::max(8, QFontInfo(look.axisFont).pixelSize() + 1)));
        p.setFont(f);
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                const double r = data->r[std::size_t(i * n + j)];
                const QRect c(g.left() + j * cell, g.top() + i * cell, cell - 1, cell - 1);
                p.fillRect(c, std::isnan(r) ? t.elevated : look.diverging(r));
                if (cell >= 28 && !std::isnan(r)) {
                    p.setPen(std::abs(r) > 0.6 ? t.bg : t.text);
                    p.drawText(c, Qt::AlignCenter, QString::number(r, 'f', 2));
                }
            }
            p.setPen(t.muted);
            const QString name = QString::fromStdString(data->columns[std::size_t(i)]);
            p.drawText(QRect(0, g.top() + i * cell, g.left() - 6, cell), Qt::AlignRight | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(name, Qt::ElideRight, g.left() - 8));
            p.save();
            p.translate(g.left() + i * cell + cell / 2, g.bottom() + 6);
            p.rotate(45);
            p.drawText(0, 0, p.fontMetrics().elidedText(name, Qt::ElideRight, 120));
            p.restore();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const auto [i, j] = cellAt(e->position().toPoint());
        if (i < 0 || !data) return QToolTip::hideText();
        const int n = int(data->columns.size());
        QToolTip::showText(e->globalPosition().toPoint(),
                           QStringLiteral("%1 × %2: r = %3").arg(QString::fromStdString(data->columns[std::size_t(i)]),
                                                                 QString::fromStdString(data->columns[std::size_t(j)]))
                               .arg(data->r[std::size_t(i * n + j)], 0, 'f', 3),
                           this);
    }
    void mousePressEvent(QMouseEvent* e) override {
        const auto [i, j] = cellAt(e->position().toPoint());
        if (i >= 0) owner_->activateCell(i, j);
    }

private:
    CorrelationView* owner_;
};

CorrelationView::CorrelationView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent)
    : ChartView(std::move(services), selection, dataset, tr("CORRELATION"), parent) {
    setObjectName("correlationView");
    auto* hint = new QLabel(tr("Pearson r; blue = negative, orange = positive. Click a cell: open its scatter."), this);
    hint->setObjectName("sectionHeader");
    controls()->addWidget(hint);
    heat_ = new HeatmapWidget(this);
    heat_->data = &data_;
    setContent(heat_);
    reload();
}

void CorrelationView::reload() {
    auto cols = numericColumns(false);
    if (int(cols.size()) > kMaxColumns) cols.resize(kMaxColumns);
    auto out = std::make_shared<data::charts::CorrelationData>();
    const std::string rel = dataset_.relation;
    runQuery(
        QStringLiteral("Correlation %1").arg(QString::fromStdString(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, data::charts::correlation(conn, rel, cols, 200000, {}, ex));
            return Status::ok();
        },
        [this, out] {
            data_ = *out;
            setBadge(data_.info);
            heat_->update();
        });
}

void CorrelationView::activateCell(int i, int j) {
    const int n = int(data_.columns.size());
    if (i < 0 || j < 0 || i >= n || j >= n) return;
    emit openScatter(QString::fromStdString(data_.columns[std::size_t(j)]), QString::fromStdString(data_.columns[std::size_t(i)]));
}

bool CorrelationView::writeCsv(QTextStream& out) const {
    const std::size_t n = data_.columns.size();
    out << "column";
    for (const auto& c : data_.columns) out << ',' << QString::fromStdString(eda::csvText(c));
    out << '\n';
    for (std::size_t i = 0; i < n; ++i) {
        out << QString::fromStdString(eda::csvText(data_.columns[i]));
        for (std::size_t j = 0; j < n; ++j) out << ',' << data_.r[i * n + j];
        out << '\n';
    }
    return true;
}

}  // namespace eda::ui
