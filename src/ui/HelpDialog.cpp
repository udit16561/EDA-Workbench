#include "ui/HelpDialog.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStyle>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <optional>

#include "assistant/Assistant.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/theme/Tokens.h"
#include "workers/TextGroupJob.h"
#include "workers/WorkerClient.h"

namespace eda::ui {

namespace help = assistant::help;

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }
QString label(const help::Section& s) { return qs(s.pageTitle) + QStringLiteral(" › ") + qs(s.title); }
void repolish(QWidget* w) {
    w->style()->unpolish(w);
    w->style()->polish(w);
}
}  // namespace

HelpDialog::HelpDialog(Services services, QWidget* parent) : QDialog(parent), services_(std::move(services)) {
    setObjectName("helpDialog");
    setWindowTitle(tr("Help"));
    auto* l = new QVBoxLayout(this);
    l->setSpacing(theme::space::s);
    auto* row = new QHBoxLayout;
    query_ = new QLineEdit(this);
    query_->setObjectName("help.query");
    query_->setPlaceholderText(tr("Ask a question, for example: how do I merge two files?"));
    query_->setAccessibleName(tr("Question"));
    query_->setClearButtonEnabled(true);
    search_ = new QPushButton(tr("Search"), this);
    search_->setObjectName("help.search");
    search_->setProperty("primary", true);
    search_->setDefault(true);
    icons::set(search_, QStringLiteral("search"));
    row->addWidget(query_, 1);
    row->addWidget(search_);
    l->addLayout(row);
    mode_ = new QLabel(modeText(), this);
    mode_->setObjectName("suggestionMeta");
    mode_->setWordWrap(true);
    l->addWidget(mode_);
    note_ = new QLabel(this);
    note_->setObjectName("assistantNote");
    note_->setWordWrap(true);
    note_->hide();
    l->addWidget(note_);
    answer_ = new QLabel(this);  // plain text: the model's output is never rendered as HTML
    answer_->setObjectName("suggestionExplanation");
    answer_->setTextFormat(Qt::PlainText);
    answer_->setWordWrap(true);
    answer_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    answer_->setAccessibleName(tr("Answer"));
    answer_->hide();
    l->addWidget(answer_);
    sources_ = new QWidget(this);
    sources_->setLayout(new FlowLayout(theme::space::s));
    sources_->hide();
    l->addWidget(sources_);

    auto* split = new QSplitter(Qt::Horizontal, this);
    results_ = new QListWidget(split);
    results_->setObjectName("help.results");
    results_->setAccessibleName(tr("Help sections"));
    results_->setWordWrap(true);
    page_ = new QTextBrowser(split);
    page_->setObjectName("help.page");
    page_->setAccessibleName(tr("Help page"));
    page_->setOpenLinks(false);  // the pages are offline text; nothing is opened from them
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    l->addWidget(split, 1);

    connect(search_, &QPushButton::clicked, this, [this] { ask(query_->text()); });
    connect(query_, &QLineEdit::returnPressed, this, [this] { ask(query_->text()); });
    connect(results_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item) showSection(item->data(Qt::UserRole).toString());
    });
    resize(1000, 680);
    showAllPages();
}

bool HelpDialog::semanticAvailable() const {
    return services_.helpSearchRunner || workers::helpSearchUnavailableReason(services_.textGroups).empty();
}

QString HelpDialog::modeText() const {
    if (semanticAvailable() && services_.assistant) return tr("Finds the Help sections by meaning, and the Assistant answers from them, citing its sources.");
    if (semanticAvailable())
        return tr("Finds the Help sections by meaning. Answers in sentences need the Assistant (Help > Install Assistant…).");
    const QString why = qs(workers::helpSearchUnavailableReason(services_.textGroups));
    return services_.assistant ? tr("Searches the Help by keywords, and the Assistant answers from the sections found. %1").arg(why)
                               : tr("Searches the Help by keywords. %1").arg(why);
}

QString HelpDialog::answerText() const { return answer_->isHidden() ? QString() : answer_->text(); }

