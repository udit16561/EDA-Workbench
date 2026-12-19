#include "ui/StatisticsPage.h"
#include "core/SafeText.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QDateTime>
#include <QDir>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>

#include "assistant/Assistant.h"
#include "data/rules/Rules.h"
#include "ui/EmptyState.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/SaveFile.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace st = analytics::stats;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
// About four significant digits, without exponents between 0.001 and a million (df 17,410, not 1.741e+04).
QString num(double v) {
    if (std::isnan(v)) return QStringLiteral("—");
    const double a = std::abs(v);
    if (a != 0 && (a < 1e-3 || a >= 1e6)) return QString::number(v, 'g', 3);
    const int decimals = a == 0 || v == std::floor(v) ? 0 : std::max(0, 3 - int(std::floor(std::log10(a))));
    return QLocale().toString(v, 'f', decimals);
}
constexpr int kKindRole = Qt::UserRole + 1;

bool twoSample(const std::string& t) { return t == "welch_t" || t == "mann_whitney" || t == "z_prop_2"; }

// Q-Q plot: sample quantiles against standard normal quantiles, with the line through the
// quartiles (as R's qqline). Painted directly: at most 100 points.
class QQPlot : public QWidget {
public:
    QQPlot(std::vector<double> x, std::vector<double> y, QString yLabel, QWidget* parent)
        : QWidget(parent), x_(std::move(x)), y_(std::move(y)), yLabel_(std::move(yLabel)) {
        setObjectName("stats.qq");
        setMinimumHeight(220);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (x_.size() < 4) return;
        const auto& c = theme::colors(isDarkTheme());
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF area = QRectF(rect()).adjusted(48, 8, -8, -32);
        const auto [xlo, xhi] = std::minmax_element(x_.begin(), x_.end());
        const auto [ylo, yhi] = std::minmax_element(y_.begin(), y_.end());
        const double x0 = *xlo, x1 = *xhi, y0 = *ylo, y1 = *yhi > *ylo ? *yhi : *ylo + 1;
        auto map = [&](double x, double y) {
            return QPointF(area.left() + (x - x0) / (x1 - x0) * area.width(), area.bottom() - (y - y0) / (y1 - y0) * area.height());
        };
        p.setPen(c.border);
        p.drawRect(area);
        p.setPen(c.muted);
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 24), Qt::AlignCenter, QObject::tr("Normal quantiles"));
        p.drawText(QRectF(0, area.top(), 44, 16), Qt::AlignRight, num(y1));
        p.drawText(QRectF(0, area.bottom() - 16, 44, 16), Qt::AlignRight, num(y0));
        p.save();
        p.translate(12, area.center().y());
        p.rotate(-90);
        p.drawText(QRectF(-area.height() / 2, -10, area.height(), 20), Qt::AlignCenter, yLabel_);
        p.restore();
        const std::size_t i1 = x_.size() / 4, i3 = x_.size() * 3 / 4;
        const double slope = (y_[i3] - y_[i1]) / (x_[i3] - x_[i1]), icpt = y_[i1] - slope * x_[i1];
        p.setPen(QPen(c.muted, 1, Qt::DashLine));
        p.setClipRect(area);
        p.drawLine(map(x0, icpt + slope * x0), map(x1, icpt + slope * x1));
        p.setPen(Qt::NoPen);
        p.setBrush(theme::chartPalette(isDarkTheme())[0]);
        for (std::size_t i = 0; i < x_.size(); ++i) p.drawEllipse(map(x_[i], y_[i]), 3, 3);
    }

private:
    std::vector<double> x_, y_;
    QString yLabel_;
};

QJsonValue jnum(double v) { return std::isnan(v) || std::isinf(v) ? QJsonValue() : QJsonValue(v); }
double unnum(const QJsonValue& v) { return v.isDouble() ? v.toDouble() : std::nan(""); }

QString columnsText(const st::TestSpec& s) {
    QStringList parts;
    for (const auto& c : {s.value, s.value2, s.outcome}) if (!c.empty()) parts << qs(c);
    QString out = parts.join(QStringLiteral(" vs "));
    if (!s.group.empty()) out += QObject::tr(" by %1").arg(qs(s.group));
    if (s.levels.size() == 2) out += QStringLiteral(" (%1 vs %2)").arg(qs(s.levels[0]), qs(s.levels[1]));
    if (!s.success.empty()) out += QObject::tr(", success = %1").arg(qs(s.success));
    return out;
}

