#include "ui/ClusterDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPen>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

#include <qwt_legend.h>
#include <qwt_plot.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_marker.h>
#include <qwt_symbol.h>
#include <qwt_text.h>

#include <algorithm>
#include <cmath>

#include "data/transform/Pca.h"
#include "ui/JobController.h"
#include "ui/Theme.h"
#include "workers/TextGroupJob.h"
#include "ui/charts/ChartStyle.h"

namespace eda::ui {
namespace {

using data::transform::ClusterMethod;
using data::transform::PackClusterMethod;
constexpr int kPackBase = 10;  // method data: 10 + PackClusterMethod

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString percent(double share) { return QLocale().toString(100 * share, 'f', 1) + QLatin1Char('%'); }
QString decimal(double v) { return std::abs(v) >= 1000 ? QLocale().toString(v, 'f', 0) : QLocale().toString(v, 'g', 4); }

// "clusters: choose ..." -> "Choose ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    if (const int at = text.indexOf(QLatin1String("clusters: ")); at >= 0) text = text.mid(at + 10);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

}  // namespace

ClusterDialog::ClusterDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Clusters"));
    setObjectName("clusterDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Finds groups of rows that are alike in the chosen columns, without labels. Every row gets the number of its group "
                                "(column cluster), so charts, the dashboard, tests and models can use it."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    auto* body = new QHBoxLayout;
    lay->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    body->addLayout(left, 1);
    left->addWidget(new QLabel(tr("Columns"), this));
    columns_ = new QListWidget(this);
    columns_->setObjectName("clusterColumns");
    columns_->setAccessibleName(tr("Columns to cluster on"));
    const auto roles = rolesOf(services_, base_);
    std::size_t checked = 0;
    for (const auto& c : base_.columns) {
        if (c.name == "split") splitColumn_ = c.name;
        if (!data::transform::isPcaColumnType(c.type)) continue;
        const auto role = roles.of(c.name);
        if (role == data::rules::ColumnRole::Target || role == data::rules::ColumnRole::Id || role == data::rules::ColumnRole::Text) continue;
        const bool on = role == data::rules::ColumnRole::Measure && checked < data::transform::kMaxClusterColumns;
        checked += on;
        auto* item = new QListWidgetItem(qs(c.name), columns_);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    left->addWidget(columns_, 1);
    auto* opts = new QFormLayout;
    scaling_ = new QComboBox(this);
    scaling_->setObjectName("clusterScaling");
    scaling_->addItem(tr("Standard (mean, standard deviation)"), false);
    scaling_->addItem(tr("Robust (median, interquartile range)"), true);
    scaling_->setToolTip(tr("Every column counts the same. Robust scaling is less pulled by a few extreme values."));
    opts->addRow(tr("Scaling"), scaling_);
    method_ = new QComboBox(this);
    method_->setObjectName("clusterMethod");
    method_->addItem(tr("k-means"), int(ClusterMethod::KMeans));
    method_->addItem(tr("Gaussian mixture"), int(ClusterMethod::Mixture));
    method_->addItem(tr("HDBSCAN (AI pack)"), kPackBase + int(PackClusterMethod::Hdbscan));
    method_->addItem(tr("Agglomerative (AI pack)"), kPackBase + int(PackClusterMethod::Agglomerative));
    method_->addItem(tr("DBSCAN (AI pack)"), kPackBase + int(PackClusterMethod::Dbscan));
    method_->setToolTip(tr("k-means: round groups of similar size, each row to the nearest centre.\n"
                           "Gaussian mixture: groups may differ in spread; each row gets the probability of its group.\n"
                           "HDBSCAN: groups of any shape and its own number of them; rows that fit no group are \"noise\".\n"
                           "Agglomerative: merges the closest groups until k are left (Ward).\n"
                           "DBSCAN: groups of dense rows within a radius of each other; rows in sparse places are \"noise\"."));
    if (const std::string why = workers::packClustersUnavailableReason(services_.textGroups); !why.empty() && !services_.packClusterRunner) {
        auto* model = qobject_cast<QStandardItemModel*>(method_->model());
        for (int i = 2; model && i < 5; ++i) {  // listed, locked, with the reason
            model->item(i)->setEnabled(false);
            model->item(i)->setToolTip(tr("Locked: %1").arg(qs(why)));
        }
    }
    opts->addRow(tr("Method"), method_);
    left->addLayout(opts);
    train_ = new QCheckBox(tr("Fit on the train split only"), this);
    train_->setObjectName("clusterTrainOnly");
    train_->setToolTip(tr("The clusters are found from the train rows; test rows are only assigned. Then a model may use the cluster columns."));
    train_->setChecked(!splitColumn_.empty());
    train_->setVisible(!splitColumn_.empty());
    left->addWidget(train_);

    auto* right = new QVBoxLayout;
    body->addLayout(right, 2);
    summary_ = new QLabel(this);
    summary_->setObjectName("clusterSummary");
    summary_->setWordWrap(true);
    right->addWidget(summary_);
    plot_ = new QwtPlot(this);
    plot_->setObjectName("clusterPlot");
    plot_->setMinimumHeight(170);
    chartstyle::apply(plot_);
    plot_->setAxisVisible(QwtAxis::YRight, true);
    plot_->setAxisTitle(QwtAxis::XBottom, tr("Number of clusters (k)"));
    plot_->setAxisTitle(QwtAxis::YRight, tr("Silhouette (higher is better)"));
    spread_ = new QwtPlotCurve(tr("Spread within clusters"));
    spread_->setPen(QPen(chartstyle::series(0), 2));
    spread_->setSymbol(new QwtSymbol(QwtSymbol::Ellipse, chartstyle::series(0), QPen(chartstyle::series(0)), QSize(6, 6)));
    spread_->setRenderHint(QwtPlotItem::RenderAntialiased);
    spread_->attach(plot_);
    silhouette_ = new QwtPlotCurve(tr("Silhouette"));
    silhouette_->setPen(QPen(chartstyle::series(1), 2, Qt::DashLine));
    silhouette_->setSymbol(new QwtSymbol(QwtSymbol::Rect, chartstyle::series(1), QPen(chartstyle::series(1)), QSize(6, 6)));
    silhouette_->setAxes(QwtAxis::XBottom, QwtAxis::YRight);
    silhouette_->setRenderHint(QwtPlotItem::RenderAntialiased);
    silhouette_->attach(plot_);
    plot_->insertLegend(new QwtLegend, QwtPlot::BottomLegend);  // which line is which
    chosen_ = new QwtPlotMarker;
    chosen_->setLineStyle(QwtPlotMarker::VLine);
    chosen_->setLinePen(QPen(chartstyle::series(2), 1, Qt::DotLine));
    chosen_->attach(plot_);
    kdistCurve_ = new QwtPlotCurve(tr("Distance to the k-th nearest row"));
    kdistCurve_->setPen(QPen(chartstyle::series(0), 2));
    kdistCurve_->setRenderHint(QwtPlotItem::RenderAntialiased);
    kdistCurve_->attach(plot_);
    epsLine_ = new QwtPlotMarker;
    epsLine_->setLineStyle(QwtPlotMarker::HLine);
    epsLine_->setLinePen(QPen(chartstyle::series(2), 1, Qt::DashLine));
    epsLine_->attach(plot_);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, plot_, [this] {  // a theme switch while the dialog is open
        chartstyle::apply(plot_);
        plot_->replot();
    });
    right->addWidget(plot_, 2);
    kNote_ = new QLabel(this);
    kNote_->setObjectName("clusterKNote");
    kNote_->setWordWrap(true);
    right->addWidget(kNote_);
    kRow_ = new QFormLayout;
    k_ = new QSpinBox(this);
    k_->setObjectName("clusterK");
    k_->setRange(data::transform::kMinClusters, data::transform::kMaxClusters);
    k_->setToolTip(tr("How many clusters. Proposed: the best silhouette (k-means) or the lowest BIC (Gaussian mixture)."));
    kRow_->addRow(tr("Clusters (k)"), k_);
    minSize_ = new QSpinBox(this);
    minSize_->setObjectName("clusterMinSize");
    minSize_->setRange(0, 1000000);
    minSize_->setSpecialValueText(tr("Automatic (1% of the rows)"));
    minSize_->setToolTip(tr("HDBSCAN: the fewest rows a cluster may have. Smaller finds more, smaller clusters."));
    minSize_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);  // as wide as its text, not the whole column
    kRow_->addRow(tr("Smallest cluster (rows)"), minSize_);
    eps_ = new QDoubleSpinBox(this);
    eps_->setObjectName("clusterEps");
    eps_->setDecimals(3);
    eps_->setRange(0.001, 1000);
    eps_->setSingleStep(0.05);
    eps_->setToolTip(tr("DBSCAN: how near (in scaled units) rows must be to count as neighbours. Proposed: the bend of the curve above."));
    kRow_->addRow(tr("Radius (ε)"), eps_);
    minSamples_ = new QSpinBox(this);
    minSamples_->setObjectName("clusterMinSamples");
    minSamples_->setRange(0, 1000);
    minSamples_->setSpecialValueText(tr("Automatic (2 × columns)"));
    minSamples_->setToolTip(tr("DBSCAN: how many rows (itself included) must be within the radius for a row to start a cluster."));
    kRow_->addRow(tr("Neighbours of a core row"), minSamples_);
    right->addLayout(kRow_);
    tableHint_ = new QLabel(tr("Each cluster's size in the sample and its centre. Colour: how far the centre is from the average, in "
                               "standard deviations (blue below, red above)."),
                            this);
    tableHint_->setWordWrap(true);
    right->addWidget(tableHint_);
    table_ = new QTableWidget(this);
    table_->setObjectName("clusterTable");
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->setMinimumHeight(140);
    right->addWidget(table_, 3);
    right->addStretch();  // stretch 0: takes the room only when the chart and the table are hidden (HDBSCAN)

