#include "ui/AuditPanel.h"

#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/SuggestionsPanel.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace audit = analytics::audit;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

QString categoryName(const std::string& c) {
    static const std::map<std::string, const char*> names = {
        {"rules", QT_TRANSLATE_NOOP("AuditPanel", "data checks")},     {"structure", QT_TRANSLATE_NOOP("AuditPanel", "structure")},
        {"completeness", QT_TRANSLATE_NOOP("AuditPanel", "completeness")}, {"validity", QT_TRANSLATE_NOOP("AuditPanel", "validity")},
        {"consistency", QT_TRANSLATE_NOOP("AuditPanel", "consistency")}, {"distributions", QT_TRANSLATE_NOOP("AuditPanel", "distributions")},
        {"relationships", QT_TRANSLATE_NOOP("AuditPanel", "relationships")}, {"target_leakage", QT_TRANSLATE_NOOP("AuditPanel", "target and leakage")},
        {"time_series", QT_TRANSLATE_NOOP("AuditPanel", "time series")}, {"text", QT_TRANSLATE_NOOP("AuditPanel", "text")},
        {"privacy", QT_TRANSLATE_NOOP("AuditPanel", "privacy")},       {"drift", QT_TRANSLATE_NOOP("AuditPanel", "drift")}};
    const auto it = names.find(c);
    return it == names.end() ? qs(c) : QCoreApplication::translate("AuditPanel", it->second);
}

// What Apply does, in the user's words ("" = nothing to apply: the finding is to investigate).
QString applyLabel(const audit::Finding& f) {
    const auto p = [&](const char* k) {
        const auto it = f.action.params.find(k);
        return it == f.action.params.end() ? std::string() : it->second;
    };
    if (f.action.op == "suggestion.apply") {
        const std::string a = p("action");
        if (a == "flag_rows") return AuditPanel::tr("Flag rows");
        if (a == "set_null_where") return AuditPanel::tr("Make missing");
        if (a == "drop_column") return AuditPanel::tr("Drop column");
        if (a == "drop_duplicates" || a == "dedupe_keys") return AuditPanel::tr("Remove duplicates");
        return {};
    }
    if (f.action.op == "clean.column") {
        const std::string a = p("action");
        if (a == "sentinel") return AuditPanel::tr("Make missing");
        if (a == "outlier_flag") return AuditPanel::tr("Flag outliers");
        if (a == "mask") return AuditPanel::tr("Mask column");
        if (a == "unit") return AuditPanel::tr("Convert units…");
    }
    return {};
}

}  // namespace