QJsonObject toJson(const st::TestSpec& s, const st::TestResult& r, const std::string& dataset) {
    QJsonArray checks, pairs, levels;
    for (const auto& c : r.checks) checks.append(QJsonObject{{"label", qs(c.label)}, {"ok", c.ok}, {"detail", qs(c.detail)}});
    for (const auto& p : r.pairs)
        pairs.append(QJsonObject{{"a", qs(p.a)}, {"b", qs(p.b)}, {"diff", jnum(p.diff)}, {"p", jnum(p.p)}, {"ci_low", jnum(p.ciLow)}, {"ci_high", jnum(p.ciHigh)}});
    for (const auto& l : s.levels) levels.append(qs(l));
    return QJsonObject{{"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                       {"dataset", qs(dataset)},
                       {"test", qs(r.test)},
                       {"title", qs(r.title)},
                       {"columns", columnsText(s)},
                       {"spec", QJsonObject{{"value", qs(s.value)}, {"value2", qs(s.value2)}, {"group", qs(s.group)}, {"levels", levels},
                                            {"outcome", qs(s.outcome)}, {"success", qs(s.success)}, {"p0", s.p0}, {"mu0", s.mu0},
                                            {"sigma", jnum(s.sigma)}, {"means", qs(s.means)}}},
                       {"data", qs(r.dataNote)},
                       {"n", r.n},
                       {"statistic_name", qs(r.statName)},
                       {"statistic", jnum(r.statistic)},
                       {"df", jnum(r.df)},
                       {"df2", jnum(r.df2)},
                       {"p", jnum(r.p)},
                       {"ci_of", qs(r.ciOf)},
                       {"ci_low", jnum(r.ciLow)},
                       {"ci_high", jnum(r.ciHigh)},
                       {"effect_name", qs(r.effectName)},
                       {"effect", jnum(r.effect)},
                       {"effect_size", qs(r.effectSize)},
                       {"sentence", qs(r.sentence)},
                       {"checks", checks},
                       {"pairs", pairs}};
}

QString warningsText(const QJsonObject& o) {
    QStringList w;
    for (const auto& c : o.value("checks").toArray())
        if (!c.toObject().value("ok").toBool()) w << c.toObject().value("label").toString() + ": " + c.toObject().value("detail").toString();
    return w.join(QStringLiteral("; "));
}

QString csvField(const QString& v) { return QString::fromStdString(csvText(v.toStdString())); }

QLabel* label(const QString& text, QWidget* parent, const char* name = nullptr) {
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    if (name) l->setObjectName(name);
    return l;
}

void clearLayout(QLayout* l) {
    while (QLayoutItem* it = l->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();  // deleteLater alone leaves it painted under the next card until the event loop runs
            w->deleteLater();
        }
        if (QLayout* sub = it->layout()) clearLayout(sub);
        delete it;
    }
}

}  // namespace

StatisticsPage::StatisticsPage(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    setObjectName("statisticsPage");
    auto* title = new QLabel(tr("Statistics"), this);
    title->setObjectName("pageTitle");
    empty_ = new EmptyState("sigma", tr("No data to test yet."), this);
    empty_->setObjectName("statsEmpty");
    empty_->setAction(tr("Try it with the customers sample"));  // v1.4 S6: the Statistics tile
    connect(empty_, &EmptyState::actionTriggered, this, &StatisticsPage::sampleRequested);

    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    l->addWidget(title);
    l->addWidget(empty_, 1);
    setDataset(std::nullopt);
}

