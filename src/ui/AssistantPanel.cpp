#include "ui/AssistantPanel.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

#include "assistant/Ask.h"
#include "assistant/ChartSpec.h"
#include "assistant/Install.h"
#include "assistant/ToolAssistant.h"
#include "ui/AiSettingsDialog.h"
#include "ui/JobController.h"
#include "ui/theme/Tokens.h"
#include "workers/ModelCompare.h"
#include "workers/TextGroupJob.h"

namespace eda::ui {
namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }

void repolish(QWidget* w) {
    w->style()->unpolish(w);
    w->style()->polish(w);
}

QJsonArray strings(const QStringList& l) {
    QJsonArray a;
    for (const auto& s : l) a.append(s);
    return a;
}

bool readStrings(const QJsonValue& v, QStringList& out) {
    if (!v.isArray()) return false;
    for (const auto& x : v.toArray()) {
        if (!x.isString()) return false;
        out << x.toString();
    }
    return true;
}
}  // namespace

QJsonObject toJson(const AssistantEntry& e) {
    QJsonArray rows, numeric;
    for (const auto& r : e.rows) rows.append(strings(r));
    for (bool n : e.numeric) numeric.append(n);
    QJsonObject o{{"question", e.question}, {"dataset", e.dataset}, {"time", e.time},      {"sql", e.sql},
                       {"table", e.table},       {"problem", e.problem}, {"answered", e.answered}, {"repaired", e.repaired},
                       {"truncated", e.truncated}, {"columns", strings(e.columns)}, {"header", strings(e.header)},
                       {"rows", rows},           {"numeric", numeric}};
    if (e.columnsLeftOut > 0) o["columns_left_out"] = e.columnsLeftOut;
    if (!e.answer.isEmpty()) {
        o["answer"] = e.answer;
        o["trace"] = strings(e.trace);
        if (!e.step.isEmpty()) o["step"] = e.step;
    }
    if (!e.chart.isEmpty()) {
        o["chart"] = e.chart;
        o["made"] = e.made;
    }
    return o;
}

std::optional<AssistantEntry> assistantEntryFromJson(const QJsonObject& o) {
    AssistantEntry e;
    for (const char* k : {"question", "dataset", "time", "sql", "table", "problem"})
        if (!o.value(k).isString()) return std::nullopt;
    for (const char* k : {"answered", "repaired", "truncated"})
        if (!o.value(k).isBool()) return std::nullopt;
    e.question = o.value("question").toString();
    e.dataset = o.value("dataset").toString();
    e.time = o.value("time").toString();
    e.sql = o.value("sql").toString();
    e.table = o.value("table").toString();
    e.problem = o.value("problem").toString();
    e.answered = o.value("answered").toBool();
    e.repaired = o.value("repaired").toBool();
    e.truncated = o.value("truncated").toBool();
    e.columnsLeftOut = std::max(0, o.value("columns_left_out").toInt());
    if (o.contains("answer")) {  // v1.3 K4b, read strictly like the rest
        if (!o.value("answer").isString() || !readStrings(o.value("trace"), e.trace) || (o.contains("step") && !o.value("step").isString()))
            return std::nullopt;
        e.answer = o.value("answer").toString().left(4000);
        e.step = o.value("step").toString().left(300);
    }
    if (e.question.isEmpty() || e.question.size() > 500) return std::nullopt;
    if (!readStrings(o.value("columns"), e.columns) || !readStrings(o.value("header"), e.header)) return std::nullopt;
    const QJsonValue rows = o.value("rows"), numeric = o.value("numeric");
    if (!rows.isArray() || !numeric.isArray() || rows.toArray().size() > static_cast<qsizetype>(assistant::kAskMaxRows)) return std::nullopt;
    if (numeric.toArray().size() != e.header.size()) return std::nullopt;
    for (const auto& n : numeric.toArray()) {
        if (!n.isBool()) return std::nullopt;
        e.numeric.push_back(n.toBool());
    }
    for (const auto& r : rows.toArray()) {
        QStringList row;
        if (!readStrings(r, row) || row.size() != e.header.size()) return std::nullopt;
        e.rows.push_back(row);
    }
    if (o.contains("chart")) {  // v1.1 A5: a chart the Assistant made; the spec must read back as one
        if (!o.value("chart").isObject() || !o.value("made").isString()) return std::nullopt;
        const QByteArray json = QJsonDocument(o.value("chart").toObject()).toJson(QJsonDocument::Compact);
        if (!assistant::parseChartSpec(json.toStdString())) return std::nullopt;
        e.chart = o.value("chart").toObject();
        e.made = o.value("made").toString();
    }
    return e;
}

namespace {
// A result number as shown: whole numbers as they are, others with 2-4 decimals (70.58, 0.1235); the
// exact value is the tooltip and is kept in the history and in Chart this.
QString shownNumber(const QString& raw) {
    bool ok = false;
    const double v = raw.toDouble(&ok);
    if (!ok || !std::isfinite(v) || v == std::floor(v)) return raw;
    const int intDigits = std::abs(v) < 1 ? 0 : static_cast<int>(std::floor(std::log10(std::abs(v)))) + 1;
    return QString::number(v, 'f', std::clamp(4 - intDigits, 2, 4));
}
}  // namespace

