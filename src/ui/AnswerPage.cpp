#include "ui/AnswerPage.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>
#include <memory>

#include "data/samples/Samples.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/charts/GalleryChart.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace an = assistant::analyst;
namespace in = analytics::insight;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

QLabel* wrapped(const QString& text, const char* name, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QString::fromLatin1(name));
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

QFrame* card(const char* name, QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setObjectName(QString::fromLatin1(name));
    return f;
}

QString number(double v) {
    if (!std::isfinite(v)) return QStringLiteral("—");
    return std::abs(v) >= 100 ? QString::number(v, 'f', 0) : QString::number(v, 'g', 3);
}

}  // namespace

std::string AnswerPage::rolesJson(const in::RoleCard& card) {
    QJsonObject roles;
    for (const auto& c : card.columns) roles.insert(qs(c.name), QString::fromLatin1(in::roleId(c.role)));
    return QJsonDocument(QJsonObject{{"confirmed", true}, {"roles", roles}}).toJson(QJsonDocument::Compact).toStdString();
}

std::vector<std::pair<std::string, std::string>> AnswerPage::rolesFromJson(const std::string& json) {
    std::vector<std::pair<std::string, std::string>> out;
    const QJsonObject roles = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object().value("roles").toObject();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        if (in::roleFromId(it.value().toString().toStdString())) out.push_back({it.key().toStdString(), it.value().toString().toStdString()});
    return out;
}

