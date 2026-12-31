#include "ui/AnomalyDialog.h"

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
#include <QStandardItemModel>
#include <QTimer>
#include <QVBoxLayout>

#include "data/transform/Pca.h"
#include "ui/JobController.h"
#include "ui/theme/Tokens.h"
#include "workers/TextGroupJob.h"

namespace eda::ui {
namespace {

using data::transform::AnomalyMethod;
using data::transform::PackAnomalyMethod;
constexpr int kPackBase = 10;  // method data: 10 + PackAnomalyMethod

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }

// "anomalies: choose ..." -> "Choose ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    if (const int at = text.indexOf(QLatin1String("anomalies: ")); at >= 0) text = text.mid(at + 11);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

}  // namespace

AnomalyDialog::AnomalyDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Anomalies"));
    setObjectName("anomalyDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Finds rows that are unusual in the chosen columns, without labels. Every row gets a score (column anomaly_score); "
                                "the most unusual are flagged in a yes/no column, for the grid, charts, the dashboard and models."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    auto* body = new QHBoxLayout;
    lay->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    body->addLayout(left, 1);
    left->addWidget(new QLabel(tr("Columns"), this));
    columns_ = new QListWidget(this);
    columns_->setObjectName("anomalyColumns");
    columns_->setAccessibleName(tr("Columns to look for unusual rows in"));
    const auto roles = rolesOf(services_, base_);
    std::size_t checked = 0;
    for (const auto& c : base_.columns) {
        if (c.name == "split") splitColumn_ = c.name;
        if (!data::transform::isPcaColumnType(c.type) || c.name == "anomaly_score") continue;
        const auto role = roles.of(c.name);
        if (role == data::rules::ColumnRole::Target || role == data::rules::ColumnRole::Id || role == data::rules::ColumnRole::Text) continue;
        const bool on = role == data::rules::ColumnRole::Measure && checked < data::transform::kMaxAnomalyColumns;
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
    auto* opts = new QFormLayout;
    method_ = new QComboBox(this);
    method_->setObjectName("anomalyMethod");
    method_->addItem(tr("Robust z"), int(AnomalyMethod::RobustZ));
    method_->addItem(tr("Mahalanobis distance"), int(AnomalyMethod::Mahalanobis));
    method_->addItem(tr("Isolation Forest (AI pack)"), kPackBase + int(PackAnomalyMethod::IsolationForest));
    method_->addItem(tr("Local Outlier Factor (AI pack)"), kPackBase + int(PackAnomalyMethod::Lof));
    if (const std::string why = workers::packAnomaliesUnavailableReason(services_.textGroups); !why.empty() && !services_.packAnomalyRunner) {
        auto* model = qobject_cast<QStandardItemModel*>(method_->model());
        for (int i = 2; model && i < 4; ++i) {  // listed, locked, with the reason
            model->item(i)->setEnabled(false);
            model->item(i)->setToolTip(tr("Locked: %1").arg(qs(why)));
        }
    }
    opts->addRow(tr("Method"), method_);
    share_ = new QDoubleSpinBox(this);
    share_->setObjectName("anomalyShare");
    share_->setRange(100 * data::transform::kMinContamination, 100 * data::transform::kMaxContamination);
    share_->setDecimals(1);
    share_->setSingleStep(0.5);
    share_->setValue(1.0);
    share_->setSuffix(QStringLiteral(" %"));
    share_->setToolTip(tr("About this share of the rows the fit uses is flagged: the ones with the highest scores."));
    opts->addRow(tr("Rows to flag"), share_);
    right->addLayout(opts);
    train_ = new QCheckBox(tr("Fit on the train split only"), this);
    train_->setObjectName("anomalyTrainOnly");
    train_->setToolTip(tr("The scaling and the threshold come from the train rows; test rows are only scored. Then a model may use the columns."));
    train_->setChecked(!splitColumn_.empty());
    train_->setVisible(!splitColumn_.empty());
    right->addWidget(train_);
    methodNote_ = new QLabel(this);
    methodNote_->setObjectName("anomalyMethodNote");
    methodNote_->setWordWrap(true);
    right->addWidget(methodNote_);
    summary_ = new QLabel(this);
    summary_->setObjectName("anomalySummary");
    summary_->setWordWrap(true);
    right->addWidget(summary_);
    warnings_ = new QLabel(this);
    warnings_->setObjectName("anomalyWarnings");
    warnings_->setTextFormat(Qt::PlainText);
    warnings_->setWordWrap(true);
    warnings_->setProperty("severity", "warning");
    right->addWidget(warnings_);
    right->addStretch(1);

    auto* form = new QFormLayout;
    name_ = new QLineEdit(qs(base_.name) + tr(" · anomalies"), this);
    name_->setObjectName("anomalyName");
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);
    problem_ = new QLabel(this);
    problem_->setObjectName("anomalyProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("severity", "warning");
    lay->addWidget(problem_);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Add anomaly scores"));
    ok_->setObjectName("anomalyOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &AnomalyDialog::compute);
    connect(columns_, &QListWidget::itemChanged, this, &AnomalyDialog::changed);
    connect(method_, &QComboBox::currentIndexChanged, this, &AnomalyDialog::changed);
    connect(share_, &QDoubleSpinBox::valueChanged, this, &AnomalyDialog::changed);
    connect(train_, &QCheckBox::toggled, this, &AnomalyDialog::changed);
    connect(name_, &QLineEdit::textChanged, this, &AnomalyDialog::updateOk);
    resize(860, 560);
    changed();
}

AnomalyDialog::~AnomalyDialog() { cancelCompute(); }

std::vector<std::string> AnomalyDialog::chosenColumns() const {
    std::vector<std::string> out;
    for (int i = 0; i < columns_->count(); ++i)
        if (columns_->item(i)->checkState() == Qt::Checked) out.push_back(columns_->item(i)->text().toStdString());
    return out;
}

bool AnomalyDialog::isPack() const { return method_->currentData().toInt() >= kPackBase; }

std::optional<data::transform::PackAnomalySpec> AnomalyDialog::packSpec() const {
    if (!isPack() || !ready_) return std::nullopt;
    data::transform::PackAnomalySpec s;
    s.method = PackAnomalyMethod(method_->currentData().toInt() - kPackBase);
    s.columns = fit_.spec.columns;
    s.center = fit_.spec.center;
    s.scale = fit_.spec.scale;
    s.contamination = fit_.spec.contamination;
    s.trainOnly = fit_.trainOnly;
    return s;
}

std::string AnomalyDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void AnomalyDialog::changed() {
    cancelCompute();
    ready_ = false;
    fit_ = {};
    const int m = method_->currentData().toInt();
    methodNote_->setText(m == int(AnomalyMethod::RobustZ) ? tr("Robust z: a row is unusual when one of its values is far from the median, in robust "
                                                               "standard deviations. Quick, and the reason is easy to see.")
                         : m == int(AnomalyMethod::Mahalanobis)
                             ? tr("Mahalanobis distance: also finds rows whose values are each ordinary but whose combination is not (for example "
                                  "a high flow with a low pressure when the two usually rise together).")
                         : m == kPackBase + int(PackAnomalyMethod::IsolationForest)
                             ? tr("Isolation Forest (AI pack): rows that random splits isolate quickly. Works with clusters and unusual shapes; scores "
                                  "the rows when you add them.")
                             : tr("Local Outlier Factor (AI pack): rows in a sparser place than their neighbours. Finds unusual rows next to a dense "
                                  "group; scores the rows when you add them."));
    showFit();
    const Status st = data::transform::validateAnomalyColumns(chosenColumns(), base_);
    valid_ = st.isOk();
    problem_->setText(valid_ ? QString() : reason(st.message()));
    if (valid_) {
        summary_->setText(tr("Scoring the rows…"));
        timer_->start();
    }
    updateOk();
}

void AnomalyDialog::updateOk() {
    if (ready_) {
        const auto pack = packSpec();
        const Status st = pack ? data::transform::validatePackAnomalySpec(*pack, base_) : data::transform::validateAnomalySpec(fit_.spec, base_);
        problem_->setText(!st.isOk()               ? reason(st.message())
                          : datasetName().empty() ? tr("Give the new dataset a name.")
                                                  : QString());
    }
    problem_->setVisible(!problem_->text().isEmpty());
    ok_->setEnabled(ready_ && problem_->text().isEmpty());
}

void AnomalyDialog::cancelCompute() {
    ++generation_;
    timer_->stop();
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void AnomalyDialog::compute() {
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    updateOk();
    analytics::AnomalyFitOptions o;
    o.columns = chosenColumns();
    // the pack's methods: the robust scaling (median, MAD) of the rows, the model is fitted by the worker
    o.method = isPack() ? AnomalyMethod::RobustZ : AnomalyMethod(method_->currentData().toInt());
    o.contamination = share_->value() / 100.0;
    if (train_->isChecked()) o.trainColumn = splitColumn_;
    auto out = std::make_shared<analytics::AnomalyFit>();
    job_ = services_.jobs->submit(
        tr("Anomalies of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, o, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, analytics::fitAnomalies(conn, base, o, ex));
            return Status::ok();
        },
        [self = QPointer<AnomalyDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->clear();
                self->problem_->setText(reason(snap.error));
                self->updateOk();
                return;
            }
            self->fit_ = std::move(*out);
            self->ready_ = true;
            self->showFit();
            self->updateOk();
        });
}

void AnomalyDialog::showFit() {
    QStringList lines;
    if (!ready_) {
        warnings_->setVisible(false);
        if (!running_) summary_->clear();
        return;
    }
    const auto& f = fit_;
    const QString rows = f.trainOnly ? tr("%1 train rows").arg(number(f.usedRows)) : tr("%1 of %2 rows").arg(number(f.usedRows), number(f.rows));
    if (isPack())
        summary_->setText(tr("Scaled on %1, %2 columns. The AI pack scores the rows and flags the highest %3 when you add them.")
                              .arg(rows)
                              .arg(f.spec.columns.size())
                              .arg(QLocale().toString(share_->value(), 'f', 1) + QStringLiteral(" %")));
    else
        summary_->setText(tr("Fitted on %1, %2 columns. Rows scoring above %3 are flagged: %4 of the fitted rows (%5).")
                              .arg(rows)
                              .arg(f.spec.columns.size())
                              .arg(QLocale().toString(f.spec.threshold, 'g', 4), number(f.flagged))
                              .arg(QLocale().toString(f.usedRows ? 100.0 * double(f.flagged) / double(f.usedRows) : 0.0, 'f', 1) + QStringLiteral(" %")));
    for (const auto& w : f.warnings) lines << QStringLiteral("• ") + qs(w);
    if (!f.trainOnly)
        lines << QStringLiteral("• ") +
                     tr("The scores are fitted on all rows, also the ones a model is tested on, so the model advisor will not use them as inputs.");
    warnings_->setText(lines.join(QLatin1Char('\n')));
    warnings_->setVisible(!lines.isEmpty());
}

}  // namespace eda::ui