    warnings_ = new QLabel(this);
    warnings_->setObjectName("clusterWarnings");
    warnings_->setTextFormat(Qt::PlainText);
    warnings_->setWordWrap(true);
    warnings_->setProperty("role", "warning");
    lay->addWidget(warnings_);
    auto* form = new QFormLayout;
    name_ = new QLineEdit(qs(base_.name) + tr(" · clusters"), this);
    name_->setObjectName("clusterName");
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);
    problem_ = new QLabel(this);
    problem_->setObjectName("clusterProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Add clusters"));
    ok_->setObjectName("clusterOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &ClusterDialog::scan);
    connect(columns_, &QListWidget::itemChanged, this, &ClusterDialog::changed);
    connect(scaling_, &QComboBox::currentIndexChanged, this, &ClusterDialog::changed);
    connect(method_, &QComboBox::currentIndexChanged, this, &ClusterDialog::changed);
    connect(train_, &QCheckBox::toggled, this, &ClusterDialog::changed);
    connect(k_, &QSpinBox::valueChanged, this, &ClusterDialog::kChanged);
    connect(name_, &QLineEdit::textChanged, this, &ClusterDialog::updateOk);
    connect(minSize_, &QSpinBox::valueChanged, this, &ClusterDialog::updateOk);
    connect(minSamples_, &QSpinBox::valueChanged, this, &ClusterDialog::minSamplesChanged);
    connect(eps_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        epsLine_->setYValue(v);
        epsLine_->setLabel(QwtText(tr("ε = %1").arg(QLocale().toString(v, 'g', 3))));
        plot_->replot();
        updateOk();
    });
    resize(1000, 760);
    changed();
}

