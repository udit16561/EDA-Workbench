#include "ui/ReviewDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/JobController.h"

namespace eda::ui {
using data::transform::ReviewItem;
using data::transform::ReviewQueue;

namespace {

QString reasonText(const ReviewItem& it) {
    const QString weak = QString::fromStdString(it.weakLabel), rules = QString::fromStdString(it.rules);
    QString text;
    if (it.reason == "conflict")
        text = weak.isEmpty() ? ReviewDialog::tr("The rules disagree, and it is a tie.") : ReviewDialog::tr("The rules disagree; most votes are for %1.").arg(weak);
    else if (it.reason == "doubtful")
        text = weak.isEmpty() ? ReviewDialog::tr("The label check doubts the label of this row.")
                                : ReviewDialog::tr("The label check doubts the label of this row; the rules say %1.").arg(weak);
    else if (it.reason == "group")
        text = ReviewDialog::tr("The rules say %1, but most rows of its text group have %2.").arg(weak, QString::fromStdString(it.groupLabel));
    else if (it.reason == "none")
        text = ReviewDialog::tr("No rule votes on this row.");
    else
        text = ReviewDialog::tr("All rules that vote say %1.").arg(weak);
    if (!rules.isEmpty()) text += QLatin1Char('\n') + ReviewDialog::tr("Votes: %1").arg(rules);
    return text;
}

}  // namespace

ReviewDialog::ReviewDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Review labels"));
    setObjectName("reviewDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("The most uncertain rows come first. Your label counts more than the rules. Nothing changes until you save; "
                                "then a new dataset version is made, and opening this window again shows the next rows."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);
    status_ = new QLabel(tr("Looking for uncertain rows…"), this);
    status_->setObjectName("reviewStatus");
    status_->setWordWrap(true);
    lay->addWidget(status_);
    reason_ = new QLabel(this);
    reason_->setObjectName("reviewReason");
    reason_->setTextFormat(Qt::PlainText);
    reason_->setWordWrap(true);
    lay->addWidget(reason_);

    values_ = new QTableWidget(0, 2, this);
    values_->setObjectName("reviewValues");
    values_->setHorizontalHeaderLabels({tr("Column"), tr("Value")});
    values_->verticalHeader()->hide();
    values_->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    values_->horizontalHeader()->setStretchLastSection(true);
    values_->setColumnWidth(0, 190);
    values_->setWordWrap(true);
    values_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    lay->addWidget(values_, 1);

    auto* row = new QHBoxLayout;
    auto* caption = new QLabel(tr("&Label"), this);
    label_ = new QComboBox(this);
    label_->setObjectName("reviewLabel");
    label_->setEditable(true);
    label_->setInsertPolicy(QComboBox::NoInsert);
    label_->setMinimumWidth(220);
    label_->setToolTip(tr("Choose a label or type a new one"));
    caption->setBuddy(label_);
    back_ = new QPushButton(tr("Back"), this);
    back_->setObjectName("reviewBack");
    skip_ = new QPushButton(tr("Skip"), this);
    skip_->setObjectName("reviewSkip");
    skip_->setToolTip(tr("Go to the next row without a decision; a decision made earlier for this row is removed"));
    confirm_ = new QPushButton(tr("Confirm and next"), this);
    confirm_->setObjectName("reviewConfirm");
    row->addWidget(caption);
    row->addWidget(label_, 1);
    row->addWidget(back_);
    row->addWidget(skip_);
    row->addWidget(confirm_);
    lay->addLayout(row);

    problem_ = new QLabel(this);
    problem_->setObjectName("reviewProblem");
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    save_ = bb->button(QDialogButtonBox::Save);
    save_->setObjectName("reviewSave");
    for (QPushButton* b : {back_, skip_, save_, bb->button(QDialogButtonBox::Cancel)}) b->setAutoDefault(false);
    confirm_->setDefault(true);  // Enter confirms the row, it never saves and closes
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &ReviewDialog::reject);
    lay->addWidget(bb);

    connect(back_, &QPushButton::clicked, this, [this] { showRow(pos_ - 1); });
    connect(skip_, &QPushButton::clicked, this, [this] {
        decided_.erase(pos_);
        showRow(pos_ + 1);
    });
    connect(confirm_, &QPushButton::clicked, this, &ReviewDialog::decide);
    connect(label_, &QComboBox::editTextChanged, this, &ReviewDialog::updateButtons);
    resize(760, 620);
    updateButtons();
    load();
}

