#include "ui/EmptyState.h"
#include "ui/SuggestionsPanel.h"

#include <QFrame>
#include <QIcon>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>

#include "data/transform/Sample.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/Theme.h"
#include "ui/EnergyPackSettings.h"
#include "ui/theme/Motion.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }

QString actionLabel(const std::string& action) {
    if (action == "set_null_where") return QObject::tr("Set to empty");
    if (action == "dedupe_keys" || action == "drop_duplicates") return QObject::tr("Remove duplicates");
    if (action == "drop_column") return QObject::tr("Remove column");
    return QObject::tr("Flag rows");
}

void repolish(QWidget* w) {
    w->style()->unpolish(w);
    w->style()->polish(w);
}
}  // namespace

TimelineStrip::TimelineStrip(std::vector<std::uint64_t> counts, QWidget* parent) : QWidget(parent), counts_(std::move(counts)) {
    setObjectName("suggestionTimeline");
    setMinimumHeight(22);
    setToolTip(tr("Where in time the affected rows are"));
}

void TimelineStrip::paintEvent(QPaintEvent*) {
    const auto& t = theme::colors(isDarkTheme());
    QPainter p(this);
    p.fillRect(rect(), t.surface);
    if (counts_.empty()) return;
    const auto peak = *std::max_element(counts_.begin(), counts_.end());
    if (peak == 0) return;
    const double bw = double(width()) / double(counts_.size());
    for (std::size_t i = 0; i < counts_.size(); ++i) {
        if (!counts_[i]) continue;
        const double h = std::max(2.0, double(height() - 2) * double(counts_[i]) / double(peak));
        p.fillRect(QRectF(i * bw, height() - h, std::max(1.0, bw - 1), h), t.accentFill);
    }
}

SuggestionsPanel::SuggestionsPanel(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    setObjectName("suggestionsPanel");
    header_ = new QLabel(this);
    header_->setObjectName("sectionHeader");
    header_->setWordWrap(true);
    runBtn_ = new QPushButton(tr("Check data"), this);
    runBtn_->setObjectName("suggestionsRun");
    runBtn_->setToolTip(tr("Run the data checks (rules and statistics) on the current dataset"));
    connect(runBtn_, &QPushButton::clicked, this, [this] { runChecks(); });
    auto* top = new QHBoxLayout;
    top->addWidget(header_, 1);
    top->addWidget(runBtn_);

    // Tier 1 assistant: Recommend (go after Spike C) and Ask (locked in v1.0: SQL quality below the bar, QUESTIONS #67).
    recommendBtn_ = new QPushButton(tr("Recommend next steps"), this);
    recommendBtn_->setObjectName("assistantRecommend");
    connect(recommendBtn_, &QPushButton::clicked, this, &SuggestionsPanel::recommend);
    askBtn_ = new QPushButton(tr("Ask Assistant"), this);
    askBtn_->setObjectName("assistantAsk");
    // v1.1 R2 (QUESTIONS #71): unlocked as a beta; locked like Recommend when the assistant is missing
    connect(askBtn_, &QPushButton::clicked, this, &SuggestionsPanel::openAsk);
    auto* assistantRow = new FlowLayout(theme::space::s);
    assistantRow->addWidget(recommendBtn_);
    assistantRow->addWidget(askBtn_);
    recoBox_ = new QWidget(this);
    recoBox_->setObjectName("recommendations");
    reco_ = new QVBoxLayout(recoBox_);
    reco_->setContentsMargins(0, 0, 0, 0);
    reco_->setSpacing(theme::space::xs);

    cardsHost_ = new QWidget(this);
    cards_ = new QVBoxLayout(cardsHost_);
    cards_->setContentsMargins(0, 0, 0, 0);
    cards_->setSpacing(theme::space::s);
    cards_->addStretch(1);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(cardsHost_);
    footer_ = new QLabel(this);
    footer_->setObjectName("suggestionsFooter");
    footer_->setWordWrap(true);
    empty_ = new EmptyState("shield-check", QString(), this);
    empty_->setObjectName("suggestionsEmpty");
    connect(empty_, &EmptyState::actionTriggered, this, &SuggestionsPanel::sampleRequested);
    scroll_ = scroll;

    // v1.4 S2: a text, document or log dataset gets Text health first
    textHealth_ = new QFrame(this);
    textHealth_->setObjectName("card");
    textHealth_->setProperty("textHealthBanner", true);
    auto* th = new QVBoxLayout(textHealth_);
    auto* thText = new QLabel(tr("Texts in this dataset: Text health checks them first for empty, duplicate, broken or personal texts, "
                                 "boilerplate and mixed languages, with a fix for each."),
                              textHealth_);
    thText->setWordWrap(true);
    auto* thOpen = new QPushButton(tr("Open Text health"), textHealth_);
    thOpen->setObjectName("suggestions.textHealth");
    connect(thOpen, &QPushButton::clicked, this, &SuggestionsPanel::textHealthRequested);
    th->addWidget(thText);
    th->addWidget(thOpen, 0, Qt::AlignLeft);
    textHealth_->hide();

    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(theme::space::s, theme::space::s, theme::space::s, theme::space::s);
    l->addLayout(top);
    l->addWidget(textHealth_);
    l->addLayout(assistantRow);
    l->addWidget(recoBox_);
    l->addWidget(empty_, 1);
    l->addWidget(scroll, 1);
    l->addWidget(footer_);
    setDataset(std::nullopt);
}