ClusterDialog::~ClusterDialog() { cancelCompute(); }

std::vector<std::string> ClusterDialog::chosenColumns() const {
    std::vector<std::string> out;
    for (int i = 0; i < columns_->count(); ++i)
        if (columns_->item(i)->checkState() == Qt::Checked) out.push_back(columns_->item(i)->text().toStdString());
    return out;
}

bool ClusterDialog::isPack() const { return method_->currentData().toInt() >= kPackBase; }

bool ClusterDialog::isDbscan() const { return method_->currentData().toInt() == kPackBase + int(PackClusterMethod::Dbscan); }

int ClusterDialog::minSamples() const {
    if (minSamples_->value() > 0) return minSamples_->value();
    return 2 * int(sample_ ? sample_->columns.size() : chosenColumns().size());
}

ClusterMethod ClusterDialog::method() const { return isPack() ? ClusterMethod::KMeans : ClusterMethod(method_->currentData().toInt()); }

std::optional<data::transform::PackClusterSpec> ClusterDialog::packSpec() const {
    if (!isPack() || !sample_ || !ready_) return std::nullopt;
    data::transform::PackClusterSpec s;
    s.method = PackClusterMethod(method_->currentData().toInt() - kPackBase);
    s.columns = sample_->columns;
    s.center = sample_->center;
    s.scale = sample_->scale;
    s.k = k_->value();
    s.minClusterSize = minSize_->value();
    if (s.method == PackClusterMethod::Dbscan) {  // stored as numbers: a replay finds the same clusters
        s.eps = eps_->value();
        s.minSamples = minSamples();
    }
    s.trainOnly = sample_->trainOnly;
    return s;
}

