#include "ui/TextView.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "data/duckdb/DuckDb.h"
#include "ui/EmptyState.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"
#include "ui/charts/SelectionModel.h"
#include "workers/TextGroupJob.h"
#include "ui/JobController.h"

namespace eda::ui {
namespace {

using data::transform::TextExtractSpec;

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }

// "text: the pattern ..." -> "The pattern ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    if (const int at = text.indexOf(QLatin1String("text: ")); at >= 0) text = text.mid(at + 6);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

bool isText(const data::ColumnInfo& c) { return c.type == "VARCHAR"; }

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

}  // namespace

TextView::TextView(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection) {
    setObjectName("discoverText");
    if (!services_.nearDupRunner) similarLocked_ = qs(workers::similarTextsUnavailableReason(services_.textGroups));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    lay->addWidget(stack_);
    auto* empty = new QWidget(stack_);
    auto* el = new QVBoxLayout(empty);
    el->addStretch(1);
    empty_ = new EmptyState(QStringLiteral("file-text"),
                            tr("Turn a text column into columns: lengths and flags, dates, amounts, codes or your own pattern."),
                            empty);
    empty_->setObjectName("discoverTextEmpty");
    empty_->setAction(tr("Try with a sample"));
    connect(empty_, &EmptyState::actionTriggered, this, &TextView::trySampleRequested);
    el->addWidget(empty_);
    docsSample_ = new QPushButton(tr("Try with sample documents"), empty);
    docsSample_->setObjectName("discoverTextDocuments");
    docsSample_->setProperty("ghost", true);
    docsSample_->setToolTip(tr("Imports three short shop documents as chunks (page, section, paragraph) and shows them here"));
    connect(docsSample_, &QPushButton::clicked, this, &TextView::tryDocumentsRequested);
    el->addWidget(docsSample_, 0, Qt::AlignHCenter);
    el->addStretch(2);
    stack_->addWidget(empty);
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &TextView::runPreview);
    setDataset(std::nullopt);
}

TextView::~TextView() {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
}