AuditPanel::AuditPanel(QWidget* parent) : QWidget(parent) {
    setObjectName("auditPanel");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* frame = new QFrame(this);
    frame->setObjectName("card");
    outer->addWidget(frame);
    auto* l = new QVBoxLayout(frame);
    l->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
    l->setSpacing(theme::space::s);

    auto* head = new QHBoxLayout;
    head->setSpacing(theme::space::s);
    title_ = new QLabel(tr("Data audit"), frame);
    title_->setObjectName("cardTitle");
    head->addWidget(title_, 1);
    cancel_ = new QPushButton(tr("Cancel"), frame);
    cancel_->setObjectName("audit.cancel");
    cancel_->setProperty("ghost", true);
    cancel_->hide();
    run_ = new QPushButton(tr("Run full audit"), frame);
    run_->setObjectName("audit.run");
    run_->setProperty("primary", true);
    run_->setToolTip(tr("Checks every aspect of the current dataset in 11 categories, in the background"));
    icons::set(run_, QStringLiteral("shield-check"));
    head->addWidget(cancel_);
    head->addWidget(run_);
    l->addLayout(head);

    intro_ = new QLabel(frame);
    intro_->setObjectName("auditIntro");
    intro_->setWordWrap(true);
    l->addWidget(intro_);

    progress_ = new QProgressBar(frame);
    progress_->setObjectName("audit.progress");
    progress_->setRange(0, 100);
    progress_->setTextVisible(false);
    progress_->setMaximumHeight(6);
    progress_->hide();
    l->addWidget(progress_);
    status_ = new QLabel(frame);
    status_->setObjectName("suggestionMeta");
    status_->setWordWrap(true);
    status_->hide();
    l->addWidget(status_);

    scoreRow_ = new QWidget(frame);
    auto* sr = new QHBoxLayout(scoreRow_);
    sr->setContentsMargins(0, 0, 0, 0);
    sr->setSpacing(theme::space::m);
    score_ = new QLabel(scoreRow_);
    score_->setObjectName("bigNumber");
    score_->setToolTip(tr("Data health score: 100 minus a penalty per finding. A critical finding costs 15 points and a warning 5, "
                          "each scaled by 0.25 + 0.75 × the share of rows it affects and by its confidence; "
                          "a category costs at most 40 points; information costs nothing (docs/AUDIT.md)."));
    score_->setAccessibleName(tr("Data health score"));
    counts_ = new QLabel(scoreRow_);
    counts_->setWordWrap(true);
    sr->addWidget(score_);
    sr->addWidget(counts_, 1);
    scoreRow_->hide();
    l->addWidget(scoreRow_);

    aiRow_ = new QWidget(frame);  // Summarise, What should I do next? (refilled by rebuild: they follow the assistant's state)
    aiRow_->setLayout(new FlowLayout(theme::space::s));
    aiRow_->hide();
    l->addWidget(aiRow_);
    aiAnswers_ = new QVBoxLayout;
    aiAnswers_->setSpacing(theme::space::xs);
    l->addLayout(aiAnswers_);

    cards_ = new QVBoxLayout;
    cards_->setSpacing(theme::space::s);
    l->addLayout(cards_);

    auto* foot = new FlowLayout(theme::space::s);
    more_ = new QPushButton(frame);
    more_->setObjectName("audit.more");
    more_->setProperty("ghost", true);
    more_->hide();
    dismissedBtn_ = new QPushButton(frame);
    dismissedBtn_->setObjectName("audit.dismissed");
    dismissedBtn_->setProperty("ghost", true);
    dismissedBtn_->hide();
    pipeline_ = new QPushButton(tr("Build a pipeline…"), frame);
    pipeline_->setObjectName("audit.pipeline");
    pipeline_->setToolTip(tr("A training pipeline that answers these findings (leaks, redundant columns, missing values, outliers)"));
    icons::set(pipeline_, QStringLiteral("wrench"));
    pipeline_->hide();
    foot->addWidget(more_);
    foot->addWidget(dismissedBtn_);
    foot->addWidget(pipeline_);
    connect(pipeline_, &QPushButton::clicked, this, &AuditPanel::pipelineRequested);
    l->addLayout(foot);

    connect(run_, &QPushButton::clicked, this, &AuditPanel::runRequested);
    connect(cancel_, &QPushButton::clicked, this, &AuditPanel::cancelRequested);
    connect(more_, &QPushButton::clicked, this, [this] {
        showAll_ = !showAll_;
        rebuild();
    });
    connect(dismissedBtn_, &QPushButton::clicked, this, [this] {
        showDismissed_ = !showDismissed_;
        rebuild();
    });
    setDataset({});
}

void AuditPanel::setDataset(const QString& name) {
    dataset_ = name;
    title_->setText(name.isEmpty() ? tr("Data audit") : tr("Data audit · %1").arg(name));
    run_->setEnabled(!name.isEmpty() && !running_);
    if (!result_ && !running_) {
        intro_->setText(name.isEmpty() ? tr("Import a dataset to audit it.")
                                       : tr("Check structure, completeness, validity, consistency, distributions, relationships, the target, "
                                            "time, text, personal data and drift in one run. Every finding shows its numbers and how they were "
                                            "computed; nothing is changed until you apply it."));
        intro_->show();
    }
}

void AuditPanel::setRunning(const QString& category, double fraction, const std::vector<audit::Finding>& soFar) {
    running_ = true;
    run_->setEnabled(false);
    cancel_->show();
    progress_->show();
    progress_->setValue(int(std::clamp(fraction, 0.0, 1.0) * 100));
    status_->setText(category.isEmpty() ? tr("Starting the audit…") : tr("Checking %1… %2 findings so far").arg(categoryName(category.toStdString())).arg(soFar.size()));
    status_->show();
    intro_->hide();
    partial_ = soFar;
    rebuild();
}