data::transform::ClusterSpec ClusterDialog::spec() const {
    return sample_ && ready_ ? analytics::clusterSpec(*sample_, fit_) : data::transform::ClusterSpec{};
}

bool ClusterDialog::trainOnly() const { return sample_ && sample_->trainOnly; }

std::string ClusterDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void ClusterDialog::changed() {
    cancelCompute();
    ready_ = false;
    sample_.reset();
    scan_ = {};
    kdist_ = {};
    fit_ = {};
    showScan();
    showFit();
    const Status st = data::transform::validateClusterColumns(chosenColumns(), base_);
    valid_ = st.isOk();
    problem_->setText(valid_ ? QString() : reason(st.message()));
    if (valid_) {
        summary_->setText(isDbscan() ? tr("Measuring how near the rows are…") : tr("Finding clusters for k = 2 to 12…"));
        timer_->start();
    }
    updateOk();
}

void ClusterDialog::kChanged() {
    if (!sample_ || running_) return;
    if (isPack()) {  // the pack fits when the step runs; the chart only marks the choice
        chosen_->setXValue(double(k_->value()));
        plot_->replot();
        return updateOk();
    }
    cancelCompute();
    ready_ = false;
    updateOk();
    fitK();
}

void ClusterDialog::updateOk() {
    if (ready_) {
        const auto pack = packSpec();
        const Status st = pack ? data::transform::validatePackClusterSpec(*pack, base_) : data::transform::validateClusterSpec(spec(), base_);
        problem_->setText(!st.isOk()               ? reason(st.message())
                          : datasetName().empty() ? tr("Give the new dataset a name.")
                                                  : QString());
    }
    problem_->setVisible(!problem_->text().isEmpty());
    k_->setEnabled(sample_ != nullptr && !running_);
    ok_->setEnabled(ready_ && problem_->text().isEmpty());
}

