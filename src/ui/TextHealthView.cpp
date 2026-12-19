#include "ui/TextHealthView.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "assistant/Assistant.h"
#include "ui/EmptyState.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "data/duckdb/DuckDb.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString percent(double share) { return QLocale().toString(100 * share, 'f', share > 0 && share < 0.001 ? 2 : 1) + QStringLiteral(" %"); }

}  // namespace

TextHealthView::TextHealthView(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    setObjectName("textHealth");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, theme::space::s, 0, 0);
    stack_ = new QStackedWidget(this);
    outer->addWidget(stack_);

    // ---- empty: no text column
    auto* emptyPage = new QWidget(stack_);
    auto* el = new QVBoxLayout(emptyPage);
    el->addStretch(1);
    empty_ = new EmptyState(QStringLiteral("file-text"),
                            tr("Text health checks a text column for empty, duplicate, broken or personal texts, boilerplate, mixed "
                               "languages and more, and fixes each in one click. This dataset has no text column."),
                            emptyPage);
    empty_->setObjectName("textHealthEmpty");
    empty_->setAction(tr("Try with the support tickets"));
    connect(empty_, &EmptyState::actionTriggered, this, &TextHealthView::trySampleRequested);
    el->addWidget(empty_);
    el->addStretch(2);
    stack_->addWidget(emptyPage);

    // ---- the result
    auto* page = new QWidget(stack_);
    auto* pl = new QVBoxLayout(page);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(theme::space::s);
    auto* top = new FlowLayout(theme::space::s);
    auto* colLabel = new QLabel(tr("Text column"), page);
    column_ = new QComboBox(page);
    column_->setObjectName("textHealth.column");
    column_->setAccessibleName(tr("Text column"));
    colLabel->setBuddy(column_);
    auto* labLabel = new QLabel(tr("Label column"), page);
    label_ = new QComboBox(page);
    label_->setObjectName("textHealth.label");
    label_->setAccessibleName(tr("Label column"));
    label_->setToolTip(tr("Optional: a column with a label per text, to check the labels too"));
    labLabel->setBuddy(label_);
    top->addWidget(colLabel);
    top->addWidget(column_);
    top->addWidget(labLabel);
    top->addWidget(label_);
    planBtn_ = new QPushButton(tr("Plan with Assistant"), page);
    planBtn_->setObjectName("textHealth.plan");
    if (services_.assistant) {
        icons::set(planBtn_, QStringLiteral("brain"));
        planBtn_->setToolTip(tr("The Assistant reads the cards (numbers only, no texts) and plans the fixes and what a model needs, citing the cards"));
    } else {
        icons::set(planBtn_, QStringLiteral("lock"));
        planBtn_->setEnabled(false);
        planBtn_->setToolTip(tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is off (Settings > AI).")
                                                                                                : services_.assistantLockedReason)));
    }
    connect(planBtn_, &QPushButton::clicked, this, &TextHealthView::planWithAssistant);
    top->addWidget(planBtn_);
    pl->addLayout(top);

    auto* head = new QHBoxLayout;
    score_ = new QLabel(page);
    score_->setObjectName("pageTitle");
    score_->setAccessibleName(tr("Text health score"));
    summary_ = new QLabel(page);
    summary_->setObjectName("muted");
    summary_->setWordWrap(true);
    head->addWidget(score_);
    head->addWidget(summary_, 1);
    pl->addLayout(head);
    plan_ = new QLabel(page);
    plan_->setObjectName("discoverExplanation");
    plan_->setWordWrap(true);
    plan_->setTextFormat(Qt::PlainText);
    plan_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    plan_->hide();
    pl->addWidget(plan_);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget(scroll);
    cards_ = new QVBoxLayout(list);
    cards_->setContentsMargins(0, 0, theme::space::s, 0);
    cards_->setSpacing(theme::space::s);
    okLine_ = new QLabel(list);
    okLine_->setObjectName("muted");
    okLine_->setWordWrap(true);
    cards_->addWidget(okLine_);
    cards_->addStretch(1);
    scroll->setWidget(list);
    pl->addWidget(scroll, 1);
    stack_->addWidget(page);

    connect(column_, &QComboBox::activated, this, [this] { run(); });
    connect(label_, &QComboBox::activated, this, [this] { run(); });
}

TextHealthView::~TextHealthView() {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
}

QWidget* TextHealthView::card(const QString& id) const {
    const auto it = cardById_.find(id);
    return it == cardById_.end() ? nullptr : it->second;
}

void TextHealthView::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = false;
    dataset_ = dataset;
    result_.reset();
    QStringList texts, labels{tr("(none)")};
    if (dataset_)
        for (const auto& c : dataset_->columns) {
            if (c.type == "VARCHAR") texts << qs(c.name);
            if (c.type == "VARCHAR" || c.type == "BOOLEAN" || c.type == "INTEGER" || c.type == "BIGINT") labels << qs(c.name);
        }
    column_->clear();
    column_->addItems(texts);
    label_->clear();
    label_->addItems(labels);
    for (const QString& guess : {QStringLiteral("label"), QStringLiteral("category"), QStringLiteral("class"), QStringLiteral("target")})
        if (labels.contains(guess)) {
            label_->setCurrentText(guess);
            break;
        }
    stack_->setCurrentIndex(texts.isEmpty() ? 0 : 1);
    pending_ = !texts.isEmpty();
    if (pending_ && isVisible()) run();
}

