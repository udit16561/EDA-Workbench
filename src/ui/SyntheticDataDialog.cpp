#include "ui/SyntheticDataDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>

namespace eda::ui {

SyntheticDataDialog::SyntheticDataDialog(const QString& defaultDir, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Generate synthetic dataset"));
    rows_ = new QComboBox(this);
    rows_->setEditable(true);
    for (const char* r : {"100000", "1000000", "5000000"}) rows_->addItem(QString::fromLatin1(r));
    rows_->setCurrentIndex(1);
    groups_ = new QSpinBox(this);
    groups_->setRange(1, 1000);
    groups_->setValue(50);
    seed_ = new QSpinBox(this);
    seed_->setRange(0, 1'000'000);
    seed_->setValue(42);
    dir_ = new QLineEdit(defaultDir, this);
    auto* browse = new QPushButton(tr("Browse…"), this);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Output folder"), dir_->text());
        if (!d.isEmpty()) dir_->setText(d);
    });
    import_ = new QCheckBox(tr("Import the generated Parquet file when done"), this);
    import_->setChecked(true);

    auto* dirRow = new QHBoxLayout;
    dirRow->addWidget(dir_, 1);
    dirRow->addWidget(browse);

    auto* form = new QFormLayout;
    form->addRow(tr("Rows"), rows_);
    form->addRow(tr("Machines (groups)"), groups_);
    form->addRow(tr("Seed"), seed_);
    form->addRow(tr("Output folder"), dirRow);
    form->addRow(QString(), import_);

    auto* note = new QLabel(tr("Writes one Parquet file: pressure, flow, temperature, vibration and state of several machines, one "
                               "row every 10 minutes, with a few known problems. The same numbers give the same data. Runs in the "
                               "background and can be cancelled."),
                            this);
    note->setWordWrap(true);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("Generate"));
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(note);
    layout->addWidget(bb);
    resize(560, sizeHint().height());
}

data::samples::SensorSpec SyntheticDataDialog::spec() const {
    data::samples::SensorSpec s;
    bool ok = false;
    const qulonglong rows = rows_->currentText().remove(',').toULongLong(&ok);
    s.rows = ok && rows > 0 ? rows : 1'000'000;
    s.machines = static_cast<std::uint32_t>(groups_->value());
    s.seed = static_cast<std::uint64_t>(seed_->value());
    return s;
}

QString SyntheticDataDialog::outputDir() const { return dir_->text(); }
QString SyntheticDataDialog::baseName() const { return QStringLiteral("synthetic_%1").arg(spec().rows); }
bool SyntheticDataDialog::importAfter() const { return import_->isChecked(); }

}  // namespace eda::ui
