#include "ui/CompareDialog.h"

#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QStyle>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimeZone>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <tuple>

#include "analytics/StatEngine.h"
#include "assistant/Assistant.h"
#include "core/SafeText.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/SaveFile.h"
#include "ui/theme/PlotStyle.h"
#include "workers/ModelCompare.h"

namespace eda::ui {
namespace dr = analytics::drift;

namespace {

constexpr int kHistRole = Qt::UserRole + 1;  // QVariantList: a0, b0, a1, b1, ...
constexpr int kHistColumn = 2;
constexpr int kMaxSliceValues = 50;
constexpr const char* kTimeFormat = "yyyy-MM-dd HH:mm:ss";

QString qs(const std::string& s) { return QString::fromStdString(s); }
// 3 significant digits; whole numbers from 1,000 to 10 million without exponents (as the Statistics tab).
QString g3(double v) {
    if (std::isnan(v)) return {};
    return std::abs(v) >= 1000 && std::abs(v) < 1e7 ? QLocale().toString(v, 'f', 0) : QLocale().toString(v, 'g', 3);
}
QString pct(double v) { return std::isnan(v) ? QStringLiteral("—") : QLocale().toString(v * 100, 'f', 1) + QLatin1Char('%'); }
QString pText(double p) { return std::isnan(p) ? QString() : qs(analytics::stats::formatP(p)); }
void put(QJsonObject& o, const char* key, double v) {
    if (!std::isnan(v)) o.insert(QLatin1String(key), v);
}
QJsonArray strings(const std::vector<std::string>& v) {
    QJsonArray a;
    for (const auto& s : v) a.append(qs(s));
    return a;
}

QString verdictText(const std::string& v) {
    if (v == "changed") return CompareDialog::tr("Changed");
    if (v == "drift") return CompareDialog::tr("Drift");
    if (v == "moderate") return CompareDialog::tr("Moderate");
    if (v == "stable") return CompareDialog::tr("Stable");
    return {};
}

bool isTimeType(const std::string& t) { return t == "DATE" || t.rfind("TIMESTAMP", 0) == 0; }
// Columns with few values to slice by: text, true/false and whole numbers.
bool isValueType(const std::string& t) { return t == "VARCHAR" || t == "BOOLEAN" || t.find("INT") != std::string::npos; }

// Two overlaid histograms (A outlined, B filled), colours from the plot style.
class HistogramDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override {
        QStyledItemDelegate::paint(p, opt, index);
        const QVariantList v = index.data(kHistRole).toList();
        if (v.size() < 2) return;
        const int bins = int(v.size() / 2);
        double top = 0;
        for (const auto& x : v) top = std::max(top, x.toDouble());
        if (!(top > 0)) return;
        const auto look = plotstyle::Styles::instance().currentLook();
        const QRectF r = QRectF(opt.rect).adjusted(4, 3, -4, -3);
        const double w = r.width() / bins;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        QColor fill = look.series(1);
        fill.setAlphaF(0.55f);
        for (int i = 0; i < bins; ++i) {
            const double hb = v[2 * i + 1].toDouble() / top * r.height();
            p->fillRect(QRectF(r.left() + i * w, r.bottom() - hb, w, hb), fill);
        }
        p->setPen(QPen(look.series(0), 1.5));
        p->setBrush(Qt::NoBrush);
        for (int i = 0; i < bins; ++i) {
            const double ha = v[2 * i].toDouble() / top * r.height();
            p->drawRect(QRectF(r.left() + i * w, r.bottom() - ha, w, ha));
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& index) const override {
        return QStyledItemDelegate::sizeHint(opt, index).expandedTo(QSize(120, 28));
    }
};

// A muted line directly under a button that cannot work, saying why (keyboard and screen readers reach it).
QLabel* lockedLine(QWidget* parent, const QString& accessibleName) {
    auto* l = new QLabel(parent);
    l->setObjectName("muted");
    l->setAccessibleName(accessibleName);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    l->setFocusPolicy(Qt::StrongFocus);  // after the flags, which reset it
    l->hide();
    return l;
}

}  // namespace

QJsonObject comparisonJson(const dr::DriftResult& r, const std::string& datasetA, const std::string& datasetB, const dr::Adversarial* adversarial,
                           const std::string& explanation) {
    QJsonObject o{{"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                  {"dataset_a", qs(datasetA)},
                  {"dataset_b", qs(datasetB)},
                  {"rows_a", r.rowsA},
                  {"rows_b", r.rowsB}};
    QJsonArray warnings;
    for (const auto& w : r.warnings) warnings.append(qs(w));
    o.insert("warnings", warnings);
    QJsonArray cols;
    for (const auto& d : r.columns) {
        QJsonObject c{{"column", qs(d.column)}, {"type_a", qs(d.typeA)}, {"type_b", qs(d.typeB)}, {"kind", qs(d.kind)},
                      {"change", qs(d.change)}, {"test", qs(d.test)}, {"statistic_name", qs(d.statName)}, {"psi_level", qs(d.psiLevel)},
                      {"effect_name", qs(d.effectName)}, {"effect_size", qs(d.effectSize)}, {"note", qs(d.note)},
                      {"verdict", qs(d.verdict)}, {"reason", qs(d.reason)}};
        put(c, "missing_a", d.missingA);
        put(c, "missing_b", d.missingB);
        put(c, "statistic", d.statistic);
        put(c, "df", d.df);
        put(c, "p", d.p);
        put(c, "psi", d.psi);
        put(c, "mean_a", d.meanA);
        put(c, "mean_b", d.meanB);
        put(c, "median_a", d.medianA);
        put(c, "median_b", d.medianB);
        put(c, "effect", d.effect);
        put(c, "hist_lo", d.histLo);
        put(c, "hist_hi", d.histHi);
        if (d.kind == "category" && d.note.empty()) {
            c.insert("new_categories", strings(d.newLevels));
            c.insert("missing_categories", strings(d.goneLevels));
            c.insert("new_category_count", d.newLevelCount);
            c.insert("missing_category_count", d.goneLevelCount);
            c.insert("new_share_b", d.newShareB);
            c.insert("missing_share_a", d.goneShareA);
        }
        QJsonArray h;
        for (const auto& s : d.histogram) h.append(QJsonObject{{"label", qs(s.label)}, {"a", s.a}, {"b", s.b}});
        c.insert("histogram", h);
        cols.append(c);
    }
    o.insert("columns", cols);
    if (adversarial && !std::isnan(adversarial->auc)) {
        QJsonArray sep;
        for (const auto& [col, auc] : adversarial->separating) sep.append(QJsonObject{{"column", qs(col)}, {"auc", auc}});
        o.insert("adversarial", QJsonObject{{"auc", adversarial->auc},
                                            {"verdict", qs(adversarial->verdict)},
                                            {"model", qs(adversarial->model)},
                                            {"rows", double(adversarial->rows)},
                                            {"folds", adversarial->folds},
                                            {"separating", sep}});
    }
    if (!explanation.empty()) o.insert("explanation", qs(explanation));
    return o;
}

CompareDialog::CompareDialog(Services services, const std::optional<data::DatasetInfo>& current, QWidget* parent)
    : QDialog(parent), services_(std::move(services)) {
    if (services_.catalog) datasets_ = services_.catalog->list();
    setWindowTitle(tr("Compare datasets"));
    setObjectName("compareDialog");
    resize(1000, 720);
    auto* lay = new QVBoxLayout(this);
    // next track N5: two short lines; the tests and thresholds are in the column headers' tooltips and the Help page
    auto* intro = new QLabel(tr("Compares every column of two datasets, two versions of one, or two slices of one dataset, most drift first. "
                                "Select a column for its verdict card; Help > Compare datasets and find drift explains each measure."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    auto* top = new QFormLayout;
    mode_ = new QComboBox(this);
    mode_->setObjectName("compare.mode");
    mode_->addItem(tr("Two datasets or versions"));
    mode_->addItem(tr("Two slices of one dataset"));
    top->addRow(tr("Compare"), mode_);
    lay->addLayout(top);

    datasetsPage_ = new QWidget(this);
    auto* form = new QFormLayout(datasetsPage_);
    form->setContentsMargins(0, 0, 0, 0);
    a_ = new QComboBox(datasetsPage_);
    a_->setObjectName("compare.a");
    b_ = new QComboBox(datasetsPage_);
    b_->setObjectName("compare.b");
    slicesPage_ = new QWidget(this);
    auto* sform = new QFormLayout(slicesPage_);
    sform->setContentsMargins(0, 0, 0, 0);
    sliceDataset_ = new QComboBox(slicesPage_);
    sliceDataset_->setObjectName("compare.sliceDataset");
    for (const auto& d : datasets_) {
        const QString label = tr("%1 (%2 rows)").arg(qs(d.name), QLocale().toString(qulonglong(d.rowCount)));
        a_->addItem(label, d.id);
        b_->addItem(label, d.id);
        sliceDataset_->addItem(label, d.id);
    }
    int ia = current ? a_->findData(current->id) : 0;
    if (ia < 0) ia = 0;
    a_->setCurrentIndex(ia);
    b_->setCurrentIndex(ia == 0 && b_->count() > 1 ? 1 : 0);
    sliceDataset_->setCurrentIndex(ia);
    form->addRow(tr("Reference (before)"), a_);
    form->addRow(tr("Compare with (after)"), b_);
    sliceColumn_ = new QComboBox(slicesPage_);
    sliceColumn_->setObjectName("compare.sliceColumn");
    sliceColumn_->setToolTip(tr("A time column splits the rows at a time; another column compares the rows of two of its values"));
    sliceAt_ = new QDateTimeEdit(slicesPage_);
    sliceAt_->setObjectName("compare.sliceAt");
    sliceAt_->setDisplayFormat(QString::fromLatin1(kTimeFormat));
    sliceAt_->setCalendarPopup(true);
    sliceAt_->setTimeZone(QTimeZone::UTC);
    valueA_ = new QComboBox(slicesPage_);
    valueA_->setObjectName("compare.valueA");
    valueA_->setEditable(true);
    valueB_ = new QComboBox(slicesPage_);
    valueB_->setObjectName("compare.valueB");
    valueB_->setEditable(true);
    sform->addRow(tr("Dataset"), sliceDataset_);
    sform->addRow(tr("Slice by"), sliceColumn_);
    atLabel_ = new QLabel(tr("Before / from"), slicesPage_);
    sform->addRow(atLabel_, sliceAt_);
    valueALabel_ = new QLabel(tr("Reference value"), slicesPage_);
    sform->addRow(valueALabel_, valueA_);
    valueBLabel_ = new QLabel(tr("Compare with value"), slicesPage_);
    sform->addRow(valueBLabel_, valueB_);
    lay->addWidget(datasetsPage_);
    lay->addWidget(slicesPage_);

    auto* row = new QHBoxLayout;
    run_ = new QPushButton(tr("Compare"), this);
    run_->setObjectName("compare.run");
    run_->setDefault(true);
    row->addWidget(run_);
    status_ = new QLabel(this);
    status_->setObjectName("compare.status");
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    row->addWidget(status_, 1);
    lay->addLayout(row);
    table_ = new QTableWidget(0, 10, this);
    table_->setObjectName("compare.table");
    table_->setHorizontalHeaderLabels({tr("Column"), tr("Verdict"), tr("Distribution"), tr("Change"), tr("Missing"), tr("Test"), tr("p"), tr("PSI"),
                                       tr("Mean / median"), tr("Effect size")});
    table_->horizontalHeaderItem(1)->setToolTip(tr("Drift: PSI ≥ 0.25, missing values moved by ≥ 10 points or new categories in ≥ 5 % of the "
                                                   "rows. Moderate: PSI ≥ 0.1, missing values moved by ≥ 2 points, any new or missing "
                                                   "category, or a medium effect size"));
    table_->horizontalHeaderItem(5)->setToolTip(tr("Kolmogorov-Smirnov (D) for numbers, chi-square for categories"));
    table_->horizontalHeaderItem(7)->setToolTip(tr("Population stability index: below 0.1 stable, 0.1 to 0.25 moderate, 0.25 or more large"));
    table_->horizontalHeaderItem(kHistColumn)->setToolTip(tr("Outline: reference (before); filled: compared (after); share of values per bin"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->verticalHeader()->hide();
    table_->setWordWrap(false);  // a cut cell ends in "…" and shows its whole text as a tooltip (fitColumns)
    table_->horizontalHeader()->setTextElideMode(Qt::ElideRight);
    table_->setItemDelegateForColumn(kHistColumn, new HistogramDelegate(table_));
    // The table and the panel under it share the height; the user can move the split, the panel scrolls.
    auto* split = new QSplitter(Qt::Vertical, this);
    split->setObjectName("compare.split");
    split->setChildrenCollapsible(false);
    split->addWidget(table_);
    auto* lower = new QWidget(this);
    auto* lowerLay = new QVBoxLayout(lower);
    lowerLay->setContentsMargins(0, 0, 0, 0);

    // The verdict card of the selected column.
    card_ = new QFrame(this);
    card_->setObjectName("card");
    auto* cardLay = new QVBoxLayout(card_);
    cardTitle_ = new QLabel(card_);
    cardTitle_->setObjectName("cardTitle");
    cardTitle_->setTextFormat(Qt::PlainText);
    cardBody_ = new QLabel(card_);
    cardBody_->setObjectName("compare.card");
    cardBody_->setAccessibleName(tr("Verdict card of the selected column"));
    cardBody_->setWordWrap(true);
    cardBody_->setTextFormat(Qt::PlainText);
    cardBody_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    cardLay->addWidget(cardTitle_);
    cardLay->addWidget(cardBody_);
    card_->hide();
    // the card on the left; the two actions in a column on the right, so they stay in view (next track N5)
    auto* cardRow = new QHBoxLayout;
    cardRow->addWidget(card_, 1, Qt::AlignTop);
    lowerLay->addLayout(cardRow);

    // Adversarial validation and Explain; a locked one says why directly under it.
    auto* side = new QVBoxLayout;
    adversarialButton_ = new QPushButton(tr("Can a model tell them apart?"), this);
    adversarialButton_->setObjectName("compare.adversarial");
    adversarialButton_->setAutoDefault(false);
    explain_ = new QPushButton(tr("Explain"), this);
    explain_->setObjectName("compare.explain");
    explain_->setAutoDefault(false);
    adversarialLocked_ = lockedLine(this, tr("Why Can a model tell them apart is locked"));
    explainLocked_ = lockedLine(this, tr("Why Explain is locked"));
    for (QWidget* w : std::initializer_list<QWidget*>{adversarialButton_, adversarialLocked_, explain_, explainLocked_}) {
        w->setMaximumWidth(fontMetrics().averageCharWidth() * 46);
        side->addWidget(w, 0, Qt::AlignLeft);
    }
    for (QLabel* l : {adversarialLocked_, explainLocked_}) l->setMinimumWidth(fontMetrics().averageCharWidth() * 40);  // wrapped labels ask for little
    side->addStretch(1);
    cardRow->addLayout(side);
    insight_ = new QLabel(this);
    insight_->setObjectName("compare.adversarialResult");
    insight_->setWordWrap(true);
    insight_->setTextFormat(Qt::PlainText);
    insight_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    insight_->hide();
    lowerLay->addWidget(insight_);
    explanation_ = new QLabel(this);
    explanation_->setObjectName("compare.explanation");
    explanation_->setWordWrap(true);
    explanation_->setTextFormat(Qt::PlainText);
    explanation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    explanation_->hide();
    lowerLay->addWidget(explanation_);
    lowerLay->addStretch(1);
    auto* lowerScroll = new QScrollArea(this);
    lowerScroll->setWidget(lower);
    lowerScroll->setWidgetResizable(true);
    lowerScroll->setFrameShape(QFrame::NoFrame);
    lowerScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    split->addWidget(lowerScroll);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    // The card's first lines and the buttons stay in view; the table gets the rest.
    lowerScroll->setMinimumHeight(fontMetrics().lineSpacing() * 9);
    lay->addWidget(split, 1);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Close, this);
    save_ = box->addButton(tr("Save in project"), QDialogButtonBox::ActionRole);
    save_->setObjectName("compare.save");
    save_->setToolTip(tr("Keep this comparison in the project; the report shows it"));
    export_ = box->addButton(tr("Export CSV…"), QDialogButtonBox::ActionRole);
    export_->setObjectName("compare.export");
    exportJson_ = box->addButton(tr("Export JSON…"), QDialogButtonBox::ActionRole);
    exportJson_->setObjectName("compare.exportJson");
    exportJson_->setToolTip(tr("Every column with its verdict, the model test and the explanation, as JSON"));
    lay->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(run_, &QPushButton::clicked, this, &CompareDialog::run);
    connect(mode_, &QComboBox::currentIndexChanged, this, &CompareDialog::modeChanged);
    connect(a_, &QComboBox::currentIndexChanged, this, &CompareDialog::choicesChanged);
    connect(b_, &QComboBox::currentIndexChanged, this, &CompareDialog::choicesChanged);
    connect(sliceDataset_, &QComboBox::currentIndexChanged, this, &CompareDialog::sliceDatasetChanged);
    connect(sliceColumn_, &QComboBox::currentIndexChanged, this, &CompareDialog::sliceColumnChanged);
    connect(sliceAt_, &QDateTimeEdit::dateTimeChanged, this, &CompareDialog::choicesChanged);
    connect(valueA_, &QComboBox::currentTextChanged, this, &CompareDialog::choicesChanged);
    connect(valueB_, &QComboBox::currentTextChanged, this, &CompareDialog::choicesChanged);
    connect(table_, &QTableWidget::currentCellChanged, this, [this](int r) { showCard(r); });
    connect(adversarialButton_, &QPushButton::clicked, this, &CompareDialog::runAdversarial);
    connect(explain_, &QPushButton::clicked, this, &CompareDialog::explain);
    connect(save_, &QPushButton::clicked, this, [this] {
        emit saveRequested(resultJson());
        save_->setEnabled(false);
        status_->setText(tr("Saved in the project."));
    });
    connect(export_, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export comparison"), tr("comparison.csv"), tr("CSV files (*.csv)"));
        if (!path.isEmpty()) exportCsv(path);
    });
    connect(exportJson_, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export comparison"), tr("comparison.json"), tr("JSON files (*.json)"));
        if (!path.isEmpty()) exportJson(path);
    });
    // Two datasets when there are two, otherwise slices of the one there is.
    mode_->setCurrentIndex(datasets_.size() < 2 ? 1 : 0);
    modeChanged();
}

CompareDialog::~CompareDialog() {
    if (!services_.jobs) return;
    for (JobId j : {job_, sliceJob_, sideJob_})
        if (j != JobId{}) services_.jobs->cancel(j);
}

const data::DatasetInfo* CompareDialog::byId(int id) const {
    for (const auto& d : datasets_)
        if (d.id == id) return &d;
    return nullptr;
}

const data::DatasetInfo* CompareDialog::chosen(const QComboBox* box) const { return byId(box->currentData().toInt()); }

bool CompareDialog::slices() const { return mode_->currentIndex() == 1; }

void CompareDialog::setDatasets(int idA, int idB) {
    mode_->setCurrentIndex(0);
    a_->setCurrentIndex(a_->findData(idA));
    b_->setCurrentIndex(b_->findData(idB));
}

void CompareDialog::setSlices(int datasetId, const QString& column) {
    mode_->setCurrentIndex(1);
    sliceDataset_->setCurrentIndex(sliceDataset_->findData(datasetId));
    sliceColumn_->setCurrentIndex(sliceColumn_->findData(column));
}

bool CompareDialog::sliceReady() const { return sliceLoaded_; }

void CompareDialog::setSplitTime(const QDateTime& at) { sliceAt_->setDateTime(at); }

void CompareDialog::setSliceValues(const QString& a, const QString& b) {
    valueA_->setCurrentText(a);
    valueB_->setCurrentText(b);
}

void CompareDialog::modeChanged() {
    datasetsPage_->setVisible(!slices());
    slicesPage_->setVisible(slices());
    if (slices() && sliceColumn_->count() == 0) sliceDatasetChanged();
    choicesChanged();
}

void CompareDialog::sliceDatasetChanged() {
    const QSignalBlocker block(sliceColumn_);
    sliceColumn_->clear();
    if (const auto* d = chosen(sliceDataset_))
        for (const auto& c : d->columns)
            if (isTimeType(c.type) || isValueType(c.type)) sliceColumn_->addItem(qs(c.name), qs(c.name));
    sliceColumnChanged();
}

// The time range or the most frequent values of the slice column, in a job.
void CompareDialog::sliceColumnChanged() {
    sliceLoaded_ = false;
    const int generation = ++sliceGeneration_;
    if (services_.jobs && sliceJob_ != JobId{}) services_.jobs->cancel(sliceJob_);
    sliceJob_ = {};
    const auto* d = chosen(sliceDataset_);
    const std::string column = sliceColumn_->currentData().toString().toStdString();
    std::string type;
    if (d)
        for (const auto& c : d->columns)
            if (c.name == column) type = c.type;
    const bool time = isTimeType(type);
    sliceTime_ = time;
    atLabel_->setVisible(time);
    sliceAt_->setVisible(time);
    for (QWidget* w : std::initializer_list<QWidget*>{valueALabel_, valueA_, valueBLabel_, valueB_}) w->setVisible(!time && !column.empty());
    choicesChanged();
    if (!d || column.empty() || !services_.jobs || !services_.database) return;
    const std::string c = data::quoteIdentifier(column);
    const std::string sql =
        time ? "SELECT concat_ws('|', strftime(min(x), '%Y-%m-%d %H:%M:%S'), strftime(max(x), '%Y-%m-%d %H:%M:%S'), "
               "strftime(min(x) + (max(x) - min(x)) / 2, '%Y-%m-%d %H:%M:%S')) FROM (SELECT CAST(" + c + " AS TIMESTAMP) AS x FROM " +
                   d->relation + ")"
             : "SELECT coalesce(string_agg(v, chr(31) ORDER BY n DESC, v), '') FROM (SELECT CAST(" + c + " AS VARCHAR) AS v, count(*) AS n FROM " +
                   d->relation + " WHERE " + c + " IS NOT NULL GROUP BY v ORDER BY n DESC, v LIMIT " + std::to_string(kMaxSliceValues) + ")";
    auto out = std::make_shared<std::string>();
    sliceJob_ = services_.jobs->submit(
        tr("Read the values of %1").arg(qs(column)), JobLane::Interactive,
        [db = services_.database, sql, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, data::queryString(conn, sql, ex));
            return Status::ok();
        },
        [self = QPointer<CompareDialog>(this), generation, time, out](const JobSnapshot& snap) {
            if (!self || self->sliceGeneration_ != generation) return;
            self->sliceJob_ = {};
            if (snap.state != JobState::Completed) {
                if (snap.state != JobState::Cancelled) self->status_->setText(tr("Could not read the column: %1").arg(qs(snap.error)));
                return;
            }
            const QString text = qs(*out);
            if (time) {
                const QStringList p = text.split(QLatin1Char('|'));
                const auto at = [&](int i) {
                    QDateTime t = QDateTime::fromString(p.value(i), QString::fromLatin1(kTimeFormat));
                    t.setTimeZone(QTimeZone::UTC);
                    return t;
                };
                if (p.size() == 3 && at(0).isValid()) {
                    const QSignalBlocker block(self->sliceAt_);
                    self->sliceAt_->setDateTimeRange(at(0), at(1));
                    self->sliceAt_->setDateTime(at(2));
                }
            } else {
                const QStringList values = text.isEmpty() ? QStringList() : text.split(QChar(31));
                const QSignalBlocker ba(self->valueA_), bb(self->valueB_);
                self->valueA_->clear();
                self->valueB_->clear();
                self->valueA_->addItems(values);
                self->valueB_->addItems(values);
                self->valueA_->setCurrentIndex(values.isEmpty() ? -1 : 0);
                self->valueB_->setCurrentIndex(values.size() > 1 ? 1 : -1);
            }
            self->sliceLoaded_ = true;
            self->choicesChanged();
        });
}

void CompareDialog::choicesChanged() {
    ++generation_;  // a running comparison of the old choice is ignored
    result_.reset();
    adversarial_.reset();
    explanationText_.clear();
    table_->setRowCount(0);
    card_->hide();
    insight_->hide();
    explanation_->hide();
    QString problem;
    bool ok = false;
    if (!slices()) {
        const bool same = a_->currentData() == b_->currentData();
        ok = !same && chosen(a_) && chosen(b_);
        if (same) problem = datasets_.size() < 2 ? tr("Import a second dataset, or compare two slices of this one.") : tr("Choose two different datasets.");
    } else if (sliceColumn_->count() == 0) {
        problem = tr("This dataset has no time column and no column with few values to slice by.");
    } else if (sliceTime_) {
        ok = sliceLoaded_ && sliceAt_->dateTime().isValid();
    } else {
        const bool same = valueA_->currentText() == valueB_->currentText();
        ok = sliceLoaded_ && !valueA_->currentText().isEmpty() && !valueB_->currentText().isEmpty() && !same;
        if (sliceLoaded_ && same) problem = tr("Choose two different values.");
    }
    run_->setEnabled(ok && job_ == JobId{});
    status_->setText(problem);
    refreshActions();
}

void CompareDialog::refreshActions() {
    const bool have = result_.has_value();
    save_->setEnabled(have);
    export_->setEnabled(have);
    exportJson_->setEnabled(have);
    const std::string advWhy = services_.modelCompareRunner ? std::string() : workers::modelCompareUnavailableReason(services_.worker);
    const std::string explainWhy = services_.assistant ? std::string()
                                                       : services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                                                  : services_.assistantLockedReason;
    const auto lock = [&](QPushButton* b, QLabel* line, const std::string& why, const QString& name, const QString& tip) {
        if (!why.empty()) {
            b->setEnabled(false);
            icons::set(b, QStringLiteral("lock"));
            b->setToolTip(tr("Locked: %1").arg(qs(why)));
            b->setAccessibleDescription(tr("Locked: %1").arg(qs(why)));
            line->setText(tr("%1 is locked: %2").arg(name, qs(why)));
            line->show();
            return;
        }
        line->hide();
        b->setIcon(QIcon());
        b->setToolTip(tip);
        b->setAccessibleDescription(QString());
        b->setEnabled(have && !sideRunning_);
    };
    lock(adversarialButton_, adversarialLocked_, advWhy, tr("Can a model tell them apart?"),
         tr("Trains models to tell the rows of the two apart (at most 25,000 of each). An AUC of 0.5 means they look alike; the columns "
            "that separate them most are named."));
    lock(explain_, explainLocked_, explainWhy, tr("Explain"),
         tr("A plain-language summary from the Assistant, using only the numbers of this comparison"));
}

QJsonObject CompareDialog::resultJson() const {
    return result_ ? comparisonJson(*result_, nameA_, nameB_, adversarial_ ? &*adversarial_ : nullptr, explanationText_) : QJsonObject{};
}

void CompareDialog::run() {
    if (!services_.jobs || !services_.database) return;
    std::string relA, relB, nameA, nameB, sliceColumn;
    std::vector<data::ColumnInfo> colsA, colsB;
    if (!slices()) {
        const data::DatasetInfo* a = chosen(a_);
        const data::DatasetInfo* b = chosen(b_);
        if (!a || !b || a->id == b->id) return;
        relA = a->relation, relB = b->relation, nameA = a->name, nameB = b->name;
        colsA = a->columns, colsB = b->columns;
    } else {
        const data::DatasetInfo* d = chosen(sliceDataset_);
        if (!d || !run_->isEnabled()) return;
        sliceColumn = sliceColumn_->currentData().toString().toStdString();
        dr::Slice sa, sb;
        if (sliceTime_) {
            const std::string at = sliceAt_->dateTime().toString(QString::fromLatin1(kTimeFormat)).toStdString();
            sa = sb = dr::timeSlice(sliceColumn, at);
            nameA = d->name + " before " + at;
            nameB = d->name + " from " + at;
        } else {
            sa = dr::valueSlice(sliceColumn, valueA_->currentText().toStdString());
            sb = dr::valueSlice(sliceColumn, valueB_->currentText().toStdString());
            nameA = d->name + " where " + sliceColumn + " = " + sa.value;
            nameB = d->name + " where " + sliceColumn + " = " + sb.value;
        }
        std::tie(relA, relB) = dr::sliceRelations(d->relation, sa, sb);
        for (const auto& c : d->columns)
            if (c.name != sliceColumn) colsA.push_back(c);  // the slice column differs by construction
        colsB = colsA;
    }
    if (job_ != JobId{}) services_.jobs->cancel(job_);
    const int generation = ++generation_;
    result_.reset();
    adversarial_.reset();
    explanationText_.clear();
    run_->setEnabled(false);
    status_->setText(tr("Comparing…"));
    auto out = std::make_shared<dr::DriftResult>();
    job_ = services_.jobs->submit(
        tr("Compare %1 with %2").arg(qs(nameA), qs(nameB)), JobLane::Interactive,
        [db = services_.database, relA, relB, colsA, colsB, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, dr::compare(conn, relA, colsA, relB, colsB, ex));
            return Status::ok();
        },
        [self = QPointer<CompareDialog>(this), generation, out, nameA, nameB, relA, relB, sliceColumn](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->job_ = {};
            self->run_->setEnabled(true);
            if (snap.state != JobState::Completed) {
                self->status_->setText(snap.state == JobState::Cancelled ? tr("Cancelled.") : tr("Could not compare: %1").arg(qs(snap.error)));
                if (snap.state != JobState::Cancelled) emit self->compared(false);
                return;
            }
            self->nameA_ = nameA;
            self->nameB_ = nameB;
            self->relA_ = relA;
            self->relB_ = relB;
            self->sliceColumnName_ = sliceColumn;
            self->result_ = *out;
            self->showResult(*out);
            emit self->compared(true);
        });
}

void CompareDialog::showResult(const dr::DriftResult& r) {
    int changed = 0, drift = 0, moderate = 0;
    for (const auto& d : r.columns) {
        changed += d.verdict == "changed";
        drift += d.verdict == "drift";
        moderate += d.verdict == "moderate";
    }
    QString text = tr("%1 rows → %2 rows. Of %3 columns: %4 changed, %5 with drift, %6 moderate.")
                       .arg(QLocale().toString(r.rowsA, 'f', 0), QLocale().toString(r.rowsB, 'f', 0))
                       .arg(r.columns.size())
                       .arg(changed)
                       .arg(drift)
                       .arg(moderate);
    for (const auto& w : r.warnings) text += QLatin1Char(' ') + qs(w);
    status_->setText(text);
    table_->setRowCount(int(r.columns.size()));
    for (int i = 0; i < int(r.columns.size()); ++i) {
        const auto& d = r.columns[std::size_t(i)];
        QString change = qs(d.change);
        if (d.change == "only in A") change = tr("only before");
        if (d.change == "only in B") change = tr("only after");
        if (d.change == "type changed") change += QStringLiteral(": %1 → %2").arg(qs(d.typeA), qs(d.typeB));
        QString test = d.test.empty() ? qs(d.note) : qs(d.statName) + QStringLiteral(" = ") + g3(d.statistic);
        QString shift;
        if (d.kind == "numeric" && !std::isnan(d.meanA))
            shift = QStringLiteral("%1 → %2 / %3 → %4").arg(g3(d.meanA), g3(d.meanB), g3(d.medianA), g3(d.medianB));
        const QString effect = std::isnan(d.effect) ? QString() : QStringLiteral("%1 = %2 (%3)").arg(qs(d.effectName), g3(d.effect), qs(d.effectSize));
        const QString psi = std::isnan(d.psi) ? QString() : QStringLiteral("%1 (%2)").arg(g3(d.psi), qs(d.psiLevel));
        const QStringList cells{qs(d.column), verdictText(d.verdict), {}, change, pct(d.missingA) + QStringLiteral(" → ") + pct(d.missingB),
                                test, pText(d.p), psi, shift, effect};
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            if (c == 5 && !d.note.empty()) item->setToolTip(qs(d.note));
            if (c == 1) item->setToolTip(qs(d.reason));
            table_->setItem(i, c, item);
        }
        QVariantList h;
        QStringList tip;
        for (const auto& s : d.histogram) {
            h << s.a << s.b;
            tip << QStringLiteral("%1: %2 → %3").arg(qs(s.label), pct(s.a), pct(s.b));
        }
        table_->item(i, kHistColumn)->setData(kHistRole, h);
        table_->item(i, kHistColumn)->setToolTip(tip.join(QLatin1Char('\n')));
    }
    table_->resizeColumnsToContents();
    table_->setColumnWidth(kHistColumn, 140);
    fitColumns();
    table_->resizeRowsToContents();
    if (!r.columns.empty()) table_->setCurrentCell(0, 0);
    showCard(r.columns.empty() ? -1 : 0);
    refreshActions();
}