void AuditPanel::setResult(const audit::Result& result, const std::set<std::string>& dismissed) {
    running_ = false;
    result_ = result;
    partial_.clear();
    answers_.clear();
    dismissed_ = dismissed;
    run_->setEnabled(!dataset_.isEmpty());
    run_->setText(tr("Run again"));
    cancel_->hide();
    progress_->hide();
    intro_->hide();
    const QLocale loc;
    QString note = tr("%1 rows, %2 columns · %3 categories checked in %4 s")
                       .arg(loc.toString(qulonglong(result.rows)), loc.toString(qulonglong(result.columns)))
                       .arg(result.categoriesRun.size())
                       .arg(loc.toString(result.ms / 1000.0, 'f', 1));
    if (!result.complete) note = tr("Cancelled: these are the findings of the checks that finished. ") + note;
    if (result.sampleRows)
        note = tr("≈ Quick answer from a random sample of %1 rows; shares and counts are estimates. Run the audit again and choose "
                  "the exact run for all rows. ").arg(loc.toString(qulonglong(result.sampleRows))) + note;
    if (!result.notApplicable.empty()) note += tr(" · %1 checks not applicable (hover)").arg(result.notApplicable.size());
    QString na;
    for (const auto& s : result.notApplicable) na += (na.isEmpty() ? "" : "\n") + qs(s);
    status_->setText(note);
    status_->setToolTip(na);
    status_->show();
    rebuild();
}

void AuditPanel::clearResult() {
    result_.reset();
    partial_.clear();
    answers_.clear();
    dismissed_.clear();
    running_ = false;
    run_->setText(tr("Run full audit"));
    cancel_->hide();
    progress_->hide();
    status_->hide();
    scoreRow_->hide();
    setDataset(dataset_);
    rebuild();
}

void AuditPanel::setFailed(const QString& message) {
    running_ = false;
    run_->setEnabled(!dataset_.isEmpty());
    cancel_->hide();
    progress_->hide();
    status_->setText(tr("The audit could not finish: %1").arg(message));
    status_->setProperty("severity", "danger");
    status_->show();
}

void AuditPanel::setDismissed(const std::string& id, bool dismissed) {
    if (dismissed) dismissed_.insert(id);
    else dismissed_.erase(id);
    rebuild();
}

void AuditPanel::setAssistant(bool available, const QString& lockedReason) {
    assistant_ = available;
    assistantLocked_ = lockedReason;
    rebuild();
}

void AuditPanel::setAnswer(const std::string& key, AnswerState state, const QString& text, const QStringList& cited) {
    answers_[key] = Answer{state, text, cited};
    rebuild();
}

QString AuditPanel::answerText(const std::string& key) const {
    const auto it = answers_.find(key);
    return it == answers_.end() || it->second.state != AnswerState::Shown ? QString() : it->second.text;
}

QPushButton* AuditPanel::assistantButton(const QString& text, const char* name, const QString& tip, QWidget* parent) const {
    auto* b = new QPushButton(text, parent);
    b->setObjectName(name);
    b->setProperty("ghost", true);
    if (!assistant_) {
        b->setEnabled(false);
        icons::set(b, QStringLiteral("lock"));
        b->setToolTip(tr("Locked: %1").arg(assistantLocked_.isEmpty() ? tr("the Assistant is not installed.") : assistantLocked_));
    } else {
        b->setToolTip(tip);
    }
    return b;
}

// The Assistant's answer for `key` (a finding id, "summary" or "next"), as plain text: model output is never rendered as HTML.
void AuditPanel::addAnswer(QVBoxLayout* l, QWidget* parent, const std::string& key) const {
    const auto it = answers_.find(key);
    if (it == answers_.end()) return;
    const Answer& a = it->second;
    auto label = [&](const QString& text, const char* name, const char* state = "") {
        auto* x = new QLabel(text, parent);
        x->setObjectName(name);
        x->setProperty("state", state);
        x->setTextFormat(Qt::PlainText);
        x->setWordWrap(true);
        l->addWidget(x);
        return x;
    };
    switch (a.state) {
    case AnswerState::Working:
        label(key == "summary" ? tr("The Assistant is summarising the audit…")
              : key == "next"  ? tr("The Assistant is reading the ranked findings…")
                               : tr("The Assistant is explaining this finding…"),
              "assistantNote");
        return;
    case AnswerState::Failed:
        label(tr("The Assistant could not answer: %1").arg(a.text), "assistantNote");
        return;
    case AnswerState::Rejected:  // A3: never show an answer whose numbers are not in the audit
        label(tr("Could not answer this from the evidence."), "suggestionExplanation", "rejected");
        return;
    case AnswerState::Shown:
        break;
    }
    // W4d P3: who wrote it, the sentences without the model's [field] markers, and the cited facts in words
    // ("category = time series", not "[time_series]") underneath.
    label(tr("Assistant"), "sectionHeader");
    QString shown = a.text;
    shown.replace(QRegularExpression(QStringLiteral("\\s*\\[[^\\]\\n]*\\]")), QString());
    auto* text = label(shown, "suggestionExplanation");
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text->setAccessibleName(tr("Assistant answer"));
    QStringList cited;
    for (QString c : a.cited) cited << c.replace(QLatin1Char('_'), QLatin1Char(' '));
    if (!cited.isEmpty()) label(tr("From the audit: %1").arg(cited.join(QStringLiteral(" · "))), "assistantCited");
}

