#include "ui/SplitDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <filesystem>
#include <memory>

#include "ui/JobController.h"

namespace eda::ui {
namespace {

using data::transform::SplitMethod;

QString qs(const std::string& s) { return QString::fromStdString(s); }

// "splits: the three shares ..." -> "The three shares ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    if (const int at = text.indexOf(QLatin1String("splits: ")); at >= 0) text = text.mid(at + 8);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

bool isTime(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }

QComboBox* columnBox(QWidget* parent, const char* name, const data::DatasetInfo& base, bool timeOnly, const std::string& chosen) {
    auto* box = new QComboBox(parent);
    box->setObjectName(name);
    box->addItem(QObject::tr("(none)"), QString());
    for (const auto& c : base.columns)
        if (!timeOnly || isTime(c.type)) box->addItem(qs(c.name), qs(c.name));
    if (const int at = box->findData(qs(chosen)); at > 0) box->setCurrentIndex(at);
    return box;
}

// The rows of a split in a temporary table of this connection (dropped with it).
Result<data::DatasetInfo> makeTemp(data::Connection& conn, const data::transform::SplitSpec& spec, const data::DatasetInfo& base,
                                   const data::ExecuteOptions& ex) {
    EDA_ASSIGN_OR_RETURN(std::string sql, data::transform::splitSelectSql(spec, base));
    EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP TABLE split_rows AS " + sql, ex));
    data::DatasetInfo made = base;
    made.relation = "split_rows";
    made.columns.push_back({spec.column, "VARCHAR"});
    return made;
}

}  // namespace

SplitDialog::SplitDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Train/validation/test split"));
    setObjectName("splitDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Adds a column that puts every row in train, validation or test, and checks first whether information can leak "
                                "from train into validation or test."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    const auto roles = rolesOf(services_, base_);
    std::string target, time, group;
    for (const auto& c : base_.columns) {
        const auto r = roles.of(c.name);
        if (r == data::rules::ColumnRole::Target && target.empty()) target = c.name;
        if (r == data::rules::ColumnRole::Group && group.empty()) group = c.name;
        if (isTime(c.type) && (time.empty() || r == data::rules::ColumnRole::Timestamp)) time = c.name;
    }

    auto* form = new QFormLayout;
    method_ = new QComboBox(this);
    method_->setObjectName("splitMethod");
    method_->addItem(tr("Random"), "random");
    method_->addItem(tr("Random, keeping the share of every class (stratified)"), "stratified");
    method_->addItem(tr("By time: the oldest rows train, the newest test"), "chronological");
    method_->addItem(tr("By group: every group in one split only"), "group");
    method_->setCurrentIndex(time.empty() ? 0 : 2);  // time series: split by time (plan v2 §5)
    form->addRow(tr("Method"), method_);

    auto* shares = new QHBoxLayout;
    auto share = [&](const char* name, int value) {
        auto* s = new QSpinBox(this);
        s->setObjectName(name);
        s->setRange(0, 100);
        s->setSuffix(tr(" %"));
        s->setValue(value);
        shares->addWidget(s);
        return s;
    };
    const data::transform::SplitSpec defaults;
    shares->addWidget(new QLabel(tr("Train"), this));
    train_ = share("splitTrain", defaults.trainPercent);
    shares->addWidget(new QLabel(tr("Validation"), this));
    validation_ = share("splitValidation", defaults.validationPercent);
    shares->addWidget(new QLabel(tr("Test"), this));
    test_ = share("splitTest", defaults.testPercent);
    shares->addStretch(1);
    form->addRow(tr("Shares"), shares);
    seed_ = new QSpinBox(this);
    seed_->setObjectName("splitSeed");
    seed_->setRange(0, int(data::transform::kMaxSplitSeed));
    seed_->setValue(int(defaults.seed));
    seed_->setToolTip(tr("The same seed gives the same split on every run and on new copies of the data, whatever the order of the rows."));
    form->addRow(tr("Seed"), seed_);
    target_ = columnBox(this, "splitTarget", base_, false, target);
    target_->setToolTip(tr("What a model will predict. Needed to keep class shares; also checks classes and columns that copy it."));
    form->addRow(tr("Target"), target_);
    time_ = columnBox(this, "splitTime", base_, true, time);
    time_->setToolTip(tr("Needed to split by time; otherwise checks whether validation and test rows come before the end of train."));
    form->addRow(tr("Time"), time_);
    group_ = columnBox(this, "splitGroup", base_, false, group);
    group_->setToolTip(tr("For example a machine, a site or a customer. Needed to split by group; otherwise checks groups in several splits."));
    form->addRow(tr("Group"), group_);
    column_ = new QLineEdit(qs(defaults.column), this);
    column_->setObjectName("splitColumn");
    form->addRow(tr("New column"), column_);
    name_ = new QLineEdit(qs(base_.name) + tr(" · split"), this);
    name_->setObjectName("splitName");
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);

