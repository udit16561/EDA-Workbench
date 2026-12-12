#include "ui/CleanDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSignalBlocker>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "ui/JobController.h"

namespace eda::ui {
using data::transform::CleanCounts;
using data::transform::CleanSpec;

namespace {
QString count(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
}  // namespace

CleanDialog::CleanDialog(Services services, const data::DatasetInfo& base, const std::string& column, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Clean a column"));
    setObjectName("cleanDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Changes one column and makes a new dataset version; the original stays as it was. The numbers below show what changes before you apply it."), this);
    intro->setWordWrap(true);
    lay->addWidget(intro);
    auto* form = new QFormLayout;
    lay->addLayout(form);

    column_ = new QComboBox(this);
    column_->setObjectName("cleanColumn");
    for (const auto& c : base.columns) column_->addItem(QString::fromStdString(c.name), QString::fromStdString(c.name));
    if (int i = column_->findData(QString::fromStdString(column)); i >= 0) column_->setCurrentIndex(i);
    action_ = new QComboBox(this);
    action_->setObjectName("cleanAction");
    action_->addItem(tr("Treat codes as missing (such as -999 or n/a)"), "sentinel");
    action_->addItem(tr("Convert units"), "unit");
    action_->addItem(tr("Flag outliers (nothing is removed)"), "outlier_flag");
    action_->addItem(tr("Fix category spellings"), "spelling");

    pages_ = new QStackedWidget(this);
    // sentinel
    auto* sPage = new QWidget(pages_);
    auto* sForm = new QFormLayout(sPage);
    values_ = new QLineEdit(sPage);
    values_->setObjectName("cleanValues");
    values_->setPlaceholderText(tr("for example -999, 9999"));
    values_->setToolTip(tr("Values separated by commas. Rows with one of them get a missing value; no row is removed."));
    findCodes_ = new QPushButton(tr("Find likely codes"), sPage);
    findCodes_->setObjectName("cleanFindCodes");
    sForm->addRow(tr("Values"), values_);
    sForm->addRow(QString(), findCodes_);
    pages_->addWidget(sPage);
    // unit
    auto* uPage = new QWidget(pages_);
    auto* uForm = new QFormLayout(uPage);
    kind_ = new QComboBox(uPage);
    kind_->setObjectName("cleanKind");
    from_ = new QComboBox(uPage);
    from_->setObjectName("cleanFrom");
    to_ = new QComboBox(uPage);
    to_->setObjectName("cleanTo");
    for (const auto& g : data::transform::unitGroups()) kind_->addItem(QString::fromStdString(g.kind));
    uForm->addRow(tr("Kind"), kind_);
    uForm->addRow(tr("Values are in"), from_);
    uForm->addRow(tr("Convert to"), to_);
    pages_->addWidget(uPage);
    // outliers
    auto* oPage = new QWidget(pages_);
    auto* oForm = new QFormLayout(oPage);
    method_ = new QComboBox(oPage);
    method_->setObjectName("cleanMethod");
    method_->addItem(tr("Outside the box fences (IQR)"), "iqr");
    method_->addItem(tr("Far from the mean (z-score)"), "zscore");
    k_ = new QDoubleSpinBox(oPage);
    k_->setObjectName("cleanK");
    k_->setRange(0.1, 100);
    k_->setSingleStep(0.5);
    k_->setValue(1.5);
    k_->setToolTip(tr("IQR: how many box widths beyond the quartiles (1.5 is the usual choice). Z-score: how many standard deviations from the mean (3 is usual)."));
    oForm->addRow(tr("Method"), method_);
    oForm->addRow(tr("Factor"), k_);
    pages_->addWidget(oPage);
    // spellings
    auto* pPage = new QWidget(pages_);
    auto* pLay = new QVBoxLayout(pPage);
    pLay->setContentsMargins(0, 0, 0, 0);
    mapping_ = new QPlainTextEdit(pPage);
    mapping_->setObjectName("cleanMapping");
    mapping_->setPlaceholderText(tr("One per line: old spelling -> new spelling"));
    mapping_->setMaximumHeight(120);
    findSpellings_ = new QPushButton(tr("Find different spellings"), pPage);
    findSpellings_->setObjectName("cleanFindSpellings");
    pLay->addWidget(mapping_);
    pLay->addWidget(findSpellings_);
    pages_->addWidget(pPage);

