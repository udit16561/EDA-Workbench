#include "ui/ValidationDialog.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <filesystem>
#include <fstream>
#include <memory>

#include "ui/JobController.h"

namespace eda::ui {
namespace {

namespace v = analytics::validation;

enum Col { kName, kType, kNotNull, kMin, kMax, kUnique, kAllowed, kCols };

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(const std::optional<double>& d) { return d ? QString::number(*d, 'g', 15) : QString(); }

QTableWidgetItem* checkItem(bool on) {
    auto* item = new QTableWidgetItem;
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    return item;
}
QTableWidgetItem* textItem(const QString& text, bool editable, const QString& tip = {}) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(editable ? Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable : Qt::ItemIsSelectable);
    if (!tip.isEmpty()) item->setToolTip(tip);
    return item;
}

Status writeText(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (!out) return Status{ErrorCode::IoError, "could not write " + file.filename().string() + " in that folder"};
    return Status::ok();
}

}  // namespace

ValidationDialog::ValidationDialog(Services services, const data::DatasetInfo& base, std::optional<v::RuleSet> saved, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Validation rules"));
    setObjectName("validationDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Rules every version of “%1” should follow. Check now shows what fails; saved rules are also checked when "
                                "the recipe runs without a window (--run), and Export pandera… gives the same rules as Python code.")
                                 .arg(qs(base_.name).toHtmlEscaped()),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    table_ = new QTableWidget(int(base_.columns.size()), kCols, this);
    table_->setObjectName("validationTable");
    table_->setHorizontalHeaderLabels({tr("Column"), tr("Type"), tr("No missing values"), tr("Min"), tr("Max"), tr("No repeated values"),
                                       tr("Allowed values")});
    table_->horizontalHeaderItem(kAllowed)->setToolTip(tr("Text columns: the only values allowed, separated by commas. Empty = any value."));
    table_->horizontalHeaderItem(kMin)->setToolTip(tr("Number columns: the smallest value allowed (included). Empty = no limit."));
    table_->horizontalHeaderItem(kMax)->setToolTip(tr("Number columns: the largest value allowed (included). Empty = no limit."));
    table_->verticalHeader()->setVisible(false);
    table_->horizontalHeader()->setStretchLastSection(true);
    lay->addWidget(table_, 1);

    auto* heading = new QLabel(tr("Result"), this);
    heading->setProperty("role", "heading");
    lay->addWidget(heading);
    result_ = new QLabel(tr("Not checked yet."), this);
    result_->setObjectName("validationResult");
    result_->setTextFormat(Qt::RichText);
    result_->setWordWrap(true);
    lay->addWidget(result_);
    problem_ = new QLabel(this);
    problem_->setObjectName("validationProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    problem_->setVisible(false);
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    suggest_ = bb->addButton(tr("Suggest from data"), QDialogButtonBox::ActionRole);
    suggest_->setObjectName("validationSuggest");
    suggest_->setToolTip(tr("Start again from the data: the types, no missing values where there are none, the limits of Project settings, "
                            "no repeated values for id columns, and the values of category columns with at most %1.")
                             .arg(v::kSuggestAllowedMax));
    check_ = bb->addButton(tr("Check now"), QDialogButtonBox::ActionRole);
    check_->setObjectName("validationCheck");
    export_ = bb->addButton(tr("Export pandera…"), QDialogButtonBox::ActionRole);
    export_->setObjectName("validationExport");
    export_->setToolTip(tr("Write the rules as a pandera schema (schema.py) and a check script (check.py) for any Parquet or CSV file."));
    for (QPushButton* b : {suggest_, check_, export_}) b->setAutoDefault(false);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Save rules"));
    ok_->setObjectName("validationOk");
    ok_->setToolTip(tr("Keep the rules in the project; they are checked on every run without a window."));
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(suggest_, &QPushButton::clicked, this, &ValidationDialog::suggest);
    connect(check_, &QPushButton::clicked, this, &ValidationDialog::runCheck);
    connect(export_, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Export pandera schema to folder"));
        if (!dir.isEmpty()) exportTo(dir);
    });
    connect(table_, &QTableWidget::itemChanged, this, [this] {
        if (!filling_) changed();
    });
    lay->addWidget(bb);
    resize(900, 600);

    if (saved) {
        fill(*saved);
    } else {
        fill(v::RuleSet{base_.name, {}});
        suggest();
    }
}

ValidationDialog::~ValidationDialog() { cancelJob(); }

void ValidationDialog::fill(const v::RuleSet& rules) {
    filling_ = true;
    for (int row = 0; row < int(base_.columns.size()); ++row) {
        const auto& c = base_.columns[std::size_t(row)];
        v::ColumnRule r{c.name, c.type};
        for (const auto& known : rules.columns)
            if (known.column == c.name) r = known;
        const v::Kind kind = v::kindOf(r.type);
        const bool isNumber = kind == v::Kind::Integer || kind == v::Kind::Decimal, isText = kind == v::Kind::Text;
        table_->setItem(row, kName, textItem(qs(c.name), false));
        auto* type = textItem(tr(v::toString(kind)), false, qs(r.type));
        type->setData(Qt::UserRole, qs(r.type));
        table_->setItem(row, kType, type);
        table_->setItem(row, kNotNull, checkItem(r.notNull));
        table_->setItem(row, kMin, textItem(number(r.min), isNumber));
        table_->setItem(row, kMax, textItem(number(r.max), isNumber));
        table_->setItem(row, kUnique, checkItem(r.unique));
        QStringList allowed;
        for (const auto& a : r.allowed) allowed << qs(a);
        table_->setItem(row, kAllowed, textItem(allowed.join(QStringLiteral(", ")), isText));
    }
    table_->resizeColumnsToContents();
    filling_ = false;
    changed();
}

