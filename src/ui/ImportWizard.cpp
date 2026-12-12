#include "ui/ImportWizard.h"

#include "ui/theme/Tokens.h"

#include <QCheckBox>
#include <algorithm>
#include <QSignalBlocker>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "ui/Icons.h"
#include "ui/JobController.h"

namespace eda::ui {

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

const std::vector<std::pair<data::ColumnKind, const char*>>& kindList() {
    static const std::vector<std::pair<data::ColumnKind, const char*>> k = {
        {data::ColumnKind::Text, "text"},         {data::ColumnKind::Integer, "integer"},
        {data::ColumnKind::Double, "double"},     {data::ColumnKind::Boolean, "boolean"},
        {data::ColumnKind::Date, "date"},         {data::ColumnKind::Timestamp, "timestamp"},
        {data::ColumnKind::Time, "time"},         {data::ColumnKind::Duration, "duration"}};
    return k;
}

bool needsFormat(data::ColumnKind k) {
    return k == data::ColumnKind::Date || k == data::ColumnKind::Timestamp || k == data::ColumnKind::Time;
}

QString defaultFormat(data::ColumnKind k) {
    switch (k) {
        case data::ColumnKind::Date: return QStringLiteral("%Y-%m-%d");
        case data::ColumnKind::Timestamp: return QStringLiteral("%Y-%m-%d %H:%M:%S");
        case data::ColumnKind::Time: return QStringLiteral("%H:%M:%S");
        default: return {};
    }
}

char charOf(const QComboBox* box) {
    const QString v = box->currentData().toString();
    return v.isEmpty() ? 0 : v.at(0).toLatin1();
}

QString fmtMB(std::uint64_t b) { return QLocale().toString(double(b) / (1024.0 * 1024.0), 'f', 1) + QStringLiteral(" MB"); }

enum ColumnCol { kName, kType, kFormat, kNulls, kIssue, kColumnCols };

}  // namespace

