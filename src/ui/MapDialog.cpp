#include "ui/MapDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTimer>
#include <QVBoxLayout>

#include <cstring>

#include "data/transform/Pca.h"
#include "ui/JobController.h"
#include "ui/theme/Tokens.h"
#include "workers/TextGroupJob.h"

namespace eda::ui {
namespace {

using data::transform::PackMapMethod;
constexpr int kPca = 0;
constexpr int kPackBase = 10;  // method data: 10 + PackMapMethod

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString percent(double share) { return QLocale().toString(100 * share, 'f', 0) + QStringLiteral("\u00a0%"); }  // never wrapped apart

// Columns Discover made (clusters, scores, components) are offered, not proposed: the map shows the data.
bool madeByDiscover(const std::string& name) {
    static const QRegularExpression re(QStringLiteral("^(cluster(_distance|_prob)?|anomaly_score|is_anomaly|pc[0-9]+)$"));
    return re.match(QString::fromStdString(name)).hasMatch();
}

// "map: choose ..." / "anomalies: ..." / "pca: ..." -> "Choose ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    for (const char* prefix : {"map: ", "anomalies: ", "pca: "})
        if (const int at = text.indexOf(QLatin1String(prefix)); at >= 0) text = text.mid(at + int(std::strlen(prefix)));
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

}  // namespace

MapDialog::MapDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Map"));
    setObjectName("mapDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Draws the rows on a 2-D map from the chosen columns: rows that are alike land close together. Colour the map "
                                "by cluster, unusual rows or any column, and select on it to see the rows."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    auto* body = new QHBoxLayout;
    lay->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    body->addLayout(left, 1);
    left->addWidget(new QLabel(tr("Columns"), this));
    columns_ = new QListWidget(this);
    columns_->setObjectName("mapColumns");
    columns_->setAccessibleName(tr("Columns the map is drawn from"));
    const auto roles = rolesOf(services_, base_);
    std::size_t checked = 0;
    for (const auto& c : base_.columns) {
        if (c.name == "split") splitColumn_ = c.name;
        if (!data::transform::isPcaColumnType(c.type) || c.name == "map_x" || c.name == "map_y") continue;
        const auto role = roles.of(c.name);
        if (role == data::rules::ColumnRole::Target || role == data::rules::ColumnRole::Id || role == data::rules::ColumnRole::Text) continue;
        const bool on = role == data::rules::ColumnRole::Measure && !madeByDiscover(c.name) && checked < data::transform::kMaxMapColumns;
        checked += on;
        auto* item = new QListWidgetItem(qs(c.name), columns_);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    if (columns_->count() > 0 && columns_->count() <= 8) {  // a few columns: as tall as its rows, not a large empty box
        columns_->setMaximumHeight(columns_->sizeHintForRow(0) * columns_->count() + 2 * columns_->frameWidth() + theme::space::xs);
        left->addWidget(columns_);
        left->addStretch(1);
    } else {
        left->addWidget(columns_, 1);
    }

    auto* right = new QVBoxLayout;
    body->addLayout(right, 1);
    opts_ = new QFormLayout;
    method_ = new QComboBox(this);
    method_->setObjectName("mapMethod");
    method_->addItem(tr("PCA"), kPca);
    method_->addItem(tr("UMAP (AI pack)"), kPackBase + int(PackMapMethod::Umap));
    method_->addItem(tr("t-SNE (AI pack)"), kPackBase + int(PackMapMethod::Tsne));
    if (const std::string why = workers::packMapUnavailableReason(services_.textGroups); !why.empty() && !services_.packMapRunner) {
        auto* model = qobject_cast<QStandardItemModel*>(method_->model());
        for (int i = 1; model && i < 3; ++i) {  // listed, locked, with the reason
            model->item(i)->setEnabled(false);
            model->item(i)->setToolTip(tr("Locked: %1").arg(qs(why)));
        }
    }
    opts_->addRow(tr("Method"), method_);
    neighbors_ = new QSpinBox(this);
    neighbors_->setObjectName("mapNeighbors");
    neighbors_->setRange(2, 200);
    neighbors_->setValue(15);
    neighbors_->setMaximumWidth(120);
    neighbors_->setToolTip(tr("How many nearby rows UMAP looks at: fewer show small groups, more show the overall shape."));
    opts_->addRow(tr("Neighbours"), neighbors_);
    perplexity_ = new QDoubleSpinBox(this);
    perplexity_->setObjectName("mapPerplexity");
    perplexity_->setRange(2, 100);
    perplexity_->setDecimals(0);
    perplexity_->setValue(30);
    perplexity_->setMaximumWidth(120);
    perplexity_->setToolTip(tr("About how many neighbours t-SNE keeps together: 5 to 50 is usual."));
    opts_->addRow(tr("Perplexity"), perplexity_);
    right->addLayout(opts_);
    train_ = new QCheckBox(tr("Fit on the train split only"), this);
    train_->setObjectName("mapTrainOnly");
    train_->setToolTip(tr("The map is made from the train rows; UMAP places the test rows on it. Then a model may use map_x and map_y."));
    train_->setChecked(!splitColumn_.empty());
    right->addWidget(train_);
    methodNote_ = new QLabel(this);
    methodNote_->setObjectName("mapMethodNote");
    methodNote_->setWordWrap(true);
    right->addWidget(methodNote_);
    summary_ = new QLabel(this);
    summary_->setObjectName("mapSummary");
    summary_->setWordWrap(true);
    right->addWidget(summary_);
    warnings_ = new QLabel(this);
    warnings_->setObjectName("mapWarnings");
    warnings_->setTextFormat(Qt::PlainText);
    warnings_->setWordWrap(true);
    warnings_->setProperty("role", "warning");
    right->addWidget(warnings_);
    right->addStretch(1);

    auto* form = new QFormLayout;
    name_ = new QLineEdit(qs(base_.name) + tr(" · map"), this);
    name_->setObjectName("mapName");
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);
    problem_ = new QLabel(this);
    problem_->setObjectName("mapProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Add the map"));
    ok_->setObjectName("mapOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &MapDialog::compute);
    connect(columns_, &QListWidget::itemChanged, this, &MapDialog::changed);
    connect(method_, &QComboBox::currentIndexChanged, this, &MapDialog::changed);
    connect(train_, &QCheckBox::toggled, this, &MapDialog::changed);
    connect(neighbors_, &QSpinBox::valueChanged, this, &MapDialog::updateOk);
    connect(perplexity_, &QDoubleSpinBox::valueChanged, this, &MapDialog::updateOk);
    connect(name_, &QLineEdit::textChanged, this, &MapDialog::updateOk);
    resize(860, 520);
    changed();
}

MapDialog::~MapDialog() { cancelCompute(); }

std::vector<std::string> MapDialog::chosenColumns() const {
    std::vector<std::string> out;
    for (int i = 0; i < columns_->count(); ++i)
        if (columns_->item(i)->checkState() == Qt::Checked) out.push_back(columns_->item(i)->text().toStdString());
    return out;
}

bool MapDialog::isPack() const { return method_->currentData().toInt() >= kPackBase; }

std::optional<data::transform::PcaSpec> MapDialog::pcaSpec() const {
    if (isPack() || !ready_ || pca_.weights.size() < 2) return std::nullopt;
    return analytics::pcaSpec(pca_, 2);
}

std::optional<data::transform::PackMapSpec> MapDialog::packSpec() const {
    if (!isPack() || !ready_) return std::nullopt;
    data::transform::PackMapSpec s;
    s.method = PackMapMethod(method_->currentData().toInt() - kPackBase);
    s.columns = scaling_.spec.columns;
    s.center = scaling_.spec.center;
    s.scale = scaling_.spec.scale;
    s.neighbors = neighbors_->value();
    s.perplexity = perplexity_->value();
    s.trainOnly = scaling_.trainOnly;
    return s;
}

std::string MapDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void MapDialog::changed() {
    cancelCompute();
    ready_ = false;
    pca_ = {};
    scaling_ = {};
    const int m = method_->currentData().toInt();
    opts_->setRowVisible(neighbors_, m == kPackBase + int(PackMapMethod::Umap));
    opts_->setRowVisible(perplexity_, m == kPackBase + int(PackMapMethod::Tsne));
    train_->setVisible(isPack() && !splitColumn_.empty());
    methodNote_->setText(m == kPca ? tr("PCA: the two directions along which the rows differ most. Quick, and the same on new data; groups that "
                                        "differ in other directions can overlap.")
                         : m == kPackBase + int(PackMapMethod::Umap)
                             ? tr("UMAP (AI pack): keeps rows that are alike close together, and the groups apart. Fitted on at most 50,000 rows; "
                                  "the other rows are placed on the map.")
                             : tr("t-SNE (AI pack): shows small groups clearly; the distance between groups means little. Fitted on at most "
                                  "50,000 rows; the other rows get no place."));
    showFit();
    const Status st = data::transform::validateMapColumns(chosenColumns(), base_);
    valid_ = st.isOk();
    problem_->setText(valid_ ? QString() : reason(st.message()));
    if (valid_) {
        summary_->setText(tr("Fitting…"));
        timer_->start();
    }
    updateOk();
}

void MapDialog::updateOk() {
    if (ready_) {
        Status st = Status::ok();
        if (const auto pack = packSpec()) st = data::transform::validatePackMapSpec(*pack, base_);
        else if (const auto pca = pcaSpec()) st = data::transform::validatePcaSpec(*pca, base_);
        else st = Status(ErrorCode::InvalidArgument, "map: the chosen columns repeat each other; a map needs two that differ");
        problem_->setText(!st.isOk()               ? reason(st.message())
                          : datasetName().empty() ? tr("Give the new dataset a name.")
                                                  : QString());
    }
    problem_->setVisible(!problem_->text().isEmpty());
    ok_->setEnabled(ready_ && problem_->text().isEmpty());
}

void MapDialog::cancelCompute() {
    ++generation_;
    timer_->stop();
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void MapDialog::compute() {
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    updateOk();
    const bool pack = isPack();
    analytics::AnomalyFitOptions o;  // the pack's methods: the robust scaling (median, MAD)
    o.columns = chosenColumns();
    if (pack && train_->isChecked()) o.trainColumn = splitColumn_;
    auto pca = std::make_shared<analytics::PcaFit>();
    auto scaling = std::make_shared<analytics::AnomalyFit>();
    job_ = services_.jobs->submit(
        tr("Map of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, o, pack, pca, scaling](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            if (pack) {
                EDA_ASSIGN_OR_RETURN(*scaling, analytics::fitAnomalies(conn, base, o, ex));
            } else {
                EDA_ASSIGN_OR_RETURN(*pca, analytics::fitPca(conn, base, o.columns, true, ex));
            }
            return Status::ok();
        },
        [self = QPointer<MapDialog>(this), generation = generation_, pca, scaling](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->clear();
                self->problem_->setText(reason(snap.error));
                self->updateOk();
                return;
            }
            self->pca_ = std::move(*pca);
            self->scaling_ = std::move(*scaling);
            self->ready_ = true;
            self->showFit();
            self->updateOk();
        });
}