// N5 P3 (final night O2): at the default 1000 px the ten columns needed the horizontal scroll. The widest
// columns other than the histogram give way, down to 72 px each; a cut cell shows its whole text as a tooltip.
void CompareDialog::showEvent(QShowEvent* e) {
    QDialog::showEvent(e);
    QTimer::singleShot(0, this, [this] { fitColumns(); });  // after the layout has given the table its width
}

void CompareDialog::fitColumns() {
    // before the dialog shows, its own width less the margins and the vertical scroll bar
    // (room for a vertical scroll bar is kept, so rows added later do not bring the horizontal one back)
    int avail = table_->isVisible() ? table_->viewport()->width() - 2 : width() - 64;
    if (!table_->verticalScrollBar()->isVisible()) avail -= table_->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, table_);
    // one cap for every column but the histogram: the largest that fits (binary search), at least 72 px
    std::vector<int> natural(static_cast<std::size_t>(table_->columnCount()));
    int fixedWidth = 0, widest = 72;
    for (int c = 0; c < table_->columnCount(); ++c) {
        natural[std::size_t(c)] = table_->columnWidth(c);
        if (c == kHistColumn) fixedWidth += natural[std::size_t(c)];
        else widest = std::max(widest, natural[std::size_t(c)]);
    }
    const auto widthAt = [&](int cap) {
        int t = fixedWidth;
        for (int c = 0; c < table_->columnCount(); ++c)
            if (c != kHistColumn) t += std::min(natural[std::size_t(c)], cap);
        return t;
    };
    int lo = 72, hi = widest;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (widthAt(mid) <= avail) lo = mid;
        else hi = mid - 1;
    }
    for (int c = 0; c < table_->columnCount(); ++c)
        if (c != kHistColumn && natural[std::size_t(c)] > lo) table_->setColumnWidth(c, lo);
    const QFontMetrics fm(table_->font());
    for (int r = 0; r < table_->rowCount(); ++r)
        for (int c = 0; c < table_->columnCount(); ++c)
            if (QTableWidgetItem* it = table_->item(r, c); it && c != kHistColumn && it->toolTip().isEmpty() &&
                                                            fm.horizontalAdvance(it->text()) + 12 > table_->columnWidth(c))
                it->setToolTip(it->text());
}