// The tabs are built when the first dataset arrives: a theme switch repolishes every widget, and
// an empty Statistics page should cost nothing.
void StatisticsPage::build() {
    tabs_ = new QTabWidget(this);
    tabs_->setObjectName("statsTabs");
    tabs_->setDocumentMode(true);

    // ---- Describe ----
    auto* desc = new QWidget(tabs_);
    auto* dl = new QVBoxLayout(desc);
    auto* dbar = new QHBoxLayout;
    descGroup_ = new QComboBox(desc);
    descGroup_->setObjectName("stats.describe.group");
    descRun_ = new QPushButton(tr("Describe"), desc);
    descRun_->setObjectName("stats.describe.run");
    descRun_->setToolTip(tr("Count, mean, spread and quartiles of every numeric column"));
    connect(descRun_, &QPushButton::clicked, this, &StatisticsPage::runDescribe);
    dbar->addWidget(new QLabel(tr("Per group of"), desc));
    dbar->addWidget(descGroup_);
    dbar->addWidget(descRun_);
    dbar->addStretch(1);
    descNote_ = label(QString(), desc, "muted");
    descTable_ = new QTableWidget(desc);
    descTable_->setObjectName("stats.describe.table");
    descTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    descTable_->verticalHeader()->hide();
    dl->addLayout(dbar);
    dl->addWidget(descNote_);
    dl->addWidget(descTable_, 1);
    tabs_->addTab(desc, tr("Describe"));

    // ---- Test (advisor + result card) ----
    auto* split = new QSplitter(Qt::Horizontal, tabs_);
    auto* formHost = new QWidget(split);
    auto* fl = new QVBoxLayout(formHost);
    form_ = new QFormLayout;
    column_ = new QComboBox(formHost);
    column_->setObjectName("stats.column");
    other_ = new QComboBox(formHost);
    other_->setObjectName("stats.other");
    paired_ = new QCheckBox(tr("Paired: both columns measure the same rows"), formHost);
    paired_->setObjectName("stats.paired");
    test_ = new QComboBox(formHost);
    test_->setObjectName("stats.test");
    reason_ = label(QString(), formHost, "muted");
    reason_->setObjectName("stats.reason");
    groupsRow_ = new QWidget(formHost);
    auto* gl = new QHBoxLayout(groupsRow_);
    gl->setContentsMargins(0, 0, 0, 0);
    levelA_ = new QComboBox(groupsRow_);
    levelA_->setObjectName("stats.levelA");
    levelB_ = new QComboBox(groupsRow_);
    levelB_->setObjectName("stats.levelB");
    gl->addWidget(levelA_, 1);
    gl->addWidget(new QLabel(tr("vs"), groupsRow_));
    gl->addWidget(levelB_, 1);
    success_ = new QComboBox(formHost);
    success_->setObjectName("stats.success");
    p0_ = new QDoubleSpinBox(formHost);
    p0_->setObjectName("stats.p0");
    p0_->setRange(0.001, 0.999);
    p0_->setDecimals(3);
    p0_->setSingleStep(0.05);
    p0_->setValue(0.5);
    mu0_ = new QDoubleSpinBox(formHost);
    mu0_->setObjectName("stats.mu0");
    mu0_->setRange(-1e12, 1e12);
    mu0_->setDecimals(4);
    sigma_ = new QDoubleSpinBox(formHost);
    sigma_->setObjectName("stats.sigma");
    sigma_->setRange(0, 1e12);
    sigma_->setDecimals(4);
    sigma_->setSpecialValueText(tr("not set"));
    sigma_->setToolTip(tr("The true standard deviation, known from outside this data (a specification or a long history). "
                          "Without it, use a t-test."));
    form_->addRow(tr("Column"), column_);
    form_->addRow(tr("Compare with"), other_);
    form_->addRow(QString(), paired_);
    form_->addRow(tr("Test"), test_);
    form_->addRow(QString(), reason_);
    form_->addRow(tr("Groups"), groupsRow_);
    form_->addRow(tr("Counts as success"), success_);
    form_->addRow(tr("Reference proportion"), p0_);
    form_->addRow(tr("Reference mean"), mu0_);
    form_->addRow(tr("Known sigma"), sigma_);
    run_ = new QPushButton(tr("Run test"), formHost);
    run_->setObjectName("stats.run");
    run_->setProperty("primary", true);
    connect(run_, &QPushButton::clicked, this, &StatisticsPage::runTest);
    fl->addLayout(form_);
    fl->addWidget(run_, 0, Qt::AlignLeft);
    fl->addStretch(1);

    auto* scroll = new QScrollArea(split);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* cardFrame = new QFrame;
    cardFrame->setObjectName("card");
    card_ = new QVBoxLayout(cardFrame);
    card_->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
    auto* holder = new QWidget;
    auto* hl = new QVBoxLayout(holder);
    hl->addWidget(cardFrame);
    hl->addStretch(1);
    scroll->setWidget(holder);
    split->addWidget(formHost);
    split->addWidget(scroll);
    split->setStretchFactor(1, 1);
    split->setSizes({360, 600});
    tabs_->addTab(split, tr("Test"));

    // ---- Results (kept in the project) ----
    auto* res = new QWidget(tabs_);
    auto* rl = new QVBoxLayout(res);
    auto* rbar = new QHBoxLayout;
    auto* exportBtn = new QPushButton(tr("Export CSV…"), res);
    exportBtn->setObjectName("stats.export");
    exportBtn->setToolTip(tr("Save every result in this list as a CSV file (opens in Excel)"));
    connect(exportBtn, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export statistics results"), tr("statistics.csv"), tr("CSV files (*.csv)"));
        if (!path.isEmpty()) exportCsv(path);
    });
    auto* removeBtn = new QPushButton(tr("Remove selected"), res);
    removeBtn->setObjectName("stats.remove");
    connect(removeBtn, &QPushButton::clicked, this, [this] {
        QList<int> rows;
        for (const auto& r : results_->selectionModel()->selectedRows()) rows << r.row();
        std::sort(rows.begin(), rows.end(), std::greater<>());
        for (int r : rows) saved_.removeAt(saved_.size() - 1 - r);  // the table lists newest first
        refreshResults();
        emit resultsChanged();
    });
    rbar->addWidget(exportBtn);
    rbar->addWidget(removeBtn);
    rbar->addStretch(1);
    results_ = new QTableWidget(res);
    results_->setObjectName("stats.results");
    results_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    results_->setSelectionBehavior(QAbstractItemView::SelectRows);
    results_->verticalHeader()->hide();
    rl->addLayout(rbar);
    rl->addWidget(label(tr("Every test you run is listed here, newest first, and kept in the project."), res, "muted"));
    rl->addWidget(results_, 1);
    tabs_->addTab(res, tr("Results"));
    refreshResults();

    connect(column_, &QComboBox::currentIndexChanged, this, &StatisticsPage::columnsChanged);
    connect(other_, &QComboBox::currentIndexChanged, this, &StatisticsPage::columnsChanged);
    connect(paired_, &QCheckBox::toggled, this, &StatisticsPage::refreshAdvice);
    connect(test_, &QComboBox::currentIndexChanged, this, &StatisticsPage::updateParams);
    connect(sigma_, &QDoubleSpinBox::valueChanged, this, &StatisticsPage::updateParams);

    static_cast<QVBoxLayout*>(layout())->addWidget(tabs_, 1);
}