    auto* heading = new QLabel(tr("Leakage check"), this);
    heading->setProperty("role", "heading");
    lay->addWidget(heading);
    check_ = new QLabel(this);
    check_->setObjectName("splitCheck");
    check_->setTextFormat(Qt::RichText);
    check_->setWordWrap(true);
    check_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    auto* scroll = new QScrollArea(this);
    scroll->setWidget(check_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    lay->addWidget(scroll, 1);

    problem_ = new QLabel(this);
    problem_->setObjectName("splitProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    format_ = new QComboBox(this);
    format_->setObjectName("splitFormat");
    format_->addItem(tr("Parquet"), ".parquet");
    format_->addItem(tr("CSV"), ".csv");
    export_ = bb->addButton(tr("Export splits…"), QDialogButtonBox::ActionRole);
    export_->setObjectName("splitExport");
    export_->setAutoDefault(false);
    export_->setToolTip(tr("Write train, validation and test to one file each in a folder (without the split column). "
                           "File > Export recipe as code gives the Python code that makes them."));
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(new QLabel(tr("Files as"), this));
    bottom->addWidget(format_);
    bottom->addWidget(bb, 1);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Add split column"));
    ok_->setObjectName("splitOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addLayout(bottom);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &SplitDialog::check);
    for (QComboBox* c : {method_, target_, time_, group_}) connect(c, &QComboBox::currentIndexChanged, this, &SplitDialog::changed);
    for (QSpinBox* s : {train_, validation_, test_, seed_}) connect(s, &QSpinBox::valueChanged, this, &SplitDialog::changed);
    connect(column_, &QLineEdit::textChanged, this, &SplitDialog::changed);
    connect(name_, &QLineEdit::textChanged, this, &SplitDialog::updateOk);
    connect(export_, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Export splits to folder"));
        if (!dir.isEmpty()) exportTo(dir);
    });
    resize(760, 720);
    changed();
}

SplitDialog::~SplitDialog() { cancelCheck(); }

data::transform::SplitSpec SplitDialog::spec() const {
    data::transform::SplitSpec s;
    if (auto m = data::transform::splitMethodFrom(method_->currentData().toString().toStdString())) s.method = *m;
    s.trainPercent = train_->value();
    s.validationPercent = validation_->value();
    s.testPercent = test_->value();
    s.seed = seed_->value();
    s.target = target_->currentData().toString().toStdString();
    s.time = time_->currentData().toString().toStdString();
    s.group = group_->currentData().toString().toStdString();
    s.column = column_->text().trimmed().toStdString();
    return s;
}

std::string SplitDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void SplitDialog::changed() {
    cancelCheck();
    ready_ = false;
    result_ = {};
    const Status st = data::transform::validateSplitSpec(spec(), base_);
    valid_ = st.isOk();
    problem_->setText(valid_ ? QString() : reason(st.message()));
    check_->setText(valid_ ? tr("Checking…") : QString());
    if (valid_) timer_->start();
    updateOk();
}

void SplitDialog::updateOk() {
    if (valid_) problem_->setText(datasetName().empty() ? tr("Give the new dataset a name.") : QString());
    problem_->setVisible(!problem_->text().isEmpty());
    ok_->setEnabled(valid_ && !datasetName().empty());
    export_->setEnabled(valid_);
}

void SplitDialog::cancelCheck() {
    ++generation_;
    timer_->stop();
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void SplitDialog::check() {
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    auto out = std::make_shared<analytics::SplitCheck>();
    job_ = services_.jobs->submit(
        tr("Check the split of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, spec = spec(), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo made, makeTemp(conn, spec, base, ex));
            EDA_ASSIGN_OR_RETURN(*out, analytics::checkSplit(conn, spec, made, ex));
            return Status::ok();
        },
        [self = QPointer<SplitDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->check_->clear();
                self->problem_->setText(reason(snap.error));
                self->problem_->setVisible(true);
                return;
            }
            self->result_ = std::move(*out);
            self->ready_ = true;
            self->showCheck();
        });
}

void SplitDialog::showCheck() {
    QString html;
    for (const auto& item : result_.items) {
        const QString mark = item.level == analytics::AuditLevel::Warning ? QStringLiteral("⚠") : item.level == analytics::AuditLevel::Note ? QStringLiteral("ℹ")
                                                                                                                                              : QStringLiteral("✓");
        html += QStringLiteral("<p>%1 <b>%2</b><br>%3</p>").arg(mark, qs(item.title).toHtmlEscaped(), qs(item.detail).toHtmlEscaped());
    }
    check_->setText(html);
}

QString SplitDialog::checkText() const {
    if (!ready_) return {};
    QStringList lines;
    for (const auto& item : result_.items) lines << qs(item.title) + QStringLiteral(": ") + qs(item.detail);
    return lines.join(QLatin1Char('\n'));
}

void SplitDialog::exportTo(const QString& folder) {
    if (!valid_ || !services_.jobs || !services_.database) return;
    const std::filesystem::path dir(folder.toStdU16String());
    const std::string ext = format_->currentData().toString().toStdString();
    services_.jobs->submit(
        tr("Export splits of %1").arg(qs(base_.name)), JobLane::Background,
        [db = services_.database, base = base_, spec = spec(), dir, ext](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo made, makeTemp(conn, spec, base, ex));
            const int shares[3] = {spec.trainPercent, spec.validationPercent, spec.testPercent};
            for (int i = 0; i < 3; ++i) {
                if (shares[i] == 0) continue;
                const std::string name = data::transform::kSplitNames[i];
                // written next to the file first, so a failed export never leaves a cut-off file under the real name
                const std::filesystem::path file = dir / (name + ext), part = dir / (name + ".part" + ext);
                EDA_RETURN_IF_ERROR(data::executeStatement(conn, data::transform::splitCopySql(spec.column, made, name, part), ex));
                std::error_code ec;
                std::filesystem::rename(part, file, ec);
                if (ec) {
                    std::filesystem::remove(part, ec);
                    return Status{ErrorCode::IoError, "could not write " + name + ext + " in that folder"};
                }
            }
            return Status::ok();
        },
        [self = QPointer<SplitDialog>(this), folder](const JobSnapshot& snap) {
            if (!self) return;
            const bool ok = snap.state == JobState::Completed;
            emit self->exportFinished(ok, ok ? tr("Splits exported to %1").arg(QDir::toNativeSeparators(folder)) : qs(snap.error));
        });
}

}  // namespace eda::ui