std::vector<data::transform::ReviewDecision> ReviewDialog::decisions() const {
    std::vector<data::transform::ReviewDecision> out;
    for (const auto& [pos, label] : decided_) {
        const ReviewItem& it = queue_.items[std::size_t(pos)];
        out.push_back({it.row, it.check, label.toStdString()});
    }
    return out;
}

void ReviewDialog::reject() {
    if (!decided_.empty() && !warned_) {
        warned_ = true;
        problem_->setText(tr("%n decision(s) are not saved. Cancel again to discard them.", nullptr, int(decided_.size())));
        return;
    }
    QDialog::reject();
}

void ReviewDialog::load() {
    if (!services_.jobs || !services_.database) return;
    auto out = std::make_shared<ReviewQueue>();
    services_.jobs->submit(
        tr("Find rows to review"), JobLane::Interactive,
        [db = services_.database, base = base_, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, data::transform::reviewQueue(conn, base, kQueueRows, ex));
            return Status::ok();
        },
        [self = QPointer<ReviewDialog>(this), out](const JobSnapshot& snap) {
            if (!self) return;
            if (snap.state != JobState::Completed) {
                self->status_->setText(tr("Could not find rows to review: %1").arg(QString::fromStdString(snap.error)));
                return;
            }
            self->queue_ = std::move(*out);
            for (const auto& l : self->queue_.labels) self->label_->addItem(QString::fromStdString(l));
            self->ready_ = true;
            self->showRow(0);
        });
}

void ReviewDialog::showRow(int position) {
    const int n = int(queue_.items.size());
    pos_ = std::clamp(position, 0, n);  // n = the end of the list
    values_->setRowCount(0);
    if (pos_ < n) {
        const ReviewItem& it = queue_.items[std::size_t(pos_)];
        reason_->setText(reasonText(it));
        values_->setRowCount(int(it.values.size()));
        for (int r = 0; r < int(it.values.size()); ++r) {
            values_->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(it.values[std::size_t(r)].first)));
            values_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(it.values[std::size_t(r)].second)));
        }
        const auto done = decided_.find(pos_);
        label_->setEditText(done != decided_.end() ? done->second : QString::fromStdString(it.weakLabel));
        label_->setFocus();
    } else {
        reason_->setText(n == 0 ? tr("Every row has a reviewed label.") : tr("End of this list. Save the decisions; opening this window again shows the next rows."));
        label_->setEditText({});
    }
    updateButtons();
}

void ReviewDialog::decide() {
    const QString label = label_->currentText().trimmed();
    if (!ready_ || pos_ >= int(queue_.items.size()) || label.isEmpty()) return;
    decided_[pos_] = label;
    if (label_->findText(label, Qt::MatchExactly | Qt::MatchCaseSensitive) < 0) label_->addItem(label);
    showRow(pos_ + 1);
}

void ReviewDialog::updateButtons() {
    const int n = int(queue_.items.size());
    const bool onRow = ready_ && pos_ < n;
    const QString label = label_->currentText().trimmed();
    const bool tooLong = label.toUtf8().size() > data::transform::kMaxLabelLength;
    label_->setEnabled(onRow);
    back_->setEnabled(ready_ && pos_ > 0);
    skip_->setEnabled(onRow);
    confirm_->setEnabled(onRow && !label.isEmpty() && !tooLong);
    save_->setEnabled(!decided_.empty());
    save_->setText(decided_.empty() ? tr("Save") : tr("Save %n decision(s)", nullptr, int(decided_.size())));
    problem_->setText(onRow && tooLong ? tr("This label is too long.") : QString());
    warned_ = false;
    if (!ready_) return;
    const QLocale loc;
    status_->setText((onRow ? tr("Row %1 of the %2 shown.").arg(pos_ + 1).arg(n) + QLatin1Char(' ') : QString()) +
                     tr("Without a reviewed label: %1 rows. Reviewed: %2. Decisions to save: %3.")
                         .arg(loc.toString(qulonglong(queue_.open)), loc.toString(qulonglong(queue_.reviewed)), loc.toString(int(decided_.size()))));
}

}  // namespace eda::ui
