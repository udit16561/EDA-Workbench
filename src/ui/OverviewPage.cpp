#include "ui/EmptyState.h"
#include "ui/OverviewPage.h"

#include "ui/AuditPanel.h"

#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QToolTip>
#include <QVBoxLayout>

#include "ui/JobController.h"
#include "ui/Theme.h"
#include "ui/theme/Motion.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
constexpr int kCell = 10, kGap = 2, kTileMin = 300;
QString qs(const std::string& s) { return QString::fromStdString(s); }
}  // namespace

// ---------------------------------------------------------------- CompletenessStrip

CompletenessStrip::CompletenessStrip(QWidget* parent) : QWidget(parent) {
    setObjectName("completenessStrip");
    setMouseTracking(true);
}

void CompletenessStrip::setData(std::vector<std::string> columns, std::vector<double> completeness) {
    columns_ = std::move(columns);
    values_ = std::move(completeness);
    updateGeometry();
    update();
}

QSize CompletenessStrip::sizeHint() const {
    const int perRow = std::max(1, (width() > 0 ? width() : 360) / (kCell + kGap));
    const int rows = std::max(1, (int(values_.size()) + perRow - 1) / perRow);
    return {360, rows * (kCell + kGap)};
}

int CompletenessStrip::cellAt(const QPoint& p) const {
    const int perRow = std::max(1, width() / (kCell + kGap));
    const int i = (p.y() / (kCell + kGap)) * perRow + p.x() / (kCell + kGap);
    return i >= 0 && i < int(values_.size()) ? i : -1;
}

void CompletenessStrip::paintEvent(QPaintEvent*) {
    const auto& t = theme::colors(isDarkTheme());
    QPainter p(this);
    const int perRow = std::max(1, width() / (kCell + kGap));
    for (int i = 0; i < int(values_.size()); ++i) {
        const double v = std::clamp(values_[std::size_t(i)], 0.0, 1.0);
        // empty → surface/border, full → primary: one hue, lightness carries the value
        QColor c = QColor::fromRgbF(float(t.primary.redF() * v + t.border.redF() * (1 - v)),
                                    float(t.primary.greenF() * v + t.border.greenF() * (1 - v)),
                                    float(t.primary.blueF() * v + t.border.blueF() * (1 - v)));
        p.fillRect(QRect((i % perRow) * (kCell + kGap), (i / perRow) * (kCell + kGap), kCell, kCell), c);
    }
}

bool CompletenessStrip::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        const int i = cellAt(he->pos());
        if (i >= 0) {
            QToolTip::showText(he->globalPos(), tr("%1: %2 % filled").arg(qs(columns_[std::size_t(i)])).arg(values_[std::size_t(i)] * 100.0, 0, 'f', 1), this);
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QWidget::event(e);
}

// ---------------------------------------------------------------- OverviewPage

OverviewPage::OverviewPage(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    setObjectName("overviewPage");
    auto* title = new QLabel(tr("Overview"), this);
    title->setObjectName("pageTitle");
    empty_ = new EmptyState("layout-dashboard", tr("No datasets yet. Each dataset you import gets a tile here."), this);
    empty_->setObjectName("overviewEmpty");
    empty_->setAction(tr("Try sample dataset"));
    connect(empty_, &EmptyState::actionTriggered, this, &OverviewPage::sampleRequested);
    auto* host = new QWidget(this);
    auto* hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(theme::space::m);
    audit_ = new AuditPanel(host);  // the current dataset's audit, above the tiles
    hostLayout->addWidget(audit_);
    auto* gridHost = new QWidget(host);
    grid_ = new QGridLayout(gridHost);
    grid_->setContentsMargins(0, 0, 0, 0);
    grid_->setSpacing(theme::space::m);
    hostLayout->addWidget(gridHost);
    hostLayout->addStretch(1);
    auto* scroll = new QScrollArea(this);
    scroll_ = scroll;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(host);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(theme::space::l, theme::space::m, theme::space::l, theme::space::m);
    layout->setSpacing(theme::space::m);
    layout->addWidget(title);
    layout->addWidget(empty_, 1);
    layout->addWidget(scroll, 1);
    scroll->hide();
}

QFrame* OverviewPage::tile(int datasetId) const {
    const auto it = tiles_.find(datasetId);
    return it == tiles_.end() ? nullptr : it->second.frame;
}

void OverviewPage::addDataset(const data::DatasetInfo& info) {
    if (tiles_.count(info.id)) return;
    Tile t;
    t.frame = new QFrame(this);
    t.frame->setObjectName("card");
    t.frame->setProperty("datasetId", info.id);
    t.frame->setMinimumWidth(kTileMin);
    t.frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);  // never squeezed below its content
    auto* l = new QVBoxLayout(t.frame);
    l->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
    auto* name = new QLabel(qs(info.name), t.frame);
    name->setObjectName("sectionHeader");
    l->addWidget(name);
    t.skeleton = new motion::Skeleton(4, t.frame);
    l->addWidget(t.skeleton);
    l->addStretch(1);
    tiles_[info.id] = t;
    relayout();

    ++pending_;
    auto db = services_.database;
    auto result = std::make_shared<std::optional<data::DatasetOverview>>();
    QPointer<OverviewPage> self(this);
    services_.jobs->submit(
        tr("Overview of %1").arg(qs(info.name)), JobLane::Interactive,
        [db, info, result](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Overview";
            EDA_ASSIGN_OR_RETURN(data::DatasetOverview ov, data::datasetOverview(conn, info, ex));
            *result = std::move(ov);
            return Status::ok();
        },
        [self, info, result](const JobSnapshot& snap) {
            if (!self) return;
            --self->pending_;
            if (snap.state == JobState::Completed && *result) self->fill(info.id, info, **result);
        });
}

