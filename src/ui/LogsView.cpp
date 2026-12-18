#include "ui/LogsView.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

#include "data/duckdb/DuckDb.h"
#include "ui/EmptyState.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/Theme.h"
#include "ui/charts/SelectionModel.h"
#include "workers/TextGroupJob.h"

namespace eda::ui {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::int64_t v) { return QLocale().toString(qlonglong(v)); }

bool has(const data::DatasetInfo& ds, const std::string& name, const char* type = nullptr) {
    return std::any_of(ds.columns.begin(), ds.columns.end(), [&](const data::ColumnInfo& c) { return c.name == name && (!type || c.type == type); });
}

QFrame* card(const QString& title, QWidget* parent, QVBoxLayout** body) {
    auto* f = new QFrame(parent);
    f->setObjectName("card");
    auto* l = new QVBoxLayout(f);
    auto* t = new QLabel(title, f);
    t->setObjectName("cardTitle");
    l->addWidget(t);
    *body = l;
    return f;
}

QTableWidget* table(const QStringList& headers, const QString& name, QWidget* parent) {
    auto* t = new QTableWidget(0, int(headers.size()), parent);
    t->setObjectName(name);
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->setVisible(false);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->setMinimumHeight(t->fontMetrics().height() * 6);
    return t;
}

QTableWidgetItem* count(std::int64_t v) {
    auto* it = new QTableWidgetItem(number(v));
    it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return it;
}

struct Template {
    std::int64_t id = 0, rows = 0;
    std::string text;
};
struct Level {
    std::string level, first, last;
    std::int64_t rows = 0;
};
struct Loaded {
    std::vector<Level> levels;
    std::vector<Template> common, rare;
    std::int64_t templates = 0, rareRows = 0, rareTemplates = 0, rows = 0;
};

std::string cell(const data::DataChunk& c, idx_t col, std::uint64_t r) {
    std::uint64_t* valid = duckdb_vector_get_validity(c.vector(col));
    if (valid && !duckdb_validity_row_is_valid(valid, r)) return {};
    auto* s = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(col)));
    return std::string(duckdb_string_t_data(&s[r]), duckdb_string_t_length(s[r]));
}

}  // namespace

LogsView::LogsView(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection) {
    setObjectName("discoverLogs");
    if (!services_.logTemplatesRunner) locked_ = qs(workers::logTemplatesUnavailableReason(services_.textGroups));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    lay->addWidget(stack_);
    auto* empty = new QWidget(stack_);
    auto* el = new QVBoxLayout(empty);
    el->addStretch(1);
    empty_ = new EmptyState(QStringLiteral("file-text"),
                            tr("See the levels of a log and group its messages into templates. Import one with File > Import data > Log file…"),
                            empty);
    empty_->setObjectName("discoverLogsEmpty");
    empty_->setAction(tr("Try with a sample"));
    connect(empty_, &EmptyState::actionTriggered, this, &LogsView::trySampleRequested);
    el->addWidget(empty_);
    el->addStretch(2);
    stack_->addWidget(empty);
}