QString SuggestionsPanel::kindLabel(const std::string& kind) {
    static const std::map<std::string, const char*> names = {
        {"missing_values", QT_TR_NOOP("Missing values")},     {"sentinel_values", QT_TR_NOOP("Placeholder values")},
        {"flatline", QT_TR_NOOP("Flat lines")},               {"stuck_sensor", QT_TR_NOOP("Stuck sensors")},
        {"out_of_range", QT_TR_NOOP("Values out of range")},  {"timestamp_gap", QT_TR_NOOP("Gaps in time")},
        {"timestamp_duplicate", QT_TR_NOOP("Repeated time stamps")}, {"dst_anomaly", QT_TR_NOOP("Daylight saving")},
        {"correlation_drift", QT_TR_NOOP("Changed relationships")}, {"duplicate_rows", QT_TR_NOOP("Duplicate rows")},
        {"constant_column", QT_TR_NOOP("Constant columns")},  {"high_cardinality", QT_TR_NOOP("Many categories")},
        {"mixed_types", QT_TR_NOOP("Mixed types")},           {"inconsistent_categories", QT_TR_NOOP("Different spellings")},
        {"extreme_skew", QT_TR_NOOP("Extreme skew")},         {"high_correlation", QT_TR_NOOP("High correlation")},
        {"class_imbalance", QT_TR_NOOP("Unbalanced classes")}, {"id_or_leakage", QT_TR_NOOP("IDs and leakage")},
        {"text_outliers", QT_TR_NOOP("Unusual texts")},        {"near_duplicate_texts", QT_TR_NOOP("Repeated texts")},
        {"label_inconsistency", QT_TR_NOOP("Inconsistent labels")},
        {"doubtful_labels", QT_TR_NOOP("Doubtful labels")}};
    if (const QString pack = EnergyPackSettings::kindLabel(kind); !pack.isEmpty()) return pack;
    const auto it = names.find(kind);
    return it == names.end() ? QString::fromStdString(kind) : tr(it->second);
}

data::rules::RuleOptions SuggestionsPanel::effectiveOptions() const {
    data::rules::RuleOptions o = options_;
    if (!services_.analysis) return o;
    const data::rules::RuleOptions a = ruleOptions(*services_.analysis);
    if (!a.roles.empty()) o.roles = a.roles;
    if (!a.limits.empty()) o.limits = a.limits;
    if (a.energy.enabled) o.energy = a.energy;
    if (!a.dstSpring.empty() || !a.dstAutumn.empty()) {
        o.dstSpring = a.dstSpring;
        o.dstAutumn = a.dstAutumn;
    }
    return o;
}

void SuggestionsPanel::invalidate() {
    cache_.clear();
    sampled_.clear();
    ++generation_;
    busy_ = false;
    runBtn_->setEnabled(dataset_.has_value());
}