AnswerPage::AnswerPage(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection) {
    setObjectName("answerPage");
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(theme::space::s);

    auto* row = new QHBoxLayout;
    row->setSpacing(theme::space::s);
    question_ = new QLineEdit(this);
    question_->setObjectName("answer.question");
    question_->setPlaceholderText(tr("Ask a question, e.g. \"Which group has the highest total?\""));
    question_->setAccessibleName(tr("Question"));
    question_->setClearButtonEnabled(true);
    connect(question_, &QLineEdit::returnPressed, this, &AnswerPage::ask);
    connect(question_, &QLineEdit::textChanged, this, &AnswerPage::updateState);
    answerBtn_ = new QPushButton(tr("Answer"), this);
    answerBtn_->setObjectName("answer.ask");
    answerBtn_->setProperty("primary", true);
    answerBtn_->setToolTip(tr("Plan at most 6 analyses, run them on all rows and write an answer that cites them (Enter)"));
    connect(answerBtn_, &QPushButton::clicked, this, [this] {
        if (job_) services_.jobs->cancel(job_);
        else ask();
    });
    autoBtn_ = new QPushButton(tr("Auto insights"), this);
    autoBtn_->setObjectName("answer.auto");
    autoBtn_->setToolTip(tr("The main facts of the dataset from its column roles, without a model"));
    connect(autoBtn_, &QPushButton::clicked, this, &AnswerPage::autoInsights);
    rolesBtn_ = new QPushButton(tr("Roles…"), this);
    rolesBtn_->setObjectName("answer.roles");
    rolesBtn_->setToolTip(tr("What each column is (a measure, an outcome, a group, time…): the answers use these roles"));
    connect(rolesBtn_, &QPushButton::clicked, this, &AnswerPage::editRoles);
    row->addWidget(question_, 1);
    row->addWidget(answerBtn_);
    row->addWidget(autoBtn_);
    row->addWidget(rolesBtn_);
    l->addLayout(row);

    chip_ = new QLabel(this);
    chip_->setObjectName("muted");
    chip_->setWordWrap(true);
    l->addWidget(chip_);
    status_ = new QLabel(this);
    status_->setObjectName("answer.status");
    status_->setWordWrap(true);
    status_->hide();
    l->addWidget(status_);

    banner_ = card("suggestionCard", this);
    banner_->setAccessibleName(tr("Column roles"));
    auto* bl = new QHBoxLayout(banner_);
    bl->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    bannerText_ = wrapped(QString(), "cardText", banner_);
    auto* check = new QPushButton(tr("Check roles…"), banner_);
    check->setObjectName("answer.banner.check");
    connect(check, &QPushButton::clicked, this, &AnswerPage::editRoles);
    auto* ok = new QPushButton(tr("Looks right"), banner_);
    ok->setObjectName("answer.banner.ok");
    ok->setToolTip(tr("Keep the detected roles; saved with the project"));
    connect(ok, &QPushButton::clicked, this, &AnswerPage::confirmRoles);
    bl->addWidget(bannerText_, 1);
    bl->addWidget(check);
    bl->addWidget(ok);
    banner_->hide();
    l->addWidget(banner_);

    clarify_ = card("suggestionCard", this);
    clarify_->setAccessibleName(tr("Clarifying question"));
    auto* cl = new QVBoxLayout(clarify_);
    cl->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    clarifyText_ = wrapped(QString(), "cardTitle", clarify_);
    choices_ = new QWidget(clarify_);
    choices_->setLayout(new FlowLayout(theme::space::s));
    cl->addWidget(clarifyText_);
    cl->addWidget(choices_);
    clarify_->hide();
    l->addWidget(clarify_);

    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("answer.scroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    list_ = new QVBoxLayout(body);
    list_->setContentsMargins(0, 0, 0, 0);
    list_->setSpacing(theme::space::m);
    empty_ = wrapped(QString(), "emptyText", body);
    empty_->setAlignment(Qt::AlignCenter);
    list_->addWidget(empty_);
    samples_ = new QWidget(body);
    samples_->setObjectName("answer.samples");
    auto* sl = new FlowLayout(theme::space::s);
    samples_->setLayout(sl);
    for (const auto s : data::samples::analystSamples()) {
        auto* b = new QPushButton(qs(data::samples::sampleTitle(s)), samples_);
        b->setObjectName(QStringLiteral("answer.sample.%1").arg(qs(data::samples::fileStem(s))));
        b->setToolTip(tr("Open the generated %1 sample (%2 rows, with effects planted to find)").arg(qs(data::samples::sampleTitle(s))).arg(data::samples::rowCount(s)));
        connect(b, &QPushButton::clicked, this, [this, s] { emit sampleRequested(int(s)); });
        sl->addWidget(b);
    }
    list_->addWidget(samples_);
    list_->addStretch(1);
    scroll->setWidget(body);
    l->addWidget(scroll, 1);
    refreshAi();
    setDataset(std::nullopt);
}

AnswerPage::~AnswerPage() {
    if (services_.jobs) {
        if (job_) services_.jobs->cancel(job_);
        if (rolesJob_) services_.jobs->cancel(rolesJob_);
    }
}

assistant::IChatBackend* AnswerPage::backend() const {
    if (services_.ai && services_.ai->settings().mode == assistant::AiMode::Off) return nullptr;
    return services_.assistant.get();
}

void AnswerPage::refreshAi() {
    if (!backend()) chip_->setText(tr("AI is off: the built-in rules plan the analyses and the answer is the results' own sentences."));
    else if (services_.ai && services_.ai->settings().mode == assistant::AiMode::Cloud) {
        // v1.5 L3: the cost before sending and the session's running total
        const auto s = services_.ai->settings();
        const double each = assistant::estimateQuestionCost(s.prices, s.cloud);
        chip_->setText(tr("Cloud model %1: it sees column names and roles to plan, and the results (no rows) to write. Every number it writes is checked. %2")
                           .arg(QString::fromStdString(s.cloud.model),
                                s.cloud.freeTier ? tr("Free tier.")
                                                 : tr("About USD %1 a question; USD %2 so far this session.")
                                                       .arg(QString::number(each, 'f', each < 0.01 ? 4 : 3), QString::number(services_.ai->sessionCostUsd(), 'f', 3))));
    }
    else chip_->setText(tr("Local model on this PC: it plans from column names and roles and writes from the results. Every number it writes is checked."));
}

void AnswerPage::setDataset(std::optional<data::DatasetInfo> dataset) {
    const bool same = dataset && dataset_ && dataset->id == dataset_->id && dataset->relation == dataset_->relation;
    if (same) return;
    if (job_ && services_.jobs) services_.jobs->cancel(job_);
    dataset_ = std::move(dataset);
    card_.reset();
    runs_.clear();
    answerLabels_.clear();
    styles_.clear();
    followUp_.reset();
    nextResult_ = 1;
    while (list_->count() > 3) {  // empty text, samples, stretch stay
        QLayoutItem* it = list_->takeAt(0);
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    clarify_->hide();
    empty_->setText(dataset_ ? tr("Ask a question about %1, or start with Auto insights.").arg(qs(dataset_->name))
                             : tr("Open a dataset, or try one of these generated samples:"));
    samples_->setVisible(!dataset_);
    detectRoles();
    updateState();
}

void AnswerPage::setSavedRoles(std::map<std::string, std::string> rolesByDataset) {
    saved_ = std::move(rolesByDataset);
    card_.reset();
    detectRoles();
}

void AnswerPage::detectRoles() {
    banner_->hide();
    if (!dataset_ || !services_.jobs || !services_.database) return;
    if (rolesJob_) services_.jobs->cancel(rolesJob_);
    const data::DatasetInfo info = *dataset_;
    const auto it = saved_.find(info.name);
    const std::string saved = it == saved_.end() ? std::string() : it->second;
    auto out = std::make_shared<std::optional<in::RoleCard>>();
    QPointer<AnswerPage> self(this);
    rolesJob_ = services_.jobs->submit(
        tr("Column roles: %1").arg(qs(info.name)), JobLane::Interactive,
        [db = services_.database, info, saved, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(in::RoleCard card, in::detectRoles(conn, info, ex));
            if (!saved.empty()) {
                in::applyOverrides(card, rolesFromJson(saved));
                card.confirmed = true;
            }
            *out = std::move(card);
            return Status::ok();
        },
        [self, out, id = info.id](const JobSnapshot& snap) {
            if (!self) return;
            self->rolesJob_ = 0;
            if (!self->dataset_ || self->dataset_->id != id) return;
            if (snap.state != JobState::Completed || !*out) {
                if (snap.state == JobState::Failed) {
                    self->status_->setText(tr("Could not read the column roles: %1").arg(qs(snap.error)));
                    self->status_->show();
                }
                return self->updateState();
            }
            self->card_ = std::move(**out);
            self->updateState();
        });
}

void AnswerPage::updateState() {
    const bool ready = dataset_ && card_ && !rolesJob_;
    const bool running = job_ != 0;
    question_->setEnabled(dataset_.has_value());
    answerBtn_->setText(running ? tr("Stop") : tr("Answer"));
    answerBtn_->setEnabled(running || (ready && !question_->text().trimmed().isEmpty()));
    autoBtn_->setEnabled(ready && !running);
    rolesBtn_->setEnabled(ready && !running);
    question_->setPlaceholderText(followUp_ ? tr("Ask a follow-up to \"%1\"").arg(qs(runs_[*followUp_].question))
                                            : tr("Ask a question, e.g. \"Which group has the highest total?\""));
    if (ready && !card_->confirmed) {
        std::size_t used = 0;
        for (const auto& c : card_->columns) used += c.role != in::Role::Ignore;
        bannerText_->setText(tr("%1 of %2 columns got a role (measure, outcome, group, time…). Check them once for this dataset: the answers use them.")
                                 .arg(used)
                                 .arg(card_->columns.size()));
        banner_->show();
    } else {
        banner_->hide();
    }
    empty_->setVisible(runs_.empty());
}

void AnswerPage::confirmRoles() {
    if (!card_ || !dataset_) return;
    card_->confirmed = true;
    const std::string json = rolesJson(*card_);
    saved_[dataset_->name] = json;
    emit rolesConfirmed(qs(dataset_->name), qs(json));
    updateState();
}

void AnswerPage::editRoles() {
    if (!card_ || !dataset_) return;
    QDialog dlg(this);
    dlg.setObjectName("answer.rolesDialog");
    dlg.setWindowTitle(tr("Column roles of %1").arg(qs(dataset_->name)));
    auto* l = new QVBoxLayout(&dlg);
    l->addWidget(wrapped(tr("The roles decide what an answer measures, compares and splits by. They never change the data."), "cardText", &dlg));
    auto* table = new QTableWidget(int(card_->columns.size()), 3, &dlg);
    table->setObjectName("answer.rolesTable");
    table->setHorizontalHeaderLabels({tr("Column"), tr("Role"), tr("Why")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    std::vector<QComboBox*> boxes;
    for (std::size_t i = 0; i < card_->columns.size(); ++i) {
        const auto& c = card_->columns[i];
        auto* name = new QTableWidgetItem(qs(c.name) + (c.unit.empty() ? QString() : QStringLiteral(" (%1)").arg(qs(c.unit))));
        name->setFlags(Qt::ItemIsEnabled);
        table->setItem(int(i), 0, name);
        auto* box = new QComboBox(table);
        box->setAccessibleName(tr("Role of %1").arg(qs(c.name)));
        for (const in::Role r : in::allRoles()) box->addItem(tr(in::roleTitle(r)), QString::fromLatin1(in::roleId(r)));
        box->setCurrentIndex(box->findData(QString::fromLatin1(in::roleId(c.role))));
        table->setCellWidget(int(i), 1, box);
        boxes.push_back(box);
        auto* why = new QTableWidgetItem(qs(c.why));
        why->setFlags(Qt::ItemIsEnabled);
        why->setToolTip(qs(c.why));
        table->setItem(int(i), 2, why);
    }
    table->resizeColumnsToContents();
    l->addWidget(table, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Save roles"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    l->addWidget(buttons);
    dlg.resize(dlg.sizeHint().expandedTo(QSize(640, 420)));
    if (dlg.exec() != QDialog::Accepted || !card_) return;
    std::vector<std::pair<std::string, std::string>> roles;
    for (std::size_t i = 0; i < boxes.size() && i < card_->columns.size(); ++i)
        roles.push_back({card_->columns[i].name, boxes[i]->currentData().toString().toStdString()});
    in::applyOverrides(*card_, roles);
    confirmRoles();
}

void AnswerPage::ask() {
    const QString q = question_->text().trimmed();
    if (q.isEmpty()) return;
    start(q, false);
}

void AnswerPage::autoInsights() { start(tr("Auto insights"), true); }

void AnswerPage::start(const QString& question, bool automatic) {
    if (job_ || !dataset_ || !card_ || !services_.jobs) return;
    clarify_->hide();
    status_->setText(automatic ? tr("Running the main analyses on all rows…")
                               : backend() ? tr("Planning and running the analyses; the model then writes the answer. This can take a minute.")
                                           : tr("Running the analyses on all rows…"));
    status_->show();
    an::AskOptions opt;
    opt.firstResult = nextResult_;
    if (followUp_ && *followUp_ < runs_.size()) {
        opt.previousQuestion = runs_[*followUp_].question;
        opt.previousCalls = runs_[*followUp_].plan.calls;
    }
    auto out = std::make_shared<std::optional<an::Run>>();
    QPointer<AnswerPage> self(this);
    assistant::IChatBackend* model = automatic ? nullptr : backend();
    std::shared_ptr<assistant::IChatBackend> keep = model ? services_.assistant : nullptr;
    job_ = services_.jobs->submit(
        tr("Answer: %1").arg(question.left(60)), model ? JobLane::Assistant : JobLane::Interactive,
        [db = services_.database, info = *dataset_, card = *card_, q = question.toStdString(), opt, out, keep, automatic](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            if (automatic) {
                EDA_ASSIGN_OR_RETURN(an::Run r, an::autoInsights(conn, info, card, opt, &ctx.token()));
                *out = std::move(r);
            } else {
                EDA_ASSIGN_OR_RETURN(an::Run r, an::ask(keep.get(), conn, info, card, q, opt, &ctx.token()));
                *out = std::move(r);
            }
            return Status::ok();
        },
        [self, out, id = dataset_->id](const JobSnapshot& snap) {
            if (!self) return;
            self->job_ = 0;
            self->status_->hide();
            self->refreshAi();  // the running total
            if (!self->dataset_ || self->dataset_->id != id) return self->updateState();
            if (snap.state != JobState::Completed || !*out) {
                if (snap.state == JobState::Failed) {
                    self->status_->setText(tr("Could not answer: %1").arg(qs(snap.error)));
                    self->status_->show();
                }
                return self->updateState();
            }
            self->finished(std::move(**out));
        });
    updateState();
}

void AnswerPage::finished(an::Run run) {
    if (!run.plan.clarify.empty()) {
        showClarify(run);
        return updateState();
    }
    nextResult_ += int(run.results.size());
    followUp_.reset();
    question_->clear();
    runs_.push_back(std::move(run));
    styles_.push_back(an::Style::Simple);
    answerLabels_.push_back(nullptr);
    list_->insertWidget(int(runs_.size()) - 1, runCard(runs_.size() - 1));
    updateState();
}

void AnswerPage::showClarify(const an::Run& run) {
    clarifyText_->setText(qs(run.plan.clarify));
    auto* fl = static_cast<FlowLayout*>(choices_->layout());
    while (QLayoutItem* it = fl->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    for (const auto& c : run.plan.choices) {
        auto* b = new QPushButton(qs(c), choices_);
        b->setObjectName(QStringLiteral("answer.choice.%1").arg(qs(c)));
        b->setToolTip(tr("Answer the question with %1").arg(qs(c)));
        connect(b, &QPushButton::clicked, this, [this, q = qs(run.question), c = qs(c)] {
            question_->setText(q + QStringLiteral(" (") + c + QStringLiteral(")"));
            ask();
        });
        fl->addWidget(b);
    }
    clarify_->show();
}

QWidget* AnswerPage::runCard(std::size_t index) {
    const an::Run& run = runs_[index];
    auto* box = card("card", nullptr);
    box->setProperty("answerCard", true);
    auto* l = new QVBoxLayout(box);
    l->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
    l->setSpacing(theme::space::s);
    l->addWidget(wrapped(qs(run.question), "cardTitle", box));
    auto* text = wrapped(qs(run.answer.text), "answer.text", box);
    answerLabels_[index] = text;
    l->addWidget(text);
    QString by = run.planBy == "auto" ? tr("Auto insights, written from the results without a model.")
                 : run.answer.fromModel ? tr("Written by %1 from the results; every number is checked against them.").arg(qs(run.answer.provider + (run.answer.model.empty() ? "" : ", " + run.answer.model)))
                                        : qs(run.answer.note.empty() ? "The answer is the results' own sentences." : run.answer.note);
    if (!run.plan.reason.empty()) by += QStringLiteral(" ") + tr("Plan (%1): %2.").arg(run.planBy == "model" ? tr("model") : tr("rules"), qs(run.plan.reason));
    if (!run.failed.empty()) {
        QStringList f;
        for (const auto& x : run.failed) f << qs(x);
        by += QStringLiteral(" ") + tr("Not run: %1").arg(f.join(QStringLiteral("; ")));
    }
    l->addWidget(wrapped(by, "muted", box));
    auto* actions = new QWidget(box);
    auto* al = new FlowLayout(theme::space::s);
    actions->setLayout(al);
    auto* explainBtn = new QPushButton(tr("Explain technically"), actions);
    explainBtn->setObjectName("answer.explain");
    explainBtn->setProperty("ghost", true);
    explainBtn->setToolTip(tr("Rewrite the answer with the statistics and every note; no new analyses"));
    connect(explainBtn, &QPushButton::clicked, this, [this, index, explainBtn] {
        explain(index);
        explainBtn->setText(styles_[index] == an::Style::Simple ? tr("Explain technically") : tr("Explain simply"));
    });
    auto* follow = new QPushButton(tr("Follow up"), actions);
    follow->setObjectName("answer.followUp");
    follow->setProperty("ghost", true);
    follow->setToolTip(tr("The next question builds on this one and its analyses"));
    connect(follow, &QPushButton::clicked, this, [this, index] {
        followUp_ = index;
        updateState();
        question_->setFocus();
    });
    auto* report = new QPushButton(tr("Add to report"), actions);
    report->setObjectName("answer.addToReport");
    report->setProperty("ghost", true);
    report->setToolTip(tr("Add the question, the answer and the results it cites to the project report"));
    connect(report, &QPushButton::clicked, this, [this, index, report] {
        emit addToReportRequested(an::reportEntry(runs_[index], dataset_ ? dataset_->name : std::string()));
        report->setText(tr("Added to report"));
        report->setEnabled(false);
    });
    for (QPushButton* b : {explainBtn, follow, report}) al->addWidget(b);
    l->addWidget(actions);
    for (const auto& r : run.results) l->addWidget(resultCard(r, run.answer.fromModel));
    return box;
}

void AnswerPage::explain(std::size_t index) {
    if (index >= runs_.size() || !answerLabels_[index]) return;
    const an::Style next = styles_[index] == an::Style::Simple ? an::Style::Technical : an::Style::Simple;
    styles_[index] = next;
    if (!backend()) {  // without a model: the model-free answer in the other style, at once
        answerLabels_[index]->setText(qs(an::modelFreeAnswer(runs_[index].results, next)));
        return;
    }
    auto out = std::make_shared<an::Answer>();
    QPointer<QLabel> label = answerLabels_[index];
    label->setText(tr("Rewriting…"));
    services_.jobs->submit(
        tr("Explain the answer"), JobLane::Assistant,
        [keep = services_.assistant, run = runs_[index], next, out](JobContext& ctx) -> Status {
            *out = an::explain(keep.get(), run, next, &ctx.token());
            return Status::ok();
        },
        [label, out](const JobSnapshot& snap) {
            if (label && snap.state == JobState::Completed) label->setText(qs(out->text));
        });
}

QWidget* AnswerPage::resultCard(const in::Insight& r, bool withSummary) {
    auto* box = card("auditCard", nullptr);
    box->setAccessibleName(qs(r.title));
    auto* l = new QVBoxLayout(box);
    l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    l->setSpacing(theme::space::xs);
    l->addWidget(wrapped(QStringLiteral("[%1] %2").arg(qs(r.id), qs(r.title)), "cardTitle", box));
    if (withSummary) l->addWidget(wrapped(qs(r.summary), "cardText", box));  // a model-free answer is the summaries already
    if (QWidget* chart = chartOf(r)) l->addWidget(chart);
    for (const auto& n : r.notes) {
        auto* note = wrapped(QStringLiteral("• ") + qs(n), "muted", box);
        // a reversed or leaked result changes what the answer means: shown as a warning
        if (n.find("Simpson") != std::string::npos || n.find("leakage") != std::string::npos) {
            note->setObjectName("answer.warning");
            note->setProperty("severity", "warning");
        }
        l->addWidget(note);
    }
    return box;
}

QWidget* AnswerPage::chartOf(const in::Insight& r) {
    if (!dataset_ || r.categories.empty() || r.values.empty()) return nullptr;
    if (r.chart == "matrix") {  // a table of strengths: rows x columns
        auto* t = new QTableWidget(int(r.rowLabels.size()), int(r.categories.size()));
        t->setObjectName("answer.matrix");
        t->setAccessibleName(qs(r.title));
        QStringList cols, rows;
        for (const auto& c : r.categories) cols << qs(c);
        for (const auto& c : r.rowLabels) rows << qs(c);
        t->setHorizontalHeaderLabels(cols);
        t->setVerticalHeaderLabels(rows);
        t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        for (std::size_t i = 0; i < r.rowLabels.size() && i < r.values.size(); ++i)
            for (std::size_t j = 0; j < r.categories.size() && j < r.values[i].size(); ++j) {
                auto* item = new QTableWidgetItem(number(r.values[i][j]));
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                t->setItem(int(i), int(j), item);
            }
        t->resizeColumnsToContents();
        t->setMinimumHeight(std::min(320, 40 + 28 * int(r.rowLabels.size())));
        return t;
    }
    using data::charts::GalleryKind;
    data::charts::GallerySpec spec;
    spec.kind = r.chart == "pareto" ? GalleryKind::Pareto
                : r.chart == "line" ? GalleryKind::Line
                : r.chart == "survival" ? GalleryKind::StepLine
                : r.chart == "waterfall" ? GalleryKind::Waterfall
                : r.chart == "combo" ? GalleryKind::Combo
                                     : GalleryKind::Column;
    spec.x = r.xLabel;
    spec.measures = r.series;
    data::charts::GalleryTable t;
    t.categories = r.categories;
    t.series = r.series;
    t.values = r.values;
    t.info = {r.rowsUsed, std::uint64_t(r.categories.size() * r.series.size()), true, tr("aggregates of all rows").toStdString()};
    auto* g = new GalleryChart(services_, selection_, *dataset_, spec, std::move(t), qs(r.title));
    g->setObjectName("answer.chart");
    if (auto* source = g->findChild<QLabel*>("gallerySource")) source->setText(tr("Result %1").arg(qs(r.id)));
    g->setMinimumHeight(260);
    return g;
}

}  // namespace eda::ui