void MapDialog::showFit() {
    QStringList lines;
    if (!ready_) {
        warnings_->setVisible(false);
        if (!running_) summary_->clear();
        return;
    }
    if (isPack()) {
        const auto& f = scaling_;
        const QString rows = f.trainOnly ? tr("%1 train rows").arg(number(f.usedRows)) : tr("%1 of %2 rows").arg(number(f.usedRows), number(f.rows));
        summary_->setText(tr("Scaled on %1, %2 columns. The AI pack makes the map when you add it.").arg(rows).arg(f.spec.columns.size()));
        for (const auto& w : f.warnings) lines << QStringLiteral("• ") + qs(w);
        if (!f.trainOnly)
            lines << QStringLiteral("• ") + tr("The map is made from all rows, also the ones a model is tested on, so the model advisor will not use it.");
    } else {
        const auto& f = pca_;
        if (f.share.size() >= 2)
            summary_->setText(tr("From %1 of %2 rows, %3 columns. The map keeps %4 of the spread (pc1 %5, pc2 %6).")
                                  .arg(number(f.usedRows), number(f.rows))
                                  .arg(f.columns.size())
                                  .arg(percent(f.share[0] + f.share[1]), percent(f.share[0]), percent(f.share[1])));
        else
            summary_->clear();
        for (const auto& w : f.warnings) lines << QStringLiteral("• ") + qs(w);
        if (f.share.size() >= 2 && f.share[0] + f.share[1] < 0.5)
            lines << QStringLiteral("• ") + tr("Less than half of the spread is on the map: groups may overlap. UMAP (AI pack) can separate them better.");
    }
    warnings_->setText(lines.join(QLatin1Char('\n')));
    warnings_->setVisible(!lines.isEmpty());
}

}  // namespace eda::ui
