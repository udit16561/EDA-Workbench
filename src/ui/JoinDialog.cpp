#include "ui/JoinDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/JobController.h"

namespace eda::ui {
using data::rules::ColumnRole;
using data::transform::JoinCardinality;
using data::transform::JoinPreview;
using data::transform::JoinSpec;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
std::string chosen(const QComboBox* box) { return box->currentData().toString().toStdString(); }

void fillColumns(QComboBox* box, const data::DatasetInfo& d) {
    box->clear();
    box->addItem(JoinDialog::tr("(none)"), QString());
    for (const auto& c : d.columns) box->addItem(qs(c.name), qs(c.name));
}

}  // namespace

std::vector<std::pair<std::string, std::string>> suggestJoinKeys(const Services& services, const data::DatasetInfo& left,
                                                                 const data::DatasetInfo& right) {
    const auto lr = rolesOf(services, left), rr = rolesOf(services, right);
    std::vector<std::pair<std::string, std::string>> ids, others;
    for (const auto& a : left.columns) {
        for (const auto& b : right.columns) {
            if (qs(a.name).compare(qs(b.name), Qt::CaseInsensitive) != 0 || !data::transform::joinKeyTypesMatch(a.type, b.type)) continue;
            const auto either = [&](ColumnRole role) { return lr.of(a.name) == role || rr.of(b.name) == role; };
            if (either(ColumnRole::Id)) ids.emplace_back(a.name, b.name);
            else if (either(ColumnRole::Group) || either(ColumnRole::Timestamp)) others.emplace_back(a.name, b.name);
        }
    }
    auto& out = ids.empty() ? others : ids;
    if (out.size() > std::size_t(data::transform::kMaxJoinKeys)) out.resize(std::size_t(data::transform::kMaxJoinKeys));
    return out;
}