// Made when a dataset with a text column is first shown (a theme switch restyles every widget).
void TextView::ensureCards() {
    if (cards_) return;
    // the cards scroll: at large font sizes they would otherwise raise the window's minimum height
    auto* scroll = new QScrollArea(stack_);
    scroll->setObjectName("textScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    cards_ = new QWidget(scroll);
    auto* cl = new QVBoxLayout(cards_);
    cl->setContentsMargins(0, 0, 0, 0);
    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Text column"), cards_));
    column_ = new QComboBox(cards_);
    column_->setObjectName("textColumn");
    column_->setMinimumContentsLength(18);
    top->addWidget(column_);
    top->addStretch(1);
    cl->addLayout(top);
    // sections: what the text holds (features, patterns), then texts alike (near-duplicates, search)
    sections_ = new QTabWidget(cards_);
    sections_->setObjectName("textSections");
    sections_->setDocumentMode(true);
    cl->addWidget(sections_, 1);
    auto* structure = new QWidget(sections_);
    auto* row = new QHBoxLayout(structure);
    row->setContentsMargins(0, theme::space::s, 0, 0);
    sections_->addTab(structure, tr("Structure"));

    // ---- features
    QVBoxLayout* fl = nullptr;
    row->addWidget(card(tr("Text features"), cards_, &fl), 1);
    auto* hint = new QLabel(tr("A number or a yes/no per row, as new columns named after the text column."), cards_);
    hint->setObjectName("muted");
    hint->setWordWrap(true);
    fl->addWidget(hint);
    auto* grid = new QGridLayout;
    const auto& all = data::transform::textFeatures();
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto* box = new QCheckBox(tr(all[i].label), cards_);
        box->setObjectName(QStringLiteral("textFeature_%1").arg(QLatin1String(all[i].id)));
        box->setProperty("feature", QLatin1String(all[i].id));
        const std::string id = all[i].id;
        box->setChecked(id == "length" || id == "words" || id == "has_url" || id == "has_email");
        grid->addWidget(box, int(i % 4), int(i / 4));
        features_.push_back(box);
        connect(box, &QCheckBox::toggled, this, [this] { patternChanged(); });
    }
    fl->addLayout(grid);
    addFeatures_ = new QPushButton(tr("Add features"), cards_);
    addFeatures_->setObjectName("textAddFeatures");
    connect(addFeatures_, &QPushButton::clicked, this, [this] { emit addRequested(featureSpec()); });
    fl->addWidget(addFeatures_, 0, Qt::AlignRight);
    fl->addStretch(1);  // the action stays next to its choices

    // ---- pattern
    QVBoxLayout* pl = nullptr;
    row->addWidget(card(tr("Extract a pattern"), cards_, &pl), 2);
    auto* form = form_ = new QFormLayout;
    pattern_ = new QComboBox(cards_);
    pattern_->setObjectName("textPattern");
    for (const auto& p : data::transform::textPatterns()) pattern_->addItem(tr(p.label), QLatin1String(p.id));
    pattern_->addItem(tr("Own pattern (regular expression)"), QStringLiteral("own"));
    form->addRow(tr("Pattern"), pattern_);
    ownRow_ = new QWidget(cards_);
    auto* own = new QHBoxLayout(ownRow_);
    own->setContentsMargins(0, 0, 0, 0);
    regex_ = new QLineEdit(ownRow_);
    regex_->setObjectName("textRegex");
    regex_->setPlaceholderText(tr("for example  order (\\d+)  - the part in brackets is kept"));
    regex_->setToolTip(tr("RE2 syntax. With a group in brackets, the group is kept; otherwise the whole match."));
    own->addWidget(regex_, 1);
    type_ = new QComboBox(ownRow_);
    type_->setObjectName("textType");
    type_->addItem(tr("Text"), QStringLiteral("text"));
    type_->addItem(tr("Number"), QStringLiteral("number"));
    type_->addItem(tr("Date"), QStringLiteral("date"));
    own->addWidget(type_);
    form->addRow(tr("Regular expression"), ownRow_);
    output_ = new QLineEdit(cards_);
    output_->setObjectName("textOutput");
    form->addRow(tr("New column"), output_);
    pl->addLayout(form);
    problem_ = new QLabel(cards_);
    problem_->setObjectName("textProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    pl->addWidget(problem_);
    summary_ = new QLabel(cards_);
    summary_->setObjectName("textSummary");
    pl->addWidget(summary_);
    preview_ = new QTableWidget(cards_);
    preview_->setObjectName("textPreview");
    preview_->setAccessibleName(tr("Preview of the first 50 texts"));
    preview_->setColumnCount(2);
    preview_->setHorizontalHeaderLabels({tr("Text"), tr("New column")});
    preview_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    preview_->setSelectionMode(QAbstractItemView::NoSelection);
    preview_->verticalHeader()->setVisible(false);
    preview_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    preview_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    preview_->setMinimumHeight(fontMetrics().height() * 8);
    pl->addWidget(preview_, 1);
    addPattern_ = new QPushButton(tr("Add column"), cards_);
    addPattern_->setObjectName("textAddPattern");
    addPattern_->setProperty("primary", true);  // the tab's one primary action: the previewed column
    connect(addPattern_, &QPushButton::clicked, this, [this] { emit addRequested(patternSpec()); });
    pl->addWidget(addPattern_, 0, Qt::AlignRight);
    sections_->addTab(buildSimilarCards(), tr("Similar texts"));
    sections_->addTab(buildFieldsCard(), tr("Fields (Assistant)"));
    scroll->setWidget(cards_);
    stack_->addWidget(scroll);

    const auto changed = [this] { patternChanged(); };
    connect(column_, &QComboBox::currentIndexChanged, this, changed);
    connect(pattern_, &QComboBox::currentIndexChanged, this, changed);
    connect(regex_, &QLineEdit::textChanged, this, changed);
    connect(type_, &QComboBox::currentIndexChanged, this, changed);
    // the name made from the column and pattern is set with signals blocked: any other change is the user's
    connect(output_, &QLineEdit::textChanged, this, [this](const QString& t) {
        outputEdited_ = !t.trimmed().isEmpty();
        patternChanged();
    });
}

QCheckBox* TextView::featureBox(const std::string& id) const {
    for (QCheckBox* b : features_)
        if (b->property("feature").toString().toStdString() == id) return b;
    return nullptr;
}

TextExtractSpec TextView::featureSpec() const {
    TextExtractSpec s;
    s.column = column_ ? column_->currentText().toStdString() : std::string();
    for (QCheckBox* b : features_)
        if (b->isChecked()) s.features.push_back(b->property("feature").toString().toStdString());
    return s;
}

TextExtractSpec TextView::patternSpec() const {
    TextExtractSpec s;
    s.column = column_ ? column_->currentText().toStdString() : std::string();
    s.kind = "pattern";
    s.pattern = pattern_ ? pattern_->currentData().toString().toStdString() : std::string();
    s.regex = regex_ ? regex_->text().toStdString() : std::string();
    s.type = type_ ? type_->currentData().toString().toStdString() : std::string("text");
    s.output = output_ ? output_->text().trimmed().toStdString() : std::string();
    return s;
}

QString TextView::previewSummary() const { return summary_ ? summary_->text() : QString(); }

void TextView::usePattern(const QString& column, const QString& regex) {
    ensureCards();
    if (!cards_) return;
    if (column_->findText(column) >= 0) column_->setCurrentText(column);
    pattern_->setCurrentIndex(pattern_->findData(QStringLiteral("own")));
    regex_->setText(regex);
    sections_->setCurrentIndex(0);
    patternChanged();
}

void TextView::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = ready_ = false;
    dataset_ = dataset;
    QStringList texts, others;
    if (dataset_) {
        const auto roles = rolesOf(services_, *dataset_);
        for (const auto& c : dataset_->columns)
            if (isText(c)) (roles.of(c.name) == data::rules::ColumnRole::Text ? texts : others) << qs(c.name);  // free text first
    }
    texts << others;
    if (texts.isEmpty()) {
        stack_->setCurrentIndex(0);
        return;
    }
    ensureCards();
    const QString keep = column_->currentText();
    {
        const QSignalBlocker block(column_);
        column_->clear();
        column_->addItems(texts);
        if (texts.contains(keep)) column_->setCurrentText(keep);
    }
    stack_->setCurrentIndex(1);
    patternChanged();
    loadNearDuplicates();
    setSearchResults(similarLocked_.isEmpty() ? tr("Double-click a found text to find rows like it.") : tr("Locked: %1").arg(similarLocked_), {});
}