void CompareDialog::showCard(int row) {
    if (!result_ || row < 0 || row >= int(result_->columns.size())) {
        card_->hide();
        return;
    }
    const auto& d = result_->columns[std::size_t(row)];
    cardTitle_->setText(tr("%1: %2").arg(qs(d.column), verdictText(d.verdict)));
    QStringList lines{qs(d.reason)};
    lines << tr("Missing values: %1 → %2").arg(pct(d.missingA), pct(d.missingB));
    if (!std::isnan(d.psi)) lines << tr("PSI: %1 (%2)").arg(g3(d.psi), qs(d.psiLevel));
    if (!d.test.empty()) lines << tr("Test: %1 = %2, %3").arg(qs(d.statName), g3(d.statistic), pText(d.p));
    if (d.kind == "numeric" && !std::isnan(d.meanA))
        lines << tr("Mean: %1 → %2; median: %3 → %4").arg(g3(d.meanA), g3(d.meanB), g3(d.medianA), g3(d.medianB));
    if (!std::isnan(d.effect)) lines << tr("Effect size: %1 = %2 (%3)").arg(qs(d.effectName), g3(d.effect), qs(d.effectSize));
    const auto names = [](const std::vector<std::string>& v, double n) {
        QStringList l;
        for (const auto& s : v) l << qs(s);
        return l.join(QStringLiteral(", ")) + (n > double(v.size()) ? QStringLiteral(", …") : QString());
    };
    if (d.newLevelCount > 0)
        lines << tr("New categories (%1, %2 of the rows after): %3").arg(g3(d.newLevelCount), pct(d.newShareB), names(d.newLevels, d.newLevelCount));
    if (d.goneLevelCount > 0)
        lines << tr("Missing categories (%1, %2 of the rows before): %3")
                     .arg(g3(d.goneLevelCount), pct(d.goneShareA), names(d.goneLevels, d.goneLevelCount));
    if (!d.note.empty()) lines << qs(d.note);
    cardBody_->setText(lines.join(QLatin1Char('\n')));
    card_->show();
}