void StatisticsPage::setDataset(std::optional<data::DatasetInfo> dataset) {
    if (dataset && dataset_ && dataset->id == dataset_->id && dataset->relation == dataset_->relation) return;
    dataset_ = std::move(dataset);
    empty_->setVisible(!dataset_);
    if (dataset_ && !tabs_) build();
    if (!tabs_) return;
    tabs_->setVisible(dataset_.has_value());
    levels_.clear();
    last_.reset();
    descTable_->clear();
    descTable_->setRowCount(0);
    descNote_->clear();
    clearLayout(card_);
    QSignalBlocker b1(column_), b2(other_), b3(descGroup_);
    column_->clear();
    other_->clear();
    descGroup_->clear();
    other_->addItem(tr("(nothing: one sample)"));
    descGroup_->addItem(tr("(no groups)"));
    if (!dataset_) return;
    card_->addWidget(label(tr("Choose a column and what to compare it with; the advisor suggests a test."), nullptr, "muted"));
    for (const auto& c : dataset_->columns) {
        const auto k = st::kindOf(c.type);
        if (k == st::ColumnKind::None) continue;
        const QString name = qs(c.name);
        const QString shown = name + (k == st::ColumnKind::Numeric ? tr("  (numeric)") : tr("  (category)"));
        column_->addItem(shown, name);
        column_->setItemData(column_->count() - 1, int(k), kKindRole);
        other_->addItem(shown, name);
        other_->setItemData(other_->count() - 1, int(k), kKindRole);
        if (k == st::ColumnKind::Category) descGroup_->addItem(name, name);
    }
    columnsChanged();
}

st::ColumnKind StatisticsPage::kind(const QComboBox* box) const {
    const QVariant v = box->currentData(kKindRole);
    return v.isValid() ? st::ColumnKind(v.toInt()) : st::ColumnKind::None;
}

void StatisticsPage::columnsChanged() {
    if (!dataset_) return;
    // Look up the values of every category column involved (groups, success level) in a job.
    std::vector<std::string> need;
    for (const QComboBox* b : {column_, other_})
        if (kind(b) == st::ColumnKind::Category) {
            const std::string c = b->currentData().toString().toStdString();
            if (!levels_.count(c)) need.push_back(c);
        }
    if (need.empty()) {
        refreshAdvice();
        return;
    }
    test_->clear();
    test_->setEnabled(false);
    run_->setEnabled(false);
    reason_->setText(tr("Reading the groups…"));
    const int serial = ++serial_;
    auto db = services_.database;
    const std::string rel = dataset_->relation;
    auto out = std::make_shared<std::map<std::string, std::vector<std::string>>>();
    QPointer<StatisticsPage> self(this);
    services_.jobs->submit(
        tr("Groups for statistics"), JobLane::Interactive,
        [db, rel, need, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            for (const auto& c : need) {
                EDA_ASSIGN_OR_RETURN((*out)[c], st::levels(conn, rel, c, 51, ex));
            }
            return Status::ok();
        },
        [self, serial, out](const JobSnapshot& snap) {
            if (!self || serial != self->serial_) return;
            if (snap.state != JobState::Completed) {
                self->reason_->setText(tr("Could not read the groups: %1").arg(qs(snap.error)));
                return;
            }
            for (auto& [k, v] : *out) self->levels_[k] = v;
            self->refreshAdvice();
        });
}

std::string StatisticsPage::groupColumn() const {
    const auto kv = kind(column_), ko = kind(other_);
    if (kv == st::ColumnKind::Category && ko == st::ColumnKind::Numeric) return column_->currentData().toString().toStdString();
    return ko == st::ColumnKind::Category ? other_->currentData().toString().toStdString() : std::string();
}

void StatisticsPage::refreshAdvice() {
    const auto kv = kind(column_), ko = kind(other_);
    const bool same = ko != st::ColumnKind::None && column_->currentData() == other_->currentData();
    const bool bothNumeric = kv == st::ColumnKind::Numeric && ko == st::ColumnKind::Numeric;
    form_->setRowVisible(paired_, bothNumeric);
    const std::string g = groupColumn();
    const int groups = g.empty() ? 0 : int(levels_[g].size());
    QSignalBlocker block(test_);
    test_->clear();
    std::vector<st::Advice> adv = same ? std::vector<st::Advice>{} : st::advise(kv, ko, groups, bothNumeric && paired_->isChecked());
    if (!g.empty() && groups < 2) adv.clear();
    for (std::size_t i = 0; i < adv.size(); ++i) {
        QString t = qs(st::testTitle(adv[i].test));
        if (i == 0) t += tr("  (recommended)");
        test_->addItem(t, qs(adv[i].test));
        test_->setItemData(int(i), qs(adv[i].reason), Qt::ToolTipRole);
    }
    test_->setEnabled(!adv.empty());
    if (same) reason_->setText(tr("Choose two different columns."));
    else if (!g.empty() && groups < 2) reason_->setText(tr("'%1' has only one value: nothing to compare.").arg(qs(g)));
    else if (!g.empty() && groups > 50) reason_->setText(tr("'%1' has more than 50 groups: choose a column with fewer.").arg(qs(g)));
    else if (adv.empty()) reason_->setText(tr("Choose a numeric or category column."));
    // group pickers
    QSignalBlocker ba(levelA_), bb(levelB_), bs(success_);
    levelA_->clear();
    levelB_->clear();
    success_->clear();
    if (!g.empty())
        for (const auto& v : levels_[g]) {
            levelA_->addItem(qs(v));
            levelB_->addItem(qs(v));
        }
    if (levelB_->count() > 1) levelB_->setCurrentIndex(1);
    if (kv == st::ColumnKind::Category) {
        const std::string vc = column_->currentData().toString().toStdString();
        for (const auto& v : levels_[vc]) success_->addItem(qs(v));
    }
    updateParams();
}

