#include "ui/AnomaliesView.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "data/transform/Pca.h"
#include "ui/EmptyState.h"
#include "ui/JobController.h"
#include "ui/charts/ChartStyle.h"

namespace eda::ui {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString value(double v) { return std::abs(v) >= 1000 ? QLocale().toString(v, 'f', 0) : QLocale().toString(v, 'g', 4); }

bool hasColumn(const data::DatasetInfo& ds, const std::string& name) {
    return std::any_of(ds.columns.begin(), ds.columns.end(), [&](const data::ColumnInfo& c) { return c.name == name; });
}

constexpr std::size_t kMaxColumns = 50;
constexpr std::size_t kTopRows = 20;

}  // namespace

AnomaliesView::AnomaliesView(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    setObjectName("discoverAnomalies");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    lay->addWidget(stack_);
    auto* empty = new QWidget(stack_);
    auto* el = new QVBoxLayout(empty);
    el->addStretch(1);
    empty_ = new EmptyState(QStringLiteral("activity"),
                            tr("Find rows that are unusual, without labels: each row gets a score and the most unusual are flagged, with the "
                               "columns that make them unusual."),
                            empty);
    empty_->setObjectName("discoverAnomaliesEmpty");
    empty_->setAction(tr("Find unusual rows…"));
    connect(empty_, &EmptyState::actionTriggered, this, &AnomaliesView::findRequested);
    el->addWidget(empty_);
    auto* sample = new QPushButton(tr("Try with a sample"), empty);
    sample->setObjectName("discoverAnomaliesSample");
    sample->setProperty("ghost", true);
    sample->setToolTip(tr("Loads the built-in Customers sample and opens Find unusual rows for it"));
    connect(sample, &QPushButton::clicked, this, &AnomaliesView::trySampleRequested);
    el->addWidget(sample, 0, Qt::AlignHCenter);
    el->addStretch(2);
    stack_->addWidget(empty);
    setDataset(std::nullopt);
}

AnomaliesView::~AnomaliesView() {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
}

// Made when a dataset with anomaly scores is first shown (a theme switch restyles every widget).
void AnomaliesView::ensureCard() {
    if (title_) return;
    auto* card = new QWidget(stack_);
    auto* cl = new QVBoxLayout(card);
    auto* head = new QHBoxLayout;
    title_ = new QLabel(card);
    title_->setObjectName("sectionHeader");
    head->addWidget(title_, 1);
    auto* again = new QPushButton(tr("Find unusual rows again…"), card);
    again->setObjectName("discoverAnomaliesAgain");
    again->setProperty("ghost", true);
    again->setToolTip(tr("Other columns, method or share: makes a new dataset version from the current one"));
    connect(again, &QPushButton::clicked, this, &AnomaliesView::findRequested);
    head->addWidget(again);
    tile_ = new QPushButton(tr("Add to dashboard"), card);
    tile_->setObjectName("discoverAnomaliesTile");
    tile_->setProperty("ghost", true);
    tile_->setToolTip(tr("Adds a tile with the share of flagged rows to the dashboard of this dataset (Explore > Dashboard)"));
    connect(tile_, &QPushButton::clicked, this, [this] {
        if (ready_) emit dashboardTileRequested(tileSpec(), tr("Unusual rows found in Discover"));
    });
    head->addWidget(tile_);
    highlight_ = new QPushButton(tr("Show on charts"), card);
    highlight_->setObjectName("discoverAnomaliesHighlight");
    highlight_->setToolTip(tr("Selects the flagged rows: every chart highlights them and the grid lists them (Clear selection ends it)"));
    connect(highlight_, &QPushButton::clicked, this, [this] {
        if (dataset_) emit highlightRequested(dataset_->id);
    });
    head->addWidget(highlight_);
    showRows_ = new QPushButton(tr("Show rows"), card);
    showRows_->setObjectName("discoverAnomaliesRows");
    showRows_->setToolTip(tr("The grid lists only the flagged rows"));
    connect(showRows_, &QPushButton::clicked, this, &AnomaliesView::showRowsRequested);
    head->addWidget(showRows_);
    cl->addLayout(head);
    summary_ = new QLabel(card);
    summary_->setObjectName("discoverAnomaliesSummary");
    summary_->setWordWrap(true);
    cl->addWidget(summary_);
    auto* hint = new QLabel(tr("The most unusual rows, the highest score first. Why: the values furthest from the median, in robust standard "
                               "deviations (sd)."),
                            card);
    hint->setWordWrap(true);
    cl->addWidget(hint);
    table_ = new QTableWidget(card);
    table_->setObjectName("discoverAnomaliesTable");
    table_->setAccessibleName(tr("Most unusual rows"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->verticalHeader()->setVisible(false);
    table_->horizontalHeader()->setStretchLastSection(true);
    cl->addWidget(table_, 1);
    stack_->addWidget(card);
}

void AnomaliesView::rememberColumns(int datasetId, const std::vector<std::string>& columns) { columns_[datasetId] = columns; }

std::vector<std::string> AnomaliesView::columnsFor(const data::DatasetInfo& ds) const {
    std::vector<std::string> out;
    if (const auto it = columns_.find(ds.id); it != columns_.end()) {
        for (const auto& c : it->second)
            if (hasColumn(ds, c)) out.push_back(c);
        if (!out.empty()) return out;
    }
    const auto roles = rolesOf(services_, ds);  // a dataset made earlier: its measures
    for (const auto& c : ds.columns) {
        if (out.size() >= kMaxColumns) break;
        if (c.name == "anomaly_score" || c.name.rfind("cluster", 0) == 0 || !data::transform::isPcaColumnType(c.type)) continue;
        if (roles.of(c.name) == data::rules::ColumnRole::Measure) out.push_back(c.name);
    }
    return out;
}

QString AnomaliesView::summary() const { return summary_ ? summary_->text() : QString(); }

data::charts::GallerySpec AnomaliesView::tileSpec() const {
    data::charts::GallerySpec spec;
    spec.kind = data::charts::GalleryKind::Donut;
    spec.x = "is_anomaly";
    spec.agg = "count";
    spec.sort = "name";
    return spec;
}

void AnomaliesView::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = ready_ = false;
    dataset_ = dataset;
    const bool scored = dataset_ && hasColumn(*dataset_, "anomaly_score") && hasColumn(*dataset_, "is_anomaly");
    empty_->button()->setEnabled(dataset_.has_value());
    empty_->button()->setToolTip(dataset_ ? QString() : tr("Open or import a dataset first, or try a sample"));
    if (scored) ensureCard();
    stack_->setCurrentIndex(scored ? 1 : 0);
    if (scored) load();
}

void AnomaliesView::load() {
    title_->setText(tr("Unusual rows of %1").arg(qs(dataset_->name)));
    summary_->setText(tr("Finding the most unusual rows…"));
    table_->clear();
    table_->setRowCount(0);
    for (auto* b : {showRows_, highlight_, tile_}) b->setEnabled(false);
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    auto out = std::make_shared<analytics::AnomalyProfile>();
    job_ = services_.jobs->submit(
        tr("Unusual rows of %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db = services_.database, ds = *dataset_, columns = columnsFor(*dataset_), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, analytics::profileAnomalies(conn, ds, columns, kTopRows, ex));
            return Status::ok();
        },
        [self = QPointer<AnomaliesView>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->setText(tr("The unusual rows could not be listed: %1").arg(qs(snap.error)));
                return;
            }
            self->profile_ = std::move(*out);
            self->ready_ = true;
            self->showProfile();
        });
}