void LogsView::ensureCards() {
    if (cards_) return;
    auto* scroll = new QScrollArea(stack_);
    scroll->setObjectName("logsScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    cards_ = new QWidget(scroll);
    auto* cl = new QVBoxLayout(cards_);
    cl->setContentsMargins(0, theme::space::s, 0, 0);
    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Message column"), cards_));
    column_ = new QComboBox(cards_);
    column_->setObjectName("logsColumn");
    column_->setAccessibleName(tr("Message column"));
    top->addWidget(column_);
    top->addStretch(1);
    cl->addLayout(top);
    auto* row = new QHBoxLayout;
    cl->addLayout(row, 1);

    QVBoxLayout* ll = nullptr;
    row->addWidget(card(tr("Levels"), cards_, &ll), 2);
    levelsNote_ = new QLabel(cards_);
    levelsNote_->setObjectName("muted");
    levelsNote_->setWordWrap(true);
    ll->addWidget(levelsNote_);
    levels_ = table({tr("Level"), tr("Rows"), tr("First"), tr("Last")}, QStringLiteral("logsLevels"), cards_);
    levels_->setAccessibleName(tr("Rows per level"));
    connect(levels_, &QTableWidget::cellClicked, this, [this](int r) { selectTemplate(levels_, r); });
    ll->addWidget(levels_, 1);

    QVBoxLayout* tl = nullptr;
    row->addWidget(card(tr("Templates"), cards_, &tl), 3);
    auto* hint = new QLabel(tr("Messages that differ only in their values (numbers, names, addresses) share a template. Rare templates "
                               "are often the unusual events."),
                            cards_);
    hint->setObjectName("muted");
    hint->setWordWrap(true);
    tl->addWidget(hint);
    find_ = new QPushButton(tr("Find templates"), cards_);
    find_->setObjectName("logsFind");
    find_->setProperty("primary", true);
    if (!locked_.isEmpty()) {
        find_->setEnabled(false);
        icons::set(find_, QStringLiteral("lock"));
        find_->setToolTip(tr("Locked: %1").arg(locked_));
    } else {
        find_->setToolTip(tr("Adds template_id, template and param_1 to param_4 (a new dataset version); Drain3 in the AI pack, on this PC"));
    }
    connect(find_, &QPushButton::clicked, this, [this] {
        data::transform::LogTemplatesSpec s;
        s.column = column_->currentText().toStdString();
        emit templatesRequested(s);
    });
    tl->addWidget(find_, 0, Qt::AlignLeft);
    summary_ = new QLabel(cards_);
    summary_->setObjectName("logsSummary");
    summary_->setWordWrap(true);
    tl->addWidget(summary_);
    commonTitle_ = new QLabel(tr("Most common"), cards_);
    commonTitle_->setObjectName("sectionHeader");
    tl->addWidget(commonTitle_);
    common_ = table({tr("Template"), tr("Rows")}, QStringLiteral("logsCommon"), cards_);
    common_->setAccessibleName(tr("Most common templates"));
    common_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    connect(common_, &QTableWidget::cellClicked, this, [this](int r) { selectTemplate(common_, r); });
    tl->addWidget(common_, 2);
    rareTitle_ = new QLabel(tr("Rare"), cards_);
    rareTitle_->setObjectName("sectionHeader");
    tl->addWidget(rareTitle_);
    rare_ = table({tr("Template"), tr("Rows")}, QStringLiteral("logsRare"), cards_);
    rare_->setAccessibleName(tr("Rare templates"));
    rare_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    connect(rare_, &QTableWidget::cellClicked, this, [this](int r) { selectTemplate(rare_, r); });
    tl->addWidget(rare_, 1);
    scroll->setWidget(cards_);
    stack_->addWidget(scroll);
    connect(column_, &QComboBox::currentIndexChanged, this, [this] {
        if (find_->isEnabled() || locked_.isEmpty()) find_->setEnabled(locked_.isEmpty() && column_->count() > 0);
    });
}

void LogsView::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    ++generation_;
    running_ = ready_ = false;
    dataset_ = dataset;
    QStringList texts;
    const auto made = data::transform::logTemplateColumns(8);
    if (dataset_)
        for (const auto& c : dataset_->columns)
            if (c.type == "VARCHAR" && std::find(made.begin(), made.end(), c.name) == made.end() && c.name != "level") texts << qs(c.name);
    if (texts.isEmpty()) {
        stack_->setCurrentIndex(0);
        return;
    }
    ensureCards();
    {
        const QSignalBlocker block(column_);
        column_->clear();
        column_->addItems(texts);
        if (texts.contains(QStringLiteral("message"))) column_->setCurrentText(QStringLiteral("message"));
    }
    find_->setEnabled(locked_.isEmpty());
    stack_->setCurrentIndex(1);
    if (isVisible()) load();
}

void LogsView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (cards_ && dataset_ && !ready_ && !running_) load();
}

QString LogsView::templatesSummary() const { return summary_ ? summary_->text() : QString(); }