std::string StatisticsPage::currentTest() const { return test_->currentData().toString().toStdString(); }

void StatisticsPage::updateParams() {
    const std::string t = currentTest();
    if (test_->count()) reason_->setText(test_->currentData(Qt::ToolTipRole).toString());
    const std::string g = groupColumn();
    const bool chooseGroups = twoSample(t) && !g.empty() && levels_[g].size() > 2;
    form_->setRowVisible(groupsRow_, chooseGroups);
    form_->setRowVisible(success_, t == "z_prop_1" || t == "z_prop_2");
    form_->setRowVisible(p0_, t == "z_prop_1");
    form_->setRowVisible(mu0_, t == "z_mean");
    form_->setRowVisible(sigma_, t == "z_mean");
    bool ok = !t.empty();
    QString why;
    if (t == "z_mean" && !(sigma_->value() > 0)) {
        ok = false;
        why = tr("Enter the known sigma first (a z-test needs the true standard deviation).");
    }
    if (chooseGroups && levelA_->currentIndex() == levelB_->currentIndex()) {
        ok = false;
        why = tr("Choose two different groups.");
    }
    run_->setEnabled(ok);
    run_->setToolTip(why);
}

st::TestSpec StatisticsPage::buildSpec() const {
    st::TestSpec s;
    s.test = currentTest();
    s.relation = dataset_->relation;
    std::string v = column_->currentData().toString().toStdString(), o = other_->currentData().toString().toStdString();
    const auto kv = kind(column_), ko = kind(other_);
    if (kv == st::ColumnKind::Category && ko == st::ColumnKind::Numeric) std::swap(v, o);
    if (st::isNumericTest(s.test)) {
        s.value = v;
        if (ko == st::ColumnKind::Numeric && kv == st::ColumnKind::Numeric) s.value2 = o;
        else s.group = o;
    } else {
        s.outcome = v;
        s.group = o;
        s.success = success_->currentText().toStdString();
        s.p0 = p0_->value();
    }
    if (form_->isRowVisible(groupsRow_)) s.levels = {levelA_->currentText().toStdString(), levelB_->currentText().toStdString()};
    s.mu0 = mu0_->value();
    if (sigma_->value() > 0) s.sigma = sigma_->value();
    const auto roles = rolesOf(services_, *dataset_);
    s.timeColumn = roles.time;
    s.entityColumn = roles.entity;
    return s;
}

void StatisticsPage::runTest() {
    if (!dataset_ || currentTest().empty()) return;
    runSpec(buildSpec());
}

void StatisticsPage::runSpec(const st::TestSpec& spec) {
    run_->setEnabled(false);
    clearLayout(card_);
    card_->addWidget(label(tr("Running %1…").arg(qs(st::testTitle(spec.test))), nullptr, "muted"));
    auto db = services_.database;
    auto out = std::make_shared<std::optional<st::TestResult>>();
    auto err = std::make_shared<std::string>();
    QPointer<StatisticsPage> self(this);
    services_.jobs->submit(
        tr("Statistics: %1").arg(qs(st::testTitle(spec.test))), JobLane::Interactive,
        [db, spec, out, err](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Statistics";
            auto r = st::runTest(conn, spec, ex);
            if (r.isOk()) *out = std::move(r).value();
            else if (r.status().code() == ErrorCode::InvalidArgument) *err = r.status().message();  // a reason for the card, not a failure
            else return r.status();
            return Status::ok();
        },
        [self, out, err, spec](const JobSnapshot& snap) {
            if (!self) return;
            self->updateParams();
            if (snap.state != JobState::Completed) return self->showError(qs(snap.error));
            if (!out->has_value()) return self->showError(qs(*err));
            self->saved_.append(toJson(spec, **out, self->dataset_ ? self->dataset_->name : std::string()));
            while (self->saved_.size() > 200) self->saved_.removeFirst();
            self->refreshResults();
            emit self->resultsChanged();
            self->showResult(**out, spec);
        });
}

void StatisticsPage::showError(const QString& message) {
    clearLayout(card_);
    auto* l = label(tr("This test cannot run: %1").arg(message), nullptr);
    l->setObjectName("stats.error");
    l->setProperty("severity", "danger");
    card_->addWidget(l);
    emit testFailed(message);
}

