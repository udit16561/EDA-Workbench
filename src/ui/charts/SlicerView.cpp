#include "ui/charts/SlicerView.h"

#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QTextStream>
#include <QTimeZone>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace charts = data::charts;

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }
constexpr int kSteps = 1000;  // slider resolution
}  // namespace

SlicerView::SlicerView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& column, QWidget* parent)
    : ChartView(std::move(services), selection, dataset, tr("SLICER"), parent), column_(column) {
    setObjectName(QStringLiteral("slicerView"));
    // a slicer has no marks to style or explain: only Export (its values) and Maximise stay in the header
    for (const char* name : {"chartStyle", "chartExplain"})
        if (auto* b = findChild<QToolButton*>(QLatin1String(name))) b->hide();
    if (column_.empty() && !dataset_.columns.empty()) {
        column_ = dataset_.columns.front().name;
        for (const auto& c : dataset_.columns)
            if (c.type == "VARCHAR") {
                column_ = c.name;
                break;
            }
    }
    columnBox_ = new QComboBox(this);
    columnBox_->setObjectName(QStringLiteral("slicer.column"));
    columnBox_->setAccessibleName(tr("Slicer column"));
    for (const auto& c : dataset_.columns) columnBox_->addItem(qs(c.name), qs(c.name));
    columnBox_->setCurrentIndex(std::max(0, columnBox_->findData(qs(column_))));
    connect(columnBox_, &QComboBox::currentIndexChanged, this, [this] { setColumn(columnBox_->currentData().toString().toStdString()); });
    controls()->addWidget(new QLabel(tr("Filter the page by:"), this));
    controls()->addWidget(columnBox_);
    auto* reset = new QPushButton(tr("Reset"), this);
    reset->setObjectName(QStringLiteral("slicer.reset"));
    reset->setProperty("ghost", true);
    reset->setToolTip(tr("Remove this slicer's filter (the other filters stay)"));
    connect(reset, &QPushButton::clicked, this, [this] {
        if (!selection_) return;
        if (values_.kind == charts::SlicerValues::Kind::Names) selection_->setValues(dataset_.id, column_, {}, {});
        else selection_->setColumnRange(dataset_.id, column_, std::nullopt);
    });
    controls()->addWidget(reset);

    auto* body = new QWidget(this);
    pages_ = new QStackedWidget(body);
    auto* listPage = new QWidget(pages_);
    auto* lv = new QVBoxLayout(listPage);
    lv->setContentsMargins(0, 0, 0, 0);
    lv->setSpacing(theme::space::xs);
    search_ = new QLineEdit(listPage);
    search_->setObjectName(QStringLiteral("slicer.search"));
    search_->setPlaceholderText(tr("Search values"));
    search_->setClearButtonEnabled(true);
    search_->setAccessibleName(tr("Search the slicer's values"));
    list_ = new QListWidget(listPage);
    list_->setObjectName(QStringLiteral("slicer.list"));
    list_->setAccessibleName(tr("Values: tick the ones to keep"));
    lv->addWidget(search_);
    lv->addWidget(list_, 1);
    connect(search_, &QLineEdit::textChanged, this, [this](const QString& t) {
        for (int i = 0; i < list_->count(); ++i) list_->item(i)->setHidden(!t.isEmpty() && !list_->item(i)->data(Qt::UserRole).toString().contains(t, Qt::CaseInsensitive));
    });
    connect(list_, &QListWidget::itemChanged, this, [this] {
        if (!syncing_) applyList();
    });

    auto* rangePage = new QWidget(pages_);
    auto* rv = new QVBoxLayout(rangePage);
    rv->setContentsMargins(0, 0, 0, 0);
    rv->setSpacing(theme::space::s);
    rangeLabel_ = new QLabel(rangePage);
    rangeLabel_->setObjectName(QStringLiteral("slicer.rangeLabel"));
    auto slider = [&](const char* name, const QString& label) {
        auto* row = new QHBoxLayout;
        auto* l = new QLabel(label, rangePage);
        auto* s = new QSlider(Qt::Horizontal, rangePage);
        s->setObjectName(QString::fromLatin1(name));
        s->setRange(0, kSteps);
        s->setAccessibleName(label);
        l->setBuddy(s);
        row->addWidget(l);
        row->addWidget(s, 1);
        rv->addLayout(row);
        connect(s, &QSlider::valueChanged, this, [this, s] {
            if (syncing_) return;
            if (from_->value() > to_->value()) {  // the handles never cross
                const QSignalBlocker b1(from_), b2(to_);
                if (s == from_) to_->setValue(from_->value());
                else from_->setValue(to_->value());
            }
            rangeLabel_->setText(tr("%1 to %2").arg(fmt(sliderValue(from_)), fmt(sliderValue(to_))));
            rangeTimer_->start();
        });
        return s;
    };
    rv->addWidget(rangeLabel_);
    from_ = slider("slicer.from", tr("&From"));
    to_ = slider("slicer.to", tr("&To"));
    rv->addStretch(1);
    rangeTimer_ = new QTimer(this);
    rangeTimer_->setSingleShot(true);
    rangeTimer_->setInterval(150);  // dragging does not query every pixel
    connect(rangeTimer_, &QTimer::timeout, this, &SlicerView::applyRange);

    pages_->addWidget(listPage);
    pages_->addWidget(rangePage);
    auto* bl = new QVBoxLayout(body);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->addWidget(pages_);
    setContent(body);
    if (selection_) connect(selection_, &SelectionModel::changed, this, &SlicerView::syncFromSelection);
    reload();
}

QString SlicerView::title() const { return tr("Slicer: %1").arg(qs(column_)); }