void TextView::patternChanged() {
    if (!cards_ || !dataset_) return;
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = ready_ = false;
    const bool own = pattern_->currentData().toString() == QLatin1String("own");
    form_->setRowVisible(ownRow_, own);
    if (!outputEdited_) {
        const QSignalBlocker block(output_);
        output_->setText(column_->currentText() + QLatin1Char('_') + (own ? QStringLiteral("match") : pattern_->currentData().toString()));
    }
    const Status fs = data::transform::validateTextExtractSpec(featureSpec(), *dataset_);
    addFeatures_->setEnabled(fs.isOk());
    addFeatures_->setToolTip(fs.isOk() ? tr("Adds the chosen features as new columns (a new dataset version)") : reason(fs.message()));
    const Status ps = data::transform::validateTextExtractSpec(patternSpec(), *dataset_);
    problem_->setText(ps.isOk() ? QString() : reason(ps.message()));
    problem_->setVisible(!ps.isOk());
    addPattern_->setEnabled(false);
    preview_->setRowCount(0);
    summary_->setText(ps.isOk() ? tr("Looking at the texts…") : QString());
    if (ps.isOk() && isVisible()) timer_->start();  // a hidden tab runs no job (showEvent starts it)
}

void TextView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (cards_ && dataset_ && !ready_ && !running_ && !timer_->isActive()) patternChanged();
    if (cards_ && dataset_ && !dupReady_) loadNearDuplicates();
}

// ---- U4d/e: near-duplicates and search by meaning (AI pack)
QWidget* TextView::buildFieldsCard() {
    auto* w = new QWidget(sections_);
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(0, theme::space::s, 0, 0);
    QVBoxLayout* fl = nullptr;
    row->addWidget(card(tr("Extract fields"), w, &fl), 1);
    auto* hint = new QLabel(tr("Name the fields to take from each text (an order number, a date, a product, yes or no…). The local "
                               "Assistant reads each text and fills them in as new columns. You check a preview of 50 texts first."),
                            w);
    hint->setObjectName("muted");
    hint->setWordWrap(true);
    fl->addWidget(hint);
    fieldsBtn_ = new QPushButton(tr("Extract fields…"), w);
    fieldsBtn_->setObjectName("textFields");
    if (!services_.assistant) {
        fieldsBtn_->setEnabled(false);
        icons::set(fieldsBtn_, QStringLiteral("lock"));
        fieldsBtn_->setToolTip(tr("Locked: %1").arg(QString::fromStdString(services_.assistantLockedReason)));
    } else {
        fieldsBtn_->setToolTip(tr("Reads the text of each row with the local Assistant; nothing leaves this PC"));
    }
    connect(fieldsBtn_, &QPushButton::clicked, this, [this] { emit fieldsRequested(column_->currentText().toStdString()); });
    fl->addWidget(fieldsBtn_, 0, Qt::AlignLeft);
    fl->addStretch(1);
    return w;
}