Result<v::RuleSet> ValidationDialog::rules() const {
    v::RuleSet rules{base_.name, {}};
    for (int row = 0; row < table_->rowCount(); ++row) {
        v::ColumnRule r;
        r.column = table_->item(row, kName)->text().toStdString();
        r.type = table_->item(row, kType)->data(Qt::UserRole).toString().toStdString();
        r.notNull = table_->item(row, kNotNull)->checkState() == Qt::Checked;
        r.unique = table_->item(row, kUnique)->checkState() == Qt::Checked;
        for (const int col : {kMin, kMax}) {
            const QString text = table_->item(row, col)->text().trimmed();
            if (text.isEmpty()) continue;
            bool ok = false;
            const double d = text.toDouble(&ok);
            if (!ok)
                return Status{ErrorCode::InvalidArgument, tr("%1 of %2 is not a number.").arg(col == kMin ? tr("Min") : tr("Max"), qs(r.column)).toStdString()};
            (col == kMin ? r.min : r.max) = d;
        }
        for (const QString& a : table_->item(row, kAllowed)->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (!a.trimmed().isEmpty()) r.allowed.push_back(a.trimmed().toStdString());
        rules.columns.push_back(std::move(r));
    }
    EDA_RETURN_IF_ERROR(v::validateRules(rules));
    return rules;
}

QString ValidationDialog::problem() const { return problem_->isHidden() ? QString() : problem_->text(); }

void ValidationDialog::changed() {
    const auto r = rules();
    QString text;
    if (!r) {
        text = qs(r.status().message());
        if (!text.isEmpty()) text[0] = text[0].toUpper();
    }
    problem_->setText(text);
    problem_->setVisible(!text.isEmpty());
    ok_->setEnabled(r.isOk() && !running_);
    check_->setEnabled(r.isOk() && !running_);
    export_->setEnabled(r.isOk());
    suggest_->setEnabled(!running_);
    if (!running_ && !resultText_.isEmpty()) {
        resultText_.clear();
        result_->setText(tr("The rules changed: check again."));
    }
}

void ValidationDialog::cancelJob() {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = false;
}

void ValidationDialog::suggest() {
    if (!services_.jobs || !services_.database) return;
    cancelJob();
    v::SuggestHints hints;
    const auto roles = rolesOf(services_, base_);
    hints.ids.insert(roles.ids.begin(), roles.ids.end());
    hints.categories.insert(roles.categories.begin(), roles.categories.end());
    if (services_.analysis) hints.limits = services_.analysis->limits;
    running_ = true;
    result_->setText(tr("Looking at the data…"));
    changed();
    auto out = std::make_shared<v::RuleSet>();
    job_ = services_.jobs->submit(
        tr("Suggest validation rules for %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, hints, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, v::suggest(conn, base, hints, ex));
            return Status::ok();
        },
        [self = QPointer<ValidationDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state == JobState::Completed) {
                self->fill(*out);
                self->result_->setText(tr("Suggested from the data: check the rules, then Check now."));
            } else {
                self->result_->setText(tr("Could not look at the data: %1").arg(qs(snap.error).toHtmlEscaped()));
                self->changed();
            }
        });
}

void ValidationDialog::runCheck() {
    auto r = rules();
    if (!r || !services_.jobs || !services_.database) return;
    cancelJob();
    running_ = true;
    result_->setText(tr("Checking…"));
    changed();
    auto out = std::make_shared<v::CheckResult>();
    job_ = services_.jobs->submit(
        tr("Check the validation rules of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, rules = *r, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, v::check(conn, base.relation, base.columns, rules, ex));
            return Status::ok();
        },
        [self = QPointer<ValidationDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->result_->setText(tr("Could not check: %1").arg(qs(snap.error).toHtmlEscaped()));
                return self->changed();
            }
            QStringList lines;
            QString html;
            if (out->passed()) {
                lines << tr("All %1 rules pass on %L2 rows.").arg(out->rules).arg(out->rows);
                html = QStringLiteral("✓ ") + lines.back().toHtmlEscaped();
            } else {
                lines << tr("%1 of %2 rules fail on %L3 rows:").arg(out->failures.size()).arg(out->rules).arg(out->rows);
                html = QStringLiteral("<p>⚠ <b>%1</b></p>").arg(lines.back().toHtmlEscaped());
                for (const auto& f : out->failures) {
                    lines << qs(v::summaryLine(f));
                    html += QStringLiteral("%1<br>").arg(lines.back().toHtmlEscaped());
                }
            }
            self->changed();
            self->resultText_ = lines.join(QLatin1Char('\n'));
            self->result_->setText(html);
        });
}

void ValidationDialog::exportTo(const QString& folder) {
    auto r = rules();
    if (!r || !services_.jobs) return;
    const std::filesystem::path dir(folder.toStdU16String());
    services_.jobs->submit(
        tr("Export the validation rules of %1").arg(qs(base_.name)), JobLane::Background,
        [rules = *r, dir, version = QCoreApplication::applicationVersion().toStdString()](JobContext&) -> Status {
            EDA_RETURN_IF_ERROR(writeText(dir / v::kSchemaFile, v::panderaSchema(rules, version)));
            return writeText(dir / v::kCheckFile, v::checkScript(rules));
        },
        [self = QPointer<ValidationDialog>(this), folder](const JobSnapshot& snap) {
            if (!self) return;
            const bool ok = snap.state == JobState::Completed;
            emit self->exportFinished(ok, ok ? tr("pandera schema and check script saved in %1").arg(QDir::toNativeSeparators(folder)) : qs(snap.error));
        });
}

}  // namespace eda::ui