QString AuditPanel::scoreText() const { return score_->isVisible() || !scoreRow_->isHidden() ? score_->text() : QString(); }

std::vector<QWidget*> AuditPanel::cards() const {  // the cards in the list (replaced ones may still wait for deletion)
    std::vector<QWidget*> out;
    for (int i = 0; i < cards_->count(); ++i)
        if (QWidget* w = cards_->itemAt(i)->widget(); w && w->objectName() == QLatin1String("auditCard")) out.push_back(w);
    return out;
}

int AuditPanel::visibleCards() const { return int(cards().size()); }

QWidget* AuditPanel::card(const audit::Finding& f, bool dismissed) {
    auto* c = new QFrame(this);
    c->setObjectName("auditCard");
    c->setProperty("findingId", qs(f.id));
    auto* l = new QVBoxLayout(c);
    l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    l->setSpacing(theme::space::xs);
    const QString sev = f.severity == "critical" ? tr("CRITICAL") : f.severity == "warning" ? tr("WARNING") : tr("INFO");
    auto* head = new QLabel(sev + QStringLiteral(" · ") + categoryName(f.category).toUpper(), c);
    head->setObjectName("sectionHeader");
    head->setProperty("severity", f.severity == "critical" ? "danger" : f.severity == "warning" ? "warning" : "");
    l->addWidget(head);
    auto* title = new QLabel(QStringLiteral("<b>%1</b>").arg(qs(f.title).toHtmlEscaped()), c);
    title->setWordWrap(true);
    title->setTextFormat(Qt::RichText);
    l->addWidget(title);
    auto* ev = new QLabel(qs(f.evidence.text), c);
    ev->setWordWrap(true);
    ev->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addWidget(ev);
    const QLocale loc;
    QString meta = qs(f.evidence.method);
    if (meta.startsWith(QLatin1String("data check ")))  // the data checks by their names, not their internal kinds
        meta = tr("data check: %1").arg(SuggestionsPanel::kindLabel(f.evidence.method.substr(11)));
    if (f.evidence.rowsTotal) meta += tr(" · %1 of %2 rows read").arg(loc.toString(qulonglong(f.evidence.rowsUsed)), loc.toString(qulonglong(f.evidence.rowsTotal)));
    meta += tr(" · confidence %1").arg(loc.toString(f.confidence, 'f', 2));
    auto* m = new QLabel(meta, c);
    m->setObjectName("suggestionMeta");
    m->setWordWrap(true);
    l->addWidget(m);
    auto* row = new FlowLayout(theme::space::s);
    if (!f.predicateTemplate.empty()) {
        auto* show = new QPushButton(tr("Show rows"), c);
        show->setObjectName("audit.showRows");
        connect(show, &QPushButton::clicked, this, [this, f] { emit showRows(f); });
        row->addWidget(show);
    }
    const QString apply = applyLabel(f);
    if (!apply.isEmpty() && !dismissed) {
        auto* a = new QPushButton(apply, c);
        a->setObjectName("audit.apply");
        a->setToolTip(tr("Makes a new version of the dataset with this change, recorded as a step; the current version stays"));
        connect(a, &QPushButton::clicked, this, [this, f] { emit applyRequested(f); });
        row->addWidget(a);
    }
    if (!dismissed) {
        auto* x = assistantButton(tr("Explain"), "audit.explain", tr("What this finding means and what its action does, from the Assistant, using only its numbers"), c);
        const auto it = answers_.find(f.id);
        x->setEnabled(assistant_ && (it == answers_.end() || it->second.state != AnswerState::Working));
        connect(x, &QPushButton::clicked, this, [this, f] { emit explainRequested(f); });
        row->addWidget(x);
    }
    auto* d = new QPushButton(dismissed ? tr("Restore") : tr("Dismiss"), c);
    d->setObjectName("audit.dismiss");
    d->setProperty("ghost", true);
    connect(d, &QPushButton::clicked, this, [this, f, dismissed] { emit dismissRequested(f, !dismissed); });
    row->addWidget(d);
    l->addLayout(row);
    addAnswer(l, c, f.id);
    return c;
}

