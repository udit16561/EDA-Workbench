#include "ui/DiscoverPage.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "assistant/Assistant.h"
#include "data/transform/Pca.h"
#include "ui/AnomaliesView.h"
#include "ui/EmptyState.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/JobController.h"
#include "ui/MapView.h"
#include "ui/TextView.h"
#include "ui/TextHealthView.h"
#include "ui/LogsView.h"
#include "ui/charts/ChartStyle.h"
#include "ui/charts/GalleryChart.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString percent(double share) { return QLocale().toString(100 * share, 'f', 1) + QLatin1Char('%'); }
// 43,490 rather than 4.349e+04; small values with four significant digits
QString value(double v) { return std::abs(v) >= 1000 ? QLocale().toString(v, 'f', 0) : QLocale().toString(v, 'g', 4); }

bool hasColumn(const data::DatasetInfo& ds, const std::string& name) {
    return std::any_of(ds.columns.begin(), ds.columns.end(), [&](const data::ColumnInfo& c) { return c.name == name; });
}

// HDBSCAN (AI pack) calls the rows that fit no cluster "noise": not a cluster, but shown with them.
bool isNoise(const std::string& label) { return label == "noise"; }

constexpr std::size_t kMaxProfileColumns = 12;

}  // namespace

DiscoverPage::DiscoverPage(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection) {
    setObjectName("discoverPage");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
}

// The page is made when it is first shown, or when a dataset with Discover columns arrives: until then
// it is one empty widget, so a theme switch (every widget restyled) stays within its budget.
void DiscoverPage::build() {
    if (tabs_) return;
    tabs_ = new QTabWidget(this);
    tabs_->setObjectName("discoverTabs");
    tabs_->setDocumentMode(true);
    tabs_->addTab(buildClustersTab(), tr("Clusters"));
    anomalies_ = new AnomaliesView(services_, tabs_);
    tabs_->addTab(anomalies_, tr("Anomalies"));
    map_ = new MapView(services_, selection_, tabs_);
    tabs_->addTab(map_, tr("Map"));
    textHealth_ = new TextHealthView(services_, tabs_);  // v1.4 S2: before the Text tab, whose tools fix what it finds
    tabs_->addTab(textHealth_, tr("Text health"));
    text_ = new TextView(services_, selection_, tabs_);
    tabs_->addTab(text_, tr("Text"));
    logs_ = new LogsView(services_, selection_, tabs_);
    tabs_->addTab(logs_, tr("Logs"));
    layout()->addWidget(tabs_);
    emit viewsBuilt();
    apply();
}

void DiscoverPage::showEvent(QShowEvent* e) {
    build();
    QWidget::showEvent(e);
}

DiscoverPage::~DiscoverPage() {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
}

QWidget* DiscoverPage::buildClustersTab() {
    clustersStack_ = new QStackedWidget(this);
    clustersStack_->setObjectName("discoverClustersStack");

    // ---- empty: one primary action, and a way in without data of one's own
    auto* empty = new QWidget(clustersStack_);
    auto* el = new QVBoxLayout(empty);
    el->addStretch(1);
    clustersEmpty_ = new EmptyState(QStringLiteral("search"),
                                    tr("Find groups of rows that are alike, without labels. Every row gets its group as a new column, for "
                                       "charts, the dashboard, tests and models."),
                                    empty);
    clustersEmpty_->setObjectName("discoverClustersEmpty");
    clustersEmpty_->setAction(tr("Find clusters…"));
    connect(clustersEmpty_, &EmptyState::actionTriggered, this, &DiscoverPage::findClustersRequested);
    el->addWidget(clustersEmpty_);
    sampleLink_ = new QPushButton(tr("Try with a sample"), empty);
    sampleLink_->setObjectName("discoverTrySample");
    sampleLink_->setProperty("ghost", true);
    sampleLink_->setToolTip(tr("Loads the built-in Customers sample and opens Find clusters for it"));
    connect(sampleLink_, &QPushButton::clicked, this, &DiscoverPage::trySampleRequested);
    el->addWidget(sampleLink_, 0, Qt::AlignHCenter);
    el->addStretch(2);
    clustersStack_->addWidget(empty);

    return clustersStack_;
}