void SuggestionsPanel::setDataset(std::optional<data::DatasetInfo> dataset) {
    if (dataset && dataset_ && dataset->id == dataset_->id) return;
    dataset_ = std::move(dataset);
    textHealth_->setVisible(dataset_ && (dataset_->format == data::SourceFormat::Log || dataset_->format == data::SourceFormat::Documents ||
                                         !data::rules::detectRoles(*dataset_).texts.empty()));
    suggestions_.clear();
    notApplicable_.clear();
    if (dataset_) {
        const auto it = cache_.find(dataset_->id);
        if (it != cache_.end()) {
            suggestions_ = it->second.first;
            notApplicable_ = it->second.second;
        }
    }
    ++generation_;
    // Test week T2: checks of a dataset that is no longer shown are cancelled, not left to run (opening a
    // project with 10 steps ran them for every version in turn before the last one's appeared).
    if (job_) services_.jobs->cancel(job_);
    job_ = 0;
    busy_ = false;
    runBtn_->setEnabled(dataset_.has_value());
    rebuild();
}

void SuggestionsPanel::setDismissed(std::set<std::string> ids) {
    dismissed_ = std::move(ids);
    rebuild();
}

void SuggestionsPanel::markDismissed(const std::string& id) {
    dismissed_.insert(id);
    rebuild();
}

void SuggestionsPanel::autoRunChecks() {
    if (!dataset_ || hasResults() || isBusy()) return;
    plan::Shape shape;
    shape.rows = dataset_->rowCount;
    shape.columns = int(dataset_->columns.size());
    const plan::Estimate e = plan::estimate(plan::Op::QualityChecks, shape, services_.machine);
    if (!e.askFirst) return runChecks();
    // the largest sample the cost model puts at about 2 s (at least 20,000 rows)
    std::uint64_t n = std::min<std::uint64_t>(shape.rows, 1000000);
    for (plan::Shape s = shape; n > 20000; n /= 2) {
        s.rows = n;
        if (plan::estimate(plan::Op::QualityChecks, s, services_.machine).seconds <= 2) break;
    }
    runChecks(n);
}

void SuggestionsPanel::runChecks(std::uint64_t sampleRows) {
    if (!dataset_) return;
    const std::uint64_t gen = ++generation_;
    busy_ = true;
    runBtn_->setEnabled(false);
    header_->setText(sampleRows ? tr("Quick check of %1 random rows of %2…").arg(QLocale().toString(qulonglong(sampleRows)), qs(dataset_->name))
                                : tr("Checking %1…").arg(qs(dataset_->name)));
    if (empty_->isVisible()) empty_->setText(tr("Checking %1…").arg(qs(dataset_->name)));
    auto db = services_.database;
    auto info = *dataset_;
    auto opts = effectiveOptions();
    auto out = std::make_shared<std::optional<data::rules::RuleRun>>();
    QPointer<SuggestionsPanel> self(this);
    if (job_) services_.jobs->cancel(job_);
    job_ = services_.jobs->submit(
        tr("Check data: %1 · %2").arg(qs(info.name), qs(plan::estimate(plan::Op::QualityChecks, {info.rowCount, int(info.columns.size()), 0, false},
                                                                         services_.machine).summary)),
        JobLane::Background,
        [db, info, opts, out, sampleRows](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Rules";
            data::DatasetInfo target = info;
            if (sampleRows) {  // the quick answer: a random sample in a table of this connection only
                EDA_ASSIGN_OR_RETURN(std::string sample, data::transform::sampleSelectSql(sampleRows, 20261220, info));
                EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP TABLE checks_quick_sample AS " + sample, ex));
                target.relation = "checks_quick_sample";
                target.rowCount = std::min(info.rowCount, sampleRows);
            }
            data::rules::RuleOptions o = opts;
            o.onStep = [&ctx](const std::string&, double) { ctx.waitIfPaused(); };  // the Jobs panel's pause, between checks
            EDA_ASSIGN_OR_RETURN(data::rules::RuleRun r, data::rules::runRules(conn, target, o, ex));
            if (sampleRows) {  // Show rows and Apply act on the whole dataset, not on the sample table
                for (auto& s : r.suggestions)
                    if (!s.predicateTemplate.empty()) s.predicate = data::rules::bindPredicate(s.predicateTemplate, info.relation);
                (void)data::executeStatement(conn, "DROP TABLE IF EXISTS checks_quick_sample");
            }
            *out = std::move(r);
            return Status::ok();
        },
        [self, gen, info, out, sampleRows](const JobSnapshot& snap) {
            if (!self || gen != self->generation_) return;
            self->job_ = 0;
            self->busy_ = false;
            self->runBtn_->setEnabled(true);
            if (snap.state != JobState::Completed || !*out) {
                self->header_->setText(tr("Checks failed: %1").arg(qs(snap.error)));
                return;
            }
            self->suggestions_ = (*out)->suggestions;
            self->notApplicable_ = (*out)->notApplicable;
            self->cache_[info.id] = {self->suggestions_, self->notApplicable_};
            if (sampleRows) self->sampled_[info.id] = std::min(info.rowCount, sampleRows);
            else self->sampled_.erase(info.id);
            self->rebuild();
            emit self->checksFinished(info, self->suggestions_);
        });
}