void ClusterDialog::cancelCompute() {
    ++generation_;
    timer_->stop();
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void ClusterDialog::scan() {
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    updateOk();
    struct Out {
        analytics::ClusterSample sample;
        analytics::KScan scan;
        analytics::ClusterFit fit;
        analytics::KDistance kdist;
    };
    auto out = std::make_shared<Out>();
    analytics::ClusterSampleOptions o;
    o.columns = chosenColumns();
    o.robust = scaling_->currentData().toBool();
    if (train_->isChecked()) o.trainColumn = splitColumn_;
    job_ = services_.jobs->submit(
        tr("Clusters of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, o, m = method(), dbscan = isDbscan(), wanted = minSamples_->value(), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(out->sample, analytics::loadClusterSample(conn, base, o, ex));
            if (out->sample.x.rows() < 3) return Status{ErrorCode::InvalidArgument, "clusters: too few complete rows"};
            if (ctx.token().isCancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
            out->scan = analytics::scanK(out->sample.x, m);
            if (ctx.token().isCancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
            out->fit = m == ClusterMethod::Mixture ? analytics::fitMixture(out->sample.x, out->scan.suggested)
                                                   : analytics::fitKMeans(out->sample.x, out->scan.suggested);
            // v1.5 Z4: k-means centres refined over all rows (DuckDB, streamed) when the sample is not every row
            if (m == ClusterMethod::KMeans && !dbscan) EDA_RETURN_IF_ERROR(analytics::refineKMeansOnAllRows(conn, out->sample, out->fit, 2, ex));
            if (dbscan) out->kdist = analytics::kDistance(out->sample.x, (wanted > 0 ? wanted : 2 * int(out->sample.columns.size())) - 1);
            return Status::ok();
        },
        [self = QPointer<ClusterDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->clear();
                self->problem_->setText(reason(snap.error));
                self->updateOk();
                return;
            }
            self->sample_ = std::make_shared<analytics::ClusterSample>(std::move(out->sample));
            self->scan_ = std::move(out->scan);
            self->fit_ = std::move(out->fit);
            self->kdist_ = std::move(out->kdist);
            if (self->kdist_.eps > 0) {
                const QSignalBlocker block(self->eps_);
                self->eps_->setValue(self->kdist_.eps);
            }
            const int wanted = std::exchange(self->requestedK_, 0);
            {
                const QSignalBlocker block(self->k_);
                self->k_->setRange(data::transform::kMinClusters, std::max(data::transform::kMinClusters, self->scan_.k.empty() ? 2 : self->scan_.k.back()));
                self->k_->setValue(wanted > 0 ? wanted : self->scan_.suggested);
            }
            self->ready_ = true;
            self->showScan();
            self->showFit();
            self->updateOk();
            if (self->k_->value() != self->scan_.suggested) self->kChanged();  // the asked-for k: fit it
        });
}

void ClusterDialog::minSamplesChanged() {
    if (!isDbscan() || !sample_ || running_) return updateOk();
    ++generation_;
    running_ = true;
    updateOk();
    auto out = std::make_shared<analytics::KDistance>();
    job_ = services_.jobs->submit(
        tr("Clusters of %1").arg(qs(base_.name)), JobLane::Interactive,
        [sample = sample_, k = minSamples() - 1, out](JobContext&) -> Status {
            *out = analytics::kDistance(sample->x, k);
            return Status::ok();
        },
        [self = QPointer<ClusterDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state == JobState::Completed) {
                self->kdist_ = std::move(*out);
                const QSignalBlocker block(self->eps_);
                if (self->kdist_.eps > 0) self->eps_->setValue(self->kdist_.eps);
            }
            self->showScan();
            self->updateOk();
        });
}

void ClusterDialog::showKDistance() {
    QVector<QPointF> pts;
    const auto& d = kdist_.distances;
    const std::size_t step = std::max<std::size_t>(1, d.size() / 1000);  // at most ~1000 points drawn
    for (std::size_t i = 0; i < d.size(); i += step) pts << QPointF(double(i), d[i]);
    if (!d.empty() && (d.size() - 1) % step) pts << QPointF(double(d.size() - 1), d.back());
    kdistCurve_->setTitle(tr("Distance to the k-th nearest row (k = %1)").arg(kdist_.k));
    kdistCurve_->setSamples(pts);
    epsLine_->setYValue(eps_->value());
    epsLine_->setLabel(QwtText(tr("ε = %1").arg(QLocale().toString(eps_->value(), 'g', 3))));
    epsLine_->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
    plot_->setAxisAutoScale(QwtAxis::XBottom);
    plot_->setAxisTitle(QwtAxis::XBottom, tr("Rows of the sample, sorted by that distance"));
    plot_->setAxisTitle(QwtAxis::YLeft, tr("Distance"));
    plot_->replot();
    kNote_->setText(d.empty() ? QString()
                              : tr("Proposed radius ε = %1, where the curve bends (rows beyond it are far from their neighbours). Neighbours of "
                                   "a core row: %2. DBSCAN fits at most 50,000 rows when you add the clusters; the others join the cluster "
                                   "of the nearest core row within ε, else they are \"noise\".")
                                    .arg(QLocale().toString(kdist_.eps, 'g', 3))
                                    .arg(minSamples()));
}

void ClusterDialog::fitK() {
    running_ = true;
    updateOk();
    auto out = std::make_shared<analytics::ClusterFit>();
    job_ = services_.jobs->submit(
        tr("Clusters of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, sample = sample_, k = k_->value(), m = method(), out](JobContext& ctx) -> Status {
            *out = m == ClusterMethod::Mixture ? analytics::fitMixture(sample->x, k) : analytics::fitKMeans(sample->x, k);
            if (m != ClusterMethod::KMeans) return Status::ok();
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            return analytics::refineKMeansOnAllRows(conn, *sample, *out, 2, ex);
        },
        [self = QPointer<ClusterDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->problem_->setText(reason(snap.error));
                self->updateOk();
                return;
            }
            self->fit_ = std::move(*out);
            self->ready_ = true;
            self->showScan();
            self->showFit();
            self->updateOk();
        });
}