void LogsView::load() {
    if (!dataset_ || !services_.jobs || !services_.database) return;
    const bool levels = has(*dataset_, "level", "VARCHAR");
    const bool times = has(*dataset_, "time");
    const bool templates = has(*dataset_, data::transform::kTemplateIdColumn) && has(*dataset_, "template");
    levelsNote_->setText(levels ? tr("Click a level to select its rows.") : tr("This dataset has no level column: import the file with File > Import data > Log file…"));
    levels_->setVisible(levels);
    for (QWidget* w : std::initializer_list<QWidget*>{commonTitle_, common_, rareTitle_, rare_}) w->setVisible(templates);
    summary_->setText(templates ? tr("Counting the templates…") : locked_.isEmpty() ? tr("No templates yet.") : tr("Locked: %1").arg(locked_));
    running_ = true;
    auto out = std::make_shared<Loaded>();
    const std::string rel = dataset_->relation;
    services_.jobs->submit(
        tr("Log overview of %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db = services_.database, rel, levels, times, templates, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            if (levels) {
                const std::string t = times ? "CAST(min(\"time\") AS VARCHAR), CAST(max(\"time\") AS VARCHAR)" : "NULL::VARCHAR, NULL::VARCHAR";
                EDA_ASSIGN_OR_RETURN(data::QueryResult qr, data::execute(conn, "SELECT coalesce(level, ''), count(*), " + t + " FROM " + rel +
                                                                                   " GROUP BY 1 ORDER BY 2 DESC LIMIT 30", ex));
                for (;;) {
                    EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
                    if (!c.valid()) break;
                    auto* n = static_cast<std::int64_t*>(duckdb_vector_get_data(c.vector(1)));
                    for (std::uint64_t r = 0; r < c.size(); ++r) out->levels.push_back({cell(c, 0, r), cell(c, 2, r), cell(c, 3, r), n[r]});
                }
            }
            if (!templates) return Status::ok();
            const std::string per = "SELECT CAST(template_id AS BIGINT) AS id, count(*) AS n, any_value(template) AS t FROM " + rel +
                                    " WHERE template_id IS NOT NULL GROUP BY 1";
            EDA_ASSIGN_OR_RETURN(std::string totals, data::queryString(conn, "SELECT count(*) || ',' || sum(n) FROM (" + per + ")", ex));
            out->templates = std::stoll(totals.substr(0, totals.find(',')));
            out->rows = std::stoll(totals.substr(totals.find(',') + 1));
            out->rareRows = std::max<std::int64_t>(2, (out->rows + 999) / 1000);  // as the worker: 2 rows, or 0.1 % of them
            const auto list = [&](const std::string& where, const std::string& order, std::vector<Template>& into) -> Status {
                EDA_ASSIGN_OR_RETURN(data::QueryResult qr, data::execute(conn, "SELECT id, n, t FROM (" + per + ") " + where + " ORDER BY " + order + " LIMIT 20", ex));
                for (;;) {
                    EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
                    if (!c.valid()) break;
                    auto* id = static_cast<std::int64_t*>(duckdb_vector_get_data(c.vector(0)));
                    auto* n = static_cast<std::int64_t*>(duckdb_vector_get_data(c.vector(1)));
                    for (std::uint64_t r = 0; r < c.size(); ++r) into.push_back({id[r], n[r], cell(c, 2, r)});
                }
                return Status::ok();
            };
            EDA_RETURN_IF_ERROR(list("", "n DESC, id", out->common));
            EDA_RETURN_IF_ERROR(list("WHERE n <= " + std::to_string(out->rareRows), "n, id", out->rare));
            EDA_ASSIGN_OR_RETURN(out->rareTemplates, data::queryInt64(conn, "SELECT count(*) FROM (" + per + ") WHERE n <= " + std::to_string(out->rareRows), ex));
            return Status::ok();
        },
        [self = QPointer<LogsView>(this), generation = generation_, out, templates](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->setText(tr("The log could not be read: %1").arg(qs(snap.error)));
                return;
            }
            self->levels_->setRowCount(int(out->levels.size()));
            for (int r = 0; r < int(out->levels.size()); ++r) {
                const Level& l = out->levels[std::size_t(r)];
                auto* name = new QTableWidgetItem(l.level.empty() ? tr("(none)") : qs(l.level));
                name->setData(Qt::UserRole, qs(l.level));
                self->levels_->setItem(r, 0, name);
                self->levels_->setItem(r, 1, count(l.rows));
                self->levels_->setItem(r, 2, new QTableWidgetItem(qs(l.first.substr(0, 19))));
                self->levels_->setItem(r, 3, new QTableWidgetItem(qs(l.last.substr(0, 19))));
            }
            const auto fill = [](QTableWidget* t, const std::vector<Template>& list) {
                t->setRowCount(int(list.size()));
                for (int r = 0; r < int(list.size()); ++r) {
                    auto* text = new QTableWidgetItem(qs(list[std::size_t(r)].text));
                    text->setToolTip(qs(list[std::size_t(r)].text));
                    text->setData(Qt::UserRole, qlonglong(list[std::size_t(r)].id));
                    t->setItem(r, 0, text);
                    t->setItem(r, 1, count(list[std::size_t(r)].rows));
                }
            };
            fill(self->common_, out->common);
            fill(self->rare_, out->rare);
            if (templates)
                self->summary_->setText(tr("%1 templates in %2 messages; %3 rare (at most %4 rows). Click a template to select its rows.")
                                            .arg(number(out->templates), number(out->rows), number(out->rareTemplates), number(out->rareRows)));
            self->ready_ = true;
        });
}

void LogsView::selectTemplate(QTableWidget* t, int row) {
    const QTableWidgetItem* it = t ? t->item(row, 0) : nullptr;
    if (!it || !selection_ || !dataset_) return;
    if (t == levels_) {
        selection_->setRanges(dataset_->id, {});
        selection_->setValues(dataset_->id, "level", {}, {it->data(Qt::UserRole).toString().toStdString()});
        return;
    }
    const double k = double(it->data(Qt::UserRole).toLongLong());
    selection_->setRanges(dataset_->id, {data::charts::Range{data::transform::kTemplateIdColumn, false, k, k}});
}

}  // namespace eda::ui