int SuggestionsPanel::visibleCards() const {
    int n = 0;
    for (const auto& s : suggestions_) n += dismissed_.count(s.id) ? 0 : 1;
    return n;
}

QWidget* SuggestionsPanel::card(const std::string& id) const {
    for (QWidget* w : cardsHost_->findChildren<QWidget*>(QStringLiteral("suggestionCard"))) {
        if (w->property("suggestionId").toString().toStdString() == id) return w;
    }
    return nullptr;
}

void SuggestionsPanel::rebuild() {
    while (cards_->count() > 1) {  // keep the trailing stretch
        QLayoutItem* it = cards_->takeAt(0);
        if (QWidget* w = it->widget()) {
            w->hide();
            w->setParent(nullptr);  // gone from card() at once; deleted later (a button of it may be emitting)
            w->deleteLater();
        }
        delete it;
    }
    if (!dataset_) {
        header_->setText(tr("DATA CHECKS"));
        footer_->clear();
        empty_->setText(tr("No data to check yet. Checks run by themselves when data loads."));
        empty_->setAction(tr("Check the customers sample"), false);  // v1.4 S6: the Check quality tile
        empty_->show();
        scroll_->hide();
        rebuildRecommendations();
        return;
    }
    const int shown = visibleCards();
    empty_->setVisible(shown == 0);
    scroll_->setVisible(shown > 0);
    empty_->setAction(QString());
    empty_->setText(busy_ ? tr("Checking %1…").arg(qs(dataset_->name)) : tr("No open findings in %1.").arg(qs(dataset_->name)));
    header_->setText(tr("DATA CHECKS · %1 · %2 open").arg(qs(dataset_->name)).arg(shown));
    if (const std::uint64_t n = sampledRows()) {
        header_->setText(header_->text() + tr(" · ≈ from a random sample of %1 rows").arg(QLocale().toString(qulonglong(n))));
        header_->setToolTip(tr("A quick check: counts and shares are those of the sample. Check data runs the checks on all %1 rows in "
                               "the background.").arg(QLocale().toString(qulonglong(dataset_->rowCount))));
    } else {
        header_->setToolTip(QString());
    }
    int i = 0;
    for (const auto& s : suggestions_) {
        if (dismissed_.count(s.id)) continue;
        cards_->insertWidget(i++, makeCard(s));
    }
    QString foot;
    const int hidden = int(suggestions_.size()) - shown;
    if (hidden > 0) foot += hidden == 1 ? tr("1 dismissed finding hidden. ") : tr("%1 dismissed findings hidden. ").arg(hidden);
    if (!notApplicable_.empty()) {
        QStringList na;
        for (const auto& n : notApplicable_) {
            const auto colon = n.find(": ");  // "kind: reason"
            na << (colon == std::string::npos ? qs(n) : kindLabel(n.substr(0, colon)) + QStringLiteral(" (") + qs(n.substr(colon + 2)) + QLatin1Char(')'));
        }
        foot += tr("Not checked: %1.").arg(na.join(QStringLiteral("; ")));
    }

    footer_->setText(foot);
    rebuildRecommendations();
}