void StatisticsPage::showResult(const st::TestResult& r, const st::TestSpec& spec) {
    last_ = r;
    clearLayout(card_);
    auto* t = label(qs(r.title), nullptr, "cardTitle");
    card_->addWidget(t);
    auto* sentence = label(qs(r.sentence), nullptr);
    sentence->setObjectName("stats.sentence");
    sentence->setTextInteractionFlags(Qt::TextSelectableByMouse);
    card_->addWidget(sentence);
    const QString on = r.dataNote == "rows" ? tr("all rows") : qs(r.dataNote);
    card_->addWidget(label(tr("Computed on %1 (n = %2).").arg(on, QLocale().toString(qint64(r.n))), nullptr, "muted"));

    auto* grid = new QFormLayout;
    if (!std::isnan(r.statistic)) grid->addRow(tr("Statistic"), label(qs(r.statName) + " = " + num(r.statistic), nullptr));
    if (!std::isnan(r.df)) grid->addRow(tr("Degrees of freedom"), label(std::isnan(r.df2) ? num(r.df) : num(r.df) + ", " + num(r.df2), nullptr));
    grid->addRow(r.test == "tukey_hsd" ? tr("Smallest adjusted p") : tr("p-value"), label(qs(st::formatP(r.p)), nullptr, "stats.p"));
    if (!r.ciOf.empty()) grid->addRow(tr("95% CI of %1").arg(qs(r.ciOf)), label(num(r.ciLow) + " to " + num(r.ciHigh), nullptr));
    if (!r.effectName.empty())
        grid->addRow(tr("Effect size"), label(qs(r.effectName) + " = " + qs(st::formatEffect(r.effect)) + (r.effectSize.empty() ? QString() : " (" + qs(r.effectSize) + ")"), nullptr));
    card_->addLayout(grid);

    if (!r.pairs.empty()) {
        auto* tbl = new QTableWidget(int(r.pairs.size()), 5);
        tbl->setObjectName("stats.pairs");
        tbl->setHorizontalHeaderLabels({tr("Group"), tr("vs"), tr("Difference"), tr("95% CI"), tr("Adjusted p")});
        tbl->verticalHeader()->hide();
        tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
        for (int i = 0; i < int(r.pairs.size()); ++i) {
            const auto& p = r.pairs[i];
            const QStringList cells{qs(p.a), qs(p.b), num(p.diff), num(p.ciLow) + " to " + num(p.ciHigh), qs(st::formatP(p.p))};
            for (int c = 0; c < cells.size(); ++c) tbl->setItem(i, c, new QTableWidgetItem(cells[c]));
        }
        tbl->resizeColumnsToContents();
        tbl->setMinimumHeight(std::min(320, 32 + 28 * int(r.pairs.size())));
        card_->addWidget(tbl);
    }
    if (!r.qqSample.empty()) {
        card_->addWidget(new QQPlot(r.qqTheoretical, r.qqSample, tr("Sample quantiles"), nullptr));
    }

    // SCADA safeguard: one click re-runs the same test on hourly or daily means per entity, where
    // consecutive values are far less dependent than 10-minute rows.
    if (r.dataNote == "rows" && st::isNumericTest(r.test) && !spec.timeColumn.empty()) {
        auto* row = new QHBoxLayout;
        const QString per = spec.entityColumn.empty() ? QString() : tr(" per %1").arg(qs(spec.entityColumn));
        const std::pair<const char*, QString> options[] = {{"hour", tr("Test on hourly means%1")}, {"day", tr("Test on daily means%1")}};
        for (const auto& [means, text] : options) {
            auto* b = new QPushButton(text.arg(per));
            b->setObjectName(QStringLiteral("stats.means.%1").arg(QLatin1String(means)));
            b->setToolTip(tr("Average first, then run the same test: rows close in time are not independent."));
            connect(b, &QPushButton::clicked, this, [this, spec, m = std::string(means)] {
                st::TestSpec s = spec;
                s.means = m;
                runSpec(s);
            });
            row->addWidget(b);
        }
        row->addStretch(1);
        card_->addLayout(row);
    }

    auto* checks = new QLabel(tr("ASSUMPTIONS AND WARNINGS"));
    checks->setObjectName("sectionHeader");
    card_->addWidget(checks);
    if (r.checks.empty()) card_->addWidget(label(tr("No assumptions to check for this test."), nullptr, "muted"));
    for (const auto& c : r.checks) {
        auto* l = label((c.ok ? QStringLiteral("✓ ") : QStringLiteral("⚠ ")) + qs(c.label) + " — " + qs(c.detail), nullptr);
        l->setObjectName(c.ok ? "stats.check.ok" : "stats.check.warn");
        if (!c.ok) l->setProperty("severity", "warning");
        card_->addWidget(l);
    }

    // Next steps (rules, analytics::stats::nextSteps): one click runs the suggested test on the same
    // columns. The hourly-means step is left out when the safeguard buttons above already offer it.
    const bool meansShown = r.dataNote == "rows" && st::isNumericTest(r.test) && !spec.timeColumn.empty();
    std::vector<st::NextStep> steps;
    for (auto& s : st::nextSteps(spec, r))
        if (!(meansShown && s.test == r.test && !s.means.empty())) steps.push_back(std::move(s));
    if (!steps.empty()) {
        auto* next = new QLabel(tr("NEXT STEPS"));
        next->setObjectName("sectionHeader");
        card_->addWidget(next);
        for (const auto& s : steps) {
            auto* row = new QHBoxLayout;
            auto* b = new QPushButton(s.means.empty() ? tr("Run %1").arg(qs(st::testTitle(s.test)))
                                                      : tr("Run %1 on hourly means").arg(qs(st::testTitle(s.test))));
            b->setObjectName("stats.next");
            b->setProperty("test", qs(s.test));
            connect(b, &QPushButton::clicked, this, [this, spec, s] {
                st::TestSpec x = spec;
                x.test = s.test;
                x.means = s.means;
                runSpec(x);
            });
            row->addWidget(b);
            row->addWidget(label(qs(s.reason), nullptr, "muted"), 1);
            card_->addLayout(row);
        }
    }

    // Explain (Tier 1 local assistant, A3 grounding): only this card's numbers, cited under the text.
    auto* explainRow = new QHBoxLayout;
    auto* explain = new QPushButton(tr("Explain"));
    explain->setObjectName("stats.explain");
    if (!services_.assistant) {
        explain->setEnabled(false);
        icons::set(explain, QStringLiteral("lock"));
        explain->setToolTip(tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                                           : services_.assistantLockedReason)));
    } else {
        explain->setToolTip(tr("A plain-language explanation from the Assistant, using only this card's numbers"));
    }
    explainRow->addWidget(explain);
    if (!services_.assistant) {  // the reason in words, not only in the tooltip (design review F14)
        explainRow->addWidget(label(tr("Needs the Assistant (Help > Install Assistant…)"), nullptr, "muted"), 1);  // the rest of the row
    } else {
        explainRow->addStretch(1);
    }
    card_->addLayout(explainRow);
    auto* answer = new QWidget;
    auto* answerLayout = new QVBoxLayout(answer);
    answerLayout->setContentsMargins(0, 0, 0, 0);
    card_->addWidget(answer);
    connect(explain, &QPushButton::clicked, this, [this, r, explain, answer, answerLayout] {
        explain->setEnabled(false);
        clearLayout(answerLayout);
        answerLayout->addWidget(label(tr("The Assistant is explaining this result…"), nullptr, "muted"));
        auto backend = services_.assistant;
        auto out = std::make_shared<std::optional<assistant::Explanation>>();
        QPointer<QWidget> host(answer);
        services_.jobs->submit(
            tr("Explain: %1").arg(qs(r.title)), JobLane::Background,
            [backend, r, out](JobContext& ctx) -> Status {
                EDA_ASSIGN_OR_RETURN(assistant::Explanation e, assistant::explainTestResult(*backend, r, &ctx.token()));
                *out = std::move(e);
                return Status::ok();
            },
            [host, explain, answerLayout, out](const JobSnapshot& snap) {
                if (!host) return;  // the card was rebuilt for another result
                explain->setEnabled(true);
                clearLayout(answerLayout);
                if (snap.state == JobState::Cancelled) return;
                if (snap.state != JobState::Completed || !*out) {
                    answerLayout->addWidget(label(QObject::tr("The Assistant could not answer: %1").arg(qs(snap.error)), nullptr, "stats.explanation.error"));
                    return;
                }
                const auto& e = **out;
                if (!e.shown) {  // A3: never show an answer whose numbers are not on the card
                    auto* l = label(QObject::tr("Could not explain this from the evidence."), nullptr, "stats.explanation");
                    l->setProperty("state", "rejected");
                    answerLayout->addWidget(l);
                    return;
                }
                auto* text = label(qs(e.text), nullptr, "stats.explanation");
                text->setTextInteractionFlags(Qt::TextSelectableByMouse);
                answerLayout->addWidget(text);
                QStringList c;
                for (const auto& x : e.cited) c << (x.value.empty() ? qs(x.field) : qs(x.field) + QStringLiteral(" = ") + qs(x.value));
                if (!c.isEmpty()) answerLayout->addWidget(label(QObject::tr("From the card: %1").arg(c.join(QStringLiteral(" · "))), nullptr, "stats.cited"));
            });
    });
    emit resultReady();
}