AssistantPanel::AssistantPanel(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    qRegisterMetaType<AssistantEntry>();
    setObjectName("assistantPanel");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    lay->setSpacing(theme::space::s);

    auto* head = new QHBoxLayout;
    auto* title = new QLabel(tr("Assistant"), this);
    title->setObjectName("cardTitle");
    auto* beta = new QLabel(tr("Beta"), this);
    beta->setObjectName("betaBadge");
    beta->setToolTip(tr("Ask Assistant is new: it wrote correct queries for 22 of 25 test questions."));
    head->addWidget(title);
    head->addWidget(beta);
    head->addStretch(1);
    // v1.3 K7: the mode (Off / Local / Cloud · provider) and, in Cloud mode, the data-sharing level.
    modeChip_ = new QLabel(this);
    modeChip_->setObjectName("aiModeChip");
    modeChip_->setProperty("severity", "info");
    head->addWidget(modeChip_);
    sharing_ = new QToolButton(this);
    sharing_->setObjectName("aiSharingChip");
    sharing_->setPopupMode(QToolButton::InstantPopup);
    sharing_->setAccessibleName(tr("Data-sharing level"));
    head->addWidget(sharing_);
    lay->addLayout(head);
    cost_ = new QLabel(this);
    cost_->setObjectName("aiCostMeter");
    cost_->setWordWrap(true);
    callLog_ = new QPushButton(tr("Call log…"), this);  // v1.3 K7: every cloud call, without its content
    callLog_->setObjectName("aiCallLog");
    callLog_->setProperty("ghost", true);
    callLog_->setToolTip(tr("Every cloud call: time, feature, provider, model, size and estimated cost (never the content)"));
    connect(callLog_, &QPushButton::clicked, this, [this] {
        AiCallLogDialog d(callLogPath(QString::fromStdWString(services_.layoutFile.wstring())), this);
        d.exec();
    });
    auto* costRow = new QHBoxLayout;
    costRow->addWidget(cost_, 1);
    costRow->addWidget(callLog_, 0, Qt::AlignTop);
    lay->addLayout(costRow);
    about_ = new QLabel(this);
    about_->setObjectName("muted");
    about_->setWordWrap(true);
    lay->addWidget(about_);

    // ---- A3: the install card, when the model is missing
    auto* card = new QFrame(this);
    card->setObjectName("card");
    card_ = card;
    auto* cl = new QVBoxLayout(card);
    cl->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
    cl->setSpacing(theme::space::s);
    auto* ct = new QLabel(tr("Install the Assistant"), card);
    ct->setObjectName("cardTitle");
    cardTitle_ = ct;
    cardText_ = new QLabel(card);
    cardText_->setWordWrap(true);
    cardText_->setObjectName("assistantInstallText");
    installBtn_ = new QPushButton(tr("Install Assistant"), card);
    installBtn_->setObjectName("assistantInstall");
    installBtn_->setProperty("primary", true);
    connect(installBtn_, &QPushButton::clicked, this, [this] {
        if (services_.ai && services_.ai->settings().mode == assistant::AiMode::Off && services_.assistant == nullptr) emit aiSettingsRequested();
        else emit installRequested();
    });
    installProgress_ = new QProgressBar(card);
    installProgress_->setObjectName("assistantInstallProgress");
    installProgress_->setRange(0, 1000);
    installProgress_->hide();
    installCancel_ = new QPushButton(tr("Cancel"), card);
    installCancel_->setObjectName("assistantInstallCancel");
    installCancel_->hide();
    connect(installCancel_, &QPushButton::clicked, this, [this] {
        if (installJob_ != 0) services_.jobs->cancel(installJob_);
    });
    auto* br = new QHBoxLayout;
    br->addWidget(installBtn_);
    br->addWidget(installProgress_, 1);
    br->addWidget(installCancel_);
    br->addStretch(1);
    packText_ = new QLabel(card);
    packText_->setObjectName("assistantNote");
    packText_->setWordWrap(true);
    cl->addWidget(ct);
    cl->addWidget(cardText_);
    cl->addLayout(br);
    cl->addWidget(packText_);
    lay->addWidget(card_);

    // ---- the chat
    chat_ = new QWidget(this);
    auto* chl = new QVBoxLayout(chat_);
    chl->setContentsMargins(0, 0, 0, 0);
    chl->setSpacing(theme::space::s);
    auto* scroll = new QScrollArea(chat_);
    scroll->setObjectName("assistantHistory");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* host = new QWidget(scroll);
    list_ = new QVBoxLayout(host);
    list_->setContentsMargins(0, 0, 0, 0);
    list_->setSpacing(theme::space::s);
    list_->addStretch(1);
    scroll->setWidget(host);
    empty_ = new QLabel(chat_);
    empty_->setObjectName("emptyText");
    empty_->setWordWrap(true);
    chl->addWidget(empty_);
    chl->addWidget(scroll, 1);
    auto* note = new QLabel(tr("Check the SQL before you rely on the answer."), chat_);
    note->setObjectName("askNote");
    note->setProperty("severity", "info");
    note->setWordWrap(true);
    chl->addWidget(note);
    auto* row = new QHBoxLayout;
    question_ = new QLineEdit(chat_);
    question_->setObjectName("assistantQuestion");
    question_->setAccessibleName(tr("Question for the Assistant"));
    question_->setPlaceholderText(tr("A question or a chart…"));
    question_->setMaxLength(500);
    askBtn_ = new QPushButton(tr("Ask"), chat_);
    askBtn_->setObjectName("assistantAskRun");
    askBtn_->setProperty("primary", true);
    chartBtn_ = new QPushButton(tr("Make chart"), chat_);
    chartBtn_->setObjectName("assistantChartRun");
    chartBtn_->setToolTip(tr("The Assistant makes a chart from your sentence, for example \"average price per category as a pie\"."));
    row->addWidget(question_, 1);
    row->addWidget(askBtn_);
    row->addWidget(chartBtn_);
    chl->addLayout(row);
    status_ = new QLabel(chat_);
    status_->setObjectName("assistantNote");
    status_->setWordWrap(true);
    status_->hide();
    chl->addWidget(status_);
    suggest_ = new QFrame(chat_);  // v1.2 U7
    suggest_->setObjectName("recommendationCard");
    auto* sl = new QVBoxLayout(suggest_);
    sl->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    sl->setSpacing(theme::space::xs);
    suggestText_ = new QLabel(suggest_);
    suggestText_->setWordWrap(true);
    suggestBtn_ = new QPushButton(suggest_);
    suggestBtn_->setObjectName("assistantOpenDiscover");
    connect(suggestBtn_, &QPushButton::clicked, this, [this] {
        suggest_->hide();
        emit discoverRequested(intent_);
    });
    auto* sb = new QHBoxLayout;
    sb->addStretch(1);
    sb->addWidget(suggestBtn_);
    sl->addWidget(suggestText_);
    sl->addLayout(sb);
    suggest_->hide();
    chl->addWidget(suggest_);
    lay->addWidget(chat_, 1);

    connect(askBtn_, &QPushButton::clicked, this, [this] {
        if (job_ != 0) services_.jobs->cancel(job_);
        else ask();
    });
    connect(chartBtn_, &QPushButton::clicked, this, &AssistantPanel::makeChart);
    connect(question_, &QLineEdit::returnPressed, this, &AssistantPanel::ask);
    connect(question_, &QLineEdit::textChanged, this, &AssistantPanel::updateState);
    connect(services_.jobs, &JobController::jobUpdated, this, [this](const JobSnapshot& s) {
        if (s.id != installJob_ || installJob_ == 0) return;
        if (s.progress.fraction >= 0) installProgress_->setValue(static_cast<int>(s.progress.fraction * 1000));
        installProgress_->setFormat(qs(s.progress.stage).isEmpty() ? QStringLiteral("%p%") : qs(s.progress.stage));
        if (!isTerminal(s.state)) return;
        installJob_ = 0;
        if (s.state == JobState::Completed) {
            cardText_->setText(tr("The Assistant is installed. Restart EDA Workbench to use it."));
            installBtn_->hide();
        } else {
            cardText_->setText(s.state == JobState::Cancelled ? tr("The download was cancelled. Install Assistant continues where it stopped.")
                                                              : tr("The download failed: %1. Install Assistant continues where it stopped.").arg(qs(s.error)));
            installBtn_->show();
        }
        installProgress_->hide();
        installCancel_->hide();
    });
    updateState();
    rebuild();
}