void SuggestionsPanel::rebuildRecommendations() {
    while (QLayoutItem* it = reco_->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete it;
    }
    const bool hasAssistant = services_.assistant != nullptr;
    recommendBtn_->setEnabled(hasAssistant && dataset_ && !recommending_);
    if (!hasAssistant) {
        icons::set(recommendBtn_, QStringLiteral("lock"));
        recommendBtn_->setToolTip(tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty()
                                                                ? std::string("the Assistant is not installed.")
                                                                : services_.assistantLockedReason)));
    } else {
        recommendBtn_->setToolTip(tr("The Assistant suggests charts to look at next, from the dataset profile and the open "
                                     "findings. It runs on this PC and never changes data."));
    }
    askBtn_->setEnabled(hasAssistant && dataset_);
    askBtn_->setText(tr("Ask Assistant"));
    if (hasAssistant) askBtn_->setIcon(QIcon());
    else icons::set(askBtn_, QStringLiteral("lock"));
    askBtn_->setToolTip(hasAssistant ? tr("Ask a question about this dataset. The Assistant writes one query and shows it with "
                                          "the result, so you can check it. It runs on this PC and never changes data.")
                                     : recommendBtn_->toolTip());
    auto note = [this](const QString& text) {
        auto* n = new QLabel(text, recoBox_);
        n->setObjectName("assistantNote");
        n->setWordWrap(true);
        reco_->addWidget(n);
    };
    if (!dataset_) return;
    if (recommending_) return note(tr("The Assistant is looking at %1…").arg(qs(dataset_->name)));
    if (!recoError_.isEmpty()) return note(tr("The Assistant could not answer: %1").arg(recoError_));
    const auto it = recommendations_.find(dataset_->id);
    if (it == recommendations_.end()) return;
    auto* head = new QLabel(tr("NEXT STEPS · Assistant"), recoBox_);
    head->setObjectName("sectionHeader");
    reco_->addWidget(head);
    if (it->second.items.empty()) return note(tr("No recommendation could be backed by the dataset profile."));
    static const std::map<std::string, const char*> chartNames = {{"time_series", QT_TR_NOOP("Time series")},
                                                                  {"histogram", QT_TR_NOOP("Histogram")},
                                                                  {"density", QT_TR_NOOP("Scatter / density")},
                                                                  {"correlation", QT_TR_NOOP("Correlation")}};
    for (const auto& r : it->second.items) {
        auto* card = new QFrame(recoBox_);
        card->setObjectName("recommendationCard");
        auto* l = new QVBoxLayout(card);
        l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
        l->setSpacing(theme::space::xs);
        auto* step = new QLabel(QStringLiteral("<b>%1</b>").arg(qs(r.step).toHtmlEscaped()), card);
        step->setWordWrap(true);
        auto* why = new QLabel(qs(r.reason), card);
        why->setWordWrap(true);
        l->addWidget(step);
        l->addWidget(why);
        if (!r.cited.empty()) {
            QStringList c;
            for (const auto& x : r.cited) c << (x.value.empty() ? qs(x.field) : qs(x.field) + QStringLiteral(" = ") + qs(x.value));
            auto* cited = new QLabel(tr("From the profile: %1").arg(c.join(QStringLiteral(" · "))), card);
            cited->setObjectName("assistantCited");
            cited->setWordWrap(true);
            l->addWidget(cited);
        }
        const auto chart = chartNames.find(r.chart);
        if (chart != chartNames.end()) {
            QStringList cols;
            for (const auto& c : r.columns) cols << qs(c);
            auto* row = new QHBoxLayout;
            auto* what = new QLabel(cols.isEmpty() ? tr(chart->second) : tr(chart->second) + QStringLiteral(" · ") + cols.join(QStringLiteral(", ")), card);
            what->setObjectName("suggestionMeta");
            auto* open = new QPushButton(tr("Open chart"), card);
            open->setObjectName("recommendationOpen");
            const QString kind = qs(r.chart);
            const QString x = r.columns.size() > 0 ? qs(r.columns[0]) : QString();
            const QString y = r.columns.size() > 1 ? qs(r.columns[1]) : QString();
            connect(open, &QPushButton::clicked, this, [this, kind, x, y] { emit openChartRequested(kind, x, y); });
            row->addWidget(what, 1);
            row->addWidget(open);
            l->addLayout(row);
        }
        reco_->addWidget(card);
    }
}