QWidget* TextView::buildSimilarCards() {
    auto* w = new QWidget(sections_);
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(0, theme::space::s, 0, 0);
    const auto lock = [this](QPushButton* b) {
        if (similarLocked_.isEmpty()) return;
        b->setEnabled(false);
        icons::set(b, QStringLiteral("lock"));
        b->setToolTip(tr("Locked: %1").arg(similarLocked_));
    };

    QVBoxLayout* dl = nullptr;
    row->addWidget(card(tr("Near-duplicates"), w, &dl), 1);
    auto* hint = new QLabel(tr("Texts that say almost the same in other words, grouped in near_dup_group. Texts repeated exactly are "
                               "in the Repeated texts finding."),
                            w);
    hint->setObjectName("muted");
    hint->setWordWrap(true);
    dl->addWidget(hint);
    auto* line = new QHBoxLayout;
    line->addWidget(new QLabel(tr("Similarity at least"), w));
    threshold_ = new QDoubleSpinBox(w);
    threshold_->setObjectName("textNearDupThreshold");
    threshold_->setRange(0.80, 1.00);
    threshold_->setSingleStep(0.01);
    threshold_->setDecimals(2);
    threshold_->setValue(0.95);
    threshold_->setToolTip(tr("Cosine similarity of the texts' meaning (MiniLM, on this PC): 1 is the same meaning; lower finds looser matches"));
    line->addWidget(threshold_);
    line->addStretch(1);
    nearDupBtn_ = new QPushButton(tr("Find near-duplicates"), w);
    nearDupBtn_->setObjectName("textNearDup");
    nearDupBtn_->setToolTip(tr("Adds near_dup_group (a new dataset version); the texts are compared by the AI pack on this PC"));
    lock(nearDupBtn_);
    connect(nearDupBtn_, &QPushButton::clicked, this, [this] {
        data::transform::NearDupSpec s;
        s.column = column_->currentText().toStdString();
        s.threshold = threshold_->value();
        emit nearDupRequested(s);
    });
    line->addWidget(nearDupBtn_);
    dl->addLayout(line);
    dupSummary_ = new QLabel(w);
    dupSummary_->setObjectName("textNearDupSummary");
    dupSummary_->setWordWrap(true);
    dupSummary_->hide();
    dl->addWidget(dupSummary_);
    dupTable_ = new QTableWidget(0, 3, w);
    dupTable_->setObjectName("textNearDupTable");
    dupTable_->setAccessibleName(tr("Groups of near-duplicate texts"));
    dupTable_->setHorizontalHeaderLabels({tr("Group"), tr("Rows"), tr("Most common text")});
    dupTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    dupTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    dupTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    dupTable_->verticalHeader()->setVisible(false);
    dupTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    dupTable_->setMinimumHeight(fontMetrics().height() * 6);
    dupTable_->hide();
    connect(dupTable_, &QTableWidget::cellClicked, this, [this](int r, int) { selectNearDupGroup(r); });
    dl->addWidget(dupTable_, 1);
    dl->addStretch(0);

    QVBoxLayout* sl = nullptr;
    row->addWidget(card(tr("Find rows like this"), w, &sl), 1);
    auto* sline = new QHBoxLayout;
    query_ = new QLineEdit(w);
    query_->setObjectName("textSearch");
    query_->setPlaceholderText(tr("What the texts are about, e.g. parcel arrived late"));
    query_->setAccessibleName(tr("Search the texts by meaning"));
    sline->addWidget(query_, 1);
    searchBtn_ = new QPushButton(tr("Search"), w);
    searchBtn_->setObjectName("textSearchButton");
    searchBtn_->setToolTip(tr("The 50 texts closest in meaning, with their similarity (AI pack, on this PC)"));
    lock(searchBtn_);
    const auto go = [this] {
        if (!searchBtn_->isEnabled() || query_->text().trimmed().isEmpty() || !dataset_) return;
        searchSummary_->setText(tr("Searching…"));
        searchSummary_->show();
        emit searchRequested(column_->currentText().toStdString(), query_->text().trimmed(), std::nullopt);
    };
    connect(searchBtn_, &QPushButton::clicked, this, go);
    connect(query_, &QLineEdit::returnPressed, this, go);
    sline->addWidget(searchBtn_);
    sl->addLayout(sline);
    searchSummary_ = new QLabel(w);
    searchSummary_->setObjectName("textSearchSummary");
    searchSummary_->setWordWrap(true);
    searchSummary_->setText(similarLocked_.isEmpty() ? tr("Double-click a found text to find rows like it.") : tr("Locked: %1").arg(similarLocked_));
    sl->addWidget(searchSummary_);
    found_ = new QTableWidget(0, 2, w);
    found_->setObjectName("textSearchTable");
    found_->setAccessibleName(tr("Texts found by meaning"));
    found_->setHorizontalHeaderLabels({tr("Similarity"), tr("Text")});
    found_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    found_->setSelectionBehavior(QAbstractItemView::SelectRows);
    found_->setSelectionMode(QAbstractItemView::SingleSelection);
    found_->verticalHeader()->setVisible(false);
    found_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    found_->setMinimumHeight(fontMetrics().height() * 6);
    found_->hide();
    connect(found_, &QTableWidget::cellDoubleClicked, this, [this](int r, int) { searchLike(r); });
    sl->addWidget(found_, 1);
    sl->addStretch(0);
    return w;
}