void StatisticsPage::setSavedResults(const QJsonArray& results) {
    saved_ = results;
    refreshResults();
}

void StatisticsPage::refreshResults() {
    if (!results_) return;
    const QStringList head{tr("Time"), tr("Dataset"), tr("Test"), tr("Columns"), tr("Data"), tr("n"), tr("Statistic"), tr("p"),
                           tr("95% CI"), tr("Effect"), tr("Result"), tr("Warnings")};
    results_->clear();
    results_->setColumnCount(int(head.size()));
    results_->setHorizontalHeaderLabels(head);
    results_->setRowCount(int(saved_.size()));
    for (int i = 0; i < int(saved_.size()); ++i) {
        const QJsonObject o = saved_[saved_.size() - 1 - i].toObject();
        const QDateTime t = QDateTime::fromString(o.value("time").toString(), Qt::ISODate).toLocalTime();
        const QString ci = o.value("ci_of").toString().isEmpty() ? QString() : num(unnum(o.value("ci_low"))) + " to " + num(unnum(o.value("ci_high")));
        const QString eff = o.value("effect_name").toString().isEmpty() ? QString()
                                : o.value("effect_name").toString() + " = " + qs(st::formatEffect(unnum(o.value("effect")))) + " (" + o.value("effect_size").toString() + ")";
        const QStringList cells{QLocale().toString(t, QLocale::ShortFormat), o.value("dataset").toString(), o.value("title").toString(),
                                o.value("columns").toString(), o.value("data").toString(), QLocale().toString(qint64(o.value("n").toDouble())),
                                o.value("statistic_name").toString() + " = " + num(unnum(o.value("statistic"))),
                                qs(st::formatP(unnum(o.value("p")))), ci, eff, o.value("sentence").toString(), warningsText(o)};
        for (int c = 0; c < cells.size(); ++c) results_->setItem(i, c, new QTableWidgetItem(cells[c]));
    }
    results_->resizeColumnsToContents();
}

