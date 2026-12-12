#include "ui/AssistantPanel.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

#include "assistant/Ask.h"
#include "assistant/ChartSpec.h"
#include "assistant/Install.h"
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
    lay->addLayout(head);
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
    cardText_ = new QLabel(card);
    cardText_->setWordWrap(true);
    cardText_->setObjectName("assistantInstallText");
    installBtn_ = new QPushButton(tr("Install Assistant"), card);
    installBtn_->setObjectName("assistantInstall");
    installBtn_->setProperty("primary", true);
    connect(installBtn_, &QPushButton::clicked, this, &AssistantPanel::installRequested);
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
    status_->setText(tr("The Assistant is writing a query… This can take up to a minute."));
    status_->show();
    askBtn_->setText(tr("Stop"));
    question_->setReadOnly(true);
    auto db = services_.database;
    auto backend = services_.assistant;
    const data::DatasetInfo info = *dataset_;
    const std::string question = q.toStdString();
    auto out = std::make_shared<std::optional<assistant::AskAnswer>>();
    QPointer<AssistantPanel> self(this);
    job_ = services_.jobs->submit(
        tr("Ask Assistant: %1").arg(qs(info.name)), JobLane::Background,
        [db, backend, info, question, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(assistant::AskAnswer a, assistant::ask(*backend, conn, info.relation, info.name, question, &ctx.token()));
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
        tr("Make chart: %1").arg(qs(info.name)), JobLane::Background,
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
