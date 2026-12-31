#include "ui/HeaderCards.h"

#include <QHelpEvent>
#include <QLocale>
#include <QPainter>
#include <QToolTip>

#include <algorithm>

#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
constexpr int kHistogram = 24;
QString qs(const std::string& s) { return QString::fromStdString(s); }
}  // namespace

HeaderCards::HeaderCards(QWidget* parent) : QHeaderView(Qt::Horizontal, parent) {
    setObjectName("headerCards");
    setSectionsClickable(true);
    setHighlightSections(true);
    setMinimumHeight(cardHeight());
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] {
        setMinimumHeight(cardHeight());
        updateGeometry();
        viewport()->update();
    });
}

void HeaderCards::setProfiles(std::optional<data::ColumnProfiles> profiles) {
    profiles_ = std::move(profiles);
    viewport()->update();
}

const data::ColumnProfile* HeaderCards::profile(int logicalIndex) const {
    if (!profiles_ || logicalIndex < 0 || logicalIndex >= int(profiles_->columns.size())) return nullptr;
    return &profiles_->columns[std::size_t(logicalIndex)];
}

// The column name, the line below it and the small histogram.
int HeaderCards::cardHeight() const {
    QFont name = theme::uiFont(), small = name;
    name.setBold(true);
    small.setPixelSize(theme::sizes().tiny);
    return 2 * theme::space::xs + QFontMetrics(name).height() + QFontMetrics(small).height() + 3 + kHistogram;
}

QSize HeaderCards::sectionSizeFromContents(int logicalIndex) const {
    QSize s = QHeaderView::sectionSizeFromContents(logicalIndex);
    s.setHeight(cardHeight());
    return s;
}