void StatisticsPage::exportCsv(const QString& path) {
    QStringList lines{QStringLiteral("time,dataset,test,columns,data,n,statistic_name,statistic,df,df2,p,ci_of,ci_low,ci_high,effect_name,effect,effect_size,sentence,warnings")};
    auto n = [](const QJsonValue& v) { return v.isDouble() ? QString::number(v.toDouble(), 'g', 10) : QString(); };
    for (const auto& v : saved_) {
        const QJsonObject o = v.toObject();
        QStringList f;
        for (const char* k : {"time", "dataset", "test", "columns", "data"}) f << csvField(o.value(k).toString());
        f << n(o.value("n")) << csvField(o.value("statistic_name").toString());
        for (const char* k : {"statistic", "df", "df2", "p"}) f << n(o.value(k));
        f << csvField(o.value("ci_of").toString()) << n(o.value("ci_low")) << n(o.value("ci_high"));
        f << csvField(o.value("effect_name").toString()) << n(o.value("effect")) << csvField(o.value("effect_size").toString());
        f << csvField(o.value("sentence").toString()) << csvField(warningsText(o));
        lines << f.join(QLatin1Char(','));
    }
    // UTF-8 with a BOM so Excel shows χ² and ρ
    const std::string text = "\xEF\xBB\xBF" + lines.join(QStringLiteral("\r\n")).toStdString() + "\r\n";
    const std::filesystem::path file = path.toStdU16String();
    const int count = int(saved_.size());
    QPointer<StatisticsPage> self(this);
    services_.jobs->submit(
        tr("Export statistics results"), JobLane::Interactive,
        [text, file](JobContext&) -> Status {
            return saveFile(QString::fromStdWString(file.wstring()), QByteArray::fromStdString(text));
        },
        [self, path, count](const JobSnapshot& snap) {
            if (!self) return;
            const bool ok = snap.state == JobState::Completed;
            emit self->exportFinished(ok, ok ? (count == 1 ? tr("1 result exported to %1") : tr("%1 results exported to %2").arg(count)).arg(QDir::toNativeSeparators(path)) : qs(snap.error));
        });
}

void StatisticsPage::runDescribe() {
    if (!dataset_) return;
    std::vector<std::string> cols;
    for (const auto& c : dataset_->columns)
        if (st::kindOf(c.type) == st::ColumnKind::Numeric && cols.size() < 40) cols.push_back(c.name);
    if (cols.empty()) {
        descNote_->setText(tr("This dataset has no numeric columns."));
        return;
    }
    const std::string group = descGroup_->currentData().toString().toStdString();
    descRun_->setEnabled(false);
    descNote_->setText((cols.size() == 1 ? tr("Describing 1 column…") : tr("Describing %1 columns…").arg(cols.size())));
    auto db = services_.database;
    const std::string rel = dataset_->relation;
    auto out = std::make_shared<std::vector<st::DescRow>>();
    QPointer<StatisticsPage> self(this);
    services_.jobs->submit(
        tr("Describe %1").arg(qs(dataset_->name)), JobLane::Interactive,
        [db, rel, cols, group, out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Describe";
            EDA_ASSIGN_OR_RETURN(*out, st::describe(conn, rel, cols, group, ex));
            return Status::ok();
        },
        [self, out, group, n = cols.size()](const JobSnapshot& snap) {
            if (!self) return;
            self->descRun_->setEnabled(true);
            if (snap.state != JobState::Completed) {
                self->descNote_->setText(tr("Describe failed: %1").arg(qs(snap.error)));
                return;
            }
            QStringList head{tr("Column")};
            if (!group.empty()) head << qs(group);
            head << tr("n") << tr("Missing") << tr("Mean") << tr("SD") << tr("Min") << tr("Q1") << tr("Median") << tr("Q3") << tr("Max")
                 << tr("Skew") << tr("Excess kurtosis");
            auto* t = self->descTable_;
            t->clear();
            t->setColumnCount(int(head.size()));
            t->setHorizontalHeaderLabels(head);
            t->setRowCount(int(out->size()));
            for (int i = 0; i < int(out->size()); ++i) {
                const auto& r = (*out)[i];
                QStringList cells{qs(r.column)};
                if (!group.empty()) cells << qs(r.level);
                cells << QLocale().toString(qint64(r.n)) << QLocale().toString(qint64(r.missing));
                for (double v : {r.mean, r.sd, r.min, r.q1, r.median, r.q3, r.max, r.skew, r.kurtosis}) cells << num(v);
                for (int c = 0; c < cells.size(); ++c) {
                    auto* item = new QTableWidgetItem(cells[c]);
                    if (c > (group.empty() ? 0 : 1)) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                    t->setItem(i, c, item);
                }
            }
            t->resizeColumnsToContents();
            self->descNote_->setText((n == 1 ? tr("Computed on all rows; 1 numeric column.") : tr("Computed on all rows; %1 numeric columns.").arg(n)) +
                                     (n >= 40 ? tr(" (first 40 shown)") : QString()) + (group.empty() ? QString() : tr(" At most 50 groups.")));
        });
}

}  // namespace eda::ui