JoinDialog::JoinDialog(Services services, const data::DatasetInfo& left, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), left_(left) {
    for (const auto& d : services_.catalog->list())
        if (d.id != left_.id) others_.push_back(d);
    setWindowTitle(tr("Join datasets"));
    setObjectName("joinDialog");
    setMinimumWidth(560);
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Adds the columns of another dataset to the rows with the same key values and makes a new dataset; both "
                                "datasets stay as they were. The rows are counted before anything is joined."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);
    form_ = new QFormLayout;
    lay->addLayout(form_);
    auto* current = new QLabel(tr("%1 (%2 rows)").arg(qs(left_.name), number(left_.rowCount)), this);
    current->setTextFormat(Qt::PlainText);
    form_->addRow(tr("Dataset"), current);
    right_ = new QComboBox(this);
    right_->setObjectName("joinRight");
    for (const auto& d : others_) right_->addItem(tr("%1 (%2 rows)").arg(qs(d.name), number(d.rowCount)), d.id);
    form_->addRow(tr("Join with"), right_);
    mode_ = new QComboBox(this);
    mode_->setObjectName("joinMode");
    mode_->addItem(tr("Equal key values"), QStringLiteral("keys"));
    mode_->addItem(tr("Nearest time (as-of)"), QStringLiteral("time"));
    mode_->setToolTip(tr("Nearest time: each row gets the row of the other dataset at or before (or after) its time, e.g. the last "
                         "event before a reading."));
    form_->addRow(tr("Match by"), mode_);
    timeRow_ = new QWidget(this);
    {
        auto* h = new QHBoxLayout(timeRow_);
        h->setContentsMargins(0, 0, 0, 0);
        leftTime_ = new QComboBox(timeRow_);
        leftTime_->setObjectName("joinLeftTime");
        leftTime_->setAccessibleName(tr("Time column of the dataset"));
        rightTime_ = new QComboBox(timeRow_);
        rightTime_->setObjectName("joinRightTime");
        rightTime_->setAccessibleName(tr("Time column of the other dataset"));
        fillColumns(leftTime_, left_);
        h->addWidget(leftTime_, 1);
        h->addWidget(new QLabel(tr("~ time of"), timeRow_));
        h->addWidget(rightTime_, 1);
    }
    form_->addRow(tr("Time"), timeRow_);
    limitRow_ = new QWidget(this);
    {
        auto* h = new QHBoxLayout(limitRow_);
        h->setContentsMargins(0, 0, 0, 0);
        direction_ = new QComboBox(limitRow_);
        direction_->setObjectName("joinDirection");
        direction_->addItem(tr("Last row at or before"), QStringLiteral("backward"));
        direction_->addItem(tr("First row at or after"), QStringLiteral("forward"));
        tolerance_ = new QDoubleSpinBox(limitRow_);
        tolerance_->setObjectName("joinTolerance");
        tolerance_->setRange(0, 1e6);
        tolerance_->setDecimals(2);
        tolerance_->setSpecialValueText(tr("no limit"));
        tolerance_->setAccessibleName(tr("Time limit"));
        toleranceUnit_ = new QComboBox(limitRow_);
        toleranceUnit_->setObjectName("joinToleranceUnit");
        toleranceUnit_->addItem(tr("seconds"), 1.0);
        toleranceUnit_->addItem(tr("minutes"), 60.0);
        toleranceUnit_->addItem(tr("hours"), 3600.0);
        toleranceUnit_->addItem(tr("days"), 86400.0);
        toleranceUnit_->setCurrentIndex(1);
        h->addWidget(direction_, 1);
        h->addWidget(new QLabel(tr("within"), limitRow_));
        h->addWidget(tolerance_);
        h->addWidget(toleranceUnit_);
    }
    form_->addRow(tr("Take"), limitRow_);
    for (int i = 0; i < data::transform::kMaxJoinKeys; ++i) {
        KeyRow k;
        k.row = new QWidget(this);
        auto* h = new QHBoxLayout(k.row);
        h->setContentsMargins(0, 0, 0, 0);
        k.left = new QComboBox(k.row);
        k.left->setObjectName(QStringLiteral("joinLeftKey%1").arg(i));
        k.left->setAccessibleName(tr("Key column of the dataset"));
        k.right = new QComboBox(k.row);
        k.right->setObjectName(QStringLiteral("joinRightKey%1").arg(i));
        k.right->setAccessibleName(tr("Key column of the other dataset"));
        fillColumns(k.left, left_);
        h->addWidget(k.left, 1);
        h->addWidget(new QLabel(QStringLiteral("="), k.row));
        h->addWidget(k.right, 1);
        form_->addRow(i == 0 ? tr("Where") : tr("and"), k.row);
        connect(k.left, &QComboBox::currentIndexChanged, this, &JoinDialog::revalidate);
        connect(k.right, &QComboBox::currentIndexChanged, this, &JoinDialog::revalidate);
        keys_.push_back(k);
    }
    type_ = new QComboBox(this);
    type_->setObjectName("joinType");
    for (const char* t : {"left", "inner", "right", "full"}) type_->addItem(QString(), QString::fromLatin1(t));
    form_->addRow(tr("Keep"), type_);
    connect(mode_, &QComboBox::currentIndexChanged, this, [this] { fillRight(); });
    for (QComboBox* c : {leftTime_, rightTime_, direction_, toleranceUnit_}) connect(c, &QComboBox::currentIndexChanged, this, &JoinDialog::revalidate);
    connect(tolerance_, &QDoubleSpinBox::valueChanged, this, &JoinDialog::revalidate);
    name_ = new QLineEdit(this);
    name_->setObjectName("joinName");
    form_->addRow(tr("New dataset"), name_);

    const auto label = [&](const char* name) {
        auto* l = new QLabel(this);
        l->setObjectName(QLatin1String(name));
        l->setWordWrap(true);
        l->setTextFormat(Qt::PlainText);  // dataset and column names are never read as HTML
        lay->addWidget(l);
        return l;
    };
    summary_ = label("joinSummary");
    warnings_ = label("joinWarnings");
    warnings_->setProperty("role", "warning");
    anyway_ = new QCheckBox(tr("Join anyway: I expect several matches on both sides"), this);
    anyway_->setObjectName("joinAnyway");
    anyway_->hide();
    lay->addWidget(anyway_);
    problem_ = label("joinProblem");
    problem_->setProperty("role", "warning");
    lay->addStretch(1);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Join"));
    ok_->setObjectName("joinOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &JoinDialog::count);
    connect(type_, &QComboBox::currentIndexChanged, this, &JoinDialog::revalidate);
    connect(name_, &QLineEdit::textChanged, this, &JoinDialog::updateOk);
    connect(anyway_, &QCheckBox::toggled, this, &JoinDialog::updateOk);
    // start with a dataset that has a likely key
    for (std::size_t i = 0; i < others_.size(); ++i) {
        if (suggestJoinKeys(services_, left_, others_[i]).empty()) continue;
        right_->setCurrentIndex(int(i));
        break;
    }
    connect(right_, &QComboBox::currentIndexChanged, this, &JoinDialog::fillRight);
    fillRight();
}