AssistantPanel::~AssistantPanel() {
    if (job_ != 0) services_.jobs->cancel(job_);
}

void AssistantPanel::setDataset(std::optional<data::DatasetInfo> dataset) {
    dataset_ = std::move(dataset);
    updateState();
}

void AssistantPanel::updateState() {
    const bool has = services_.assistant != nullptr;
    card_->setVisible(!has);
    chat_->setVisible(has);
    refreshAi();
    const bool off = services_.ai && services_.ai->settings().mode == assistant::AiMode::Off;
    if (!has && off && installJob_ == 0) {  // v1.3: Off is the default; Settings > AI turns it on
        cardTitle_->setText(tr("The Assistant is off"));
        cardText_->setText(tr("Nothing runs and nothing is sent. Choose Local (on this PC) or Cloud (your own key) in Settings > AI."));
        installBtn_->setText(tr("Open AI settings…"));
        installBtn_->setVisible(true);
        packText_->hide();
        about_->setText(tr("Ask questions about your data in plain words; the answer comes with its SQL."));
        return;
    }
    cardTitle_->setText(tr("Install the Assistant"));
    installBtn_->setText(tr("Install Assistant"));
    if (!has) {
        const double gb = double(assistant::totalBytes(assistant::assistantDownloads())) / 1e9;
        const bool canInstall = !services_.assistantInstallRoot.empty();
        if (installJob_ == 0) {
            cardText_->setText(canInstall ? tr("A local model (Qwen3-4B with llama.cpp), about %1 GB, downloaded once and checked. "
                                               "It works offline after the install, and nothing you ask leaves this PC. "
                                               "Recommended for PCs with 16 GB of memory.")
                                                .arg(gb, 0, 'f', 1)
                                          : tr("The Assistant is not available: %1")
                                                .arg(qs(services_.assistantLockedReason.empty() ? std::string("it is not installed.")
                                                                                                : services_.assistantLockedReason)));
            installBtn_->setVisible(canInstall);
        }
        // the AI pack features, named when the pack is missing
        QStringList pack;
        if (!workers::textGroupUnavailableReason(services_.textGroups).empty()) pack << tr("Group similar texts");
        if (!workers::pdfUnavailableReason(services_.textGroups).empty()) pack << tr("Read PDF files");
        if (!workers::labelIssuesUnavailableReason(services_.textGroups).empty()) pack << tr("Check labels");
        if (!workers::modelCompareUnavailableReason(services_.worker).empty()) pack << tr("Compare models");
        if (!workers::helpSearchUnavailableReason(services_.textGroups).empty()) pack << tr("Help by meaning");
        packText_->setText(pack.isEmpty() ? QString() : tr("Needs the AI pack (a separate download): %1.").arg(pack.join(QStringLiteral(", "))));
        packText_->setVisible(!pack.isEmpty());
        about_->setText(tr("Ask questions about your data in plain words; the answer comes with its SQL."));
        return;
    }
    about_->setText(dataset_ ? tr("About %1: Ask writes one SQL query, Make chart draws a chart; the app checks both and runs them on this PC.")
                                   .arg(qs(dataset_->name).toHtmlEscaped())
                             : tr("Open a dataset to ask about it."));
    question_->setEnabled(dataset_.has_value());
    askBtn_->setEnabled(job_ != 0 || (dataset_ && !question_->text().trimmed().isEmpty()));
    chartBtn_->setEnabled(job_ == 0 && dataset_ && !question_->text().trimmed().isEmpty());
}