ImportWizard::ImportWizard(Services services, const std::filesystem::path& file, data::StorageMode mode, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), file_(file), mode_(mode) {
    setObjectName("importWizard");
    const QString fileName = QString::fromStdWString(file.filename().wstring());
    setWindowTitle(tr("Import %1").arg(fileName));
    resize(1100, 760);

    summary_ = new QLabel(tr("Detecting the file layout…"), this);
    summary_->setObjectName("importSummary");
    summary_->setWordWrap(true);
    name_ = new QLineEdit(QString::fromStdWString(file.stem().wstring()), this);
    name_->setObjectName("importName");

    // ---- dialect options
    delimiter_ = new QComboBox(this);
    delimiter_->setObjectName("importDelimiter");
    delimiter_->addItem(tr("Comma  ,"), QStringLiteral(","));
    delimiter_->addItem(tr("Semicolon  ;"), QStringLiteral(";"));
    delimiter_->addItem(tr("Tab"), QStringLiteral("\t"));
    delimiter_->addItem(tr("Pipe  |"), QStringLiteral("|"));
    header_ = new QCheckBox(tr("First row is the header"), this);
    header_->setObjectName("importHeader");
    skip_ = new QSpinBox(this);
    skip_->setObjectName("importSkip");
    skip_->setRange(0, 100000);
    skip_->setToolTip(tr("Lines before the header (report titles, # comments)"));
    encoding_ = new QComboBox(this);
    encoding_->setObjectName("importEncoding");
    encoding_->addItem(QStringLiteral("UTF-8"), QStringLiteral("utf-8"));
    encoding_->addItem(QStringLiteral("Latin-1 (ISO-8859-1)"), QStringLiteral("latin-1"));
    decimal_ = new QComboBox(this);
    decimal_->setObjectName("importDecimal");
    decimal_->addItem(tr("Point  1.5"), QStringLiteral("."));
    decimal_->addItem(tr("Comma  1,5"), QStringLiteral(","));
    thousands_ = new QComboBox(this);
    thousands_->setObjectName("importThousands");
    thousands_->addItem(tr("None"), QString());
    thousands_->addItem(tr("Comma  1,000"), QStringLiteral(","));
    thousands_->addItem(tr("Point  1.000"), QStringLiteral("."));
    fillDown_ = new QCheckBox(this);
    fillDown_->setObjectName("importFillDown");
    fillDown_->hide();
    connect(fillDown_, &QCheckBox::toggled, this, [this] { schedulePreview(); });
    nulls_ = new QLineEdit(this);
    nulls_->setObjectName("importNulls");
    nulls_->setPlaceholderText(tr("e.g. NaN, -, NA (empty cells are always missing)"));

    auto* opts = new QGroupBox(tr("File layout"), this);
    auto* form = new QFormLayout(opts);
    form->addRow(tr("Dataset name"), name_);
    form->addRow(tr("Delimiter"), delimiter_);
    form->addRow(tr("Lines to skip"), skip_);
    form->addRow(QString(), header_);
    form->addRow(tr("Encoding"), encoding_);
    form->addRow(tr("Decimal separator"), decimal_);
    form->addRow(tr("Thousands separator"), thousands_);
    form->addRow(tr("Missing-value tokens"), nulls_);
    form->addRow(QString(), fillDown_);

    warningList_ = new QListWidget(this);
    warningList_->setObjectName("importWarnings");
    warningList_->setWordWrap(true);
    auto* warnBox = new QGroupBox(tr("Findings"), this);
    auto* wl = new QVBoxLayout(warnBox);
    wl->addWidget(warningList_);

    auto* left = new QWidget(this);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(opts);
    leftLayout->addWidget(warnBox, 1);

    // ---- column plan + typed preview
    columns_ = new QTableWidget(0, kColumnCols, this);
    columns_->setObjectName("importColumns");
    columns_->setHorizontalHeaderLabels({tr("Column"), tr("Type"), tr("Format"), tr("Missing"), tr("Not convertible")});
    columns_->horizontalHeader()->setStretchLastSection(true);
    columns_->verticalHeader()->setDefaultSectionSize(theme::sizes().row + 8);  // with a list box
    columns_->setColumnWidth(kName, 260);
    columns_->setColumnWidth(kType, 120);
    columns_->setColumnWidth(kFormat, 170);
    preview_ = new QTableWidget(0, 0, this);
    preview_->setObjectName("importPreview");
    preview_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    preview_->verticalHeader()->setDefaultSectionSize(theme::sizes().row);
    preview_->setWordWrap(false);
    auto* previewBox = new QGroupBox(tr("Preview: first 100 rows as they will be imported"), this);
    auto* pl = new QVBoxLayout(previewBox);
    pl->addWidget(preview_);
    auto* colBox = new QGroupBox(tr("Columns"), this);
    auto* cl = new QVBoxLayout(colBox);
    cl->addWidget(columns_);
    auto* rightSplit = new QSplitter(Qt::Vertical, this);
    rightSplit->addWidget(colBox);
    rightSplit->addWidget(previewBox);
    rightSplit->setSizes({300, 380});

    auto* split = new QSplitter(this);
    split->addWidget(left);
    split->addWidget(rightSplit);
    split->setStretchFactor(1, 1);
    split->setSizes({340, 760});

    status_ = new QLabel(this);
    status_->setObjectName("importStatus");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    importBtn_ = buttons->addButton(mode == data::StorageMode::Imported ? tr("Import") : tr("Link"), QDialogButtonBox::AcceptRole);
    importBtn_->setObjectName("importAccept");
    importBtn_->setDefault(true);
    importBtn_->setEnabled(false);
    icons::set(importBtn_, QStringLiteral("file-up"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(status_, 1);
    bottom->addWidget(buttons);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(summary_);
    layout->addWidget(split, 1);
    layout->addLayout(bottom);

    previewTimer_ = new QTimer(this);
    previewTimer_->setSingleShot(true);
    previewTimer_->setInterval(250);
    connect(previewTimer_, &QTimer::timeout, this, &ImportWizard::runPreview);

    // Structural options re-run detection with overrides; the others only change the spec.
    auto resniff = [this] {
        if (!updating_) startSniff(true);
    };
    connect(delimiter_, &QComboBox::currentIndexChanged, this, resniff);
    connect(encoding_, &QComboBox::currentIndexChanged, this, resniff);
    connect(header_, &QCheckBox::toggled, this, resniff);
    connect(skip_, &QSpinBox::valueChanged, this, resniff);
    auto respec = [this] {
        if (!updating_) schedulePreview();
    };
    connect(decimal_, &QComboBox::currentIndexChanged, this, respec);
    connect(thousands_, &QComboBox::currentIndexChanged, this, respec);
    connect(nulls_, &QLineEdit::editingFinished, this, respec);
    connect(columns_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem*) {
        if (!updating_) schedulePreview();
    });

    startSniff(false);
}

QString ImportWizard::datasetName() const {
    const QString n = name_->text().trimmed();
    return n.isEmpty() ? QString::fromStdWString(file_.stem().wstring()) : n;
}

void ImportWizard::setDatasetName(const QString& name) { name_->setText(name); }

void ImportWizard::setBusy(bool busy) {
    pendingJobs_ += busy ? 1 : -1;
    importBtn_->setEnabled(pendingJobs_ == 0 && sniffed_.has_value());
}

void ImportWizard::startSniff(bool useOverrides) {
    data::CsvSniffOptions o;
    if (useOverrides && sniffed_) {
        o.forceDelimiter = charOf(delimiter_);
        o.forceSkipLines = skip_->value();
        o.forceHeader = header_->isChecked() ? 1 : 0;
        if (sniffed_->dialect.encoding != "utf-16") o.forceEncoding = encoding_->currentData().toString().toStdString();
    }
    const int gen = ++sniffGeneration_;
    auto result = std::make_shared<std::optional<data::CsvSniffResult>>();
    const auto path = file_;
    status_->setText(tr("Detecting…"));
    setBusy(true);
    QPointer<ImportWizard> self(this);
    services_.jobs->submit(
        tr("Detect layout of %1").arg(QString::fromStdWString(file_.filename().wstring())), JobLane::Interactive,
        [path, o, result](JobContext& ctx) mutable -> Status {
            o.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(data::CsvSniffResult r, data::sniffCsv(path, o));
            *result = std::move(r);
            return Status::ok();
        },
        [self, gen, result](const JobSnapshot& snap) {
            if (!self) return;
            self->setBusy(false);
            if (gen != self->sniffGeneration_) return;  // a newer detection is running
            if (snap.state == JobState::Completed && *result) {
                self->applySniff(**result);
            } else {
                const QString msg = qs(snap.error);
                self->status_->setText(tr("Detection failed: %1").arg(msg));
                emit self->failed(msg);
            }
        });
}

void ImportWizard::applySniff(const data::CsvSniffResult& r) {
    sniffed_ = r;
    warnings_ = r.warnings;
    updating_ = true;
    const auto& d = r.dialect;
    summary_->setText(tr("<b>%1</b> · %2 · %3 columns · %4%5")
                          .arg(QString::fromStdWString(file_.filename().wstring()).toHtmlEscaped(), fmtMB(r.fileBytes))
                          .arg(r.columns.size())
                          .arg(r.sampledWholeFile ? tr("whole file read for detection")
                                                  : tr("detected on %1 sampled").arg(fmtMB(r.sampledBytes)))
                          .arg(d.encoding == "utf-16" ? tr(" · UTF-16") : QString()));
    delimiter_->setCurrentIndex(std::max(0, delimiter_->findData(QString(QChar::fromLatin1(d.delimiter)))));
    skip_->setValue(d.skipLines);
    header_->setChecked(d.header);
    if (d.encoding == "utf-16") {
        encoding_->setEnabled(false);
    } else {
        encoding_->setCurrentIndex(std::max(0, encoding_->findData(qs(d.encoding))));
    }
    decimal_->setCurrentIndex(std::max(0, decimal_->findData(QString(QChar::fromLatin1(d.decimal)))));
    thousands_->setCurrentIndex(std::max(0, thousands_->findData(d.thousands ? QString(QChar::fromLatin1(d.thousands)) : QString())));
    QStringList toks;
    for (const auto& t : d.nullTokens) toks << qs(t);
    nulls_->setText(toks.join(QStringLiteral(", ")));

    fillCandidates_.clear();  // new layout: detect again from the next preview
    fillDetected_ = false;
    updateFillDown();
    columns_->setRowCount(int(r.columns.size()));
    for (int i = 0; i < int(r.columns.size()); ++i) {
        const auto& c = r.columns[std::size_t(i)];
        auto* nameItem = new QTableWidgetItem(qs(c.name));
        nameItem->setToolTip(tr("In the file: %1").arg(qs(c.rawName)));
        columns_->setItem(i, kName, nameItem);
        auto* box = new QComboBox(columns_);
        for (const auto& [k, label] : kindList()) box->addItem(QString::fromLatin1(label), int(k));
        box->setCurrentIndex(box->findData(int(c.kind)));
        columns_->setCellWidget(i, kType, box);
        connect(box, &QComboBox::currentIndexChanged, this, [this, i] { onKindChanged(i); });
        auto* fmt = new QTableWidgetItem(qs(c.format));
        if (!needsFormat(c.kind)) fmt->setFlags(fmt->flags() & ~Qt::ItemIsEditable);
        columns_->setItem(i, kFormat, fmt);
        const double total = double(c.values + c.nulls);
        auto* nullItem = new QTableWidgetItem(total > 0 ? QLocale().toString(100.0 * double(c.nulls) / total, 'f', 1) + QStringLiteral(" %") : QStringLiteral("—"));
        nullItem->setFlags(Qt::ItemIsEnabled);
        columns_->setItem(i, kNulls, nullItem);
        auto* issue = new QTableWidgetItem(c.nonConforming ? tr("%1 (e.g. \"%2\")").arg(c.nonConforming).arg(qs(c.example)) : QString());
        issue->setFlags(Qt::ItemIsEnabled);
        columns_->setItem(i, kIssue, issue);
    }

    warningList_->clear();
    for (const auto& w : r.warnings) {
        auto* it = new QListWidgetItem(qs(w.message), warningList_);
        it->setData(Qt::UserRole, qs(w.code));
        it->setIcon(icons::get(w.severity == "warning" ? QStringLiteral("octagon-exclamation-point") : QStringLiteral("info")));
    }
    if (r.warnings.empty()) new QListWidgetItem(tr("Nothing unusual found."), warningList_);
    updating_ = false;
    status_->setText(tr("Ready. Change any option or column type; the preview follows."));
    importBtn_->setEnabled(pendingJobs_ == 0);
    emit ready();
    schedulePreview();
}

void ImportWizard::onKindChanged(int row) {
    if (updating_) return;
    auto* box = qobject_cast<QComboBox*>(columns_->cellWidget(row, kType));
    const auto k = static_cast<data::ColumnKind>(box->currentData().toInt());
    QTableWidgetItem* fmt = columns_->item(row, kFormat);
    updating_ = true;
    if (needsFormat(k)) {
        fmt->setFlags(fmt->flags() | Qt::ItemIsEditable);
        if (fmt->text().isEmpty()) fmt->setText(defaultFormat(k));
    } else {
        fmt->setText(QString());
        fmt->setFlags(fmt->flags() & ~Qt::ItemIsEditable);
    }
    updating_ = false;
    schedulePreview();
}

void ImportWizard::setColumnKind(int col, data::ColumnKind kind, const QString& format) {
    auto* box = qobject_cast<QComboBox*>(columns_->cellWidget(col, kType));
    if (!box) return;
    if (!format.isEmpty()) columns_->item(col, kFormat)->setText(format);
    box->setCurrentIndex(box->findData(int(kind)));
}

QStringList ImportWizard::fillDownColumns() const {
    QStringList out;
    for (int i : fillCandidates_)
        if (i < columns_->rowCount() && columns_->item(i, kName)) out << columns_->item(i, kName)->text();
    return out;
}

void ImportWizard::updateFillDown() {
    const QStringList names = fillDownColumns();
    fillDown_->setVisible(!names.isEmpty());
    if (names.isEmpty()) return;
    const bool copy = mode_ == data::StorageMode::Imported;
    QSignalBlocker block(fillDown_);
    fillDown_->setText(tr("Fill down %1 (written only on the first row)").arg(names.join(QStringLiteral(", "))));
    fillDown_->setEnabled(copy);
    fillDown_->setChecked(copy);  // on by default when detected
    fillDown_->setToolTip(copy ? tr("Empty cells in these columns take the value above, as in the report.")
                               : tr("Needs the data copied into the project: the original file has no row order to follow."));
}

data::CsvImportSpec ImportWizard::spec() const {
    data::CsvImportSpec s;
    if (!sniffed_) return s;
    s.dialect = sniffed_->dialect;
    s.dialect.decimal = charOf(decimal_);
    s.dialect.thousands = charOf(thousands_);
    s.dialect.nullTokens.clear();
    for (const QString& t : nulls_->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (!t.trimmed().isEmpty()) s.dialect.nullTokens.push_back(t.trimmed().toStdString());
    }
    for (int i = 0; i < columns_->rowCount(); ++i) {
        data::CsvColumnSpec c;
        c.name = columns_->item(i, kName)->text().trimmed().toStdString();
        if (c.name.empty()) c.name = "column_" + std::to_string(i + 1);
        if (auto* box = qobject_cast<QComboBox*>(columns_->cellWidget(i, kType))) c.kind = static_cast<data::ColumnKind>(box->currentData().toInt());
        c.format = needsFormat(c.kind) ? columns_->item(i, kFormat)->text().trimmed().toStdString() : std::string();
        if (needsFormat(c.kind) && c.format.empty()) c.format = defaultFormat(c.kind).toStdString();
        c.fillDown = fillDown_->isChecked() && fillDown_->isEnabled() &&
                     std::find(fillCandidates_.begin(), fillCandidates_.end(), i) != fillCandidates_.end();
        s.columns.push_back(std::move(c));
    }
    return s;
}

void ImportWizard::schedulePreview() { previewTimer_->start(); }

void ImportWizard::runPreview() {
    if (!sniffed_) return;
    const int gen = ++previewGeneration_;
    const auto spec = this->spec();
    const auto path = file_;
    auto db = services_.database;
    auto result = std::make_shared<std::optional<data::CsvPreview>>();
    setBusy(true);
    QPointer<ImportWizard> self(this);
    services_.jobs->submit(
        tr("Preview %1").arg(QString::fromStdWString(file_.filename().wstring())), JobLane::Interactive,
        [db, path, spec, result](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Preview";
            EDA_ASSIGN_OR_RETURN(data::CsvPreview p, data::csvPreview(conn, path, spec, 100, ex));
            *result = std::move(p);
            return Status::ok();
        },
        [self, gen, result, spec](const JobSnapshot& snap) {
            if (!self) return;
            self->setBusy(false);
            if (gen != self->previewGeneration_) return;
            if (snap.state == JobState::Completed && *result) {
                if (!self->fillDetected_) {  // from the raw rows, before any fill-down
                    self->fillDetected_ = true;
                    self->fillCandidates_ = data::detectFillDown(**result);
                    self->updateFillDown();
                    if (!self->fillCandidates_.empty() && self->fillDown_->isChecked()) self->schedulePreview();
                }
                data::applyFillDown(**result, spec);  // the preview shows what the import produces
                const auto& p = **result;
                auto* t = self->preview_;
                t->clear();
                t->setColumnCount(int(p.columns.size()));
                QStringList headers;
                for (const auto& c : p.columns) headers << qs(c);
                t->setHorizontalHeaderLabels(headers);
                t->setRowCount(int(p.rows.size()));
                for (int r = 0; r < int(p.rows.size()); ++r) {
                    for (int c = 0; c < int(p.columns.size()); ++c) {
                        const auto& v = p.rows[std::size_t(r)][std::size_t(c)];
                        auto* it = new QTableWidgetItem(v ? qs(*v) : QString());
                        if (!v) it->setData(Qt::UserRole, true);  // NULL
                        t->setItem(r, c, it);
                    }
                }
                self->status_->setText(tr("Preview: %1 rows shown. Empty cells are missing values.").arg(p.rows.size()));
            } else {
                self->status_->setText(tr("Preview failed: %1").arg(qs(snap.error)));
            }
            emit self->previewUpdated();
        });
}

}  // namespace eda::ui