JoinDialog::~JoinDialog() { cancelCount(); }

const data::DatasetInfo& JoinDialog::right() const { return others_[std::size_t(std::max(0, right_->currentIndex()))]; }

bool JoinDialog::byTime() const { return mode_ && mode_->currentData().toString() == QLatin1String("time"); }

void JoinDialog::fillType() {
    const QSignalBlocker b(type_);
    const QString keep = type_->currentData().toString();
    type_->clear();
    const QString l = qs(left_.name), r = qs(right().name);
    type_->addItem(tr("All rows of %1 (left join)").arg(l), QStringLiteral("left"));
    type_->addItem(tr("Only rows that match (inner join)"), QStringLiteral("inner"));
    if (!byTime()) {
        type_->addItem(tr("All rows of %1 (right join)").arg(r), QStringLiteral("right"));
        type_->addItem(tr("All rows of both (full join)"), QStringLiteral("full"));
    }
    if (const int i = type_->findData(keep); i >= 0) type_->setCurrentIndex(i);
}

void JoinDialog::setMode() {
    const bool t = byTime();
    form_->setRowVisible(timeRow_, t);
    form_->setRowVisible(limitRow_, t);
    if (auto* lbl = qobject_cast<QLabel*>(form_->labelForField(keys_[0].row))) lbl->setText(t ? tr("Same group") : tr("Where"));
    fillType();
}

void JoinDialog::proposeTimes() {
    // the same name on both sides first, else a timestamp role, else any date or time column
    const auto lr = rolesOf(services_, left_), rr = rolesOf(services_, right());
    const auto isTime = [](const data::ColumnInfo& c) { return c.type.rfind("TIMESTAMP", 0) == 0 || c.type == "DATE"; };
    std::string l, r;
    for (const auto& a : left_.columns)
        for (const auto& b : right().columns)
            if (l.empty() && isTime(a) && isTime(b) && qs(a.name).compare(qs(b.name), Qt::CaseInsensitive) == 0) l = a.name, r = b.name;
    const auto first = [&](const data::DatasetInfo& d, const auto& roles) {
        for (const auto& c : d.columns)
            if (roles.of(c.name) == ColumnRole::Timestamp && isTime(c)) return c.name;
        for (const auto& c : d.columns)
            if (isTime(c)) return c.name;
        return std::string();
    };
    if (l.empty()) l = first(left_, lr), r = first(right(), rr);
    const QSignalBlocker b1(leftTime_), b2(rightTime_);
    fillColumns(rightTime_, right());
    leftTime_->setCurrentIndex(std::max(0, leftTime_->findData(qs(l))));
    rightTime_->setCurrentIndex(std::max(0, rightTime_->findData(qs(r))));
}

void JoinDialog::fillRight() {
    const data::DatasetInfo& r = right();
    auto proposed = suggestJoinKeys(services_, left_, r);
    if (byTime()) {
        proposeTimes();
        // the time columns are not a group; only ids and groups are proposed
        std::erase_if(proposed, [&](const auto& k) { return k.first == chosen(leftTime_) || k.second == chosen(rightTime_); });
    }
    for (std::size_t i = 0; i < keys_.size(); ++i) {
        const QSignalBlocker b1(keys_[i].left), b2(keys_[i].right);
        fillColumns(keys_[i].right, r);
        const bool has = i < proposed.size();
        keys_[i].left->setCurrentIndex(has ? keys_[i].left->findData(qs(proposed[i].first)) : 0);
        keys_[i].right->setCurrentIndex(has ? keys_[i].right->findData(qs(proposed[i].second)) : 0);
    }
    setMode();
    if (!name_->isModified()) name_->setText(tr("%1 + %2").arg(qs(left_.name), qs(r.name)));
    revalidate();
}