QString TextView::nearDupSummary() const { return dupSummary_ ? dupSummary_->text() : QString(); }
QString TextView::searchSummary() const { return searchSummary_ ? searchSummary_->text() : QString(); }

void TextView::setNearDupColumn(int datasetId, const std::string& column, double threshold) { nearDupColumns_[datasetId] = {column, threshold}; }

void TextView::loadNearDuplicates() {
    dupReady_ = false;
    const bool has = dataset_ && std::any_of(dataset_->columns.begin(), dataset_->columns.end(),
                                             [](const data::ColumnInfo& c) { return c.name == data::transform::kNearDupColumn; });
    dupTable_->setVisible(has);
    dupSummary_->setVisible(has);
    if (!has || !services_.jobs || !services_.database || !isVisible()) return;
    const auto it = nearDupColumns_.find(dataset_->id);
    const std::string column = it != nearDupColumns_.end() ? it->second.first : column_->currentText().toStdString();
    const double threshold = it != nearDupColumns_.end() ? it->second.second : 0;
    dupSummary_->setText(tr("Counting the groups…"));
    struct Group {
        int group;
        std::int64_t rows;
        std::string text;
    };
    auto out = std::make_shared<std::vector<Group>>();
    auto totals = std::make_shared<std::pair<std::int64_t, std::int64_t>>();
    const std::string g = data::quoteIdentifier(data::transform::kNearDupColumn), t = data::quoteIdentifier(column);
    services_.jobs->submit(
        tr("Near-duplicates of %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db = services_.database, relation = dataset_->relation, g, t, out, totals](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(std::string n, data::queryString(conn, "SELECT count(DISTINCT " + g + ") || ',' || count(" + g + ") FROM " + relation, ex));
            const auto comma = n.find(',');
            *totals = {std::stoll(n.substr(0, comma)), std::stoll(n.substr(comma + 1))};
            EDA_ASSIGN_OR_RETURN(data::QueryResult qr,
                                 data::execute(conn, "SELECT CAST(" + g + " AS BIGINT), count(*), CAST(mode(CAST(" + t + " AS VARCHAR)) AS VARCHAR) FROM " +
                                                         relation + " WHERE " + g + " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT 20",
                                               ex));
            for (;;) {
                EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
                if (!c.valid()) break;
                auto* gs = static_cast<std::int64_t*>(duckdb_vector_get_data(c.vector(0)));
                auto* ns = static_cast<std::int64_t*>(duckdb_vector_get_data(c.vector(1)));
                auto* ts = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(2)));
                std::uint64_t* valid = duckdb_vector_get_validity(c.vector(2));
                for (std::uint64_t r = 0; r < c.size(); ++r) {
                    std::string text;
                    if (!valid || duckdb_validity_row_is_valid(valid, r)) text.assign(duckdb_string_t_data(&ts[r]), duckdb_string_t_length(ts[r]));
                    out->push_back({int(gs[r]), ns[r], std::move(text)});
                }
            }
            return Status::ok();
        },
        [self = QPointer<TextView>(this), generation = generation_, out, totals, threshold](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            if (snap.state != JobState::Completed) {
                self->dupSummary_->setText(tr("The groups could not be counted: %1").arg(reason(snap.error)));
                return;
            }
            const QString at = threshold > 0 ? tr(" (similarity at least %1)").arg(QLocale().toString(threshold, 'f', 2)) : QString();
            self->dupSummary_->setText(totals->first == 0 ? tr("No near-duplicates%1.").arg(at)
                                                          : tr("%1 groups of near-duplicates, %2 rows%3. Click a group to select its rows.")
                                                                .arg(number(std::uint64_t(totals->first)), number(std::uint64_t(totals->second)), at));
            self->dupTable_->setRowCount(int(out->size()));
            for (int r = 0; r < int(out->size()); ++r) {
                const auto& x = (*out)[std::size_t(r)];
                auto* g = new QTableWidgetItem(QString::number(x.group));
                g->setData(Qt::UserRole, x.group);
                self->dupTable_->setItem(r, 0, g);
                self->dupTable_->setItem(r, 1, new QTableWidgetItem(number(std::uint64_t(x.rows))));
                auto* text = new QTableWidgetItem(qs(x.text));
                text->setToolTip(text->text());
                self->dupTable_->setItem(r, 2, text);
            }
            self->dupReady_ = true;
        });
}