    name_ = new QLineEdit(QString::fromStdString(base.name) + tr(" · cleaned"), this);
    name_->setObjectName("cleanName");
    form->addRow(tr("Column"), column_);
    form->addRow(tr("What to do"), action_);
    lay->addWidget(pages_);
    auto* nameForm = new QFormLayout;
    nameForm->addRow(tr("New dataset"), name_);
    lay->addLayout(nameForm);

    summary_ = new QLabel(this);
    summary_->setObjectName("cleanSummary");
    summary_->setWordWrap(true);
    lay->addWidget(summary_);
    problem_ = new QLabel(this);
    problem_->setObjectName("cleanProblem");
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Clean"));
    ok_->setObjectName("cleanOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    countTimer_ = new QTimer(this);
    countTimer_->setSingleShot(true);
    countTimer_->setInterval(300);
    connect(countTimer_, &QTimer::timeout, this, &CleanDialog::recount);

    const auto pick = [this] {  // a sensible action for the column's type
        const std::string name = column_->currentData().toString().toStdString();
        bool text = false;
        for (const auto& c : base_.columns)
            if (c.name == name) text = c.type == "VARCHAR";
        action_->setCurrentIndex(text ? 3 : 0);
    };
    connect(column_, &QComboBox::currentIndexChanged, this, [this, pick] {
        pick();
        revalidate();
    });
    connect(action_, &QComboBox::currentIndexChanged, this, [this] {
        pages_->setCurrentIndex(action_->currentIndex());
        revalidate();
    });
    connect(kind_, &QComboBox::currentIndexChanged, this, [this] { fillUnits(); });
    connect(from_, &QComboBox::currentIndexChanged, this, &CleanDialog::revalidate);
    connect(to_, &QComboBox::currentIndexChanged, this, &CleanDialog::revalidate);
    connect(method_, &QComboBox::currentIndexChanged, this, [this] {
        k_->setValue(method_->currentData().toString() == "zscore" ? 3.0 : 1.5);
        revalidate();
    });
    connect(k_, &QDoubleSpinBox::valueChanged, this, &CleanDialog::revalidate);
    connect(values_, &QLineEdit::textChanged, this, &CleanDialog::revalidate);
    connect(mapping_, &QPlainTextEdit::textChanged, this, &CleanDialog::revalidate);
    connect(name_, &QLineEdit::textChanged, this, &CleanDialog::revalidate);
    connect(findCodes_, &QPushButton::clicked, this, [this] { suggest(true); });
    connect(findSpellings_, &QPushButton::clicked, this, [this] { suggest(false); });
    fillUnits();
    pick();
    pages_->setCurrentIndex(action_->currentIndex());
    revalidate();
}

void CleanDialog::fillUnits() {
    const auto& groups = data::transform::unitGroups();
    const int k = std::max(0, kind_->currentIndex());
    {
        const QSignalBlocker b1(from_), b2(to_);
        from_->clear();
        to_->clear();
        if (k < int(groups.size()))
            for (const auto& u : groups[std::size_t(k)].units) {
                from_->addItem(QString::fromStdString(u), QString::fromStdString(u));
                to_->addItem(QString::fromStdString(u), QString::fromStdString(u));
            }
        if (to_->count() > 1) to_->setCurrentIndex(1);
    }
    revalidate();
}

CleanSpec CleanDialog::spec() const {
    CleanSpec s;
    s.action = action_->currentData().toString().toStdString();
    s.column = column_->currentData().toString().toStdString();
    if (s.action == "sentinel") {
        for (const QString& v : values_->text().split(',', Qt::SkipEmptyParts)) {
            const QString t = v.trimmed();
            if (!t.isEmpty()) s.values.push_back(t.toStdString());
        }
    } else if (s.action == "unit") {
        s.fromUnit = from_->currentData().toString().toStdString();
        s.toUnit = to_->currentData().toString().toStdString();
    } else if (s.action == "outlier_flag") {
        s.method = method_->currentData().toString().toStdString();
        s.k = k_->value();
    } else {
        for (const QString& line : mapping_->toPlainText().split('\n')) {
            const int i = line.indexOf(QLatin1String(" -> "));
            if (i < 0) continue;
            s.mapping.push_back({line.left(i).toStdString(), line.mid(i + 4).toStdString()});
        }
    }
    return s;
}

std::string CleanDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void CleanDialog::revalidate() {
    const Status st = data::transform::validateCleanSpec(spec(), base_);
    QString text;
    if (!st.isOk()) {
        text = QString::fromStdString(st.message());
        if (text.startsWith(QLatin1String("clean column: "))) text = text.mid(14);
        text[0] = text[0].toUpper();
    } else if (datasetName().empty()) {
        text = tr("Give the new dataset a name.");
    }
    problem_->setText(text);
    problem_->setVisible(!text.isEmpty());
    ok_->setEnabled(text.isEmpty());
    ++generation_;
    summary_->clear();
    counting_ = false;
    if (st.isOk()) countTimer_->start();
    else countTimer_->stop();
}

void CleanDialog::recount() {
    if (!services_.jobs || !services_.database) return;
    const CleanSpec s = spec();
    const int generation = generation_;
    counting_ = true;
    summary_->setText(tr("Counting…"));
    auto out = std::make_shared<CleanCounts>();
    auto db = services_.database;
    const data::DatasetInfo base = base_;
    services_.jobs->submit(
        tr("Count cleaning of %1").arg(QString::fromStdString(s.column)), JobLane::Interactive,
        [db, s, base, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, data::transform::cleanCounts(conn, s, base, ex));
            return Status::ok();
        },
        [self = QPointer<CleanDialog>(this), generation, out, action = s.action](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->counting_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->setText(tr("Could not count: %1").arg(QString::fromStdString(snap.error)));
                return;
            }
            const QString what = (action == "outlier_flag" ? tr("%1 values are flagged") : tr("%1 values change")).arg(count(out->affected));
            self->summary_->setText(tr("%1 (of %2 rows). Before: %3. After: %4.")
                                        .arg(what, count(out->rows), QString::fromStdString(out->before), QString::fromStdString(out->after)));
        });
}