QString CompareDialog::verdictCardText() const { return card_->isHidden() ? QString() : cardTitle_->text() + QLatin1Char('\n') + cardBody_->text(); }

void CompareDialog::runAdversarial() {
    if (!result_ || !services_.jobs || !services_.database || sideRunning_) return;
    std::error_code ec;
    std::filesystem::path root = services_.workspaceDir;
    if (root.empty()) root = std::filesystem::temp_directory_path(ec) / "eda-workbench";
    workers::CompareJob job;
    job.plan.target = "dataset (before or after)";
    job.plan.task = analytics::ModelTask::Classification;
    for (const auto k : analytics::kConfirmations) job.plan.confirmed.insert(k);  // fixed plan: rows of A against rows of B, random folds
    job.dataPath = root / workers::makeJobId("drift-data") / "data.parquet";
    sideRunning_ = true;
    refreshActions();
    insight_->setText(tr("Training models to tell the two apart. This can take a few minutes…"));
    insight_->show();
    auto out = std::make_shared<dr::Adversarial>();
    sideJob_ = services_.jobs->submit(
        tr("Can a model tell %1 and %2 apart?").arg(qs(nameA_), qs(nameB_)), JobLane::Background,
        [db = services_.database, drift = *result_, relA = relA_, relB = relB_, slice = sliceColumnName_, job, config = services_.worker,
         runner = services_.modelCompareRunner, out](JobContext& ctx) mutable -> Status {
            const auto run = [&]() -> Status {
                std::error_code dirError;
                std::filesystem::create_directories(job.dataPath.parent_path(), dirError);
                {
                    EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
                    data::ExecuteOptions ex;
                    ex.token = &ctx.token();
                    ex.stage = "Exporting the rows";
                    EDA_ASSIGN_OR_RETURN(auto inputs, dr::adversarialInputs(conn, relA, drift, slice, ex));
                    if (inputs.empty())
                        return Status(ErrorCode::InvalidArgument, "no column a model could use: only identifiers, dates or columns of one dataset");
                    for (const auto& i : inputs) job.inputs.push_back({i.column, i.number});
                    EDA_RETURN_IF_ERROR(data::executeStatement(conn, dr::adversarialCopySql(relA, relB, inputs, job.dataPath), ex));
                }
                EDA_ASSIGN_OR_RETURN(auto cmp, runner ? runner(job, &ctx.token()) : workers::runModelComparison(config, job, &ctx.token()));
                EDA_ASSIGN_OR_RETURN(*out, dr::summariseAdversarial(cmp));
                return Status::ok();
            };
            const Status st = run();
            std::error_code removeError;
            std::filesystem::remove_all(job.dataPath.parent_path(), removeError);  // our own folder, made above
            return st;
        },
        [self = QPointer<CompareDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->sideJob_ = {};
            self->sideRunning_ = false;
            const bool ok = snap.state == JobState::Completed;
            if (ok) {
                self->adversarial_ = *out;
                QStringList sep;
                for (const auto& [col, auc] : out->separating) sep << QStringLiteral("%1 (%2)").arg(qs(col), g3(auc));
                const QString auc = QLocale().toString(out->auc, 'f', 2);
                const QString rows = QLocale().toString(qulonglong(out->rows));
                QString text = out->verdict == "cannot tell apart"
                                   ? tr("A model cannot tell them apart: AUC %1 (0.5 = not at all) on %2 rows.").arg(auc, rows)
                                   : tr("A model tells them apart %1: AUC %2 (0.5 = not at all) on %3 rows.").arg(qs(out->verdict), auc, rows);
                if (!sep.isEmpty()) text += QLatin1Char(' ') + tr("Columns that separate them most (AUC of each alone): %1.").arg(sep.join(QStringLiteral(", ")));
                self->insight_->setText(text);
                self->save_->setEnabled(true);  // a saved comparison keeps the result
            } else {
                self->insight_->setText(snap.state == JobState::Cancelled ? tr("Cancelled.") : tr("Could not test with a model: %1").arg(qs(snap.error)));
            }
            self->refreshActions();
            if (snap.state != JobState::Cancelled) emit self->adversarialFinished(ok);
        });
}