void ClusterDialog::showScan() {
    const bool mixture = method() == ClusterMethod::Mixture;
    const bool hdbscan = isPack() && method_->currentData().toInt() == kPackBase + int(PackClusterMethod::Hdbscan);
    const bool dbscan = isDbscan();
    plot_->setVisible(!hdbscan);  // HDBSCAN finds the number of clusters itself
    kRow_->setRowVisible(k_, !hdbscan && !dbscan);
    kRow_->setRowVisible(minSize_, hdbscan);
    kRow_->setRowVisible(eps_, dbscan);
    kRow_->setRowVisible(minSamples_, dbscan);
    spread_->setVisible(!dbscan);
    silhouette_->setVisible(!dbscan);
    chosen_->setVisible(!dbscan);
    kdistCurve_->setVisible(dbscan);
    epsLine_->setVisible(dbscan);
    plot_->setAxisVisible(QwtAxis::YRight, !dbscan);
    plot_->setAxisMaxMajor(QwtAxis::YLeft, dbscan ? 4 : 8);
    table_->setVisible(!isPack());  // the pack's clusters exist once the step has run (then: Discover's profile)
    tableHint_->setVisible(!isPack());
    if (dbscan) {
        spread_->setItemAttribute(QwtPlotItem::Legend, false);
        silhouette_->setItemAttribute(QwtPlotItem::Legend, false);
        kdistCurve_->setItemAttribute(QwtPlotItem::Legend, true);
        return showKDistance();
    }
    spread_->setItemAttribute(QwtPlotItem::Legend, true);
    silhouette_->setItemAttribute(QwtPlotItem::Legend, true);
    kdistCurve_->setItemAttribute(QwtPlotItem::Legend, false);
    plot_->setAxisTitle(QwtAxis::XBottom, tr("Number of clusters (k)"));
    plot_->setAxisTitle(QwtAxis::YLeft, mixture ? tr("BIC (lower is better)") : tr("Spread within clusters (elbow)"));
    spread_->setTitle(mixture ? tr("BIC") : tr("Spread within clusters"));
    QVector<QPointF> left, right;
    for (std::size_t i = 0; i < scan_.k.size(); ++i) {
        left << QPointF(scan_.k[i], mixture ? scan_.bic[i] : scan_.inertia[i]);
        right << QPointF(scan_.k[i], scan_.silhouette[i]);
    }
    spread_->setSamples(left);
    silhouette_->setSamples(right);
    chosen_->setXValue(ready_ ? double(fit_.k) : 0.0);
    chosen_->setVisible(ready_);
    plot_->setAxisScale(QwtAxis::XBottom, 1.5, double(scan_.k.empty() ? data::transform::kMaxClusters : scan_.k.back()) + 0.5, 1);
    plot_->replot();
    if (scan_.k.empty()) {
        kNote_->clear();
        return;
    }
    if (isPack()) {
        kNote_->setText(hdbscan ? tr("HDBSCAN finds the number of clusters itself when you add them; rows that fit no cluster are called "
                                     "\"noise\". Fits at most 50,000 rows; the others join the cluster of the nearest fitted row.")
                                : tr("The chart is from k-means, as a guide for k (proposed: %1). Agglomerative fits at most 10,000 rows when "
                                     "you add the clusters; the others join the nearest cluster centre.")
                                      .arg(scan_.suggested));
        return;
    }
    kNote_->setText(mixture ? tr("Proposed: k = %1, the lowest BIC. The silhouette uses %2 rows of the sample.").arg(scan_.suggested).arg(number(scan_.silhouetteRows))
                            : tr("Proposed: k = %1, the best silhouette. Look for the bend (elbow) in the spread too. The silhouette uses %2 rows of the sample.")
                                  .arg(scan_.suggested)
                                  .arg(number(scan_.silhouetteRows)));
}

