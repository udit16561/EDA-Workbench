#include "ui/WindowDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

namespace eda::ui {
using data::transform::WindowSpec;

namespace {
bool isTime(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }
bool isNumeric(const std::string& t) {
    return t.find("INT") != std::string::npos || t == "DOUBLE" || t == "FLOAT" || t == "REAL" || t.rfind("DECIMAL", 0) == 0;
}
}  // namespace

WindowDialog::WindowDialog(const data::DatasetInfo& base, const std::string& entity, const std::string& time,
                           const std::vector<std::string>& defaultSignals, QWidget* parent)
    : QDialog(parent), base_(base) {
    setWindowTitle(tr("Make time windows"));
    setObjectName("windowDialog");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Cuts each group's series into windows of a fixed number of rows and makes a new "
                                "dataset with one row per window (mean, min, max, spread and empty values per signal). "
                                "Windows never mix two groups; only full windows are kept."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);
    auto* form = new QFormLayout;
    lay->addLayout(form);

    entity_ = new QComboBox(this);
    entity_->setObjectName("windowEntity");
    entity_->addItem(tr("(none: one series)"), QString());
    time_ = new QComboBox(this);
    time_->setObjectName("windowTime");
    signals_ = new QListWidget(this);
    signals_->setObjectName("windowSignals");
    for (const auto& c : base.columns) {
        const QString n = QString::fromStdString(c.name);
        if (isTime(c.type)) time_->addItem(n, n);
        else entity_->addItem(n, n);
        if (isNumeric(c.type)) {
            auto* item = new QListWidgetItem(n, signals_);
            const bool on = std::find(defaultSignals.begin(), defaultSignals.end(), c.name) != defaultSignals.end();
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        }
    }
    if (int i = entity_->findData(QString::fromStdString(entity)); i >= 0) entity_->setCurrentIndex(i);
    if (int i = time_->findData(QString::fromStdString(time)); i >= 0) time_->setCurrentIndex(i);
    signals_->setMaximumHeight(160);

    length_ = new QSpinBox(this);
    length_->setObjectName("windowLength");
    length_->setRange(2, data::transform::kMaxWindowLength);
    length_->setValue(6);
    length_->setSuffix(tr(" rows"));
    length_->setToolTip(tr("Rows per window. With 10-minute data, 6 rows = 1 hour, 144 rows = 1 day."));
    stride_ = new QSpinBox(this);
    stride_->setObjectName("windowStride");
    stride_->setRange(1, data::transform::kMaxWindowLength);
    stride_->setValue(6);
    stride_->setSuffix(tr(" rows"));
    stride_->setToolTip(tr("Rows from one window's start to the next. Equal to the length: windows do not overlap."));
    name_ = new QLineEdit(QString::fromStdString(base.name) + tr(" windows"), this);
    name_->setObjectName("windowName");

    form->addRow(tr("Group / entity"), entity_);
    form->addRow(tr("Time"), time_);
    form->addRow(tr("Signals"), signals_);
    form->addRow(tr("Window length"), length_);
    form->addRow(tr("Start every"), stride_);
    form->addRow(tr("New dataset"), name_);

    problem_ = new QLabel(this);
    problem_->setObjectName("windowProblem");
    problem_->setWordWrap(true);
    problem_->setProperty("role", "warning");
    lay->addWidget(problem_);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Make windows"));
    ok_->setObjectName("windowOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    connect(entity_, &QComboBox::currentIndexChanged, this, &WindowDialog::revalidate);
    connect(time_, &QComboBox::currentIndexChanged, this, &WindowDialog::revalidate);
    connect(signals_, &QListWidget::itemChanged, this, &WindowDialog::revalidate);
    connect(length_, &QSpinBox::valueChanged, this, &WindowDialog::revalidate);
    connect(stride_, &QSpinBox::valueChanged, this, &WindowDialog::revalidate);
    connect(name_, &QLineEdit::textChanged, this, &WindowDialog::revalidate);
    revalidate();
}

WindowSpec WindowDialog::spec() const {
    WindowSpec s;
    s.entity = entity_->currentData().toString().toStdString();
    s.time = time_->currentData().toString().toStdString();
    for (int i = 0; i < signals_->count(); ++i)
        if (signals_->item(i)->checkState() == Qt::Checked) s.signalColumns.push_back(signals_->item(i)->text().toStdString());
    s.length = length_->value();
    s.stride = stride_->value();
    return s;
}

std::string WindowDialog::datasetName() const { return name_->text().trimmed().toStdString(); }

QString WindowDialog::problem() const { return problem_->text(); }

void WindowDialog::revalidate() {
    Status st = data::transform::validateWindowSpec(spec(), base_);
    QString text;
    if (!st.isOk()) {
        text = QString::fromStdString(st.message());
        if (text.startsWith(QLatin1String("time windows: "))) text = text.mid(14);
        text[0] = text[0].toUpper();
    } else if (datasetName().empty()) {
        text = tr("Give the new dataset a name.");
    }
    problem_->setText(text);
    problem_->setVisible(!text.isEmpty());
    ok_->setEnabled(text.isEmpty());
}

}  // namespace eda::ui