void CleanDialog::suggest(bool sentinel) {
    if (!services_.jobs || !services_.database) return;
    const std::string column = column_->currentData().toString().toStdString();
    auto out = std::make_shared<std::vector<std::string>>();
    auto db = services_.database;
    const data::DatasetInfo base = base_;
    services_.jobs->submit(
        tr("Look for %1 in %2").arg(sentinel ? tr("codes") : tr("spellings"), QString::fromStdString(column)), JobLane::Interactive,
        [db, base, column, sentinel, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            if (sentinel) {
                EDA_ASSIGN_OR_RETURN(*out, data::transform::suggestSentinels(conn, base, column, ex));
            } else {
                EDA_ASSIGN_OR_RETURN(auto pairs, data::transform::suggestSpellings(conn, base, column, ex));
                for (const auto& [a, b] : pairs) out->push_back(a + " -> " + b);
            }
            return Status::ok();
        },
        [self = QPointer<CleanDialog>(this), sentinel, out](const JobSnapshot& snap) {
            if (!self || snap.state != JobState::Completed) return;
            QStringList lines;
            for (const auto& s : *out) lines << QString::fromStdString(s);
            if (sentinel) {
                self->values_->setText(lines.join(QLatin1String(", ")));
                if (lines.isEmpty()) self->summary_->setText(tr("No typical codes found in this column."));
            } else {
                self->mapping_->setPlainText(lines.join('\n'));
                if (lines.isEmpty()) self->summary_->setText(tr("No spellings that differ only in case, spaces, - or _ were found."));
            }
        });
}

}  // namespace eda::ui
