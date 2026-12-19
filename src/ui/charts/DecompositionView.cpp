#include "ui/charts/DecompositionView.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

#include "ui/theme/Tokens.h"

namespace eda::ui {
namespace {

class Panels : public QWidget {
public:
    Panels(QStringList categories, data::charts::Decomposition d, plotstyle::Look look, QWidget* parent)
        : QWidget(parent), cats_(std::move(categories)), d_(std::move(d)), look_(std::move(look)) {
        setObjectName("decompositionPanels");
        setMinimumHeight(fontMetrics().height() * 24);
        setAccessibleName(tr("Trend, seasonal and remainder panels"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto& tk = look_.tokens;
        p.fillRect(rect(), look_.background.alpha() ? look_.background : tk.surface);
        const QFontMetricsF fm(font());
        const struct {
            QString name;
            const std::vector<double>* v;
        } panels[] = {{tr("Trend (centred moving average over one season)"), &d_.trend},
                      {tr("Seasonal (the average pattern of one season of %1 points)").arg(d_.period), &d_.seasonal},
                      {tr("Remainder (what trend and season do not explain)"), &d_.remainder}};
        const double labelW = 64, bottom = fm.height() + 6;
        const double h = (height() - bottom) / 3.0;
        const std::size_t n = d_.trend.size();
        if (n < 2) return;
        const auto x = [&](std::size_t i) { return labelW + (width() - labelW - 12) * double(i) / double(n - 1); };
        for (int k = 0; k < 3; ++k) {
            const QRectF r(labelW, k * h + fm.height() + 4, width() - labelW - 12, h - fm.height() - 12);
            p.setPen(tk.text);
            p.drawText(QRectF(labelW, k * h, r.width(), fm.height()), Qt::AlignLeft | Qt::AlignVCenter, panels[k].name);
            double lo = std::numeric_limits<double>::infinity(), hi = -lo;
            for (double v : *panels[k].v)
                if (!std::isnan(v)) lo = std::min(lo, v), hi = std::max(hi, v);
            if (!std::isfinite(lo)) continue;
            if (k > 0) lo = std::min(lo, 0.0), hi = std::max(hi, 0.0);
            if (!(hi > lo)) hi = lo + 1;
            const auto y = [&](double v) { return r.bottom() - (v - lo) / (hi - lo) * r.height(); };
            p.setPen(QPen(tk.border, 1));
            p.drawRect(r);
            if (k > 0) p.drawLine(QPointF(r.left(), y(0)), QPointF(r.right(), y(0)));
            p.setPen(tk.muted);
            const QLocale loc;
            p.drawText(QRectF(0, r.top() - fm.height() / 2, labelW - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter, loc.toString(hi, 'g', 4));
            p.drawText(QRectF(0, r.bottom() - fm.height() / 2, labelW - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter, loc.toString(lo, 'g', 4));
            QPainterPath path;
            bool started = false;
            for (std::size_t i = 0; i < n; ++i) {
                const double v = (*panels[k].v)[i];
                if (std::isnan(v)) {
                    started = false;
                    continue;
                }
                if (!started) path.moveTo(x(i), y(v));
                else path.lineTo(x(i), y(v));
                started = true;
            }
            p.setPen(QPen(k == 2 ? tk.muted : look_.series(0), look_.lineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
        }
        p.setPen(tk.muted);
        if (!cats_.isEmpty()) {
            p.drawText(QRectF(labelW, height() - bottom, 200, bottom), Qt::AlignLeft | Qt::AlignVCenter, cats_.front());
            p.drawText(QRectF(width() - 212, height() - bottom, 200, bottom), Qt::AlignRight | Qt::AlignVCenter, cats_.back());
        }
    }

private:
    QStringList cats_;
    data::charts::Decomposition d_;
    plotstyle::Look look_;
};

}  // namespace

DecompositionDialog::DecompositionDialog(const QString& title, const QStringList& categories, data::charts::Decomposition d,
                                         const plotstyle::Look& look, QWidget* parent)
    : QDialog(parent) {
    setObjectName("decomposition");
    setWindowTitle(title);
    auto* l = new QVBoxLayout(this);
    l->setSpacing(theme::space::s);
    auto* note = new QLabel(tr("Classical additive decomposition: value = trend + seasonal + remainder. Gaps are filled by straight lines "
                               "first. It describes the past; it is not a forecast."),
                            this);
    note->setObjectName("muted");
    note->setWordWrap(true);
    l->addWidget(note);
    l->addWidget(new Panels(categories, std::move(d), look, this), 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    l->addWidget(buttons);
    resize(fontMetrics().averageCharWidth() * 100, fontMetrics().height() * 32);
}

}  // namespace eda::ui