void AssistantPanel::refreshAi() {
    if (!modeChip_) return;
    const bool router = services_.ai != nullptr;
    modeChip_->setVisible(router);
    sharing_->setVisible(false);
    cost_->setVisible(false);
    callLog_->setVisible(false);
    if (!router) return;
    const auto mode = services_.ai->settings().mode;
    modeChip_->setText(qs(services_.ai->modeLabel()));
    modeChip_->setToolTip(mode == assistant::AiMode::Cloud ? tr("Cloud model with your own key (Settings > AI)")
                          : mode == assistant::AiMode::Local ? tr("Local model: nothing leaves this PC")
                                                             : tr("The Assistant is off (Settings > AI)"));
    if (mode != assistant::AiMode::Cloud) return;
    const assistant::ProjectAi p = services_.ai->project();
    sharing_->setVisible(true);
    sharing_->setText(tr("Sharing: level %1").arg(p.level));
    sharing_->setToolTip(levelName(p.level) + "\n" + levelDetail(p.level) +
                         (p.sensitiveColumns.empty() ? QString() : "\n" + (p.sensitiveColumns.size() == 1 ? tr("Never sent: 1 sensitive column.")
                                                                                      : tr("Never sent: %1 sensitive columns.").arg(p.sensitiveColumns.size()))) +
                         (p.redact ? "\n" + tr("E-mails, phone numbers, long digit runs and links are masked.") : QString()));
    auto* menu = new QMenu(sharing_);
    auto* group = new QActionGroup(menu);
    for (int l = assistant::kLevelAggregates; l <= assistant::kLevelRowText; ++l) {
        QAction* a = menu->addAction(levelName(l));
        a->setObjectName(QStringLiteral("aiLevel%1").arg(l));
        a->setCheckable(true);
        a->setChecked(l == p.level);
        a->setToolTip(levelDetail(l));
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, l] {
            assistant::ProjectAi q = services_.ai->project();
            if (l > q.level) {
                const assistant::AiPreset* pr = assistant::findPreset(services_.ai->settings().cloud.preset);
                QString text = levelDetail(l);
                if (pr && pr->spec.freeTier) text += "\n\n" + qs(pr->trainingNote);
                if (QMessageBox::question(this, tr("Raise the data-sharing level?"), text) != QMessageBox::Yes) return refreshAi();
            }
            q.level = l;
            services_.ai->setProject(q);
            refreshAi();
            emit projectAiChanged();
        });
    }
    menu->addSeparator();
    QAction* redact = menu->addAction(tr("Mask e-mails, phone numbers, long digit runs and links"));
    redact->setObjectName("aiRedact");
    redact->setCheckable(true);
    redact->setChecked(p.redact);
    connect(redact, &QAction::toggled, this, [this](bool on) {
        assistant::ProjectAi q = services_.ai->project();
        q.redact = on;
        services_.ai->setProject(q);
        refreshAi();
        emit projectAiChanged();
    });
    QAction* sens = menu->addAction(tr("Sensitive columns (never sent)…"));
    sens->setObjectName("aiSensitive");
    sens->setEnabled(dataset_.has_value());
    connect(sens, &QAction::triggered, this, &AssistantPanel::chooseSensitiveColumns);
    if (QMenu* old = sharing_->menu()) old->deleteLater();
    sharing_->setMenu(menu);
    const auto calls = services_.ai->callsThisSession();
    if (!calls.empty()) {
        cost_->setVisible(true);
        callLog_->setVisible(true);
        cost_->setText(tr("This session: %1, about USD %2 · last answer from %3")
                           .arg(calls.size() == 1 ? tr("1 call") : tr("%1 calls").arg(calls.size()))
                           .arg(services_.ai->sessionCostUsd(), 0, 'f', 4)
                           .arg(qs(calls.back().provider)));
        // v1.5 Z5: which model answered and why
        cost_->setToolTip(calls.back().route.empty() ? QString() : tr("Last answer from %1: %2").arg(qs(calls.back().provider), qs(calls.back().route)));
    }
}

void AssistantPanel::showCall(const assistant::CallRecord&) { refreshAi(); }

