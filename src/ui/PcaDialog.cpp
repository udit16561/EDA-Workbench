#include "ui/PcaDialog.h"
#include "core/SafeText.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPen>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <qwt_plot.h>
#include <qwt_plot_curve.h>
#include <qwt_plot_histogram.h>
#include <qwt_scale_div.h>
#include <qwt_text.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "ui/JobController.h"
#include "ui/SaveFile.h"
#include "ui/charts/ChartStyle.h"

namespace eda::ui {
namespace {

constexpr std::size_t kShown = 10;  // components in the chart and the table; the CSV has all of them

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString number(std::uint64_t v) { return QLocale().toString(qulonglong(v)); }
QString percent(double share) { return QLocale().toString(100 * share, 'f', 1) + QLatin1Char('%'); }

// "principal components: choose ..." -> "Choose ..."
QString reason(const std::string& message) {
    QString text = qs(message);
    if (const int at = text.indexOf(QLatin1String("principal components: ")); at >= 0) text = text.mid(at + 22);
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

}  // namespace

PcaDialog::PcaDialog(Services services, const data::DatasetInfo& base, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base) {
    setWindowTitle(tr("Principal components"));
    setObjectName("pcaDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Combines number columns that move together into a few new columns (principal components, PCA). The first one keeps "
                                "as much of the variance as possible, the next ones as much as possible of the rest."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    auto* body = new QHBoxLayout;
    lay->addLayout(body, 1);
    auto* left = new QVBoxLayout;
    body->addLayout(left, 1);
    left->addWidget(new QLabel(tr("Columns"), this));
    columns_ = new QListWidget(this);
    columns_->setObjectName("pcaColumns");
    const auto roles = rolesOf(services_, base_);
    std::size_t checked = 0;
    for (const auto& c : base_.columns) {
        if (!data::transform::isPcaColumnType(c.type)) continue;
        const bool on = roles.of(c.name) == data::rules::ColumnRole::Measure && checked < data::transform::kMaxPcaColumns;
        checked += on;
        auto* item = new QListWidgetItem(qs(c.name), columns_);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    left->addWidget(columns_, 1);
    scale_ = new QCheckBox(tr("Common scale for all columns"), this);
    scale_->setObjectName("pcaScale");
    scale_->setChecked(true);
    scale_->setToolTip(tr("Every column counts the same: its mean is subtracted, and the rest is divided by its standard deviation. "
                          "Switch this off only if all columns have the same unit."));
    left->addWidget(scale_);

    auto* right = new QVBoxLayout;
    body->addLayout(right, 3);
    summary_ = new QLabel(this);
    summary_->setObjectName("pcaSummary");
    summary_->setWordWrap(true);
    right->addWidget(summary_);
    plot_ = new QwtPlot(this);
    plot_->setObjectName("pcaPlot");
    plot_->setMinimumHeight(160);
    chartstyle::apply(plot_);
    plot_->setAxisTitle(QwtAxis::YLeft, tr("% of the variance"));
    plot_->setAxisTitle(QwtAxis::XBottom, tr("Component (bar: alone, line: together with those before it)"));
    plot_->setAxisScale(QwtAxis::YLeft, 0, 100, 20);
    bars_ = new QwtPlotHistogram;
    bars_->setBrush(chartstyle::series(1));
    bars_->setPen(QPen(Qt::NoPen));
    bars_->attach(plot_);
    together_ = new QwtPlotCurve;
    together_->setPen(QPen(chartstyle::series(0), 2));
    together_->setRenderHint(QwtPlotItem::RenderAntialiased);
    together_->attach(plot_);
    right->addWidget(plot_, 2);
    auto* hint = new QLabel(tr("Correlation of each column with each component: near 1 or −1 = they move together, near 0 = unrelated."), this);
    hint->setWordWrap(true);
    right->addWidget(hint);
    table_ = new QTableWidget(this);
    table_->setObjectName("pcaTable");
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setMinimumHeight(140);
    right->addWidget(table_, 3);

    warnings_ = new QLabel(this);
    warnings_->setObjectName("pcaWarnings");
    warnings_->setTextFormat(Qt::PlainText);
    warnings_->setWordWrap(true);
    warnings_->setProperty("role", "warning");
    lay->addWidget(warnings_);

    auto* form = new QFormLayout;
    components_ = new QSpinBox(this);
    components_->setObjectName("pcaComponents");
    components_->setRange(1, 1);
    components_->setToolTip(tr("How many new columns (pc1, pc2, ...) are added. Proposed: as many as keep 80% of the variance, from 2 to 10."));
    name_ = new QLineEdit(qs(base_.name) + tr(" · components"), this);
    name_->setObjectName("pcaName");
    form->addRow(tr("Components to add"), components_);
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);
    auto* model = new QLabel(tr("The components are computed from all complete rows, also the ones a model is tested on. Use them to explore the "
                                "data. For a model, compute them again from its training rows only, or its test results look too good."),
                             this);
    model->setObjectName("pcaModelNote");
    model->setWordWrap(true);
    lay->addWidget(model);
    problem_ = new QLabel(this);
    problem_->setObjectName("pcaProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    export_ = bb->addButton(tr("Export CSV…"), QDialogButtonBox::ActionRole);
    export_->setObjectName("pcaExport");
    export_->setAutoDefault(false);
    export_->setToolTip(tr("Save the variance of every component and the correlations as a CSV file (opens in Excel)"));
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Add components"));
    ok_->setObjectName("pcaOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(300);
    connect(timer_, &QTimer::timeout, this, &PcaDialog::compute);
    connect(columns_, &QListWidget::itemChanged, this, &PcaDialog::changed);
    connect(scale_, &QCheckBox::toggled, this, &PcaDialog::changed);
    connect(components_, &QSpinBox::valueChanged, this, &PcaDialog::updateOk);
    connect(name_, &QLineEdit::textChanged, this, &PcaDialog::updateOk);
    connect(export_, &QPushButton::clicked, this, &PcaDialog::exportCsv);
    resize(980, 760);
    changed();
}

PcaDialog::~PcaDialog() { cancelCompute(); }

std::vector<std::string> PcaDialog::chosenColumns() const {
    std::vector<std::string> out;
    for (int i = 0; i < columns_->count(); ++i)
        if (columns_->item(i)->checkState() == Qt::Checked) out.push_back(columns_->item(i)->text().toStdString());
    return out;
}

data::transform::PcaSpec PcaDialog::spec() const { return analytics::pcaSpec(fit_, std::size_t(components_->value())); }

std::string PcaDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

void PcaDialog::changed() {
    cancelCompute();
    ready_ = false;
    fit_ = {};
    showFit();
    const Status st = data::transform::validatePcaColumns(chosenColumns(), base_);
    valid_ = st.isOk();
    problem_->setText(valid_ ? QString() : reason(st.message()));
    if (valid_) {
        summary_->setText(tr("Computing…"));
        timer_->start();
    }
    updateOk();
}

void PcaDialog::updateOk() {
    if (ready_) {
        const Status st = data::transform::validatePcaSpec(spec(), base_);
        problem_->setText(!st.isOk()               ? reason(st.message())
                          : datasetName().empty() ? tr("Give the new dataset a name.")
                                                  : QString());
    }
    problem_->setVisible(!problem_->text().isEmpty());
    components_->setEnabled(ready_);
    export_->setEnabled(ready_);
    ok_->setEnabled(ready_ && problem_->text().isEmpty());
}

void PcaDialog::cancelCompute() {
    ++generation_;
    timer_->stop();
    if (running_) services_.jobs->cancel(job_);
    running_ = false;
}

void PcaDialog::compute() {
    if (!services_.jobs || !services_.database) return;
    running_ = true;
    auto out = std::make_shared<analytics::PcaFit>();
    job_ = services_.jobs->submit(
        tr("Principal components of %1").arg(qs(base_.name)), JobLane::Interactive,
        [db = services_.database, base = base_, columns = chosenColumns(), scale = scale_->isChecked(), out](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(*out, analytics::fitPca(conn, base, columns, scale, ex));
            return Status::ok();
        },
        [self = QPointer<PcaDialog>(this), generation = generation_, out](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            if (snap.state != JobState::Completed) {
                self->summary_->clear();
                self->problem_->setText(reason(snap.error));
                self->updateOk();
                return;
            }
            self->fit_ = std::move(*out);
            self->ready_ = true;
            self->showFit();
            self->updateOk();
        });
}

void PcaDialog::showFit() {
    const auto& f = fit_;
    const std::size_t shown = std::min(kShown, f.share.size());
    {
        const QSignalBlocker block(components_);
        components_->setRange(1, std::max(1, int(f.share.size())));
        components_->setValue(std::max(1, int(f.suggested)));
    }
    QVector<QwtIntervalSample> bars;
    QVector<QPointF> line;
    double sum = 0, kept = 0;
    for (std::size_t k = 0; k < f.share.size(); ++k) {
        sum += f.share[k];
        if (k < f.suggested) kept = sum;
        if (k >= shown) continue;
        bars << QwtIntervalSample(100 * f.share[k], double(k) + 0.6, double(k) + 1.4);
        line << QPointF(double(k) + 1, 100 * sum);
    }
    bars_->setSamples(bars);
    together_->setSamples(line);
    plot_->setAxisScale(QwtAxis::XBottom, 0.5, double(std::max<std::size_t>(shown, 1)) + 0.5, 1);
    plot_->replot();

    table_->clear();
    table_->setRowCount(int(f.columns.size()));
    table_->setColumnCount(int(shown));
    QStringList rows, heads;
    for (const auto& c : f.columns) rows << qs(c);
    for (std::size_t k = 0; k < shown; ++k) heads << QStringLiteral("pc%1 (%2)").arg(k + 1).arg(percent(f.share[k]));
    table_->setVerticalHeaderLabels(rows);
    table_->setHorizontalHeaderLabels(heads);
    for (std::size_t k = 0; k < shown; ++k) {
        for (std::size_t j = 0; j < f.columns.size(); ++j) {
            const double r = f.correlations[k][j];
            auto* item = new QTableWidgetItem(QLocale().toString(std::abs(r) < 0.005 ? 0.0 : r, 'f', 2));
            item->setTextAlignment(Qt::AlignCenter);
            const QColor back = chartstyle::diverging(r);
            item->setBackground(back);
            item->setForeground(qGray(back.rgb()) > 128 ? QColor(Qt::black) : QColor(Qt::white));
            table_->setItem(int(j), int(k), item);
        }
    }
    table_->resizeColumnsToContents();

    summary_->setText(f.share.empty() ? QString()
                                      : tr("Computed from %1 of %2 rows. The first %3 of %4 components keep %5 of the variance.")
                                            .arg(number(f.usedRows), number(f.rows))
                                            .arg(f.suggested)
                                            .arg(f.share.size())
                                            .arg(percent(kept)));
    QStringList lines;
    for (const auto& w : f.warnings) lines << QStringLiteral("• ") + qs(w);
    warnings_->setText(lines.join(QLatin1Char('\n')));
    warnings_->setVisible(!lines.isEmpty());
}

QString PcaDialog::csv() const {
    const auto field = [](const std::string& text) { return qs(csvText(text)); };
    QStringList head{QStringLiteral("component"), QStringLiteral("variance"), QStringLiteral("share"), QStringLiteral("share_together")};
    for (const auto& c : fit_.columns) head << field("correlation with " + c);
    QStringList lines{head.join(QLatin1Char(','))};
    double sum = 0;
    for (std::size_t k = 0; k < fit_.share.size(); ++k) {
        sum += fit_.share[k];
        QStringList row{QStringLiteral("pc%1").arg(k + 1)};
        for (double v : {fit_.variance[k], fit_.share[k], sum}) row << QString::number(v, 'g', 10);
        for (double v : fit_.correlations[k]) row << QString::number(v, 'g', 10);
        lines << row.join(QLatin1Char(','));
    }
    return lines.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
}

void PcaDialog::exportCsv() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Export principal components"), tr("components.csv"), tr("CSV files (*.csv)"));
    if (path.isEmpty()) return;
    services_.jobs->submit(
        tr("Export principal components"), JobLane::Interactive,
        [text = "\xEF\xBB\xBF" + csv().toStdString(), file = std::filesystem::path(path.toStdU16String())](JobContext&) -> Status {
            return saveFile(QString::fromStdWString(file.wstring()), QByteArray::fromStdString(text));  // UTF-8 with a BOM, for Excel
        },
        [self = QPointer<PcaDialog>(this), path](const JobSnapshot& snap) {
            if (!self) return;
            const bool ok = snap.state == JobState::Completed;
            emit self->exportFinished(ok, ok ? tr("Components exported to %1").arg(QDir::toNativeSeparators(path)) : qs(snap.error));
        });
}

}  // namespace eda::ui