void SuggestionsPanel::openAsk() {
    if (!services_.assistant || !dataset_) return;
    emit askAssistantRequested();
}

void SuggestionsPanel::recommend() {
    if (!services_.assistant || !dataset_ || recommending_) return;
    recommending_ = true;
    recoError_.clear();
    rebuildRecommendations();
    const auto info = *dataset_;
    const auto roles = rolesOf(services_, info);
    std::vector<data::rules::Suggestion> open;
    for (const auto& s : suggestions_)
        if (!dismissed_.count(s.id)) open.push_back(s);
    const QJsonObject facts = assistant::datasetFacts(info, roles, open);
    auto backend = services_.assistant;
    auto out = std::make_shared<std::optional<assistant::Recommendations>>();
    QPointer<SuggestionsPanel> self(this);
    services_.jobs->submit(
        tr("Recommend next steps: %1").arg(qs(info.name)), JobLane::Background,
        [backend, facts, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Recommendations r, assistant::recommendNextSteps(*backend, facts, &ctx.token()));
            *out = std::move(r);
            return Status::ok();
        },
        [self, info, out](const JobSnapshot& snap) {
            if (!self) return;
            self->recommending_ = false;
            if (snap.state == JobState::Completed && *out) self->recommendations_[info.id] = std::move(**out);
            else if (snap.state != JobState::Cancelled) self->recoError_ = qs(snap.error);
            self->rebuildRecommendations();
        });
}