void CompareDialog::explain() {
    if (!result_ || !services_.assistant || !services_.jobs || sideRunning_) return;
    const QJsonObject facts = assistant::driftFacts(*result_, adversarial_ ? &*adversarial_ : nullptr, nameA_, nameB_);
    sideRunning_ = true;
    refreshActions();
    explanation_->setText(tr("The Assistant is explaining the comparison…"));
    explanation_->show();
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    sideJob_ = services_.jobs->submit(
        tr("Explain the comparison"), JobLane::Background,
        [backend = services_.assistant, facts, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::explainDrift(*backend, facts, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self = QPointer<CompareDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->sideJob_ = {};
            self->sideRunning_ = false;
            const bool shown = snap.state == JobState::Completed && *out && (*out)->shown;
            if (shown) {
                self->explanationText_ = (*out)->text;
                self->explanation_->setText(tr("Assistant (every number checked against the comparison): %1").arg(qs((*out)->text)));
                self->save_->setEnabled(true);
            } else {
                self->explanation_->setText(snap.state == JobState::Completed ? tr("Could not explain this from the evidence.")
                                            : snap.state == JobState::Cancelled ? tr("Cancelled.")
                                                                                 : tr("Could not explain: %1").arg(qs(snap.error)));
            }
            self->refreshActions();
            if (snap.state != JobState::Cancelled) emit self->explained(shown);
        });
}

void CompareDialog::save(const QByteArray& bytes, const QString& path) {
    QPointer<CompareDialog> self(this);
    services_.jobs->submit(
        tr("Export comparison"), JobLane::Interactive, [bytes, path](JobContext&) -> Status { return saveFile(path, bytes); },
        [self, path](const JobSnapshot& snap) {
            if (!self) return;
            const bool ok = snap.state == JobState::Completed;
            emit self->exportFinished(ok, ok ? tr("Comparison exported to %1").arg(QDir::toNativeSeparators(path)) : qs(snap.error));
        });
}

void CompareDialog::exportCsv(const QString& path) {
    if (!result_ || !services_.jobs) return;
    auto n = [](double v) { return std::isnan(v) ? QString() : QString::number(v, 'g', 10); };
    auto f = [](const std::string& s) { return qs(csvText(s)); };
    QStringList lines{QStringLiteral("dataset_a,dataset_b,column,type_a,type_b,change,missing_a,missing_b,test,statistic_name,statistic,df,p,"
                                     "psi,psi_level,mean_a,mean_b,median_a,median_b,effect_name,effect,effect_size,note,verdict,reason")};
    for (const auto& d : result_->columns)
        lines << QStringList{f(nameA_), f(nameB_), f(d.column), f(d.typeA), f(d.typeB), f(d.change), n(d.missingA), n(d.missingB), f(d.test),
                             f(d.statName), n(d.statistic), n(d.df), n(d.p), n(d.psi), f(d.psiLevel), n(d.meanA), n(d.meanB), n(d.medianA),
                             n(d.medianB), f(d.effectName), n(d.effect), f(d.effectSize), f(d.note), f(d.verdict), f(d.reason)}
                     .join(QLatin1Char(','));
    // UTF-8 with a BOM so Excel shows χ² and Cramér
    save("\xEF\xBB\xBF" + lines.join(QStringLiteral("\r\n")).toUtf8() + "\r\n", path);
}

void CompareDialog::exportJson(const QString& path) {
    if (!result_ || !services_.jobs) return;
    save(QJsonDocument(resultJson()).toJson(QJsonDocument::Indented), path);
}

}  // namespace eda::ui