// The profile card is made when a dataset with clusters is first shown: until then the page stays
// small, which keeps a theme switch (every widget restyled) within its budget.
void DiscoverPage::ensureCard() {
    if (title_) return;
    auto* card = new QWidget(clustersStack_);
    auto* cl = new QVBoxLayout(card);
    auto* head = new QHBoxLayout;
    title_ = new QLabel(card);
    title_->setObjectName("sectionHeader");
    head->addWidget(title_, 1);
    again_ = new QPushButton(tr("Find clusters again…"), card);
    again_->setObjectName("discoverClustersAgain");
    again_->setProperty("ghost", true);
    again_->setToolTip(tr("Other columns, method or number of clusters: makes a new dataset version from the current one"));
    connect(again_, &QPushButton::clicked, this, &DiscoverPage::findClustersRequested);
    head->addWidget(again_);
    tile_ = new QPushButton(tr("Add to dashboard"), card);
    tile_->setObjectName("discoverAddTile");
    tile_->setProperty("ghost", true);
    tile_->setToolTip(tr("Adds a tile with the cluster profile to the dashboard of this dataset (Explore > Dashboard)"));
    connect(tile_, &QPushButton::clicked, this, [this] {
        if (ready_) emit dashboardTileRequested(tileSpec(), tr("Clusters found in Discover"));
    });
    head->addWidget(tile_);
    // Explain (local Assistant, A3 grounding): only the profile numbers, cited under the text.
    explain_ = new QPushButton(tr("Explain clusters"), card);
    explain_->setObjectName("discoverExplain");
    head->addWidget(explain_);
    connect(explain_, &QPushButton::clicked, this, &DiscoverPage::explainClusters);
    cl->addLayout(head);
    summary_ = new QLabel(card);
    summary_->setObjectName("discoverClustersSummary");
    summary_->setWordWrap(true);
    cl->addWidget(summary_);
    if (!services_.assistant) {  // the reason in words, not only in the tooltip
        explain_->setEnabled(false);
        icons::set(explain_, QStringLiteral("lock"));
        explain_->setToolTip(tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                                            : services_.assistantLockedReason)));
        explainLocked_ = new QLabel(tr("Explain clusters needs the Assistant (Help > Install Assistant…)."), card);
        explainLocked_->setObjectName("muted");
        cl->addWidget(explainLocked_);
    } else {
        explain_->setToolTip(tr("A plain-language explanation from the Assistant, using only the numbers of this profile"));
    }
    explanation_ = new QLabel(card);
    explanation_->setObjectName("discoverExplanation");
    explanation_->setWordWrap(true);
    explanation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cl->addWidget(explanation_);
    cited_ = new QLabel(card);
    cited_->setObjectName("muted");
    cited_->setWordWrap(true);
    cl->addWidget(cited_);
    auto* body = new QHBoxLayout;
    cl->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    body->addLayout(left, 1);
    auto* hint = new QLabel(tr("Average of each column per cluster. Colour: how far it is from the average of all rows, in standard deviations "
                               "(blue below, red above); the three columns that set a cluster apart most are in bold."),
                            card);
    hint->setWordWrap(true);
    left->addWidget(hint);
    table_ = new QTableWidget(card);
    table_->setObjectName("discoverProfileTable");
    table_->setAccessibleName(tr("Cluster profile"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    left->addWidget(table_, 1);
    radarBox_ = new QVBoxLayout;
    body->addLayout(radarBox_, 1);  // the radar keeps room for its header (min. width below)
    clearExplanation();
    clustersStack_->addWidget(card);
}

void DiscoverPage::rememberClusterColumns(int datasetId, const std::vector<std::string>& columns) { clusterColumns_[datasetId] = columns; }

std::vector<std::string> DiscoverPage::profileColumns(const data::DatasetInfo& ds) const {
    std::vector<std::string> out;
    if (const auto it = clusterColumns_.find(ds.id); it != clusterColumns_.end()) {
        for (const auto& c : it->second)
            if (hasColumn(ds, c) && out.size() < kMaxProfileColumns) out.push_back(c);
        if (!out.empty()) return out;
    }
    const auto roles = rolesOf(services_, ds);  // a dataset made earlier: its measures
    for (const auto& c : ds.columns) {
        if (out.size() >= kMaxProfileColumns) break;
        if (c.name.rfind("cluster", 0) == 0 || !data::transform::isPcaColumnType(c.type)) continue;
        if (roles.of(c.name) == data::rules::ColumnRole::Measure) out.push_back(c.name);
    }
    return out;
}

void DiscoverPage::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = ready_ = false;
    dataset_ = dataset;
    const bool discovered =
        dataset_ && (hasColumn(*dataset_, "cluster") || hasColumn(*dataset_, "anomaly_score") || !MapView::mapColumns(*dataset_).first.empty());
    if (discovered) build();  // the card's numbers are computed now, also while the page is hidden
    if (tabs_) apply();
}