QStringList HelpDialog::resultIds() const {
    QStringList ids;
    for (int i = 0; i < results_->count(); ++i) ids << results_->item(i)->data(Qt::UserRole).toString();
    return ids;
}

void HelpDialog::showSection(const QString& id) {
    const help::Section* s = help::find(id.toStdString());
    if (!s) return;
    shown_ = id;
    page_->setMarkdown(qs(help::pageMarkdown(s->page)));
    // W5 P3: room above and below each heading (Markdown gives them almost none)
    for (QTextBlock b = page_->document()->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() == 0) continue;
        QTextCursor c(b);
        QTextBlockFormat f = b.blockFormat();
        f.setTopMargin(b == page_->document()->begin() ? 0 : theme::space::l);
        f.setBottomMargin(theme::space::s);
        c.setBlockFormat(f);
    }
    page_->moveCursor(QTextCursor::End);  // so that find() scrolls the heading to the top
    page_->moveCursor(QTextCursor::Start);
    page_->find(qs(s->title));
    for (int i = 0; i < results_->count(); ++i)
        if (results_->item(i)->data(Qt::UserRole).toString() == id && results_->currentRow() != i) {
            const QSignalBlocker block(results_);
            results_->setCurrentRow(i);
        }
}

void HelpDialog::setResults(const std::vector<const help::Section*>& sections, const std::vector<double>& scores) {
    const QSignalBlocker block(results_);
    results_->clear();
    for (std::size_t i = 0; i < sections.size(); ++i) {
        auto* item = new QListWidgetItem(label(*sections[i]), results_);
        item->setData(Qt::UserRole, qs(sections[i]->id));
        if (i < scores.size()) item->setToolTip(tr("Match %1").arg(scores[i], 0, 'f', 2));
    }
    if (!sections.empty()) {
        results_->setCurrentRow(0);
        showSection(qs(sections.front()->id));
    }
}

void HelpDialog::showAllPages() {  // the first section of every page
    std::vector<const help::Section*> firsts;
    std::string page;
    for (const auto& s : help::sections())
        if (s.page != page) {
            firsts.push_back(&s);
            page = s.page;
        }
    setResults(firsts, {});
}

