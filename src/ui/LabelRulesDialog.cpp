#include "ui/LabelRulesDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/JobController.h"

namespace eda::ui {
using data::transform::LabelRule;
using data::transform::LabelRuleReport;

namespace {

enum Col { kName, kKind, kColumn, kWhat, kLabel, kVotes, kOverlap, kConflict, kCorrect, kColumns };

QString count(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString share(std::uint64_t part, std::uint64_t all) {
    return all ? QLocale().toString(100.0 * double(part) / double(all), 'f', 1) + QLatin1Char('%') : QStringLiteral("–");
}

}  // namespace

LabelRulesDialog::LabelRulesDialog(Services services, const data::DatasetInfo& base, const std::vector<LabelRule>& rules, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Label rows with rules"));
    setObjectName("labelRulesDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Each rule votes for its label on the rows it matches. A row gets the label with the most votes; a tie gives no label. "
                                "The result is a new dataset version; the labels are suggestions to review, not facts."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    table_ = new QTableWidget(0, kColumns, this);
    table_->setObjectName("labelRules");
    table_->setHorizontalHeaderLabels({tr("Rule"), tr("Kind"), tr("Column"), tr("Looks for"), tr("Label"), tr("Votes"), tr("Overlap"),
                                       tr("Conflict"), tr("Correct")});
    const char* const tips[kColumns] = {
        QT_TR_NOOP("A short name; it is listed in the column weak_rules"),
        QT_TR_NOOP("Values: the column is one of these. Text pattern: a regular expression found anywhere in the text. SQL condition: any condition on the columns of one row."),
        QT_TR_NOOP("The column that values and text patterns look at"),
        QT_TR_NOOP("Values, separated by commas; or a pattern such as late|delayed (upper and lower case are the same); or a condition such as amount > 100 AND city = 'Oslo'"),
        QT_TR_NOOP("The label this rule votes for"),
        QT_TR_NOOP("Rows this rule votes on (coverage)"),
        QT_TR_NOOP("Rows where at least one other rule votes too"),
        QT_TR_NOOP("Rows where another rule votes for a different label"),
        QT_TR_NOOP("Votes that agree with the reviewed label, on reviewed rows. The review shows uncertain rows first, so this is usually lower than on all rows."),
    };
    for (int c = 0; c < kColumns; ++c) table_->horizontalHeaderItem(c)->setToolTip(tr(tips[c]));
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(kWhat, QHeaderView::Stretch);
    table_->setColumnWidth(kName, 130);
    table_->setColumnWidth(kKind, 130);
    table_->setColumnWidth(kColumn, 140);
    table_->setColumnWidth(kLabel, 110);
    for (int c = kVotes; c < kColumns; ++c) table_->setColumnWidth(c, 120);
    table_->setMinimumHeight(170);
    lay->addWidget(table_, 3);

    auto* buttons = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add rule"), this);
    add->setObjectName("labelRuleAdd");
    remove_ = new QPushButton(tr("Remove rule"), this);
    remove_->setObjectName("labelRuleRemove");
    buttons->addWidget(add);
    buttons->addWidget(remove_);
    buttons->addStretch();
    lay->addLayout(buttons);

    summary_ = new QLabel(this);
    summary_->setObjectName("labelRulesSummary");
    summary_->setTextFormat(Qt::PlainText);
    summary_->setWordWrap(true);
    lay->addWidget(summary_);
    matrixTitle_ = new QLabel(tr("Conflicts between rules: rows where both vote for different labels, of the rows where both vote"), this);
    matrixTitle_->setWordWrap(true);
    lay->addWidget(matrixTitle_);
    matrix_ = new QTableWidget(this);
    matrix_->setObjectName("labelRulesMatrix");
    matrix_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    matrix_->setMinimumHeight(120);
    lay->addWidget(matrix_, 2);

    auto* form = new QFormLayout;
    const QString baseName = QString::fromStdString(base.name);
    name_ = new QLineEdit(data::transform::hasRuleLabels(base) ? baseName : baseName + tr(" · rule labels"), this);
    name_->setObjectName("labelRulesName");
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);

    problem_ = new QLabel(this);
    problem_->setObjectName("labelRulesProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Label rows"));
    ok_->setObjectName("labelRulesOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    countTimer_ = new QTimer(this);
    countTimer_->setSingleShot(true);
    countTimer_->setInterval(300);
    connect(countTimer_, &QTimer::timeout, this, &LabelRulesDialog::recount);
    connect(table_, &QTableWidget::cellChanged, this, &LabelRulesDialog::revalidate);
    connect(name_, &QLineEdit::textChanged, this, &LabelRulesDialog::updateOk);
    connect(add, &QPushButton::clicked, this, [this] {
        addRule({});
        table_->selectRow(table_->rowCount() - 1);
        revalidate();
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        const int row = table_->currentRow() >= 0 ? table_->currentRow() : table_->rowCount() - 1;
        if (row >= 0) table_->removeRow(row);
        revalidate();
    });
    resize(1180, 660);
    setRules(rules.empty() ? std::vector<LabelRule>(1) : rules);
}

void LabelRulesDialog::setRules(const std::vector<LabelRule>& rules) {
    table_->setRowCount(0);
    for (const auto& r : rules) addRule(r);
    revalidate();
}

void LabelRulesDialog::addRule(const LabelRule& rule) {
    const QSignalBlocker block(table_);
    const int row = table_->rowCount();
    table_->insertRow(row);
    const auto text = [&](int c, const std::string& s) { table_->setItem(row, c, new QTableWidgetItem(QString::fromStdString(s))); };
    QString name = QString::fromStdString(rule.name);
    for (int n = row + 1; name.isEmpty(); ++n) {  // the first free "rule N"
        const QString candidate = tr("rule %1").arg(n);
        bool used = false;
        for (int r = 0; r < row; ++r) used = used || table_->item(r, kName)->text().compare(candidate, Qt::CaseInsensitive) == 0;
        if (!used) name = candidate;
    }
    table_->setItem(row, kName, new QTableWidgetItem(name));
    std::string what = rule.kind == "pattern" ? rule.pattern : rule.condition;
    if (rule.kind == "values") {
        what.clear();
        for (const auto& v : rule.values) what += (what.empty() ? "" : ", ") + v;
    }
    text(kWhat, what);
    text(kLabel, rule.label);
    for (int c = kVotes; c < kColumns; ++c) {
        auto* item = new QTableWidgetItem;
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table_->setItem(row, c, item);
    }

    auto* kind = new QComboBox(table_);
    kind->addItem(tr("Text pattern"), "pattern");
    kind->addItem(tr("Values"), "values");
    kind->addItem(tr("SQL condition"), "sql");
    auto* column = new QComboBox(table_);
    for (const auto& c : base_.columns) column->addItem(QString::fromStdString(c.name));
    if (rule.kind.empty()) {  // a new rule: a pattern on the first text column, else values
        const auto it = std::find_if(base_.columns.begin(), base_.columns.end(), [](const auto& c) { return c.type == "VARCHAR"; });
        kind->setCurrentIndex(it == base_.columns.end() ? 1 : 0);
        if (it != base_.columns.end()) column->setCurrentIndex(int(it - base_.columns.begin()));
    } else {
        kind->setCurrentIndex(kind->findData(QString::fromStdString(rule.kind)));
        column->setCurrentIndex(column->findText(QString::fromStdString(rule.column)));
    }
    table_->setCellWidget(row, kKind, kind);
    table_->setCellWidget(row, kColumn, column);
    table_->setRowHeight(row, std::max(table_->rowHeight(row), kind->sizeHint().height()));
    updateRow(row);
    connect(kind, &QComboBox::currentIndexChanged, this, [this, kind] {
        for (int r = 0; r < table_->rowCount(); ++r)
            if (table_->cellWidget(r, kKind) == kind) updateRow(r);
        revalidate();
    });
    connect(column, &QComboBox::currentIndexChanged, this, &LabelRulesDialog::revalidate);
}

void LabelRulesDialog::updateRow(int row) {
    const QString kind = qobject_cast<QComboBox*>(table_->cellWidget(row, kKind))->currentData().toString();
    table_->cellWidget(row, kColumn)->setEnabled(kind != QLatin1String("sql"));  // a condition names its columns itself
}

std::vector<LabelRule> LabelRulesDialog::rules() const {
    std::vector<LabelRule> out;
    for (int row = 0; row < table_->rowCount(); ++row) {
        const auto text = [&](int c) { return table_->item(row, c)->text(); };
        LabelRule r;
        r.name = text(kName).trimmed().toStdString();
        r.kind = qobject_cast<QComboBox*>(table_->cellWidget(row, kKind))->currentData().toString().toStdString();
        r.label = text(kLabel).trimmed().toStdString();
        if (r.kind == "sql") {
            r.condition = text(kWhat).trimmed().toStdString();
        } else {
            r.column = qobject_cast<QComboBox*>(table_->cellWidget(row, kColumn))->currentText().toStdString();
            if (r.kind == "pattern") {
                r.pattern = text(kWhat).toStdString();
            } else {
                for (const QString& v : text(kWhat).split(',', Qt::SkipEmptyParts))
                    if (!v.trimmed().isEmpty()) r.values.push_back(v.trimmed().toStdString());
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

std::string LabelRulesDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void LabelRulesDialog::revalidate() {
    ++generation_;
    counted_ = false;
    {
        const QSignalBlocker block(table_);
        for (int r = 0; r < table_->rowCount(); ++r)
            for (int c = kVotes; c < kColumns; ++c) table_->item(r, c)->setText({});
    }
    matrix_->setRowCount(0);
    matrix_->setColumnCount(0);
    remove_->setEnabled(table_->rowCount() > 0);
    const Status st = data::transform::validateLabelRules(rules(), base_);
    QString text;
    if (!st.isOk()) {
        text = QString::fromStdString(st.message()).remove(QStringLiteral("label rules: "));
        text[0] = text[0].toUpper();
        countTimer_->stop();
        summary_->clear();
    } else {
        countTimer_->start();
        summary_->setText(tr("Counting…"));
    }
    problem_->setText(text);
    updateOk();
}

void LabelRulesDialog::updateOk() {
    ok_->setEnabled(counted_ && !datasetName().empty());
    ok_->setToolTip(!counted_ ? tr("Waits for valid rules and their counts") : datasetName().empty() ? tr("Give the new dataset a name") : QString());
}

void LabelRulesDialog::recount() {
    if (!services_.jobs || !services_.database) return;
    auto out = std::make_shared<LabelRuleReport>();
    services_.jobs->submit(
        tr("Count labelling rules"), JobLane::Interactive,
        [db = services_.database, rules = rules(), base = base_, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, data::transform::labelRuleReport(conn, rules, base, ex));
            return Status::ok();
        },
        [self = QPointer<LabelRulesDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            if (snap.state != JobState::Completed) {
                self->summary_->clear();
                self->problem_->setText(tr("Could not count: %1").arg(QString::fromStdString(snap.error).remove(QStringLiteral("label rules: "))));
                return;
            }
            self->showReport(*out);
            self->counted_ = true;
            self->updateOk();
        });
}

void LabelRulesDialog::showReport(const LabelRuleReport& rep) {
    const QSignalBlocker block(table_);
    const int n = table_->rowCount();
    QStringList names;
    for (int r = 0; r < n; ++r) {
        const auto& s = rep.rules[std::size_t(r)];
        const auto cell = [&](int c, std::uint64_t part, std::uint64_t all) {
            table_->item(r, c)->setText(QStringLiteral("%1 (%2)").arg(count(part), share(part, all)));
        };
        cell(kVotes, s.votes, rep.rows);
        cell(kOverlap, s.overlaps, rep.rows);
        cell(kConflict, s.conflicts, rep.rows);
        table_->item(r, kCorrect)->setText(s.judged ? tr("%1 of %2").arg(count(s.correct), count(s.judged)) : QStringLiteral("–"));
        names << table_->item(r, kName)->text();
    }
    std::uint64_t labelled = 0;
    QStringList perLabel;
    for (const auto& [label, rows] : rep.labels) {
        labelled += rows;
        perLabel << QStringLiteral("%1: %2").arg(QString::fromStdString(label), count(rows));
    }
    QString text = tr("%1 of %2 rows get a label (%3). Without a vote: %4. Rules disagree on %5 rows, and %6 of them are a tie without a label.")
                       .arg(count(labelled), count(rep.rows), share(labelled, rep.rows), count(rep.rows - rep.covered), count(rep.conflicted), count(rep.tied));
    text += QLatin1Char('\n') + perLabel.join(QStringLiteral("   "));
    if (rep.judged)
        text += QLatin1Char('\n') + tr("On reviewed rows, %1 of %2 rule labels are correct (%3); the review shows uncertain rows first, so this is usually lower than on all rows.")
                                        .arg(count(rep.correct), count(rep.judged), share(rep.correct, rep.judged));
    summary_->setText(text);

    matrix_->setRowCount(n);
    matrix_->setColumnCount(n);
    matrix_->setHorizontalHeaderLabels(names);
    matrix_->setVerticalHeaderLabels(names);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const auto both = rep.overlap[std::size_t(i)][std::size_t(j)], differ = rep.conflict[std::size_t(i)][std::size_t(j)];
            auto* item = new QTableWidgetItem(i == j ? QStringLiteral("–") : tr("%1 of %2").arg(count(differ), count(both)));
            item->setTextAlignment(Qt::AlignCenter);
            if (i != j) {
                item->setToolTip(tr("%1 and %2 both vote on %3 rows, for different labels on %4").arg(names[i], names[j], count(both), count(differ)));
                QFont f = item->font();
                f.setBold(differ > 0);
                item->setFont(f);
            }
            matrix_->setItem(i, j, item);
        }
    }
    matrix_->resizeColumnsToContents();
}

}  // namespace eda::ui