void DiscoverPage::apply() {
    clearExplanation();
    const bool clustered = dataset_ && hasColumn(*dataset_, "cluster");
    clustersEmpty_->button()->setEnabled(dataset_.has_value());
    clustersEmpty_->button()->setToolTip(dataset_ ? QString() : tr("Open or import a dataset first, or try a sample"));
    if (clustered) ensureCard();
    clustersStack_->setCurrentIndex(clustered ? 1 : 0);
    anomalies_->setDataset(dataset_);
    map_->setDataset(dataset_);
    text_->setDataset(dataset_);
    textHealth_->setDataset(dataset_);
    logs_->setDataset(dataset_);
    if (clustered) loadProfile();
}

QString DiscoverPage::profileSummary() const { return summary_ ? summary_->text() : QString(); }

void DiscoverPage::clearExplanation() {
    if (!table_) return;  // no card yet (or still being made)
    explanation_->clear();
    explanation_->hide();
    cited_->clear();
    cited_->hide();
    if (services_.assistant) explain_->setEnabled(ready_ && !profile_.clusters.empty());
    tile_->setEnabled(ready_ && !profile_.clusters.empty());
}

data::charts::GallerySpec DiscoverPage::tileSpec() const {
    data::charts::GallerySpec spec;
    spec.x = "cluster";
    spec.sort = "name";
    spec.topN = 12;
    if (profile_.columns.size() >= 3) {
        spec.kind = data::charts::GalleryKind::Radar;
        spec.agg = "avg";
        for (const auto& c : profile_.columns) spec.measures.push_back(c.name);
    } else {
        spec.kind = data::charts::GalleryKind::Column;
        spec.agg = "count";
    }
    return spec;
}

void DiscoverPage::explainClusters() {
    if (!ready_ || !dataset_ || !services_.assistant || !services_.jobs) return;
    const QJsonObject facts = assistant::clusterFacts(profile_, dataset_->name);
    explain_->setEnabled(false);
    cited_->hide();
    explanation_->setText(tr("The Assistant is explaining the clusters…"));
    explanation_->setProperty("state", QVariant());
    explanation_->show();
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    services_.jobs->submit(
        tr("Explain the clusters of %1").arg(qs(dataset_->name)), JobLane::Assistant,
        [backend = services_.assistant, facts, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::explainClusters(*backend, facts, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self = QPointer<DiscoverPage>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;  // another dataset is shown now
            self->explain_->setEnabled(true);
            if (snap.state == JobState::Cancelled) {
                self->clearExplanation();
                return;
            }
            if (snap.state != JobState::Completed || !*out) {
                self->explanation_->setText(tr("The Assistant could not answer: %1").arg(qs(snap.error)));
                return;
            }
            const auto& e = **out;
            if (!e.shown) {  // A3: never show an answer whose numbers are not in the profile
                self->explanation_->setText(tr("Could not explain these clusters from the profile's numbers."));
                self->explanation_->setProperty("state", "rejected");
                return;
            }
            self->explanation_->setText(qs(e.text));
            QStringList c;
            for (const auto& x : e.cited) c << (x.value.empty() ? qs(x.field) : qs(x.field) + QStringLiteral(" = ") + qs(x.value));
            if (!c.isEmpty()) {
                self->cited_->setText(tr("From the profile: %1").arg(c.join(QStringLiteral(" · "))));
                self->cited_->show();
            }
        });
}

void DiscoverPage::loadProfile() {
    clearExplanation();
    title_->setText(tr("Clusters of %1").arg(qs(dataset_->name)));
    summary_->setText(tr("Computing the profile…"));
    table_->clear();
    table_->setRowCount(0);
    if (radar_) {
        radar_->deleteLater();
        radar_ = nullptr;
    }
    const auto columns = profileColumns(*dataset_);
    if (columns.empty()) {
        summary_->setText(tr("No number columns to describe the clusters with."));
        return;
    }
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    auto out = std::make_shared<analytics::ClusterProfile>();
    job_ = services_.jobs->submit(
        tr("Cluster profile of %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db = services_.database, ds = *dataset_, columns, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, analytics::profileClusters(conn, ds, columns, "cluster", ex));
            return Status::ok();
        },
        [self = QPointer<DiscoverPage>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->setText(tr("The profile could not be computed: %1").arg(qs(snap.error)));
                return;
            }
            self->profile_ = std::move(*out);
            self->ready_ = true;
            self->showProfile();
            self->clearExplanation();
        });
}