void TextView::selectNearDupGroup(int row) {
    const QTableWidgetItem* it = dupTable_ ? dupTable_->item(row, 0) : nullptr;
    if (!it || !selection_ || !dataset_) return;
    const double k = it->data(Qt::UserRole).toInt();
    selection_->setRanges(dataset_->id, {data::charts::Range{data::transform::kNearDupColumn, false, k, k}});
}

void TextView::searchLike(int row) {
    if (row < 0 || row >= int(foundRows_.size()) || !searchBtn_->isEnabled() || !dataset_) return;
    query_->setText(foundRows_[std::size_t(row)].text.left(200));
    searchSummary_->setText(tr("Searching…"));
    emit searchRequested(column_->currentText().toStdString(), foundRows_[std::size_t(row)].text, foundRows_[std::size_t(row)].id);
}

void TextView::setSearchResults(const QString& message, const std::vector<Found>& found) {
    foundRows_ = found;
    searchSummary_->setText(message);
    searchSummary_->show();
    found_->setRowCount(int(found.size()));
    for (int r = 0; r < int(found.size()); ++r) {
        auto* score = new QTableWidgetItem(QLocale().toString(found[std::size_t(r)].score, 'f', 2));
        score->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        found_->setItem(r, 0, score);
        auto* text = new QTableWidgetItem(found[std::size_t(r)].text);
        text->setToolTip(found[std::size_t(r)].text);
        found_->setItem(r, 1, text);
    }
    found_->setVisible(!found.empty());
}

void TextView::runPreview() {
    if (!services_.jobs || !services_.database || !dataset_) return;
    running_ = true;
    auto out = std::make_shared<data::transform::TextExtractPreview>();
    job_ = services_.jobs->submit(
        tr("Preview of a pattern in %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db = services_.database, base = *dataset_, spec = patternSpec(), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, data::transform::previewTextExtract(conn, spec, base, ex));
            return Status::ok();
        },
        [self = QPointer<TextView>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->clear();
                self->problem_->setText(reason(snap.error));
                self->problem_->setVisible(true);
                return;
            }
            const auto& p = *out;
            self->summary_->setText(tr("Found in %1 of %2 texts.").arg(number(p.matched), number(p.texts)));
            self->preview_->setRowCount(int(p.rows.size()));
            for (int r = 0; r < int(p.rows.size()); ++r) {
                auto* text = new QTableWidgetItem(qs(p.rows[std::size_t(r)].first));
                text->setToolTip(text->text());
                self->preview_->setItem(r, 0, text);
                self->preview_->setItem(r, 1, new QTableWidgetItem(p.rows[std::size_t(r)].second.empty() ? tr("(none)") : qs(p.rows[std::size_t(r)].second)));
            }
            self->ready_ = true;
            self->addPattern_->setEnabled(p.matched > 0);
            self->addPattern_->setToolTip(p.matched > 0 ? tr("Adds the new column (a new dataset version)") : tr("The pattern matches no text"));
        });
}

}  // namespace eda::ui