void HelpDialog::setAnswer(const QString& text, const QString& state, const std::vector<const help::Section*>& sources) {
    note_->hide();
    answer_->setText(text);
    answer_->setProperty("state", state);
    repolish(answer_);
    answer_->setVisible(!text.isEmpty());
    while (QLayoutItem* it = sources_->layout()->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    for (const auto* s : sources) {
        const auto at = std::find(given_.begin(), given_.end(), s);  // the answer cites it as H<n>
        const QString tag = at == given_.end() ? QString() : QStringLiteral("H%1 · ").arg(at - given_.begin() + 1);
        auto* b = new QPushButton(tag + label(*s), sources_);
        b->setObjectName("help.source");
        b->setProperty("ghost", true);
        b->setToolTip(tr("Show this section of the Help"));
        connect(b, &QPushButton::clicked, this, [this, id = qs(s->id)] { showSection(id); });
        sources_->layout()->addWidget(b);
    }
    sources_->setVisible(!sources.empty());
}

void HelpDialog::ask(const QString& question) {
    const std::string q = question.trimmed().toStdString();
    if (query_->text() != question) query_->setText(question);  // also when asked from elsewhere
    ++generation_;
    setAnswer({}, {});
    if (q.empty()) return showAllPages();
    // keywords first: at once, and the only search without the AI pack
    const auto hits = help::keywordSearch(q, help::sections(), 5);
    std::vector<const help::Section*> found;
    std::vector<double> scores;
    for (const auto& h : hits) {
        found.push_back(h.section);
        scores.push_back(h.score);
    }
    if (!semanticAvailable()) {
        if (found.empty()) {
            setAnswer(tr("I don't know: no Help section matches these words. Every Help page is listed below."), "rejected");
            return showAllPages();
        }
        setResults(found, scores);
        if (services_.assistant) answerWith({found.begin(), found.begin() + std::min<std::size_t>(3, found.size())});
        return;
    }
    if (!found.empty()) setResults(found, scores);
    note_->setText(tr("Searching the Help by meaning…"));
    note_->show();
    ++busy_;
    workers::HelpSearchJob job;
    job.query = q;
    for (const auto& s : help::sections()) job.sections.emplace_back(s.id, s.pageTitle + ". " + s.title + ". " + s.text);
    std::error_code ec;
    std::filesystem::path root = services_.workspaceDir.empty() ? std::filesystem::temp_directory_path(ec) / "eda-workbench" : services_.workspaceDir;
    job.cacheDir = root / "help-cache";
    job.jobDir = root / workers::makeJobId("help");
    auto out = std::make_shared<std::vector<workers::HelpSearchHit>>();
    services_.jobs->submit(
        tr("Search the Help"), JobLane::Background,
        [job, config = services_.textGroups, runner = services_.helpSearchRunner, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(*out, runner ? runner(job, &ctx.token()) : workers::searchHelp(config, job, &ctx.token()));
            return Status::ok();
        },
        [self = QPointer<HelpDialog>(this), gen = generation_, out, found](const JobSnapshot& snap) {
            if (!self) return;
            --self->busy_;
            if (gen != self->generation_) return;  // another question was asked meanwhile
            self->note_->hide();
            if (snap.state != JobState::Completed) {
                if (snap.state == JobState::Failed) {
                    self->note_->setText(tr("Search by meaning failed (%1); the keyword results are shown.").arg(qs(snap.error)));
                    self->note_->show();
                }
                return;
            }
            if (out->empty() || out->front().score < help::kMinSemanticScore) {
                self->setAnswer(tr("I don't know: no Help section answers this well. Every Help page is listed below."), "rejected");
                return self->showAllPages();
            }
            std::vector<const help::Section*> best;
            std::vector<double> scores;
            for (const auto& h : *out)
                if (const auto* s = help::find(h.id); s && h.score >= help::kMinSemanticScore) {
                    best.push_back(s);
                    scores.push_back(h.score);
                }
            self->setResults(best, scores);
            if (self->services_.assistant) self->answerWith({best.begin(), best.begin() + std::min<std::size_t>(3, best.size())});
        });
}

void HelpDialog::answerWith(const std::vector<const help::Section*>& top) {
    if (top.empty() || !services_.assistant) return;
    note_->setText(tr("The Assistant is writing an answer from these sections…"));
    note_->show();
    ++busy_;
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    services_.jobs->submit(
        tr("Answer a Help question"), JobLane::Background,
        [backend = services_.assistant, q = query_->text().trimmed().toStdString(), top, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::answerHelp(*backend, q, top, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self = QPointer<HelpDialog>(this), gen = generation_, top, out](const JobSnapshot& snap) {
            if (!self) return;
            --self->busy_;
            if (gen != self->generation_) return;
            self->note_->hide();
            if (snap.state != JobState::Completed || !*out) {
                if (snap.state == JobState::Failed) {
                    self->note_->setText(tr("The Assistant could not answer: %1").arg(qs(snap.error)));
                    self->note_->show();
                }
                return;
            }
            const auto& e = **out;
            if (!e.shown) return self->setAnswer(tr("Could not answer this from the Help; the sections found are listed below."), "rejected");
            if (assistant::saysDontKnow(e.text))
                return self->setAnswer(tr("I don't know: the sections found do not answer this. They are listed below."),
                                       "rejected");
            self->given_ = top;
            std::vector<const help::Section*> cited;
            for (const auto& c : e.cited) {  // H1, H2, … -> the sections given to the model
                if (c.field.size() < 2 || c.field[0] != 'H') continue;
                const int i = std::atoi(c.field.c_str() + 1) - 1;
                if (i >= 0 && i < static_cast<int>(top.size()) && std::find(cited.begin(), cited.end(), top[std::size_t(i)]) == cited.end())
                    cited.push_back(top[std::size_t(i)]);
            }
            self->setAnswer(qs(e.text), {}, cited);
        });
}

}  // namespace eda::ui
