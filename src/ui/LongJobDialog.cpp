#include "ui/LongJobDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

#include "core/HostInfo.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }
}  // namespace

std::uint64_t smallerRowsFor(std::uint64_t rows, std::uint64_t quickRows) {
    return std::min(rows, std::max<std::uint64_t>(quickRows, std::min<std::uint64_t>(rows / 10, 10000000)));
}

LongJobDialog::LongJobDialog(const QString& what, const plan::Estimate& e, const plan::Shape& shape, const plan::Machine& m,
                             std::uint64_t smallerRows, QWidget* parent)
    : QDialog(parent) {
    setObjectName("longJobDialog");
    setWindowTitle(tr("This will take a while"));
    const plan::Advice advice = plan::advise(e, shape, m);
    const QLocale loc;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(theme::space::l, theme::space::l, theme::space::l, theme::space::l);
    layout->setSpacing(theme::space::s);

    auto* headline = new QLabel(tr("%1 on %2 rows: about %3 on this PC.")
                                    .arg(what, loc.toString(qulonglong(shape.rows)), qs(plan::formatDuration(e.seconds))),
                                this);
    headline->setObjectName("cardTitle");
    headline->setWordWrap(true);
    layout->addWidget(headline);

    QString how = tr("Plan: %1.").arg(qs(plan::planName(e.plan)));
    if (e.spillBytes) how += ' ' + tr("About %1 of temporary files on the %2.").arg(qs(plan::formatSize(e.spillBytes)), qs(diskKindName(m.spillDisk)));
    how += ' ' + tr("The engine may use %1 of memory with %2 threads.").arg(qs(plan::formatSize(m.memoryLimitBytes))).arg(m.threads);
    auto* facts = new QLabel(how, this);
    facts->setObjectName("longJobFacts");
    facts->setWordWrap(true);
    layout->addWidget(facts);

    for (const std::string& w : advice.warnings) {
        auto* warn = new QLabel(qs(w), this);
        warn->setProperty("severity", "warning");
        warn->setWordWrap(true);
        layout->addWidget(warn);
    }

    group_ = new QButtonGroup(this);
    const auto add = [&](plan::Choice c, const QString& text, const QString& detail, const char* name) {
        auto* b = new QRadioButton(text, this);
        b->setObjectName(name);
        b->setToolTip(detail);
        group_->addButton(b, int(c));
        layout->addWidget(b);
        auto* d = new QLabel(detail, this);
        d->setWordWrap(true);
        d->setIndent(theme::space::l);
        d->setObjectName("cardText");
        layout->addWidget(d);
    };
    if (advice.quick)
        add(plan::Choice::Quick, tr("Quick answer now"),
            tr("≈ from a random sample of %1 rows, about %2. Numbers are marked ≈ with their error; run the exact one later.")
                .arg(loc.toString(qulonglong(advice.quickRows)), qs(plan::formatDuration(advice.quickSeconds))),
            "longJob.quick");
    add(plan::Choice::Background, tr("Run in the background, exact"),
        tr("Keep working meanwhile. The Jobs panel shows the time left; you can pause and resume it."), "longJob.background");
    if (advice.quick && smallerRows < shape.rows)
        add(plan::Choice::Smaller, tr("Make it smaller"),
            tr("A new version of the dataset with a random sample of %1 rows (a recipe step; the original stays).")
                .arg(loc.toString(qulonglong(smallerRows))),
            "longJob.smaller");
    if (advice.convert)
        add(plan::Choice::Convert, tr("Convert first"),
            tr("Copy the file into the workspace once; reading it is then much faster than reading the text file each time."),
            "longJob.convert");
    if (auto* pre = group_->button(int(advice.preselected))) pre->setChecked(true);

    auto* askRow = new QHBoxLayout;
    dontAsk_ = new QCheckBox(tr("Don't ask again for jobs under"), this);
    dontAsk_->setObjectName("longJob.dontAsk");
    minutes_ = new QSpinBox(this);
    minutes_->setRange(1, 600);
    minutes_->setValue(10);
    minutes_->setSuffix(tr(" min"));
    minutes_->setAccessibleName(tr("Minutes"));
    minutes_->setEnabled(false);
    connect(dontAsk_, &QCheckBox::toggled, minutes_, &QWidget::setEnabled);
    askRow->addWidget(dontAsk_);
    askRow->addWidget(minutes_);
    askRow->addStretch();
    layout->addSpacing(theme::space::s);
    layout->addLayout(askRow);

    auto* buttons = new QDialogButtonBox(this);
    QPushButton* go = buttons->addButton(tr("Continue"), QDialogButtonBox::AcceptRole);
    go->setProperty("primary", true);
    go->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

plan::Choice LongJobDialog::choice() const {
    const int id = group_->checkedId();
    return id < 0 ? plan::Choice::Background : plan::Choice(id);
}

int LongJobDialog::dontAskUnderMinutes() const { return dontAsk_->isChecked() ? minutes_->value() : 0; }

std::optional<plan::Choice> askBeforeLongJob(QWidget* parent, const QString& settingsFile, const QString& what, plan::Op op,
                                             const plan::Shape& shape, plan::Machine machine) {
    machine.power = probePower();  // it changes while the app runs
    const plan::Estimate e = plan::estimate(op, shape, machine);
    QSettings st(settingsFile, QSettings::IniFormat);
    if (!plan::shouldAsk(e, st.value(kDontAskUnderMinutesKey, 0).toDouble())) return plan::Choice::Background;
    const plan::Advice a = plan::advise(e, shape, machine);
    LongJobDialog dlg(what, e, shape, machine, smallerRowsFor(shape.rows, a.quickRows), parent);
    if (dlg.exec() != QDialog::Accepted) return std::nullopt;
    if (dlg.dontAskUnderMinutes() > 0) st.setValue(kDontAskUnderMinutesKey, dlg.dontAskUnderMinutes());
    return dlg.choice();
}

}  // namespace eda::ui