void HeaderCards::paintSection(QPainter* p, const QRect& rect, int logicalIndex) const {
    const auto& t = theme::colors(isDarkTheme());
    p->save();
    p->fillRect(rect, t.elevated);
    p->setPen(t.border);
    p->drawLine(rect.topRight(), rect.bottomRight());
    p->drawLine(rect.bottomLeft(), rect.bottomRight());
    const QRect inner = rect.adjusted(theme::space::s, theme::space::xs, -theme::space::s, -theme::space::xs);

    const QString name = model() ? model()->headerData(logicalIndex, orientation(), Qt::DisplayRole).toString() : QString();
    QFont f = font();
    f.setBold(true);
    p->setFont(f);
    p->setPen(t.text);
    const QFontMetrics fm(f);
    p->drawText(QRect(inner.left(), inner.top(), inner.width(), fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                fm.elidedText(name, Qt::ElideRight, inner.width()));

    const auto* prof = profile(logicalIndex);
    QFont small = font();
    small.setPixelSize(theme::sizes().tiny);
    p->setFont(small);
    const QFontMetrics sm(small);
    const int y2 = inner.top() + fm.height() + 1;
    const QString meta = typeLine(logicalIndex);
    p->setPen(prof && prof->nullShare > 0.2 ? t.warningText : t.muted);
    p->drawText(QRect(inner.left(), y2, inner.width(), sm.height()), Qt::AlignLeft | Qt::AlignVCenter, sm.elidedText(meta, Qt::ElideRight, inner.width()));

    if (prof && !prof->histogram.empty()) {
        const QRect h(inner.left(), y2 + sm.height() + 2, inner.width(), inner.bottom() - (y2 + sm.height() + 2));
        const auto peak = *std::max_element(prof->histogram.begin(), prof->histogram.end());
        const int n = int(prof->histogram.size());
        const double bw = double(h.width()) / n;
        for (int i = 0; peak > 0 && i < n; ++i) {
            const double v = double(prof->histogram[std::size_t(i)]) / double(peak);
            const int bh = std::max(v > 0 ? 1 : 0, int(v * h.height()));
            p->fillRect(QRectF(h.left() + i * bw, h.bottom() - bh + 1, std::max(1.0, bw - 1), bh), t.primary);
        }
    }
    p->restore();
}

void HeaderCards::setTextColumns(std::set<std::string> names) {
    textColumns_ = std::move(names);
    viewport()->update();
}

QString HeaderCards::typeLine(int logicalIndex) const {
    const auto* prof = profile(logicalIndex);
    if (!prof) return {};
    QString meta = isTextColumn(prof->name) ? tr("free text") : friendlyColumnType(prof->type);
    meta += QStringLiteral(" · ") + QLocale().toString(prof->nullShare * 100.0, 'f', prof->nullShare > 0 && prof->nullShare < 0.001 ? 2 : 1) + tr(" % missing");
    return meta;
}

QString friendlyColumnType(const std::string& t) {
    if (t.rfind("TIMESTAMP", 0) == 0) return HeaderCards::tr("date-time");
    if (t == "DATE") return HeaderCards::tr("date");
    if (t == "TIME") return HeaderCards::tr("time");
    if (t == "INTERVAL") return HeaderCards::tr("duration");
    if (t == "BOOLEAN") return HeaderCards::tr("yes/no");
    if (t == "VARCHAR") return HeaderCards::tr("text");
    if (t.find("INT") != std::string::npos) return HeaderCards::tr("whole number");
    if (t == "DOUBLE" || t == "FLOAT" || t == "REAL" || t.rfind("DECIMAL", 0) == 0) return HeaderCards::tr("number");
    return QString::fromStdString(t).toLower();
}

bool HeaderCards::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        const auto* prof = profile(logicalIndexAt(he->pos()));
        if (prof) {
            QString tip = QStringLiteral("<b>%1</b> (%2)<br>").arg(qs(prof->name).toHtmlEscaped(), qs(prof->type)) +
                          tr("Missing: %1 of %2 rows").arg(QLocale().toString(qulonglong(prof->nulls)), QLocale().toString(qulonglong(profiles_->rows)));
            if (!prof->min.empty()) tip += QStringLiteral("<br>") + tr("Range: %1 … %2").arg(qs(prof->min), qs(prof->max));
            // v1.5 Z2: an approximate count says so, with its 95 % range
            if (prof->distinctExact)
                tip += QStringLiteral("<br>") + tr("Distinct values: %1").arg(QLocale().toString(qulonglong(prof->distinct)));
            else if (!profiles_->distinctOfAllRows)
                tip += QStringLiteral("<br>") + tr("Distinct values in the sample: ≈ %1 (all rows are being counted)").arg(QLocale().toString(qulonglong(prof->distinct)));
            else
                tip += QStringLiteral("<br>") + tr("Distinct values: ≈ %1 (95 %: %2 – %3, estimated over all rows)")
                                                    .arg(QLocale().toString(qulonglong(prof->distinct)), QLocale().toString(qulonglong(prof->distinctLo)),
                                                         QLocale().toString(qulonglong(prof->distinctHi)));
            if (isTextColumn(prof->name))
                tip += QStringLiteral("<br>") + tr("Marked as free text: used for grouping and labelling (right-click to change)");
            else if (prof->looksLikeText)
                tip += QStringLiteral("<br>") + tr("Looks like free text (about %1 words per value). Right-click → Treat as free text to use it for grouping and labelling.")
                                                    .arg(QLocale().toString(prof->avgWords, 'f', 0));
            if (profiles_->sampled)
                tip += QStringLiteral("<br><i>") +
                       (profiles_->distinctOfAllRows ? tr("Histogram from a sample of %1 rows; missing values, range and distinct values from all rows")
                                                     : tr("Histogram from a sample of %1 rows; missing values and range from all rows"))
                           .arg(QLocale().toString(qulonglong(profiles_->sampledRows))) +
                       QStringLiteral("</i>");
            QToolTip::showText(he->globalPos(), tip, this);
            return true;
        }
    }
    return QHeaderView::event(e);
}

}  // namespace eda::ui