void AnomaliesView::showProfile() {
    const auto& p = profile_;
    const double share = p.scored ? 100.0 * double(p.flagged) / double(p.scored) : 0.0;
    QString text = tr("%1 of %2 scored rows are flagged as unusual (%3).").arg(number(p.flagged), number(p.scored), QLocale().toString(share, 'f', 1) + QStringLiteral(" %"));
    if (p.scored < p.rows) text += QLatin1Char(' ') + tr("%1 rows have no score (a missing value in a scored column).").arg(number(p.rows - p.scored));
    summary_->setText(text);
    const QStringList heads{tr("Row"), tr("Score"), tr("Flagged"), tr("Why it is unusual")};
    table_->setColumnCount(int(heads.size()));
    table_->setHorizontalHeaderLabels(heads);
    table_->setRowCount(int(p.top.size()));
    for (int r = 0; r < int(p.top.size()); ++r) {
        const auto& row = p.top[std::size_t(r)];
        auto* id = new QTableWidgetItem(number(row.rowid + 1));
        id->setToolTip(tr("Row %1 of the dataset, as in the grid").arg(number(row.rowid + 1)));
        table_->setItem(r, 0, id);
        table_->setItem(r, 1, new QTableWidgetItem(value(row.score)));
        table_->setItem(r, 2, new QTableWidgetItem(row.flagged ? tr("Yes") : tr("No")));
        QStringList why;
        for (const auto& reason : row.reasons)
            why << tr("%1 = %2 (%3 sd %4)")
                       .arg(qs(reason.column), value(reason.value), QLocale().toString(std::abs(reason.z), 'f', 1),
                            reason.z >= 0 ? tr("above") : tr("below"));
        auto* reasons = new QTableWidgetItem(why.join(QStringLiteral("; ")));
        reasons->setToolTip(why.join(QLatin1Char('\n')));  // the whole text when the column cuts it
        table_->setItem(r, 3, reasons);
    }
    table_->resizeColumnsToContents();
    for (auto* b : {showRows_, highlight_, tile_}) b->setEnabled(p.flagged > 0);
}

}  // namespace eda::ui