void SlicerView::setColumn(const std::string& column) {
    if (column == column_) return;
    column_ = column;
    {
        const QSignalBlocker b(columnBox_);
        columnBox_->setCurrentIndex(std::max(0, columnBox_->findData(qs(column_))));
    }
    reload();
    emit columnChanged();
}

void SlicerView::reload() {
    auto out = std::make_shared<charts::SlicerValues>();
    const auto info = dataset_;
    const auto col = column_;
    runQuery(
        QStringLiteral("Slicer %1").arg(qs(dataset_.name)),
        [=](data::Connection& conn, const data::ExecuteOptions& ex) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, charts::slicerValues(conn, info, col, 500, ex));
            return Status::ok();
        },
        [this, out] {
            values_ = *out;
            fill();
        });
}

void SlicerView::fill() {
    syncing_ = true;
    const bool names = values_.kind == charts::SlicerValues::Kind::Names;
    pages_->setCurrentIndex(names ? 0 : 1);
    list_->clear();
    const QLocale loc;
    for (std::size_t i = 0; i < values_.values.size(); ++i) {
        const QString v = qs(values_.values[i]);
        auto* item = new QListWidgetItem(tr("%1  (%2)").arg(v, loc.toString(qulonglong(values_.counts[i]))), list_);
        item->setData(Qt::UserRole, v);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
    }
    charts::SamplingInfo info;
    info.pointsOut = names ? values_.values.size() : 2;
    info.reduced = values_.more;
    const QLocale num;
    info.method = (names ? values_.more ? tr("the %1 most frequent values").arg(num.toString(qulonglong(values_.values.size())))
                         : values_.values.size() == 1 ? tr("1 value")
                                                      : tr("%1 values").arg(num.toString(qulonglong(values_.values.size())))
                         : tr("%1 to %2").arg(fmt(values_.lo), fmt(values_.hi)))
                      .toStdString();
    setBadge(info);
    syncing_ = false;
    syncFromSelection();
}

void SlicerView::syncFromSelection() {
    if (!selection_) return;
    syncing_ = true;
    const bool mine = selection_->datasetId() == dataset_.id;
    if (values_.kind == charts::SlicerValues::Kind::Names) {
        const auto picked = mine ? selection_->picked(column_, {}) : std::vector<std::string>{};
        for (int i = 0; i < list_->count(); ++i) {
            const std::string v = list_->item(i)->data(Qt::UserRole).toString().toStdString();
            list_->item(i)->setCheckState(std::find(picked.begin(), picked.end(), v) != picked.end() ? Qt::Checked : Qt::Unchecked);
        }
    } else {
        const auto r = mine ? selection_->range(column_) : std::nullopt;
        const double span = values_.hi - values_.lo;
        auto pos = [&](double v) { return span > 0 ? static_cast<int>(std::lround((v - values_.lo) / span * kSteps)) : 0; };
        from_->setValue(r ? std::clamp(pos(r->lo), 0, kSteps) : 0);
        to_->setValue(r ? std::clamp(pos(r->hi), 0, kSteps) : kSteps);
        rangeLabel_->setText(r ? tr("%1 to %2").arg(fmt(r->lo), fmt(r->hi)) : tr("All: %1 to %2").arg(fmt(values_.lo), fmt(values_.hi)));
    }
    syncing_ = false;
}

void SlicerView::applyList() {
    if (!selection_) return;
    std::vector<std::string> picked;
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->checkState() == Qt::Checked) picked.push_back(list_->item(i)->data(Qt::UserRole).toString().toStdString());
    selection_->setValues(dataset_.id, column_, {}, std::move(picked));
}

void SlicerView::applyRange() {
    if (!selection_) return;
    if (from_->value() == 0 && to_->value() == kSteps) {
        selection_->setColumnRange(dataset_.id, column_, std::nullopt);
        return;
    }
    charts::Range r;
    r.time = values_.kind == charts::SlicerValues::Kind::Time;
    r.lo = sliderValue(from_);
    r.hi = sliderValue(to_);
    selection_->setColumnRange(dataset_.id, column_, r);
}

void SlicerView::setRange(double lo, double hi) {
    if (!selection_ || values_.kind == charts::SlicerValues::Kind::Names) return;
    charts::Range r;  // exactly these values; the handles move to the nearest step
    r.time = values_.kind == charts::SlicerValues::Kind::Time;
    r.lo = std::min(lo, hi);
    r.hi = std::max(lo, hi);
    rangeTimer_->stop();
    selection_->setColumnRange(dataset_.id, column_, r);
}

double SlicerView::sliderValue(const QSlider* s) const {
    if (s->value() >= kSteps) return values_.hi;  // the ends are exact
    if (s->value() <= 0) return values_.lo;
    return values_.lo + (values_.hi - values_.lo) * s->value() / kSteps;
}

QString SlicerView::fmt(double v) const {
    if (values_.kind == charts::SlicerValues::Kind::Time)
        return QDateTime::fromSecsSinceEpoch(static_cast<qint64>(std::floor(v)), QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    return QLocale().toString(v, 'g', 6);
}

bool SlicerView::writeCsv(QTextStream& out) const {
    if (values_.kind == charts::SlicerValues::Kind::Names) {
        out << "value,rows\n";
        for (std::size_t i = 0; i < values_.values.size(); ++i)
            out << '"' << qs(values_.values[i]).replace('"', QStringLiteral("\"\"")) << "\"," << values_.counts[i] << '\n';
    } else {
        out << "from,to\n" << sliderValue(from_) << ',' << sliderValue(to_) << '\n';
    }
    return true;
}

}  // namespace eda::ui
