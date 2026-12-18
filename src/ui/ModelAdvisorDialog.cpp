#include "ui/ModelAdvisorDialog.h"
#include "core/SafeText.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "assistant/Assistant.h"
#include "project/ModelResults.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/SaveFile.h"
#include "workers/ModelCompare.h"

namespace eda::ui {
namespace {

using analytics::AuditItem;
using analytics::AuditLevel;
using analytics::ModelTask;
using analytics::ModelValidation;

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString score(double v) { return QLocale().toString(v, 'g', 4); }

// "model advisor: choose ..." -> "Choose ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    if (const int at = text.indexOf(QLatin1String("model advisor: ")); at >= 0) text = text.mid(at + 15);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

QString level(AuditLevel l) {
    switch (l) {
        case AuditLevel::Passed: return ModelAdvisorDialog::tr("OK");
        case AuditLevel::Note: return ModelAdvisorDialog::tr("Note");
        case AuditLevel::Warning: return ModelAdvisorDialog::tr("Warning");
    }
    return {};
}

// Warnings first.
QString auditHtml(std::vector<AuditItem> items) {
    std::stable_sort(items.begin(), items.end(), [](const AuditItem& a, const AuditItem& b) { return int(a.level) > int(b.level); });
    QString html;
    for (const auto& i : items)
        html += QStringLiteral("<p><b>%1: %2</b><br>%3</p>").arg(level(i.level), qs(i.title).toHtmlEscaped(), qs(i.detail).toHtmlEscaped());
    return html;
}

QString listHtml(const QString& title, const std::vector<std::string>& lines) {
    QString html = QStringLiteral("%1<ul>").arg(title);
    for (const auto& l : lines) html += QStringLiteral("<li>%1</li>").arg(qs(l).toHtmlEscaped());
    return html + QStringLiteral("</ul>");
}

QString when(std::int64_t microseconds) {
    return QDateTime::fromMSecsSinceEpoch(microseconds / 1000, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

}  // namespace

ModelAdvisorDialog::ModelAdvisorDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base), roles_(rolesOf(services_, base)) {
    setWindowTitle(tr("Model advisor: %1").arg(qs(base_.name)));
    setObjectName("modelAdvisorDialog");
    auto* lay = new QVBoxLayout(this);
    step_ = new QLabel(this);
    step_->setObjectName("sectionHeader");  // the eyebrow above the page heading (design review F12)
    lay->addWidget(step_);
    pages_ = new QStackedWidget(this);
    pages_->setObjectName("advisorPages");
    lay->addWidget(pages_, 1);

    // 1. Target
    QVBoxLayout* p = addPage(tr("What should be predicted?"), tr("Choose the target: the column whose values a model should predict from the other columns."));
    targetBox_ = new QComboBox(this);
    targetBox_->setObjectName("advisorTarget");
    targetBox_->addItem(tr("Choose a column…"), QString());
    for (const auto& c : base_.columns)
        if (analytics::isTargetType(c.type)) targetBox_->addItem(qs(c.name), qs(c.name));
    if (!roles_.target.empty()) targetBox_->setCurrentIndex(std::max(0, targetBox_->findData(qs(roles_.target))));
    p->addWidget(targetBox_);
    targetFacts_ = new QLabel(this);
    targetFacts_->setObjectName("advisorTargetFacts");
    targetFacts_->setTextFormat(Qt::PlainText);
    targetFacts_->setWordWrap(true);
    p->addWidget(targetFacts_);
    addConfirmation(p, Target, tr("I confirm: this is the target"));

    // 2. Task
    p = addPage(tr("What kind of prediction is it?"), tr("This decides which models are compared and how their errors are measured."));
    classification_ = new QRadioButton(tr("A class: which group a row belongs to (classification)"), this);
    classification_->setObjectName("advisorClassification");
    regression_ = new QRadioButton(tr("A number: how large a value is (regression)"), this);
    regression_->setObjectName("advisorRegression");
    p->addWidget(classification_);
    p->addWidget(regression_);
    taskReason_ = new QLabel(this);
    taskReason_->setObjectName("advisorTaskReason");
    taskReason_->setTextFormat(Qt::PlainText);
    taskReason_->setWordWrap(true);
    p->addWidget(taskReason_);
    addConfirmation(p, Task, tr("I confirm: this is the kind of prediction"));

    // 3. Time
    p = addPage(tr("Does the order in time matter?"),
                tr("If the model will be used on later rows than it has learned from, choose the time column. It is then always tested on rows that are "
                   "later than all its training rows. Otherwise it could learn from the future, and its scores would look too good."));
    timeBox_ = new QComboBox(this);
    timeBox_->setObjectName("advisorTime");
    timeBox_->addItem(tr("The order does not matter"), QString());
    for (const auto& c : base_.columns)
        if (c.type.rfind("TIMESTAMP", 0) == 0 || c.type == "DATE") timeBox_->addItem(qs(c.name), qs(c.name));
    timeBox_->setCurrentIndex(std::max(0, timeBox_->findData(qs(roles_.time))));
    p->addWidget(timeBox_);
    addConfirmation(p, Time, tr("I confirm: this is how time matters"));

    // 4. Groups
    p = addPage(tr("Do rows belong to groups?"),
                tr("Rows of the same machine, customer or patient are alike. If the model must also work for groups it has never seen, choose the group "
                   "column. It is then always tested on groups that are not in its training rows. If it will only be used for the groups in this "
                   "dataset, groups do not matter."));
    groupBox_ = new QComboBox(this);
    groupBox_->setObjectName("advisorGroup");
    p->addWidget(groupBox_);
    groupBox_->addItem(tr("Groups do not matter"), QString());
    for (const auto& c : base_.columns) {
        const auto role = roles_.of(c.name);
        const bool whole = c.type.find("INT") != std::string::npos;
        if (c.type == "VARCHAR" || c.type == "UUID" || c.type.rfind("ENUM", 0) == 0 || whole || role == data::rules::ColumnRole::Group)
            if (role != data::rules::ColumnRole::Text) groupBox_->addItem(qs(c.name), qs(c.name));
    }
    groupBox_->setCurrentIndex(std::max(0, groupBox_->findData(qs(roles_.entity))));
    addConfirmation(p, Groups, tr("I confirm: this is how groups matter"));

    // 5. Validation
    p = addPage(tr("How are the models tested?"), tr("Every model is trained and tested several times (folds). How the rows are divided follows from your "
                                                     "answers about time and groups."));
    validation_ = new QLabel(this);
    validation_->setObjectName("advisorValidation");
    validation_->setTextFormat(Qt::PlainText);
    validation_->setWordWrap(true);
    p->addWidget(validation_);
    auto* form = new QFormLayout;
    folds_ = new QSpinBox(this);
    folds_->setObjectName("advisorFolds");
    folds_->setRange(2, 10);
    folds_->setValue(5);
    form->addRow(tr("Folds"), folds_);
    p->addLayout(form);
    addConfirmation(p, Validation, tr("I confirm: the models are tested like this"));

    // 6. Inputs, audit and cards
    p = addPage(tr("Inputs, leakage audit and suggested models"),
                tr("Leakage means that an input gives away something that is not known yet when the prediction is needed. Hover over a column to see why "
                   "it is left out."));
    auto* body = new QHBoxLayout;
    inputs_ = new QListWidget(this);
    inputs_->setObjectName("advisorInputs");
    body->addWidget(inputs_, 1);
    audit_ = new QTextBrowser(this);
    audit_->setObjectName("advisorAudit");
    body->addWidget(audit_, 3);
    p->addLayout(body, 1);

    // 7. Results
    p = addPage(tr("Results"), QString());
    recommendation_ = new QLabel(this);
    recommendation_->setObjectName("advisorRecommendation");
    recommendation_->setTextFormat(Qt::PlainText);
    recommendation_->setWordWrap(true);
    p->addWidget(recommendation_);
    scores_ = new QTableWidget(this);
    scores_->setObjectName("advisorScores");
    scores_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    scores_->setSelectionMode(QAbstractItemView::NoSelection);
    scores_->setMinimumHeight(170);
    p->addWidget(scores_, 2);
    measured_ = new QTextBrowser(this);
    measured_->setObjectName("advisorMeasured");
    p->addWidget(measured_, 3);

    explanation_ = new QLabel(this);
    explanation_->setObjectName("advisorExplanation");
    explanation_->setTextFormat(Qt::PlainText);
    explanation_->setWordWrap(true);
    explanation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(explanation_);
    cited_ = new QLabel(this);
    cited_->setObjectName("advisorCited");
    cited_->setTextFormat(Qt::PlainText);
    cited_->setWordWrap(true);
    cited_->setProperty("role", "muted");
    lay->addWidget(cited_);
    explanation_->hide();
    cited_->hide();
    problem_ = new QLabel(this);
    problem_->setObjectName("advisorProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);
    // a grid, so the locked Explain's reason sits in the Explain column, directly under the button (next track N5)
    auto* buttons = new QGridLayout;
    busy_ = new QProgressBar(this);
    busy_->setRange(0, 0);
    busy_->setTextVisible(false);
    busy_->setMaximumWidth(160);
    buttons->addWidget(busy_, 0, 0);
    buttons->setColumnStretch(1, 1);
    explain_ = new QPushButton(tr("Explain the model choice"), this);
    explain_->setObjectName("advisorExplain");
    explain_->setAutoDefault(false);
    export_ = new QPushButton(tr("Export CSV…"), this);
    export_->setObjectName("advisorExport");
    export_->setAutoDefault(false);
    export_->setToolTip(tr("Save your answers, the scores of every fold and the leakage audit as a CSV file (opens in Excel)"));
    save_ = new QPushButton(tr("Save in project"), this);
    save_->setObjectName("advisorSave");
    save_->setAutoDefault(false);
    save_->setToolTip(tr("Keep your answers, the scores of every fold and the leakage audit in the project, for the report. No trained model "
                         "is saved."));
    pipeline_ = new QPushButton(tr("Try this pipeline…"), this);
    pipeline_->setObjectName("advisorPipeline");
    pipeline_->setAutoDefault(false);
    pipeline_->setToolTip(tr("A full pipeline for this plan: cleaning, missing values, categories, new inputs, more models, tuning and a "
                             "holdout, each step with its reason; exportable as Python code"));
    connect(pipeline_, &QPushButton::clicked, this, &ModelAdvisorDialog::pipelineRequested);
    back_ = new QPushButton(tr("Back"), this);
    back_->setObjectName("advisorBack");
    back_->setAutoDefault(false);
    next_ = new QPushButton(this);
    next_->setObjectName("advisorNext");
    next_->setDefault(true);
    auto* close = new QPushButton(tr("Close"), this);
    close->setAutoDefault(false);
    int column = 2;
    for (QPushButton* b : {explain_, save_, export_, pipeline_, back_, next_, close}) buttons->addWidget(b, 0, column++);
    lay->addLayout(buttons);
    // final polish F1: a locked Explain says why in a muted line under it, not only in its tooltip;
    // focusable and selectable, so the keyboard and a screen reader reach it
    explainLocked_ = new QLabel(this);
    explainLocked_->setObjectName("muted");
    explainLocked_->setAccessibleName(tr("Why Explain the model choice is locked"));
    explainLocked_->setWordWrap(true);
    explainLocked_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    explainLocked_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    explainLocked_->setFocusPolicy(Qt::StrongFocus);  // after the flags, which reset it
    explainLocked_->hide();
    buttons->addWidget(explainLocked_, 1, 2);

    connect(targetBox_, &QComboBox::currentIndexChanged, this, [this] {
        changed(Target);
        inspectTarget();
    });
    connect(classification_, &QRadioButton::toggled, this, [this] { changed(Task); });
    connect(timeBox_, &QComboBox::currentIndexChanged, this, [this] { changed(Time); });
    connect(groupBox_, &QComboBox::currentIndexChanged, this, [this] { changed(Groups); });
    connect(folds_, &QSpinBox::valueChanged, this, [this] { changed(Validation); });
    connect(inputs_, &QListWidget::itemChanged, this, [this] {
        done_ = false;
        clearExplanation();
        showAudit();
        refresh();
    });
    connect(back_, &QPushButton::clicked, this, &ModelAdvisorDialog::back);
    connect(next_, &QPushButton::clicked, this, &ModelAdvisorDialog::next);
    connect(export_, &QPushButton::clicked, this, &ModelAdvisorDialog::exportCsv);
    connect(explain_, &QPushButton::clicked, this, &ModelAdvisorDialog::explain);
    connect(save_, &QPushButton::clicked, this, [this] {
        if (!done_ || saved_) return;
        saved_ = true;
        refresh();
        emit saveRequested(resultJson());
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    resize(980, 720);
    showPage(Target);
    inspectTarget();
}

ModelAdvisorDialog::~ModelAdvisorDialog() { cancelJob(); }

QVBoxLayout* ModelAdvisorDialog::addPage(const QString& title, const QString& text) {
    auto* w = new QWidget(pages_);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    auto* head = new QLabel(title, w);
    head->setObjectName("cardTitle");
    l->addWidget(head);
    if (!text.isEmpty()) {
        auto* intro = new QLabel(text, w);
        intro->setWordWrap(true);
        l->addWidget(intro);
    }
    pages_->addWidget(w);
    return l;
}

void ModelAdvisorDialog::addConfirmation(QVBoxLayout* layout, Page step, const QString& text) {
    auto* box = new QCheckBox(text, this);
    box->setObjectName(QStringLiteral("advisorConfirm%1").arg(int(step) + 1));
    confirm_[std::size_t(step)] = box;
    layout->addWidget(box);
    layout->addStretch(1);
    connect(box, &QCheckBox::toggled, this, &ModelAdvisorDialog::refresh);
}

ModelAdvisorDialog::Page ModelAdvisorDialog::page() const { return Page(pages_->currentIndex()); }

analytics::AdvisorPlan ModelAdvisorDialog::plan() const {
    analytics::AdvisorPlan p;
    p.target = targetBox_->currentData().toString().toStdString();
    p.task = classification_->isChecked() ? ModelTask::Classification : ModelTask::Regression;
    p.time = timeBox_->currentData().toString().toStdString();
    p.group = groupBox_->currentData().toString().toStdString();
    p.folds = folds_->value();
    for (int i = 0; i < kSteps; ++i)
        if (confirm_[std::size_t(i)]->isChecked()) p.confirmed.insert(analytics::kConfirmations[i]);
    p.trainFitted = trainFitted_;
    return p;
}

std::vector<std::string> ModelAdvisorDialog::chosenInputs() const {
    std::vector<std::string> out;
    for (int i = 0; i < inputs_->count(); ++i)
        if (inputs_->item(i)->checkState() == Qt::Checked) out.push_back(inputs_->item(i)->data(Qt::UserRole).toString().toStdString());
    return out;
}

QString ModelAdvisorDialog::problem() const { return problem_->text(); }

void ModelAdvisorDialog::setProblem(const QString& text) {
    problem_->setText(text);
    problem_->setVisible(!text.isEmpty());
}

void ModelAdvisorDialog::changed(Page step) {
    cancelJob();
    for (int i = int(step); i < kSteps; ++i) {
        const QSignalBlocker block(confirm_[std::size_t(i)]);
        confirm_[std::size_t(i)]->setChecked(false);
    }
    factsReady_ = done_ = false;
    clearExplanation();
    setProblem({});
    // a later answer changed while the target was still being inspected: that inspection was cancelled above
    if (step != Target && !targetReady_) return inspectTarget();
    refresh();
}

void ModelAdvisorDialog::showPage(Page page) {
    pages_->setCurrentIndex(page);
    if (page == Validation) showValidation();
    setProblem({});
    refresh();
}

void ModelAdvisorDialog::back() {
    if (page() == Target) return;
    if (page() >= Inputs) cancelJob();
    showPage(Page(page() - 1));
}

void ModelAdvisorDialog::next() {
    if (!next_->isEnabled()) return;
    const Page from = page();
    showPage(Page(from + 1));
    if (from == Validation && !factsReady_) inspectInputs();
    if (from == Inputs && !done_) compare();
}

void ModelAdvisorDialog::setPipelineMode(bool on) {
    pipelineMode_ = on;
    setWindowTitle(on ? tr("Build pipeline") : windowTitle());
    pipeline_->setText(on ? tr("Build pipeline…") : tr("Try this pipeline…"));
    pipeline_->setProperty("primary", on);
    pipeline_->setDefault(on);
    refresh();
}

void ModelAdvisorDialog::refresh() {
    const Page at = page();
    step_->setText(at < Inputs ? tr("Step %1 of 5: confirm before you go on").arg(int(at) + 1) : tr("All five steps are confirmed"));
    const auto p = plan();
    bool ok = !running_;
    QString tip;
    if (at == Target) ok = ok && targetReady_;
    if (at == Task) ok = ok && (classification_->isChecked() || regression_->isChecked());
    if (at == Groups && !p.group.empty() && p.group == p.target) {
        ok = false;
        setProblem(tr("The target cannot be the group column too."));
    }
    if (at < Inputs) {
        QCheckBox* confirm = confirm_[std::size_t(at)];
        confirm->setEnabled(ok);
        if (ok && !confirm->isChecked()) tip = tr("Confirm this step first");
        ok = ok && confirm->isChecked();
    }
    if (at == Inputs) {
        ok = ok && factsReady_ && analytics::checkPlan(p, base_).isOk();
        const std::string why = services_.modelCompareRunner ? std::string() : workers::modelCompareUnavailableReason(services_.worker);
        if (!why.empty()) {
            ok = false;
            tip = tr("Locked: %1").arg(qs(why));
            if (factsReady_) setProblem(tip);
        } else if (ok) {
            const auto inputs = analytics::compareInputs(p, base_, facts_, chosenInputs());
            setProblem(inputs ? QString() : reason(inputs.status().message()));
            ok = inputs.isOk();
        }
    }
    next_->setText(at == Validation ? tr("Check the inputs") : at == Inputs ? (done_ ? tr("Results") : tr("Compare models")) : tr("Next"));
    next_->setVisible(at != Results);
    next_->setEnabled(ok);
    next_->setToolTip(tip);
    back_->setEnabled(at != Target);
    export_->setVisible(at == Results);
    export_->setEnabled(done_);
    // the pipeline needs the five confirmations and the checked inputs, not the comparison
    pipeline_->setVisible(at == Inputs || at == Results);
    pipeline_->setEnabled(factsReady_ && !running_ && analytics::checkPlan(plan(), base_).isOk() && !chosenInputs().empty());
    if (pipelineMode_ && at == Inputs) next_->setVisible(false);
    save_->setVisible(at == Results);
    save_->setEnabled(done_ && !saved_);
    explain_->setVisible(at == Inputs || at == Results);
    explainLocked_->setVisible(!services_.assistant && (at == Inputs || at == Results));
    if (!services_.assistant) {
        explain_->setEnabled(false);
        icons::set(explain_, QStringLiteral("lock"));
        const QString why = qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                       : services_.assistantLockedReason);
        explain_->setToolTip(tr("Locked: %1").arg(why));
        explain_->setAccessibleDescription(tr("Locked: %1").arg(why));
        explainLocked_->setText(tr("Explain the model choice is locked: %1").arg(why));
    } else {
        explain_->setEnabled(factsReady_ && !running_ && (at == Inputs || done_));
        explain_->setToolTip(tr("A plain-language explanation from the Assistant, using only the facts shown in this window"));
    }
    if (at != Inputs && at != Results) {
        explanation_->hide();
        cited_->hide();
    } else {
        explanation_->setVisible(!explanation_->text().isEmpty());
        cited_->setVisible(!cited_->text().isEmpty());
    }
    busy_->setVisible(running_);
}

void ModelAdvisorDialog::cancelJob() {
    ++generation_;
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void ModelAdvisorDialog::inspectTarget() {
    cancelJob();
    targetReady_ = false;
    targetFacts_->clear();
    const std::string column = targetBox_->currentData().toString().toStdString();
    if (column.empty() || !services_.jobs || !services_.database) return refresh();
    running_ = true;
    auto out = std::make_shared<analytics::TargetFacts>();
    job_ = services_.jobs->submit(
        tr("Inspect %1").arg(qs(column)), JobLane::Interactive,
        [db = services_.database, base = base_, column, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, analytics::inspectTarget(conn, base, column, ex));
            return Status::ok();
        },
        [self = QPointer<ModelAdvisorDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state == JobState::Completed) {
                self->target_ = std::move(*out);
                self->targetReady_ = true;
                self->showTask();
            } else {
                self->setProblem(reason(snap.error));
            }
            self->refresh();
        });
    refresh();
}

void ModelAdvisorDialog::showTask() {
    const auto& t = target_;
    QString text = tr("%1 of %2 rows have a value; %3 different values.").arg(number(t.usable), number(t.rows), number(t.distinct));
    if (!t.classes.empty()) {
        QStringList classes;
        for (std::size_t i = 0; i < t.classes.size() && i < 5; ++i) classes << QStringLiteral("%1 (%2)").arg(qs(t.classes[i].first), number(t.classes[i].second));
        text += QLatin1Char('\n') + tr("Most frequent: %1").arg(classes.join(QStringLiteral(", ")));
    }
    targetFacts_->setText(text);
    const bool classes = t.distinct <= analytics::kMaxClasses;
    {
        // Both off first: another target starts with its own proposal.
        const QSignalBlocker a(classification_), b(regression_);
        for (QRadioButton* r : {classification_, regression_}) {
            r->setAutoExclusive(false);
            r->setChecked(false);
            r->setAutoExclusive(true);
        }
        classification_->setEnabled(classes);
        regression_->setEnabled(t.number);
        if (t.proposed == ModelTask::Classification && classes) classification_->setChecked(true);
        else if (t.number) regression_->setChecked(true);
    }
    QString why = qs(t.reason);
    if (!classes) why += QLatin1Char('\n') + tr("It has too many different values for classes (at most %1).").arg(analytics::kMaxClasses);
    if (!classes && !t.number) why += QLatin1Char(' ') + tr("Choose another target.");
    taskReason_->setText(why);
}

void ModelAdvisorDialog::showValidation() {
    const auto p = plan();
    QString text;
    switch (analytics::validationFor(p)) {
        case ModelValidation::Random:
            text = tr("Random folds: the rows are divided at random. This is right only when neither time nor groups matter, as you confirmed.");
            break;
        case ModelValidation::Chronological:
            text = tr("Later rows: '%1' is cut into blocks. Every fold is trained on all earlier blocks and tested on the next one. Rows with the same time "
                      "are never divided.").arg(qs(p.time));
            break;
        case ModelValidation::Group:
            text = tr("New groups: every fold is tested on groups in '%1' that are not in its training rows.").arg(qs(p.group));
            break;
        case ModelValidation::ChronologicalGroup:
            text = tr("New groups on later rows: '%1' is cut into blocks. Every fold is tested on the next block, only with groups in '%2' that are not in "
                      "its training rows, and trained on the other groups in all earlier blocks.").arg(qs(p.time), qs(p.group));
            break;
    }
    validation_->setText(text + QStringLiteral("\n\n") +
                         tr("Typical values for missing numbers, scales and categories are learned from the training rows of each fold only."));
}

void ModelAdvisorDialog::inspectInputs() {
    cancelJob();
    factsReady_ = false;
    {
        const QSignalBlocker block(inputs_);
        inputs_->clear();
    }
    audit_->setPlainText(tr("Checking the columns…"));
    if (!services_.jobs || !services_.database) return refresh();
    running_ = true;
    auto out = std::make_shared<analytics::AdvisorFacts>();
    job_ = services_.jobs->submit(
        tr("Check the inputs for %1").arg(targetBox_->currentText()), JobLane::Interactive,
        [db = services_.database, base = base_, roles = roles_, plan = plan(), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, analytics::inspectInputs(conn, base, roles, plan, ex));
            return Status::ok();
        },
        [self = QPointer<ModelAdvisorDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state == JobState::Completed) {
                self->facts_ = std::move(*out);
                self->factsReady_ = true;
                self->showInputs();
                self->refresh();
            } else {
                self->audit_->clear();
                self->refresh();
                self->setProblem(reason(snap.error));
            }
        });
    refresh();
}

void ModelAdvisorDialog::showInputs() {
    {
        const QSignalBlocker block(inputs_);
        inputs_->clear();
        for (const auto& in : facts_.inputs) {
            auto* item = new QListWidgetItem(in.number ? qs(in.column) : tr("%1 (category)").arg(qs(in.column)), inputs_);
            item->setData(Qt::UserRole, qs(in.column));
            item->setToolTip(in.note.empty() ? tr("%1% missing, about %2 different values").arg(score(100 * in.missingShare), number(in.distinct))
                                             : qs(in.note).toHtmlEscaped());
            if (in.allowed) {
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState(in.proposed ? Qt::Checked : Qt::Unchecked);
            } else {
                // Still enabled (and not checkable), so that its tooltip says why.
                item->setText(tr("%1 (cannot be used)").arg(qs(in.column)));
                item->setFlags(Qt::ItemIsEnabled);
            }
        }
    }
    showAudit();
}

void ModelAdvisorDialog::showAudit() {
    const auto p = plan();
    const auto chosen = chosenInputs();
    QString html = QStringLiteral("<h3>%1</h3>").arg(tr("Leakage audit")) + auditHtml(analytics::auditInputs(p, facts_, chosen)) +
                   QStringLiteral("<h3>%1</h3>").arg(tr("Suggested models"));
    for (const auto& m : analytics::suggestModels(p, facts_, chosen))
        html += QStringLiteral("<p><b>%1</b></p>").arg(qs(m.title).toHtmlEscaped()) + listHtml(tr("Why"), m.evidence) + listHtml(tr("Limits"), m.caveats);
    audit_->setHtml(html);
}

void ModelAdvisorDialog::clearExplanation() {
    ++explainGeneration_;
    explanation_->clear();
    cited_->clear();
    explanation_->hide();
    cited_->hide();
}

void ModelAdvisorDialog::explain() {
    if (!services_.assistant || !services_.jobs || !factsReady_) return;
    const auto facts = assistant::modelFacts(plan(), facts_, done_ ? compared_ : chosenInputs(), done_ ? &result_ : nullptr);
    explain_->setEnabled(false);
    explanation_->setText(tr("The Assistant is explaining the model choice…"));
    cited_->clear();
    explanation_->show();
    cited_->hide();
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    services_.jobs->submit(
        tr("Explain the model choice"), JobLane::Background,
        [backend = services_.assistant, facts, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::explainModelChoice(*backend, facts, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self = QPointer<ModelAdvisorDialog>(this), generation = explainGeneration_, out](const JobSnapshot& snap) {
            if (!self || self->explainGeneration_ != generation) return;  // the answers changed meanwhile
            self->clearExplanation();
            self->refresh();
            if (snap.state == JobState::Cancelled) return;
            if (snap.state != JobState::Completed || !*out) {
                self->explanation_->setText(tr("The Assistant could not answer: %1").arg(qs(snap.error)));
            } else if (!(*out)->shown) {  // A3: never show an answer whose numbers are not in the facts
                self->explanation_->setText(tr("Could not explain this from the evidence."));
            } else {
                const auto& e = **out;
                self->explanation_->setText(qs(e.text));
                QStringList c;
                for (const auto& x : e.cited) c << (x.value.empty() ? qs(x.field) : qs(x.field) + QStringLiteral(" = ") + qs(x.value));
                if (!c.isEmpty()) self->cited_->setText(tr("From the advisor: %1").arg(c.join(QStringLiteral(" · "))));
            }
            self->explanation_->setVisible(true);
            self->cited_->setVisible(!self->cited_->text().isEmpty());
        });
}

void ModelAdvisorDialog::compare() {
    clearExplanation();
    cancelJob();
    done_ = false;
    scores_->clear();
    scores_->setRowCount(0);
    scores_->setColumnCount(0);
    measured_->clear();
    recommendation_->setText(tr("Comparing a baseline and three models. This can take a few minutes…"));
    const auto p = plan();
    compared_ = chosenInputs();
    const auto inputs = analytics::compareInputs(p, base_, facts_, compared_);
    if (!inputs || !services_.jobs || !services_.database) {
        recommendation_->clear();
        refresh();
        return setProblem(inputs ? QString() : reason(inputs.status().message()));
    }
    std::error_code ec;
    std::filesystem::path root = services_.workspaceDir;
    if (root.empty()) root = std::filesystem::temp_directory_path(ec) / "eda-workbench";
    workers::CompareJob job{p, *inputs, root / workers::makeJobId("compare-data") / "data.parquet"};
    running_ = true;
    auto out = std::make_shared<analytics::ModelComparison>();
    job_ = services_.jobs->submit(
        tr("Compare models for %1").arg(qs(p.target)), JobLane::Background,
        [db = services_.database, base = base_, job, config = services_.worker, runner = services_.modelCompareRunner, out](JobContext& ctx) -> Status {
            const auto run = [&]() -> Status {
                std::error_code dirError;
                std::filesystem::create_directories(job.dataPath.parent_path(), dirError);
                {
                    EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
                    data::ExecuteOptions ex;
                    ex.token = &ctx.token();
                    ex.stage = "Exporting the rows";
                    EDA_RETURN_IF_ERROR(data::executeStatement(conn, analytics::compareCopySql(job.plan, base, job.inputs, job.dataPath), ex));
                }
                EDA_ASSIGN_OR_RETURN(*out, runner ? runner(job, &ctx.token()) : workers::runModelComparison(config, job, &ctx.token()));
                return Status::ok();
            };
            const Status st = run();
            std::error_code removeError;
            std::filesystem::remove_all(job.dataPath.parent_path(), removeError);  // our own folder, made above
            return st;
        },
        [self = QPointer<ModelAdvisorDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            self->recommendation_->clear();
            if (snap.state == JobState::Completed) {
                self->result_ = std::move(*out);
                self->done_ = true;
                self->saved_ = false;
                self->showResult();
            }
            self->refresh();
            if (!self->done_) self->setProblem(snap.state == JobState::Cancelled ? tr("The comparison was cancelled. Go back to start it again.") : reason(snap.error));
        });
    refresh();
}

void ModelAdvisorDialog::showResult() {
    const auto& c = result_;
    const auto best = analytics::recommend(c);
    recommendation_->setText(qs(best.text));
    QStringList heads{c.higherIsBetter ? tr("Balanced accuracy") : tr("Mean absolute error"), tr("Varies by (±)"), tr("In training rows")};
    for (const auto& f : c.folds) heads << tr("Fold %1").arg(f.fold);
    scores_->setColumnCount(int(heads.size()));
    scores_->setHorizontalHeaderLabels(heads);
    scores_->setRowCount(int(c.models.size()));
    QStringList rows;
    // One precision for the whole table (all cells share the metric's unit): 3 decimals for a score from 0 to 1,
    // else by the size of the largest error (design review F5).
    double largest = 0;
    for (const auto& m : c.models)
        for (double v : m.train) largest = std::max(largest, std::fabs(v));
    for (const auto& m : c.models)
        for (double v : m.test) largest = std::max(largest, std::fabs(v));
    const int decimals = c.higherIsBetter || largest <= 0 ? 3 : std::clamp(2 - int(std::floor(std::log10(largest))), 0, 4);
    for (int r = 0; r < int(c.models.size()); ++r) {
        const auto& m = c.models[std::size_t(r)];
        rows << qs(analytics::modelTitle(m.id, c.task)) + (m.id == best.model && m.id != "baseline" ? tr(" (suggested)") : QString());
        std::vector<double> values{analytics::mean(m.test), analytics::standardDeviation(m.test), analytics::mean(m.train)};
        values.insert(values.end(), m.test.begin(), m.test.end());
        for (int k = 0; k < int(values.size()); ++k) {
            auto* item = new QTableWidgetItem(QLocale().toString(values[std::size_t(k)], 'f', decimals));
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            scores_->setItem(r, k, item);
        }
    }
    scores_->setVerticalHeaderLabels(rows);
    scores_->resizeColumnsToContents();

    QString html = QStringLiteral("<p>%1</p>").arg(
        (c.higherIsBetter ? tr("Higher is better: 1 is perfect. All classes count the same.") : tr("Lower is better; the error has the unit of the target.")) +
        QLatin1Char(' ') + tr("If a model is much better in its training rows than in the folds, it has learned noise."));
    html += QStringLiteral("<h3>%1</h3>").arg(tr("Leakage audit, measured")) + auditHtml(analytics::auditComparison(c));
    html += QStringLiteral("<h3>%1</h3><ul>").arg(tr("Folds"));
    for (const auto& f : c.folds) {
        QString line = tr("Fold %1: %2 training rows, %3 test rows").arg(f.fold).arg(number(f.trainRows), number(f.testRows));
        if (c.validation == ModelValidation::Chronological || c.validation == ModelValidation::ChronologicalGroup)
            line += tr("; trained until %1, tested from %2 to %3").arg(when(f.trainUntil), when(f.testFrom), when(f.testUntil));
        if (c.validation == ModelValidation::Group || c.validation == ModelValidation::ChronologicalGroup)
            line += tr("; %1 training groups, %2 new test groups").arg(f.trainGroups).arg(f.testGroups);
        html += QStringLiteral("<li>%1</li>").arg(line.toHtmlEscaped());
    }
    html += QStringLiteral("</ul><h3>%1</h3>").arg(tr("Leakage audit, before the comparison")) + auditHtml(analytics::auditInputs(plan(), facts_, compared_));
    measured_->setHtml(html);
}

QString ModelAdvisorDialog::csv() const {
    QStringList lines{QStringLiteral("section,item,fold,name,value")};
    const auto add = [&](const QString& section, const QString& item, const QString& fold, const QString& name, const QString& value) {
        QStringList row;
        for (const QString& v : {section, item, fold, name}) row << qs(csvText(v.toStdString()));
        bool number = false;  // scores can be negative and stay numbers
        (void)value.toDouble(&number);
        row << (number ? value : qs(csvText(value.toStdString())));
        lines << row.join(QLatin1Char(','));
    };
    const auto p = plan();
    const auto& c = result_;
    const auto setting = [&](const char* name, const QString& value) { add(QStringLiteral("confirmed"), {}, {}, QLatin1String(name), value); };
    setting("target", qs(p.target));
    setting("task", QLatin1String(analytics::toString(p.task)));
    setting("time", p.time.empty() ? QStringLiteral("does not matter") : qs(p.time));
    setting("groups", p.group.empty() ? QStringLiteral("do not matter") : qs(p.group));
    setting("validation", QLatin1String(analytics::toString(c.validation)));
    for (const auto& i : compared_) add(QStringLiteral("input"), {}, {}, qs(i), {});
    for (const auto& m : c.models) {
        for (std::size_t i = 0; i < m.test.size() && i < c.folds.size(); ++i) {
            const QString fold = QString::number(c.folds[i].fold);
            add(QStringLiteral("test score"), qs(m.id), fold, qs(c.metric), QString::number(m.test[i], 'g', 10));
            add(QStringLiteral("training score"), qs(m.id), fold, qs(c.metric), QString::number(m.train[i], 'g', 10));
        }
    }
    for (const auto& f : c.folds) {
        add(QStringLiteral("fold"), {}, QString::number(f.fold), QStringLiteral("training rows"), QString::number(f.trainRows));
        add(QStringLiteral("fold"), {}, QString::number(f.fold), QStringLiteral("test rows"), QString::number(f.testRows));
    }
    const auto best = analytics::recommend(c);
    add(QStringLiteral("suggestion"), qs(best.model), {}, {}, qs(best.text));
    for (const auto& audit : {analytics::auditInputs(p, facts_, compared_), analytics::auditComparison(c)})
        for (const auto& i : audit) add(QStringLiteral("audit"), level(i.level), {}, qs(i.title), qs(i.detail));
    return lines.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
}

QJsonObject ModelAdvisorDialog::resultJson() const {
    if (!done_) return {};
    return project::modelResultJson(plan(), facts_, compared_, result_, base_.name, {},
                                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString(), {});
}

void ModelAdvisorDialog::exportCsv() {
    if (!done_) return;
    const QString path = QFileDialog::getSaveFileName(this, tr("Export the model comparison"), tr("model-comparison.csv"), tr("CSV files (*.csv)"));
    if (path.isEmpty()) return;
    services_.jobs->submit(
        tr("Export the model comparison"), JobLane::Interactive,
        [text = "\xEF\xBB\xBF" + csv().toStdString(), file = std::filesystem::path(path.toStdU16String())](JobContext&) -> Status {
            return saveFile(QString::fromStdWString(file.wstring()), QByteArray::fromStdString(text));  // UTF-8 with a BOM, for Excel
        },
        [self = QPointer<ModelAdvisorDialog>(this), path](const JobSnapshot& snap) {
            if (!self) return;
            const bool ok = snap.state == JobState::Completed;
            emit self->exportFinished(ok, ok ? tr("Model comparison exported to %1").arg(QDir::toNativeSeparators(path)) : qs(snap.error));
        });
}

}  // namespace eda::ui