void TextHealthView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (pending_) run();
}

void TextHealthView::run() {
    if (!dataset_ || !services_.jobs || !services_.database || column_->count() == 0) return;
    pending_ = false;
    ++generation_;
    if (running_) services_.jobs->cancel(job_);
    running_ = true;
    score_->setText(tr("Checking…"));
    summary_->clear();
    plan_->hide();
    data::transform::TextHealthOptions o;
    o.kind = data::transform::textHealthKind(*dataset_);
    o.column = column_->currentText().toStdString();
    o.labelColumn = label_->currentIndex() > 0 ? label_->currentText().toStdString() : std::string();
    const bool firstRun = !result_.has_value() && column_->currentIndex() == 0;
    auto out = std::make_shared<std::optional<data::transform::TextHealth>>();
    job_ = services_.jobs->submit(
        tr("Text health of %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db = services_.database, base = *dataset_, o, firstRun, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            auto opts = o;
            if (firstRun)  // the text column to check first: the log message, the document text or the longest texts
                if (std::string best = data::transform::defaultTextColumn(conn, base, ex); !best.empty()) opts.column = best;
            EDA_ASSIGN_OR_RETURN(data::transform::TextHealth h, data::transform::textHealth(conn, base, opts, ex));
            *out = std::move(h);
            return Status::ok();
        },
        [self = QPointer<TextHealthView>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed || !*out) {
                self->score_->setText(tr("Not checked"));
                self->summary_->setText(snap.state == JobState::Cancelled ? QString() : tr("The check failed: %1").arg(qs(snap.error)));
                return;
            }
            self->show(**out);
        });
}

void TextHealthView::show(const data::transform::TextHealth& h) {
    result_ = h;
    if (column_->currentText() != qs(h.column)) column_->setCurrentText(qs(h.column));
    for (auto& [id, w] : cardById_) w->deleteLater();
    cardById_.clear();
    int problems = 0;
    QStringList fine;
    int at = 0;
    for (const auto& c : h.cards) {
        if (c.affected == 0) {
            fine << tr(c.title.c_str());
            continue;
        }
        ++problems;
        QWidget* w = makeCard(c);
        cards_->insertWidget(at++, w);
        cardById_[qs(c.id)] = w;
    }
    score_->setText(tr("Text health %1 / 100").arg(h.score));
    score_->setProperty("severity", h.score >= 85 ? "" : h.score >= 60 ? "warning" : "danger");
    const QString found = problems == 1 ? tr("1 problem found") : tr("%1 problems found").arg(problems);
    summary_->setText(tr("%1 rows of \"%2\"; %3. Each fix adds a step and a new dataset version: the source is never changed.")
                          .arg(number(h.rows), qs(h.column), found));
    okLine_->setText(fine.isEmpty() ? QString() : tr("Nothing found: %1.").arg(fine.join(QStringLiteral(", "))));
    if (services_.assistant) planBtn_->setEnabled(problems > 0);
}