void ClusterDialog::showFit() {
    table_->clear();
    QStringList lines;
    if (!sample_ || !ready_) {
        table_->setRowCount(0);
        table_->setColumnCount(0);
        warnings_->setVisible(false);
        if (!running_) summary_->clear();
        return;
    }
    const auto& s = *sample_;
    const auto p = s.columns.size();
    table_->setRowCount(fit_.k);
    table_->setColumnCount(int(p) + 2);
    QStringList heads{tr("Rows"), tr("Share")};
    for (const auto& c : s.columns) heads << qs(c);
    table_->setHorizontalHeaderLabels(heads);
    QStringList rows;
    const double n = double(s.x.rows());
    for (int c = 0; c < fit_.k; ++c) {
        rows << tr("Cluster %1").arg(qs(data::transform::clusterLabel(std::size_t(c), std::size_t(fit_.k))));
        const auto size = fit_.sizes[std::size_t(c)];
        table_->setItem(c, 0, new QTableWidgetItem(number(size)));
        table_->setItem(c, 1, new QTableWidgetItem(percent(n > 0 ? double(size) / n : 0)));
        for (std::size_t j = 0; j < p; ++j) {
            const double z = fit_.centers(c, Eigen::Index(j));
            auto* item = new QTableWidgetItem(decimal(z * s.scale[j] + s.center[j]));
            item->setTextAlignment(Qt::AlignCenter);
            const QColor back = chartstyle::diverging(std::clamp(z / 2, -1.0, 1.0));
            item->setBackground(back);
            item->setForeground(qGray(back.rgb()) > 128 ? QColor(Qt::black) : QColor(Qt::white));
            item->setToolTip(tr("%1 standard deviations from the average").arg(QLocale().toString(z, 'f', 2)));
            table_->setItem(c, int(j) + 2, item);
        }
    }
    table_->setVerticalHeaderLabels(rows);
    table_->resizeColumnsToContents();
    const QString rowsText = s.trainOnly ? tr("%1 train rows").arg(number(s.usedRows)) : tr("%1 of %2 rows").arg(number(s.usedRows), number(s.rows));
    if (isPack())
        summary_->setText(tr("Scaled on %1, %2 columns. The AI pack finds the clusters when you add them.").arg(rowsText).arg(p));
    else
        summary_->setText(tr("Fitted on %1 (sample: %2 rows), %3 columns, k = %4.").arg(rowsText, number(std::uint64_t(s.x.rows()))).arg(p).arg(fit_.k));
    for (const auto& w : s.warnings) lines << QStringLiteral("• ") + qs(w);
    if (!s.trainOnly)
        lines << QStringLiteral("• ") +
                     tr("The clusters are found from all rows, also the ones a model is tested on, so the model advisor will not use them as inputs.");
    warnings_->setText(lines.join(QLatin1Char('\n')));
    warnings_->setVisible(!lines.isEmpty());
}

}  // namespace eda::ui