void AuditPanel::rebuild() {
    while (QLayoutItem* it = cards_->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    const std::vector<audit::Finding>& all = running_ ? partial_ : result_ ? result_->findings : partial_;
    std::vector<const audit::Finding*> active, gone;
    for (const auto& f : all) (dismissed_.count(f.id) ? gone : active).push_back(&f);
    if (running_) {  // partial results are not ranked yet: rank what is there
        std::stable_sort(active.begin(), active.end(), [](const audit::Finding* a, const audit::Finding* b) { return audit::rankScore(*a) > audit::rankScore(*b); });
    }
    if (result_ && !running_) {
        const double score = audit::healthScore([&] {
            std::vector<audit::Finding> v;
            for (const auto* f : active) v.push_back(*f);
            return v;
        }());
        score_->setText(tr("%1 / 100").arg(int(score)));
        int crit = 0, warn = 0, info = 0;
        for (const auto* f : active) (f->severity == "critical" ? crit : f->severity == "warning" ? warn : info)++;
        counts_->setText(tr("<b>Data health</b><br>%1 critical · %2 warnings · %3 for information").arg(crit).arg(warn).arg(info));
        scoreRow_->show();
    } else {
        scoreRow_->hide();
    }
    while (QLayoutItem* it = aiRow_->layout()->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();  // deleted later: never drawn over the new buttons
            w->deleteLater();
        }
        delete it;
    }
    while (QLayoutItem* it = aiAnswers_->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    aiRow_->setVisible(result_ && !running_);
    if (result_ && !running_) {
        const auto busy = [this](const char* key) {
            const auto it = answers_.find(key);
            return it != answers_.end() && it->second.state == AnswerState::Working;
        };
        auto* sum = assistantButton(tr("Summarise"), "audit.summary", tr("The dataset in a few sentences: its size, the health score and the top findings, from the Assistant"), aiRow_);
        auto* next = assistantButton(tr("What should I do next?"), "audit.next",
                                     tr("The next actions in the order the audit ranked them, each with its reason, from the Assistant"), aiRow_);
        for (auto* b : {sum, next})
            if (assistant_) icons::set(b, QStringLiteral("brain"));
        sum->setEnabled(assistant_ && !busy("summary"));
        next->setEnabled(assistant_ && !busy("next"));
        connect(sum, &QPushButton::clicked, this, &AuditPanel::summaryRequested);
        connect(next, &QPushButton::clicked, this, &AuditPanel::nextRequested);
        aiRow_->layout()->addWidget(sum);
        aiRow_->layout()->addWidget(next);
        auto* host = aiAnswers_->parentWidget();
        for (const char* key : {"summary", "next"}) addAnswer(aiAnswers_, host ? host : this, key);
    }
    const int limit = showAll_ ? int(active.size()) : std::min<int>(kTop, int(active.size()));
    for (int i = 0; i < limit; ++i) cards_->addWidget(card(*active[std::size_t(i)], false));
    if (showDismissed_)
        for (const auto* f : gone) cards_->addWidget(card(*f, true));
    const bool more = int(active.size()) > kTop;
    more_->setVisible(more && !running_);
    more_->setText(showAll_ ? tr("Show the top %1").arg(kTop) : tr("Show all %1 findings").arg(active.size()));
    dismissedBtn_->setVisible(!gone.empty() && !running_);
    pipeline_->setVisible(result_.has_value() && !running_);
    dismissedBtn_->setText(showDismissed_ ? tr("Hide dismissed") : tr("Show dismissed (%1)").arg(gone.size()));
    if (result_ && !running_ && active.empty()) {
        auto* none = new QLabel(tr("No findings left: every check passed or was dismissed."), this);
        none->setObjectName("auditNone");
        cards_->addWidget(none);
    }
}

}  // namespace eda::ui