void AssistantPanel::chooseSensitiveColumns() {
    if (!dataset_ || !services_.ai) return;
    QDialog d(this);
    d.setObjectName("aiSensitiveDialog");
    d.setWindowTitle(tr("Sensitive columns"));
    auto* l = new QVBoxLayout(&d);
    auto* t = new QLabel(tr("Ticked columns are never sent to a cloud model: not their name, statistics or values. They stay usable on this PC."), &d);
    t->setWordWrap(true);
    t->setObjectName("muted");
    l->addWidget(t);
    auto* list = new QListWidget(&d);
    list->setObjectName("aiSensitiveList");
    list->setAccessibleName(tr("Columns"));
    assistant::ProjectAi p = services_.ai->project();
    for (const auto& c : dataset_->columns) {
        auto* it = new QListWidgetItem(qs(c.name), list);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(p.sensitiveColumns.count(c.name) ? Qt::Checked : Qt::Unchecked);
    }
    l->addWidget(list, 1);
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    connect(b, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    l->addWidget(b);
    if (d.exec() != QDialog::Accepted) return;
    for (int i = 0; i < list->count(); ++i) {
        const std::string name = list->item(i)->text().toStdString();
        if (list->item(i)->checkState() == Qt::Checked) p.sensitiveColumns.insert(name);
        else p.sensitiveColumns.erase(name);
    }
    services_.ai->setProject(p);
    refreshAi();
    emit projectAiChanged();
}

void AssistantPanel::focusQuestion() {
    if (question_->isVisible() && question_->isEnabled()) {
        question_->setFocus();
        question_->selectAll();
    } else if (installBtn_->isVisible()) {
        installBtn_->setFocus();
    }
}

void AssistantPanel::setInstallJob(JobId id) {
    installJob_ = id;
    if (id == 0) return;
    installBtn_->hide();
    installProgress_->setValue(0);
    installProgress_->show();
    installCancel_->show();
    cardText_->setText(tr("Downloading the Assistant… You can keep working; it continues where it stopped if it is interrupted."));
}

int AssistantPanel::setHistory(const QJsonArray& entries) {
    entries_.clear();
    int bad = 0;
    for (const auto& v : entries) {
        auto e = v.isObject() ? assistantEntryFromJson(v.toObject()) : std::nullopt;
        if (!e) {
            ++bad;
            continue;
        }
        entries_.push_back(std::move(*e));
    }
    while (static_cast<int>(entries_.size()) > kAssistantHistoryMax) entries_.erase(entries_.begin());
    rebuild();
    return bad;
}

QJsonArray AssistantPanel::history() const {
    QJsonArray a;
    for (const auto& e : entries_) a.append(toJson(e));
    return a;
}

void AssistantPanel::ask() {
    const QString q = question_->text().trimmed();
    if (job_ != 0 || q.isEmpty() || !dataset_ || !services_.assistant) return;
    suggest_->hide();
    std::vector<std::string> names;
    for (const auto& c : dataset_->columns) names.push_back(c.name);
    if (auto intent = assistant::discoverIntent(q.toStdString(), names); intent.action != assistant::DiscoverAction::None)
        return showIntent(q, std::move(intent));  // v1.2 U7: a Discover task, recognised by fixed rules (QUESTIONS #103)
    if (services_.ai && services_.ai->settings().mode == assistant::AiMode::Cloud && services_.ai->settings().toolsAssistant)
        return askWithTools(q);
    status_->setText(tr("The Assistant is writing a query… This can take up to a minute."));
    status_->show();
    askBtn_->setText(tr("Stop"));
    question_->setReadOnly(true);
    auto db = services_.database;
    auto backend = services_.assistant;
    const data::DatasetInfo info = *dataset_;
    const std::string question = q.toStdString();
    auto out = std::make_shared<std::optional<assistant::AskAnswer>>();
    auto picked = std::make_shared<assistant::DiscoverIntent>();
    const bool maybeDiscover = assistant::mayBeDiscover(question);
    QPointer<AssistantPanel> self(this);
    job_ = services_.jobs->submit(
        tr("Ask Assistant: %1").arg(qs(info.name)), JobLane::Assistant,
        [db, backend, info, question, out, picked, maybeDiscover, names](JobContext& ctx) -> Status {
            if (maybeDiscover) {  // v1.3 (#103): the model picks a Discover tool; anything that does not fit stays a question
                auto intent = assistant::modelDiscoverIntent(*backend, question, names, &ctx.token());
                if (!intent && intent.status().code() == ErrorCode::Cancelled) return intent.status();
                if (intent && intent->action != assistant::DiscoverAction::None) {
                    *picked = std::move(*intent);
                    return Status::ok();
                }
            }
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(assistant::AskAnswer a, assistant::ask(*backend, conn, info.relation, info.name, question, &ctx.token()));
            *out = std::move(a);
            return Status::ok();
        },
        [self, q, info, out, picked](const JobSnapshot& snap) {
            if (!self) return;
            self->job_ = 0;
            self->askBtn_->setText(tr("Ask"));
            self->question_->setReadOnly(false);
            self->status_->hide();
            if (snap.state == JobState::Completed && picked->action != assistant::DiscoverAction::None) {
                self->showIntent(q, std::move(*picked));
                self->updateState();
                return;
            }
            if (snap.state != JobState::Completed || !*out) {
                if (snap.state != JobState::Cancelled) {
                    self->status_->setText(tr("The Assistant could not answer: %1").arg(qs(snap.error)));
                    self->status_->show();
                }
                self->updateState();
                return;
            }
            const assistant::AskAnswer& a = **out;
            AssistantEntry e;
            e.question = q;
            e.dataset = qs(info.name);
            e.time = QDateTime::currentDateTime().toString(Qt::ISODate);
            e.sql = qs(a.sql);
            e.table = qs(a.table);
            e.problem = qs(a.problem);
            e.answered = a.answered;
            e.repaired = a.repaired;
            e.truncated = a.truncated;
            e.columnsLeftOut = a.columnsLeftOut;
            for (const auto& c : a.columns) e.columns << qs(c);
            for (const auto& h : a.header) e.header << qs(h);
            for (const auto& r : a.cells) {
                QStringList row;
                for (const auto& c : r) row << qs(c);
                e.rows.push_back(row);
            }
            for (std::size_t c = 0; c < a.header.size(); ++c) {
                bool num = !a.rows.isEmpty();
                for (const auto& r : a.rows) {
                    const QJsonValue v = r.toArray().at(static_cast<qsizetype>(c));
                    if (!v.isDouble() && !v.isNull()) num = false;
                }
                e.numeric.push_back(num);
            }
            self->entries_.push_back(std::move(e));
            while (static_cast<int>(self->entries_.size()) > kAssistantHistoryMax) self->entries_.erase(self->entries_.begin());
            self->question_->clear();
            self->rebuild();
            emit self->historyChanged();
            self->updateState();
        });
    updateState();
}

void AssistantPanel::askWithTools(const QString& q) {
    status_->setText(tr("The cloud model is looking into the data with read-only tools (at most %1 calls)…").arg(assistant::kMaxToolCalls));
    status_->show();
    askBtn_->setText(tr("Stop"));
    question_->setReadOnly(true);
    auto db = services_.database;
    auto backend = services_.assistant;
    const data::DatasetInfo info = *dataset_;
    const std::string question = q.toStdString();
    auto out = std::make_shared<std::optional<assistant::ToolAnswer>>();
    QPointer<AssistantPanel> self(this);
    job_ = services_.jobs->submit(
        tr("Ask Assistant (tools): %1").arg(qs(info.name)), JobLane::Assistant,
        [db, backend, info, question, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(assistant::ToolAnswer a, assistant::askWithTools(*backend, conn, info, question, &ctx.token()));
            *out = std::move(a);
            return Status::ok();
        },
        [self, q, info, out](const JobSnapshot& snap) {
            if (!self) return;
            self->job_ = 0;
            self->askBtn_->setText(tr("Ask"));
            self->question_->setReadOnly(false);
            self->status_->hide();
            if (snap.state != JobState::Completed || !*out) {
                if (snap.state != JobState::Cancelled) {
                    self->status_->setText(tr("The Assistant could not answer: %1").arg(qs(snap.error)));
                    self->status_->show();
                }
                self->updateState();
                return;
            }
            const assistant::ToolAnswer& a = **out;
            AssistantEntry e;
            e.question = q;
            e.dataset = qs(info.name);
            e.time = QDateTime::currentDateTime().toString(Qt::ISODate);
            e.answered = !a.text.empty();
            e.answer = a.text.empty() ? tr("No answer.") : qs(a.text);
            for (const auto& t : a.trace)
                e.trace << QStringLiteral("%1 %2 → %3").arg(qs(t.tool), qs(t.arguments).left(300), qs(t.result).left(600));
            e.step = qs(a.step);
            if (a.chart) {
                e.chart = assistant::chartSpecJson(*a.chart);
                e.made = qs(assistant::describeChartSpec(*a.chart));
            }
            self->entries_.push_back(std::move(e));
            while (static_cast<int>(self->entries_.size()) > kAssistantHistoryMax) self->entries_.erase(self->entries_.begin());
            self->question_->clear();
            self->rebuild();
            if (a.discover) self->showIntent(q, *a.discover);  // the same card as a Discover sentence: the user confirms
            emit self->historyChanged();
            self->updateState();
        });
    updateState();
}

void AssistantPanel::showIntent(const QString& q, assistant::DiscoverIntent intent) {
    // The tool opens with the choices filled in; nothing runs until the user confirms there.
    intent_ = std::move(intent);
    suggestText_->setText(tr("<b>%1</b><br>This is a Discover task: %2. The tool opens with these choices; check them and confirm there.")
                              .arg(q.toHtmlEscaped(), qs(assistant::describe(intent_)).toHtmlEscaped()));
    const bool dialog = intent_.action == assistant::DiscoverAction::Clusters || intent_.action == assistant::DiscoverAction::Anomalies ||
                        intent_.action == assistant::DiscoverAction::Map || intent_.action == assistant::DiscoverAction::Fields;
    suggestBtn_->setText(dialog ? tr("Open the dialog…") : tr("Open in Discover"));
    suggest_->show();
    question_->clear();
}

void AssistantPanel::makeChart() {
    const QString q = question_->text().trimmed();
    if (job_ != 0 || q.isEmpty() || !dataset_ || !services_.assistant) return;
    status_->setText(tr("The Assistant is making a chart…"));
    status_->show();
    askBtn_->setText(tr("Stop"));
    question_->setReadOnly(true);
    auto db = services_.database;
    auto backend = services_.assistant;
    const data::DatasetInfo info = *dataset_;
    const std::string request = q.toStdString();
    auto out = std::make_shared<std::optional<assistant::ChartSpecAnswer>>();
    QPointer<AssistantPanel> self(this);
    job_ = services_.jobs->submit(
        tr("Make chart: %1").arg(qs(info.name)), JobLane::Assistant,
        [db, backend, info, request, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(assistant::ChartSpecAnswer a, assistant::makeChartSpec(*backend, conn, info, request, &ctx.token()));
            *out = std::move(a);
            return Status::ok();
        },
        [self, q, info, out](const JobSnapshot& snap) {
            if (!self) return;
            self->job_ = 0;
            self->askBtn_->setText(tr("Ask"));
            self->question_->setReadOnly(false);
            self->status_->hide();
            if (snap.state != JobState::Completed || !*out) {
                if (snap.state != JobState::Cancelled) {
                    self->status_->setText(tr("The Assistant could not make a chart: %1").arg(qs(snap.error)));
                    self->status_->show();
                }
                self->updateState();
                return;
            }
            const assistant::ChartSpecAnswer& a = **out;
            AssistantEntry e;
            e.question = q;
            e.dataset = qs(info.name);
            e.time = QDateTime::currentDateTime().toString(Qt::ISODate);
            e.table = qs(assistant::askTableName(info.name));
            e.repaired = a.repaired;
            e.answered = a.spec.has_value();
            e.problem = qs(a.problem);
            if (a.spec) {
                e.chart = assistant::chartSpecJson(*a.spec);
                e.made = qs(assistant::describeChartSpec(*a.spec));
            }
            self->entries_.push_back(e);
            while (static_cast<int>(self->entries_.size()) > kAssistantHistoryMax) self->entries_.erase(self->entries_.begin());
            self->question_->clear();
            self->rebuild();
            emit self->historyChanged();
            self->updateState();
            if (a.spec) emit self->chartSpecRequested(*a.spec, e.made);
        });
    updateState();
}

void AssistantPanel::rebuild() {
    while (list_->count() > 1) {  // the stretch at the end stays
        QLayoutItem* it = list_->takeAt(0);
        if (QWidget* w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) addEntryWidget(entries_[static_cast<std::size_t>(i)], i);
    empty_->setText(tr("No questions yet. Try, for example, \"How many rows are there per category?\" or \"What is the average "
                       "of a column per month?\""));
    empty_->setVisible(entries_.empty());
}

void AssistantPanel::addEntryWidget(const AssistantEntry& e, int index) {
    auto* card = new QFrame;
    card->setObjectName("recommendationCard");
    card->setProperty("entryIndex", index);
    auto* l = new QVBoxLayout(card);
    l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    l->setSpacing(theme::space::xs);
    auto* q = new QLabel(QStringLiteral("<b>%1</b>").arg(e.question.toHtmlEscaped()), card);
    q->setWordWrap(true);
    auto* meta = new QLabel(tr("%1 · %2").arg(e.dataset, QDateTime::fromString(e.time, Qt::ISODate).toString(QStringLiteral("d MMM, HH:mm"))), card);
    meta->setObjectName("suggestionMeta");
    l->addWidget(q);
    l->addWidget(meta);
    if (!e.answer.isEmpty()) {  // v1.3 K4b: an answer with tools: the text, what it looked at, and its proposals
        auto* text = new QLabel(e.answer, card);
        text->setObjectName("assistantToolsAnswer");
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->addWidget(text);
        auto* steps = new QLabel(e.trace.join(QStringLiteral("\n\n")), card);
        steps->setObjectName("assistantTrace");
        steps->setTextFormat(Qt::PlainText);
        steps->setWordWrap(true);
        steps->setFont(theme::monoFont());
        steps->setTextInteractionFlags(Qt::TextSelectableByMouse);
        steps->hide();
        auto* actions = new QHBoxLayout;
        auto* show = new QPushButton(e.trace.size() == 1 ? tr("Show the tool call") : tr("Show the %1 tool calls").arg(e.trace.size()), card);
        show->setObjectName("assistantShowTrace");
        show->setProperty("ghost", true);
        show->setCheckable(true);
        show->setEnabled(!e.trace.isEmpty());
        connect(show, &QPushButton::toggled, steps, [steps, show, n = e.trace.size()](bool on) {
            steps->setVisible(on);
            show->setText(on ? (n == 1 ? tr("Hide the tool call") : tr("Hide the %1 tool calls").arg(n))
                             : (n == 1 ? tr("Show the tool call") : tr("Show the %1 tool calls").arg(n)));
        });
        actions->addWidget(show);
        actions->addStretch(1);
        if (!e.chart.isEmpty()) {
            auto* open = new QPushButton(tr("Open the proposed chart"), card);
            open->setObjectName("assistantOpenChart");
            open->setProperty("ghost", true);
            connect(open, &QPushButton::clicked, this, [this, index] {
                if (index >= static_cast<int>(entries_.size()) || !dataset_) return;
                const AssistantEntry& x = entries_[static_cast<std::size_t>(index)];
                const auto spec = assistant::parseChartSpec(QJsonDocument(x.chart).toJson(QJsonDocument::Compact).toStdString());
                const std::string problem = spec ? assistant::validateChartSpec(*spec, *dataset_) : std::string("the chart could not be read");
                if (!problem.empty()) {
                    status_->setText(tr("This chart does not fit %1: %2.").arg(qs(dataset_->name), qs(problem)));
                    status_->show();
                    return;
                }
                emit chartSpecRequested(*spec, x.made);
            });
            actions->addWidget(open);
        }
        l->addLayout(actions);
        l->addWidget(steps);
        if (!e.step.isEmpty()) {
            l->addSpacing(theme::space::s);  // keeps the proposed step apart from the open trace above
            auto* step = new QLabel(tr("Proposed step: %1. Nothing was changed; add it from the Data menu if you agree.").arg(e.step), card);
            step->setObjectName("assistantNote");
            step->setTextFormat(Qt::PlainText);
            step->setWordWrap(true);
            l->addWidget(step);
        }
        list_->insertWidget(list_->count() - 1, card);
        return;
    }
    if (!e.chart.isEmpty() || (e.sql.isEmpty() && !e.answered)) {  // v1.1 A5: a chart from the sentence
        auto* made = new QLabel(e.answered ? tr("Assistant made: %1").arg(e.made)
                                           : tr("Could not make a chart from this: %1. Try naming the kind and the columns.").arg(e.problem),
                                card);
        made->setObjectName(e.answered ? "assistantMade" : "assistantProblem");
        if (!e.answered) made->setProperty("severity", "warning");
        made->setWordWrap(true);
        l->addWidget(made);
        if (e.answered) {
            auto* actions = new QHBoxLayout;
            actions->addStretch(1);
            auto* open = new QPushButton(tr("Open chart"), card);
            open->setObjectName("assistantOpenChart");
            open->setProperty("ghost", true);
            connect(open, &QPushButton::clicked, this, [this, index] {
                if (index >= static_cast<int>(entries_.size()) || !dataset_) return;
                const AssistantEntry& x = entries_[static_cast<std::size_t>(index)];
                const auto spec = assistant::parseChartSpec(QJsonDocument(x.chart).toJson(QJsonDocument::Compact).toStdString());
                const std::string problem = spec ? assistant::validateChartSpec(*spec, *dataset_) : std::string("the chart could not be read");
                if (!problem.empty()) {
                    status_->setText(tr("This chart does not fit %1: %2.").arg(qs(dataset_->name), qs(problem)));
                    status_->show();
                    return;
                }
                emit chartSpecRequested(*spec, x.made);
            });
            actions->addWidget(open);
            l->addLayout(actions);
        }
        list_->insertWidget(list_->count() - 1, card);
        return;
    }
    auto* sql = new QPlainTextEdit(e.sql, card);
    sql->setObjectName("askSql");
    sql->setAccessibleName(tr("Query"));
    sql->setReadOnly(true);
    sql->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    // as tall as the query (its lines, long ones wrapping at about 48 characters), 1 to 6 lines (R2 P3)
    int lines = 0;
    for (const QString& line : e.sql.split(QLatin1Char('\n'))) lines += static_cast<int>(line.size() / 48) + 1;
    lines = std::clamp(lines, 1, 6);
    sql->setFixedHeight(sql->fontMetrics().lineSpacing() * lines + 2 * theme::space::s);
    l->addWidget(sql);
    if (!e.answered) {
        auto* p = new QLabel(tr("Could not answer this question: %1. Try asking it another way.").arg(e.problem), card);
        p->setObjectName("assistantProblem");
        p->setProperty("severity", "warning");
        p->setWordWrap(true);
        l->addWidget(p);
    } else {
        auto* reads = new QLabel(e.columns.isEmpty() ? tr("Reads %1.").arg(e.dataset)
                                                     : tr("Reads %1, columns: %2.").arg(e.dataset, e.columns.join(QStringLiteral(", "))),
                                 card);
        reads->setObjectName("assistantCited");
        reads->setWordWrap(true);
        l->addWidget(reads);
        auto* t = new QTableWidget(static_cast<int>(e.rows.size()), static_cast<int>(e.header.size()), card);
        t->setObjectName("assistantResult");
        t->setAccessibleName(tr("Result"));
        t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        t->verticalHeader()->hide();
        t->setHorizontalHeaderLabels(e.header);
        for (int r = 0; r < static_cast<int>(e.rows.size()); ++r)
            for (int c = 0; c < e.header.size(); ++c) {
                const QString raw = e.rows[static_cast<std::size_t>(r)].value(c);
                auto* item = new QTableWidgetItem(e.numeric[static_cast<std::size_t>(c)] ? shownNumber(raw) : raw);
                if (e.numeric[static_cast<std::size_t>(c)]) {
                    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                    item->setToolTip(raw);  // the exact value
                }
                t->setItem(r, c, item);
            }
        t->resizeColumnsToContents();
        const int shown = std::min<int>(static_cast<int>(e.rows.size()), 8);
        t->setFixedHeight(t->horizontalHeader()->height() + shown * t->verticalHeader()->defaultSectionSize() + 4);
        l->addWidget(t);
        if (e.truncated) {
            auto* more = new QLabel(tr("Showing the first %1 rows.").arg(assistant::kAskMaxRows), card);
            more->setObjectName("assistantNote");
            l->addWidget(more);
        }
    }
    if (e.columnsLeftOut > 0) {  // v1.3 K1b: nothing is left out without saying so
        auto* cut = new QLabel(tr("The Assistant saw the first %1 columns; %2 more were not shown to it, so this answer cannot use them.")
                                   .arg(assistant::kAskMaxColumns)
                                   .arg(e.columnsLeftOut),
                               card);
        cut->setObjectName("assistantNote");
        cut->setWordWrap(true);
        l->addWidget(cut);
    }
    auto* actions = new QHBoxLayout;
    actions->addStretch(1);
    auto* copy = new QPushButton(tr("Copy SQL"), card);
    copy->setObjectName("assistantCopySql");
    copy->setProperty("ghost", true);
    connect(copy, &QPushButton::clicked, this, [s = e.sql] { QApplication::clipboard()->setText(s); });
    actions->addWidget(copy);
    if (e.answered) {
        // a chart needs a column of names or times and a column of numbers
        int numbers = 0;
        for (bool n : e.numeric) numbers += n;
        auto* chart = new QPushButton(tr("Chart this"), card);
        chart->setObjectName("assistantChartThis");
        chart->setProperty("ghost", true);
        const bool can = !e.rows.empty() && numbers >= 1 && e.header.size() >= 2;
        chart->setEnabled(can);
        chart->setToolTip(can ? tr("Draw the result as a chart in Explore") : tr("A chart needs a column of names and a column of numbers"));
        connect(chart, &QPushButton::clicked, this, [this, index] {
            if (index < static_cast<int>(entries_.size())) emit chartRequested(entries_[static_cast<std::size_t>(index)]);
        });
        actions->addWidget(chart);
    }
    l->addLayout(actions);
    list_->insertWidget(list_->count() - 1, card);
}

}  // namespace eda::ui