void DiscoverPage::showProfile() {
    const auto& p = profile_;
    const int n = int(p.columns.size());
    table_->clear();
    table_->setRowCount(int(p.clusters.size()));
    table_->setColumnCount(n + 2);
    QStringList heads{tr("Rows"), tr("Share")}, rows;
    for (const auto& c : p.columns) heads << qs(c.name);
    table_->setHorizontalHeaderLabels(heads);
    for (int r = 0; r < int(p.clusters.size()); ++r) {
        const auto& c = p.clusters[std::size_t(r)];
        rows << (isNoise(c.label) ? tr("Noise") : tr("Cluster %1").arg(qs(c.label)));
        table_->setItem(r, 0, new QTableWidgetItem(number(c.size)));
        table_->setItem(r, 1, new QTableWidgetItem(percent(c.share)));
        for (int j = 0; j < n; ++j) {
            const double z = c.diff[std::size_t(j)];
            auto* item = new QTableWidgetItem(value(c.mean[std::size_t(j)]));
            item->setTextAlignment(Qt::AlignCenter);
            const QColor back = chartstyle::diverging(std::clamp(z / 2, -1.0, 1.0));
            item->setBackground(back);
            item->setForeground(qGray(back.rgb()) > 128 ? QColor(Qt::black) : QColor(Qt::white));
            if (std::find(c.distinguishing.begin(), c.distinguishing.end(), std::size_t(j)) != c.distinguishing.end()) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
            }
            item->setToolTip((p.medianApprox ? tr("Median ≈ %1 (±0.5 percentile points); %2 standard deviations from the average of all rows (%3)")
                                             : tr("Median %1; %2 standard deviations from the average of all rows (%3)"))
                                 .arg(value(c.median[std::size_t(j)]), QLocale().toString(z, 'f', 2), value(p.columns[std::size_t(j)].mean)));
            table_->setItem(r, j + 2, item);
        }
    }
    table_->setVerticalHeaderLabels(rows);
    table_->resizeColumnsToContents();

    QStringList apart;
    for (const auto& c : p.clusters) {
        QStringList names;
        for (std::size_t j : c.distinguishing)
            names << QStringLiteral("%1 %2").arg(qs(p.columns[j].name), c.diff[j] > 0 ? tr("higher") : tr("lower"));
        if (!names.isEmpty())
            apart << (isNoise(c.label) ? tr("noise: %1") : tr("cluster %1: %2").arg(qs(c.label))).arg(names.join(QStringLiteral(", ")));
    }
    const auto noise = std::find_if(p.clusters.begin(), p.clusters.end(), [](const auto& c) { return isNoise(c.label); });
    const std::size_t found = p.clusters.size() - (noise != p.clusters.end() ? 1 : 0);
    QString text = tr("%1 clusters over %2 rows.").arg(found).arg(number(p.rows - p.unassigned));
    if (noise != p.clusters.end()) text += QLatin1Char(' ') + tr("%1 rows fit no cluster (noise).").arg(number(noise->size));
    if (p.unassigned) text += QLatin1Char(' ') + tr("%1 rows have no cluster (a missing value in a clustered column).").arg(number(p.unassigned));
    if (!apart.isEmpty()) text += QLatin1Char(' ') + tr("What sets them apart: %1.").arg(apart.join(QStringLiteral("; ")));
    summary_->setText(text);

    // The radar: one shape per cluster over the columns (each axis from the lowest to the highest cluster).
    if (n >= 3 && dataset_) {
        data::charts::GallerySpec spec;
        spec.kind = data::charts::GalleryKind::Radar;
        spec.x = "cluster";
        data::charts::GalleryTable t;
        for (const auto& c : p.clusters) t.categories.push_back(c.label);
        for (int j = 0; j < n; ++j) {
            t.series.push_back(p.columns[std::size_t(j)].name);
            spec.measures.push_back(p.columns[std::size_t(j)].name);
            std::vector<double> v;
            for (const auto& c : p.clusters) v.push_back(c.diff[std::size_t(j)]);
            t.values.push_back(std::move(v));
        }
        t.info = {p.rows, std::uint64_t(n) * p.clusters.size(), true, tr("averages").toStdString()};
        radar_ = new GalleryChart(services_, selection_, *dataset_, spec, std::move(t), tr("Cluster profiles"), this);
        radar_->setObjectName("discoverRadar");
        radar_->setMinimumSize(440, 260);
        if (auto* source = radar_->findChild<QLabel*>("gallerySource")) source->setText(tr("Standardised averages"));
        radarBox_->addWidget(radar_, 1);
    }
}

}  // namespace eda::ui