void OverviewPage::fill(int id, const data::DatasetInfo& info, const data::DatasetOverview& ov) {
    const auto it = tiles_.find(id);
    if (it == tiles_.end()) return;
    QFrame* f = it->second.frame;
    delete it->second.skeleton;
    it->second.skeleton = nullptr;
    auto* l = static_cast<QVBoxLayout*>(f->layout());
    while (l->count() > 1) delete l->takeAt(1);  // keep the name label

    auto* numbers = new QGridLayout;
    auto addNumber = [&](int col, const QString& caption, const QString& value, const char* objectName) {
        auto* v = new QLabel(value, f);
        v->setObjectName("bigNumber");
        v->setProperty("metric", objectName);
        auto* c = new QLabel(caption, f);
        c->setObjectName("sectionHeader");
        numbers->addWidget(v, 0, col);
        numbers->addWidget(c, 1, col);
    };
    const QLocale loc;
    addNumber(0, tr("ROWS"), loc.toString(qulonglong(ov.rows)), "rows");
    addNumber(1, tr("COLUMNS"), QString::number(ov.columns.size()), "columns");
    addNumber(2, tr("FILLED"), loc.toString(ov.overallCompleteness * 100.0, 'f', 1) + QStringLiteral(" %"), "completeness");
    l->addLayout(numbers);

    auto* span = new QLabel(ov.timeColumn.empty() ? tr("No time column")
                                                  : tr("%1: %2 → %3").arg(qs(ov.timeColumn), qs(ov.timeMin), qs(ov.timeMax)),
                            f);
    span->setObjectName("overviewSpan");
    l->addWidget(span);

    std::uint64_t issues = 0;
    for (const auto& i : info.conversionIssues) issues += i.count;
    auto* issueLabel = new QLabel(issues ? (issues == 1 ? tr("1 value could not be converted at import (see Problems)") : tr("%1 values could not be converted at import (see Problems)").arg(loc.toString(qulonglong(issues))))
                                         : tr("No conversion issues at import"),
                                  f);
    issueLabel->setObjectName("overviewIssues");
    issueLabel->setProperty("severity", issues ? "warning" : "success");
    l->addWidget(issueLabel);

    auto* strip = new CompletenessStrip(f);
    strip->setData(ov.columns, ov.completeness);
    strip->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* stripCaption = new QLabel(tr("COMPLETENESS PER COLUMN"), f);
    stripCaption->setObjectName("sectionHeader");
    l->addWidget(stripCaption);
    l->addWidget(strip);

    auto* sugg = new QPushButton(tr("See data checks"), f);
    sugg->setObjectName("overviewSuggestions");
    sugg->setProperty("ghost", true);
    connect(sugg, &QPushButton::clicked, this, [this, id] { emit openChecks(id); });
    l->addWidget(sugg, 0, Qt::AlignLeft);

    auto* open = new QPushButton(tr("Open in Data"), f);
    open->setObjectName("overviewOpen");
    connect(open, &QPushButton::clicked, this, [this, id] { emit openDataset(id); });
    l->addWidget(open, 0, Qt::AlignLeft);
    l->addStretch(1);
    // re-polish so the severity colour from the style sheet applies
    issueLabel->style()->unpolish(issueLabel);
    issueLabel->style()->polish(issueLabel);
    motion::fadeIn(f, theme::motion::normal);
}

void OverviewPage::removeDataset(int id) {
    const auto it = tiles_.find(id);
    if (it == tiles_.end()) return;
    delete it->second.frame;
    tiles_.erase(it);
    relayout();
}

void OverviewPage::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const int width = scroll_ ? scroll_->viewport()->width() : this->width();
    const int cols = std::max(1, (width + theme::space::m) / (kTileMin + theme::space::m));
    if (cols != columns_) relayout();
}

void OverviewPage::relayout() {
    const int width = scroll_ ? scroll_->viewport()->width() : this->width();
    columns_ = std::max(1, (width + theme::space::m) / (kTileMin + theme::space::m));
    while (grid_->count() > 0) grid_->takeAt(0);
    for (int c = 0; c < 8; ++c) grid_->setColumnStretch(c, c < columns_ ? 1 : 0);
    int i = 0;
    for (auto& [id, t] : tiles_) {
        // bento: the first tile is twice as wide when at least three columns fit
        if (i == 0 && columns_ >= 3) {
            grid_->addWidget(t.frame, 0, 0, 1, 2);
            i = 2;
        } else {
            grid_->addWidget(t.frame, i / columns_, i % columns_);
            ++i;
        }
    }
    grid_->setRowStretch((i + columns_ - 1) / columns_ + 1, 1);
    empty_->setVisible(tiles_.empty());
    scroll_->setVisible(!tiles_.empty());
}

}  // namespace eda::ui