JoinSpec JoinDialog::spec() const {
    JoinSpec s;
    s.type = chosen(type_);
    for (const auto& k : keys_)
        if (!chosen(k.left).empty() && !chosen(k.right).empty()) s.keys.emplace_back(chosen(k.left), chosen(k.right));
    if (byTime())
        s.asof = data::transform::AsOfSpec{chosen(leftTime_), chosen(rightTime_), direction_->currentData().toString().toStdString(),
                                           tolerance_->value() * toleranceUnit_->currentData().toDouble()};
    return s;
}

std::string JoinDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void JoinDialog::revalidate() {
    cancelCount();
    counted_ = false;
    summary_->clear();
    warnings_->clear();
    warnings_->hide();
    anyway_->setChecked(false);  // it was about other counts
    anyway_->hide();

    QString text;
    bool next = true;  // one empty row after the last pair in use
    for (const auto& k : keys_) {
        const bool l = !chosen(k.left).empty(), r = !chosen(k.right).empty();
        form_->setRowVisible(k.row, l || r || next);
        next = l && r;
        if (l != r && text.isEmpty()) text = tr("Choose both columns of a pair.");
    }
    if (text.isEmpty()) {
        if (const Status st = data::transform::validateJoinSpec(spec(), left_, right()); !st.isOk()) {
            text = qs(st.message());
            if (text.startsWith(QLatin1String("join: "))) text = text.mid(6);
            text[0] = text[0].toUpper();
        }
    }
    valid_ = text.isEmpty();
    problem_->setText(text);
    problem_->setVisible(!valid_);
    if (valid_) {
        summary_->setText(tr("Counting…"));
        timer_->start();
    }
    updateOk();
}

void JoinDialog::updateOk() {
    if (valid_) {
        problem_->setText(datasetName().empty() ? tr("Give the new dataset a name.") : QString());
        problem_->setVisible(!problem_->text().isEmpty());
    }
    ok_->setEnabled(valid_ && counted_ && !datasetName().empty() && (anyway_->isHidden() || anyway_->isChecked()));
    growToFit();
}

void JoinDialog::growToFit() {
    layout()->activate();
    if (const int h = layout()->totalHeightForWidth(width()); h > height()) resize(width(), h);
}

void JoinDialog::cancelCount() {
    ++generation_;
    timer_->stop();
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void JoinDialog::count() {
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    auto out = std::make_shared<JoinPreview>();
    job_ = services_.jobs->submit(
        tr("Count the join of %1 and %2").arg(qs(left_.name), qs(right().name)), JobLane::Interactive,
        [db = services_.database, s = spec(), l = left_, r = right(), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, data::transform::previewJoin(conn, s, l, r, ex));
            return Status::ok();
        },
        [self = QPointer<JoinDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->setText(tr("Could not count the rows: %1").arg(qs(snap.error)));
                return;
            }
            const JoinPreview& p = *out;
            const QString l = qs(self->left_.name), r = qs(self->right().name);
            QString how;
            switch (p.cardinality) {
                case JoinCardinality::NoMatch: how = tr("No rows match."); break;
                case JoinCardinality::OneToOne: how = tr("One-to-one: every row matches at most one row."); break;
                case JoinCardinality::OneToMany: how = tr("One-to-many: a row of %1 can match several rows of %2.").arg(l, r); break;
                case JoinCardinality::ManyToOne: how = tr("Many-to-one: several rows of %1 can match the same row of %2.").arg(l, r); break;
                case JoinCardinality::ManyToMany: how = tr("Many-to-many: rows on both sides match several rows."); break;
            }
            self->summary_->setText(tr("The result has %1 rows. %2\nRows with a match: %3 of %4 in %5, %6 of %7 in %8.")
                                        .arg(number(p.resultRows), how, number(p.left.matched), number(p.left.rows), l, number(p.right.matched),
                                             number(p.right.rows), r));
            QStringList lines;
            for (const auto& w : p.warnings) lines << QStringLiteral("• ") + qs(w);
            self->warnings_->setText(lines.join('\n'));
            self->warnings_->setVisible(!lines.isEmpty());
            self->anyway_->setVisible(p.cardinality == JoinCardinality::ManyToMany);
            self->counted_ = true;
            self->updateOk();
        });
}

}  // namespace eda::ui