void SuggestionsPanel::explain(const std::string& id) {
    if (!services_.assistant || explaining_.count(id)) return;
    const auto s = std::find_if(suggestions_.begin(), suggestions_.end(), [&](const auto& x) { return x.id == id; });
    if (s == suggestions_.end()) return;
    explaining_.insert(id);
    explainErrors_.erase(id);
    explanations_.erase(id);
    rebuild();
    auto backend = services_.assistant;
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    QPointer<SuggestionsPanel> self(this);
    services_.jobs->submit(
        tr("Explain: %1").arg(qs(s->title)), JobLane::Assistant,
        [backend, sug = *s, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::explainSuggestion(*backend, sug, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self, id, out](const JobSnapshot& snap) {
            if (!self) return;
            self->explaining_.erase(id);
            if (snap.state == JobState::Completed && *out) self->explanations_[id] = std::move(**out);
            else if (snap.state != JobState::Cancelled) self->explainErrors_[id] = snap.error;
            self->rebuild();
        });
}

void SuggestionsPanel::addExplanation(QVBoxLayout* l, QWidget* card, const std::string& id) {
    auto label = [&](const QString& text, const char* name, const char* state = "") {
        auto* x = new QLabel(text, card);
        x->setObjectName(name);
        x->setProperty("state", state);
        x->setWordWrap(true);
        l->addWidget(x);
        return x;
    };
    if (explaining_.count(id)) {
        label(tr("The Assistant is explaining this finding…"), "assistantNote");
        return;
    }
    if (const auto err = explainErrors_.find(id); err != explainErrors_.end()) {
        label(tr("The Assistant could not answer: %1").arg(qs(err->second)), "assistantNote");
        return;
    }
    const auto it = explanations_.find(id);
    if (it == explanations_.end()) return;
    if (!it->second.shown) {
        // A3: never show an answer whose numbers are not in the card.
        label(tr("Could not explain this from the evidence."), "suggestionExplanation", "rejected");
        return;
    }
    label(qs(it->second.text), "suggestionExplanation");
    QStringList c;
    for (const auto& x : it->second.cited) c << (x.value.empty() ? qs(x.field) : qs(x.field) + QStringLiteral(" = ") + qs(x.value));
    if (!c.isEmpty()) label(tr("From the card: %1").arg(c.join(QStringLiteral(" · "))), "assistantCited");
}

QWidget* SuggestionsPanel::makeCard(const data::rules::Suggestion& s) {
    auto* card = new QFrame(cardsHost_);
    card->setObjectName("suggestionCard");
    card->setProperty("suggestionId", qs(s.id));
    auto* l = new QVBoxLayout(card);
    l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    l->setSpacing(theme::space::xs);

    auto* sev = new QLabel(qs(s.severity).toUpper() + QStringLiteral(" · ") + kindLabel(s.kind), card);
    sev->setObjectName("sectionHeader");
    sev->setProperty("severity", s.severity == "error" ? "danger" : s.severity == "warning" ? "warning" : "");
    repolish(sev);
    auto* title = new QLabel(QStringLiteral("<b>%1</b>").arg(qs(s.title).toHtmlEscaped()), card);
    title->setWordWrap(true);
    auto* ev = new QLabel(qs(s.evidence), card);
    ev->setObjectName("suggestionEvidence");
    ev->setWordWrap(true);
    const QLocale loc;
    const bool wholeColumn = s.predicate == data::rules::kWholeColumn;
    QString meta = wholeColumn ? tr("whole column, %1 rows").arg(loc.toString(qulonglong(s.rowsUsed)))
                               : tr("%1 of %2 rows").arg(loc.toString(qulonglong(s.rowsAffected)), loc.toString(qulonglong(s.rowsUsed)));
    if (!s.timeFrom.empty()) meta += tr(" · %1 → %2").arg(qs(s.timeFrom).left(16), qs(s.timeTo).left(16));
    auto* metaLbl = new QLabel(meta, card);
    metaLbl->setObjectName("suggestionMeta");
    for (QLabel* label : {sev, metaLbl}) label->setWordWrap(true);
    l->addWidget(sev);
    l->addWidget(title);
    l->addWidget(ev);
    l->addWidget(metaLbl);
    if (!s.timeline.empty()) l->addWidget(new TimelineStrip(s.timeline, card));

    auto* buttons = new FlowLayout(theme::space::s);  // wraps, so the card never gets wider than the panel
    auto* show = new QPushButton(tr("Show rows"), card);
    show->setObjectName("suggestionShow");
    auto* apply = new QPushButton(actionLabel(s.action), card);
    apply->setObjectName("suggestionApply");
    apply->setToolTip(tr("Creates a new dataset version (recorded as a recipe step); the current data stays as it is."));
    auto* dismiss = new QPushButton(tr("Dismiss"), card);
    dismiss->setObjectName("suggestionDismiss");
    auto* explainBtn = new QPushButton(tr("Explain"), card);
    explainBtn->setObjectName("suggestionExplain");
    if (!services_.assistant) {
        explainBtn->setEnabled(false);
        icons::set(explainBtn, QStringLiteral("lock"));
        explainBtn->setToolTip(tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                                              : services_.assistantLockedReason)));
    } else {
        explainBtn->setEnabled(!explaining_.count(s.id));
        explainBtn->setToolTip(tr("A plain-language explanation from the Assistant, using only this card's numbers"));
    }
    show->setVisible(!wholeColumn);        // no rows to show
    apply->setVisible(s.action != "none");  // information only
    buttons->addWidget(show);
    buttons->addWidget(apply);
    buttons->addWidget(explainBtn);
    buttons->addWidget(dismiss);
    l->addLayout(buttons);
    addExplanation(l, card, s.id);
    const auto sCopy = s;
    connect(explainBtn, &QPushButton::clicked, this, [this, id = s.id] { explain(id); });
    connect(show, &QPushButton::clicked, this, [this, sCopy] { emit showRows(sCopy); });
    connect(apply, &QPushButton::clicked, this, [this, sCopy] {
        if (dataset_) emit applyRequested(*dataset_, sCopy);
    });
    connect(dismiss, &QPushButton::clicked, this, [this, sCopy] {
        if (dataset_) emit dismissRequested(*dataset_, sCopy);
        markDismissed(sCopy.id);
    });
    motion::fadeIn(card, theme::motion::fast);
    return card;
}

}  // namespace eda::ui