QWidget* TextHealthView::makeCard(const data::transform::TextHealthCard& c) {
    auto* f = new QFrame(this);
    f->setObjectName("card");
    f->setProperty("textHealthCard", qs(c.id));
    f->setAccessibleName(tr(c.title.c_str()));
    auto* l = new QVBoxLayout(f);
    auto* titleRow = new QHBoxLayout;
    auto* title = new QLabel(tr(c.title.c_str()), f);
    title->setObjectName("cardTitle");
    auto* sev = new QLabel(c.severity == "high" ? tr("High") : c.severity == "medium" ? tr("Medium") : tr("Low"), f);
    sev->setObjectName("textHealthSeverity");  // coloured by its severity (QLabel[severity] in the style sheet)
    sev->setProperty("severity", c.severity == "high" ? "danger" : c.severity == "medium" ? "warning" : "");
    auto* count = new QLabel(tr("%1 rows (%2)").arg(number(c.affected), percent(c.share)), f);
    count->setObjectName("muted");
    titleRow->addWidget(title);
    titleRow->addWidget(sev);
    titleRow->addStretch(1);
    titleRow->addWidget(count);
    l->addLayout(titleRow);
    auto* detail = new QLabel(qs(c.detail), f);
    detail->setWordWrap(true);
    detail->setTextFormat(Qt::PlainText);
    l->addWidget(detail);
    auto* why = new QLabel(tr("Why it matters: %1").arg(tr(c.why.c_str())), f);
    why->setObjectName("muted");
    why->setWordWrap(true);
    l->addWidget(why);
    for (const auto& ex : c.examples) {
        auto* e = new QLabel(QStringLiteral("“%1”").arg(qs(ex)), f);
        e->setObjectName("suggestionEvidence");
        e->setTextFormat(Qt::PlainText);
        e->setWordWrap(true);
        e->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->addWidget(e);
    }
    auto* buttons = new FlowLayout(theme::space::s);
    if (!c.fix.empty()) {
        auto* fix = new QPushButton(tr(c.fixLabel.c_str()), f);
        fix->setObjectName(QStringLiteral("textHealth.fix.%1").arg(qs(c.id)));
        fix->setToolTip(tr("Adds a Clean step to the recipe: a new dataset version with this fixed. The current version stays."));
        connect(fix, &QPushButton::clicked, this, [this, c] {
            if (!result_) return;
            data::transform::CleanSpec s;
            s.action = c.fix, s.column = result_->column, s.method = c.fixMethod, s.values = c.fixValues, s.k = 3;
            emit fixRequested(s, tr("%1: %2").arg(tr(c.title.c_str()), tr(c.fixLabel.c_str())));
        });
        buttons->addWidget(fix);
    }
    auto* improve = new QToolButton(f);
    improve->setObjectName(QStringLiteral("textHealth.improve.%1").arg(qs(c.id)));
    improve->setText(tr("Improve with Assistant"));
    improve->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    improve->setPopupMode(QToolButton::InstantPopup);
    if (services_.assistant) {
        icons::set(improve, QStringLiteral("brain"));
        improve->setToolTip(tr("Ideas from the Assistant; nothing runs until you click it. Local or Cloud as Settings > AI says, with its data-sharing level."));
        auto* menu = new QMenu(improve);
        menu->addAction(tr("Plan the fixes and a model (cites the cards)"), this, &TextHealthView::planWithAssistant);
        QAction* rx = menu->addAction(tr("Write a pattern rule, with a preview…"), this, [this, id = qs(c.id)] { regexWithAssistant(id); });
        rx->setObjectName("textHealth.regex");
        menu->addAction(tr("Label groups of similar texts…"), this, [this] {
            if (result_) emit groupTextsRequested(qs(result_->column));
        });
        menu->addAction(tr("Extract fields from 10 examples…"), this, [this] {
            if (result_) emit fieldsRequested(qs(result_->column));
        });
        improve->setMenu(menu);
    } else {
        icons::set(improve, QStringLiteral("lock"));
        improve->setEnabled(false);
        improve->setToolTip(tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is off (Settings > AI).")
                                                                                              : services_.assistantLockedReason)));
    }
    buttons->addWidget(improve);
    l->addLayout(buttons);
    return f;
}

void TextHealthView::setNote(const QString& text) {
    plan_->setText(text);
    plan_->setVisible(!text.isEmpty());
}

void TextHealthView::planWithAssistant() {
    if (!result_ || !dataset_ || !services_.assistant || !services_.jobs) return;
    const QJsonObject facts = assistant::textHealthFacts(*result_, dataset_->name);
    planBtn_->setEnabled(false);
    plan_->setProperty("state", QVariant());
    setNote(tr("The Assistant is planning from the cards…"));
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    services_.jobs->submit(
        tr("Plan for the texts of %1").arg(qs(dataset_->name)), JobLane::Background,
        [backend = services_.assistant, facts, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::planFromTextHealth(*backend, facts, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self = QPointer<TextHealthView>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->planBtn_->setEnabled(true);
            if (snap.state != JobState::Completed || !*out) return self->setNote(snap.state == JobState::Cancelled ? QString() : tr("The Assistant could not answer: %1").arg(qs(snap.error)));
            if (!(*out)->shown) {
                self->plan_->setProperty("state", "rejected");
                return self->setNote(tr("Could not plan from the cards' numbers (an answer with other numbers is not shown)."));
            }
            self->setNote(qs((*out)->text));
        });
}

void TextHealthView::regexWithAssistant(const QString& cardId) {
    if (!result_ || !services_.assistant || !services_.jobs) return;
    const auto it = std::find_if(result_->cards.begin(), result_->cards.end(), [&](const auto& c) { return qs(c.id) == cardId; });
    if (it == result_->cards.end()) return;
    setNote(tr("The Assistant is writing a pattern for \"%1\"…").arg(tr(it->title.c_str())));
    auto out = std::make_shared<std::optional<assistant::RegexRule>>();
    services_.jobs->submit(
        tr("Pattern rule for %1").arg(tr(it->title.c_str())), JobLane::Background,
        [backend = services_.assistant, card = *it, column = result_->column, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::RegexRule r, assistant::suggestRegexRule(*backend, card, &ctx.token(), column));
            *out = std::move(r);
            return Status::ok();
        },
        [self = QPointer<TextHealthView>(this), generation = generation_, column = qs(result_->column), out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            if (snap.state != JobState::Completed || !*out) return self->setNote(snap.state == JobState::Cancelled ? QString() : tr("The Assistant could not answer: %1").arg(qs(snap.error)));
            if (!(*out)->shown) return self->setNote(tr("The Assistant gave no usable pattern."));
            self->setNote(tr("Pattern: %1 (%2). It opens in Text > Extract a pattern with a preview; nothing is added until you click Add.")
                              .arg(qs((*out)->regex), qs((*out)->meaning)));
            emit self->patternRequested(column, qs((*out)->regex));
        });
}

}  // namespace eda::ui
