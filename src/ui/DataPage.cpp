#include "ui/DataPage.h"

#include "data/import/SourceTables.h"
#include "ui/Icons.h"

#include <QFileDialog>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTableView>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>

#include "analytics/ColumnSummaryService.h"
#include "core/ProcessMetrics.h"
#include "data/catalog/Approx.h"
#include "data/arrow/ArrowIpc.h"
#include "data/import/CsvSniffer.h"
#include "data/import/Xlsx.h"
#include "ui/HeaderCards.h"
#include "ui/ImportWizard.h"
#include "ui/EmptyState.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"
#include "ui/JobController.h"
#include "ui/QueryTableModel.h"

namespace eda::ui {

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }
QString fmtRows(std::uint64_t n) { return QLocale().toString(qulonglong(n)); }

data::ExecuteOptions jobExecOptions(JobContext& ctx, const std::string& stage) {
    data::ExecuteOptions opts;
    opts.token = &ctx.token();
    opts.progress = ctx.progressFn();
    opts.stage = stage;
    return opts;
}
}  // namespace

DataPage::DataPage(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    auto* toolbar = new QToolBar(tr("Data"), this);  // the title prefixes its commands in the palette
    toolbar->setIconSize({16, 16});
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    auto* importBtn = new QToolButton(toolbar);
    importBtn->setText(tr("Import data"));
    importBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    icons::set(importBtn, QStringLiteral("file-up"));
    importBtn->setToolTip(tr("Import a table (CSV, TSV, Excel, Parquet, JSON, SQLite, DuckDB) or documents (Word, PDF)"));
    importBtn->setPopupMode(QToolButton::MenuButtonPopup);
    auto* importMenu = new QMenu(importBtn);
    importMenu->setToolTipsVisible(true);
    importMenu->addAction(tr("Copy into project"), this, [this] { promptImport(data::StorageMode::Imported); })
        ->setToolTip(tr("Fast to explore; the original file is never changed."));
    importMenu->addAction(tr("Read original file (no copy)"), this, [this] { promptImport(data::StorageMode::Linked); })
        ->setToolTip(tr("Saves disk space; slower, because the file is read every time."));
    importBtn->setMenu(importMenu);
    connect(importBtn, &QToolButton::clicked, this, [this] { promptImport(data::StorageMode::Imported); });
    toolbar->addWidget(importBtn);

    QAction* removeAct = toolbar->addAction(tr("Remove"), this, &DataPage::removeSelected);
    icons::set(removeAct, QStringLiteral("trash"));
    removeAct->setToolTip(tr("Remove the selected dataset from this session (the source file is not touched)"));
    toolbar->addSeparator();
    toolbar->addWidget(new QLabel(tr(" Go to row "), toolbar));
    rowSpin_ = new QSpinBox(toolbar);
    rowSpin_->setRange(1, 1);
    rowSpin_->setGroupSeparatorShown(true);
    rowSpin_->setMinimumWidth(110);
    toolbar->addWidget(rowSpin_);
    icons::set(toolbar->addAction(tr("Go"), this, &DataPage::goToRow), QStringLiteral("arrow-right"));
    connect(rowSpin_, &QSpinBox::editingFinished, this, &DataPage::goToRow);

    list_ = new QListWidget(this);
    list_->setMinimumWidth(180);
    connect(list_, &QListWidget::currentRowChanged, this, &DataPage::onDatasetSelected);

    info_ = new QLabel(this);
    info_->setTextFormat(Qt::RichText);
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    info_->setWordWrap(true);
    info_->setObjectName("datasetInfo");

    model_ = new QueryTableModel(services_, this);
    connect(model_, &QueryTableModel::pageLoaded, this, [this](qint64, double ms) {
        lastPageMs_ = ms;
        refreshInfo();
    });
    connect(model_, &QueryTableModel::fetchFailed, this,
            [this](const QString& msg) { emit statusMessage(tr("Preview fetch failed: %1").arg(msg), 8000); });

    table_ = new QTableView(this);
    cards_ = new HeaderCards(table_);
    table_->setHorizontalHeader(cards_);
    cards_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(cards_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu* m = headerMenu(cards_->logicalIndexAt(pos));
        if (!m) return;
        m->setAttribute(Qt::WA_DeleteOnClose);
        m->popup(cards_->mapToGlobal(pos));
    });
    table_->setModel(model_);
    // Fixed row heights and column widths: the view never measures millions of rows.
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table_->verticalHeader()->setMinimumSectionSize(12);
    // Only when they change: Qt then visits every row, and a column loses the width the user chose.
    const auto sizeSections = [this] {
        const int row = theme::sizes().row, column = 10 * theme::sizes().body;
        if (table_->verticalHeader()->defaultSectionSize() != row) table_->verticalHeader()->setDefaultSectionSize(row);
        if (table_->horizontalHeader()->defaultSectionSize() != column) table_->horizontalHeader()->setDefaultSectionSize(column);
    };
    sizeSections();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, sizeSections);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table_->setAlternatingRowColors(true);
    table_->setSelectionBehavior(QAbstractItemView::SelectItems);
    table_->setWordWrap(false);

    auto* right = new QWidget(this);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(table_, 1);  // info_ lives in the main window's Inspector dock

    auto* left = new QWidget(this);
    auto* ll = new QVBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    auto* header = new QLabel(tr("DATASETS"), left);
    header->setObjectName("sectionHeader");
    ll->addWidget(header);
    ll->addWidget(list_, 1);

    auto* split = new QSplitter(this);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    split->setSizes({220, 900});

    empty_ = new EmptyState("table", tr("No datasets yet. Import a file to see its rows here."), this);
    empty_->setObjectName("dataEmpty");
    empty_->setAction(tr("Import data"));
    empty_->setTile("import", tr("Or try it with a sample"));  // v1.4 S6
    connect(empty_, &EmptyState::actionTriggered, this, [this] { promptImport(data::StorageMode::Imported); });
    split_ = split;

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 4, 8, 8);
    layout->addWidget(toolbar);
    layout->addWidget(empty_, 1);
    layout->addWidget(split, 1);
    split->hide();
    connect(this, &DataPage::datasetCountChanged, this, [this](int n) {
        empty_->setVisible(n == 0);
        split_->setVisible(n > 0);
    });
    refreshInfo();
}

std::optional<data::DatasetInfo> DataPage::currentDataset() const { return model_->dataset(); }

void DataPage::promptImport(data::StorageMode mode) {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, mode == data::StorageMode::Imported ? tr("Import datasets") : tr("Link datasets"), {},
        tr("Data files (*.csv *.tsv *.txt *.parquet *.pq *.xlsx *.xlsm *.json *.jsonl *.ndjson *.db *.sqlite *.sqlite3 *.db3 *.duckdb *.docx *.pdf *.md *.log);;"
           "CSV/TSV (*.csv *.tsv *.txt);;Excel (*.xlsx *.xlsm);;Parquet (*.parquet *.pq);;JSON (*.json *.jsonl *.ndjson);;"
           "Database files (*.db *.sqlite *.sqlite3 *.db3 *.duckdb);;Documents (*.docx *.pdf *.md);;Log files (*.log)"));
    QStringList direct, sources;
    for (const QString& f : files) {
        // CSV-like files go through the wizard; Parquet carries its own schema.
        const auto fmt = data::detectFormat(f.toStdWString());
        if (data::isExcelFile(f.toStdWString())) openExcelImport(f, mode);
        else if (fmt.isOk() && *fmt == data::SourceFormat::Csv) openCsvWizard(f, mode);
        else if (data::sourceKindOf(f.toStdWString())) sources << f;
        else direct << f;
    }
    if (!sources.isEmpty()) emit sourcesChosen(sources);
    if (!direct.isEmpty()) importFiles(direct, mode);
}

ImportWizard* DataPage::openCsvWizard(const QString& path, data::StorageMode mode, std::optional<ExcelOrigin> excel) {
    auto* wiz = new ImportWizard(services_, path.toStdWString(), mode, this);
    wiz->setAttribute(Qt::WA_DeleteOnClose);
    if (excel) {
        wiz->setWindowTitle(tr("Import %1, sheet %2").arg(QString::fromStdWString(excel->workbook.filename().wstring()), qs(excel->sheet)));
        wiz->setDatasetName(QString::fromStdWString(excel->workbook.stem().wstring()) + QStringLiteral(" - ") + qs(excel->sheet));
    }
    connect(wiz, &QDialog::accepted, this, [this, wiz, excel] {
        importCsv(wiz->file(), wiz->spec(), wiz->datasetName(), wiz->mode(), wiz->warnings(), false, std::nullopt, excel);
    });
    wiz->open();
    return wiz;
}

std::filesystem::path DataPage::excelCachePath(const std::filesystem::path& workbook, const std::string& sheet) const {
    std::filesystem::path base = services_.workspaceDir;
    if (base.empty()) base = std::filesystem::temp_directory_path() / "eda-workbench";
    const QByteArray key = QByteArray::fromStdString(project::sourceIdFor(workbook) + "|" + sheet);
    return base / "xlsx-cache" / (QCryptographicHash::hash(key, QCryptographicHash::Sha256).left(12).toHex().toStdString() + ".csv");
}

void DataPage::openExcelImport(const QString& path, data::StorageMode mode, const QString& sheet) {
    const std::filesystem::path workbook = path.toStdWString();
    auto sheets = std::make_shared<std::vector<data::XlsxSheetInfo>>();
    services_.jobs->submit(
        tr("Read sheets of %1").arg(QFileInfo(path).fileName()), JobLane::Interactive,
        [workbook, sheets](JobContext&) -> Status {
            EDA_ASSIGN_OR_RETURN(*sheets, data::listXlsxSheets(workbook));
            return Status::ok();
        },
        [this, path, workbook, sheets, mode, sheet](const JobSnapshot& snap) {
            if (snap.state != JobState::Completed) {
                emit csvImportFailed(QFileInfo(path).fileName(), qs(snap.error));
                return;
            }
            QString chosen = sheet;
            if (chosen.isEmpty()) {
                QStringList names;
                for (const auto& s : *sheets) names << qs(s.name) + (s.dimension.empty() ? QString() : QStringLiteral("   (%1)").arg(qs(s.dimension)));
                if (names.size() == 1) {
                    chosen = qs(sheets->front().name);
                } else {
                    bool ok = false;
                    const QString item = QInputDialog::getItem(this, tr("Choose a sheet"), tr("Sheet of %1:").arg(QFileInfo(path).fileName()), names, 0, false, &ok);
                    if (!ok) return;
                    chosen = qs((*sheets)[std::size_t(names.indexOf(item))].name);
                }
            }
            ExcelOrigin origin{workbook, chosen.toStdString()};
            const auto csv = excelCachePath(workbook, origin.sheet);
            services_.jobs->submit(
                tr("Convert sheet %1").arg(chosen), JobLane::Interactive,
                [origin, csv](JobContext& ctx) -> Status {
                    EDA_ASSIGN_OR_RETURN(auto st, data::xlsxSheetToCsv(origin.workbook, origin.sheet, csv, &ctx.token()));
                    (void)st;
                    return Status::ok();
                },
                [this, origin, csv, mode, path](const JobSnapshot& s2) {
                    if (s2.state != JobState::Completed) {
                        emit csvImportFailed(QFileInfo(path).fileName(), qs(s2.error));
                        return;
                    }
                    emit excelWizardOpened(openCsvWizard(QString::fromStdWString(csv.wstring()), mode, origin));
                });
        });
}

void DataPage::importCsv(const std::filesystem::path& path, const data::CsvImportSpec& spec, const QString& name,
                         data::StorageMode mode, std::vector<data::ImportWarning> warnings, bool fromRecipe,
                         std::optional<project::SourceRecord> expected, std::optional<ExcelOrigin> excel,
                         const std::string& stepOutput) {
    auto out = std::make_shared<CsvImportOutcome>();
    out->spec = spec;
    out->warnings = std::move(warnings);
    out->mode = mode;
    out->fromRecipe = fromRecipe;
    out->excel = excel;
    out->stepOutput = stepOutput;
    auto db = services_.database;
    auto* catalog = services_.catalog;
    const QString fileName = QString::fromStdWString((excel ? excel->workbook : path).filename().wstring());
    const std::string display = name.toStdString();
    services_.jobs->submit(
        tr("Import %1").arg(fileName), JobLane::Background,
        [db, catalog, path, mode, display, out, expected, excel](JobContext& ctx) -> Status {
            if (expected) {  // replay: compare with the source recorded at import (file system, so inside the job)
                const auto state = project::checkSource(*expected);
                if (state == project::SourceState::Missing) return Status(ErrorCode::NotFound, "source file not found: " + expected->path.generic_string());
                out->sourceChanged = state == project::SourceState::Changed;
            }
            // Excel: the workbook is the source; the sheet is (re)converted to the cached CSV first.
            EDA_ASSIGN_OR_RETURN(out->source, project::describeSource(excel ? excel->workbook : path, &ctx.token()));
            if (excel) {
                EDA_ASSIGN_OR_RETURN(auto st, data::xlsxSheetToCsv(excel->workbook, excel->sheet, path, &ctx.token()));
                (void)st;
            }
            EDA_ASSIGN_OR_RETURN(data::SourceFormat format, data::detectFormat(path));
            out->parquet = format == data::SourceFormat::Parquet;
            if (!out->parquet && out->spec.columns.empty()) {  // no wizard: the layout it would detect
                data::CsvSniffOptions sniff;
                sniff.token = &ctx.token();
                EDA_ASSIGN_OR_RETURN(data::CsvSniffResult r, data::sniffCsv(path, sniff));
                out->spec = data::specFromSniff(r);
                out->warnings = std::move(r.warnings);
            }
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ImportOptions opts;
            opts.mode = mode;
            opts.displayName = display;
            if (!out->parquet) opts.csv = out->spec;
            EDA_ASSIGN_OR_RETURN(out->info, catalog->importFile(conn, path, opts, jobExecOptions(ctx, "Importing")));
            return Status::ok();
        },
        [this, self = QPointer<DataPage>(this), out, fileName](const JobSnapshot& snap) {
            if (!self) return;  // the page (window) was closed while the import ran
            if (snap.state == JobState::Completed) {
                addDataset(out->info);
                emit statusMessage(tr("Loaded %1 (%2 rows) in %3 s").arg(qs(out->info.name), fmtRows(out->info.rowCount)).arg(snap.runMs / 1000.0, 0, 'f', 2), 6000);
                emit csvImported(*out);
            } else {
                emit csvImportFailed(fileName, snap.state == JobState::Cancelled ? tr("cancelled") : qs(snap.error));
            }
        });
}

void DataPage::importFiles(const QStringList& paths, data::StorageMode mode) {
    // Through importCsv, so every file is recorded in the project and replayed when it is reopened.
    for (const QString& path : paths) importCsv(path.toStdWString(), {}, {}, mode, {}, false);
    emit statusMessage(paths.size() == 1 ? tr("Loading 1 file; progress is in Jobs.") : tr("Loading %1 files; progress is in Jobs.").arg(paths.size()), 5000);
}

void DataPage::addDataset(const data::DatasetInfo& info) {
    auto* item = new QListWidgetItem(QStringLiteral("%1\n%2 · %3 rows").arg(qs(info.name), QString::fromLatin1(toString(info.mode)), fmtRows(info.rowCount)));
    item->setData(Qt::UserRole, info.id);
    item->setToolTip(QString::fromStdWString(info.source.wstring()));
    list_->addItem(item);
    list_->setCurrentItem(item);
    emit datasetAdded(tr("Import %1 → %2 (%3, %4 rows)")
                          .arg(QString::fromStdWString(info.source.filename().wstring()), qs(info.name),
                               QString::fromLatin1(toString(info.mode)), fmtRows(info.rowCount)));
    emit datasetCountChanged(list_->count());
    emit datasetLoaded(info);
}

int DataPage::datasetCount() const { return list_->count(); }

bool DataPage::selectDataset(int id) {
    for (int i = 0; i < list_->count(); ++i) {
        if (list_->item(i)->data(Qt::UserRole).toInt() == id) {
            list_->setCurrentRow(i);
            return true;
        }
    }
    return false;
}

std::optional<data::DatasetInfo> DataPage::currentBaseDataset() const {
    auto* item = list_->currentItem();
    if (!item) return std::nullopt;
    return services_.catalog->get(item->data(Qt::UserRole).toInt());
}

void DataPage::showSelection(std::optional<data::charts::Filter> filter) {
    const auto base = currentBaseDataset();
    const std::uint64_t gen = ++selectionGeneration_;
    if (!filter || filter->empty() || !base) {
        if (showingSelection_) {
            showingSelection_ = false;
            onDatasetSelected();
        }
        return;
    }
    showWhereSql(*base, data::charts::whereSql(*filter), gen);
}

void DataPage::showWhere(const std::string& predicate, const QString& label) {
    const auto base = currentBaseDataset();
    if (!base || predicate.empty()) return;
    (void)label;
    showWhereSql(*base, " WHERE " + predicate, ++selectionGeneration_);
}

void DataPage::showWhereSql(const data::DatasetInfo& baseInfo, const std::string& where, std::uint64_t gen) {
    const std::optional<data::DatasetInfo> base = baseInfo;
    auto db = services_.database;
    auto rows = std::make_shared<std::uint64_t>(0);
    const std::string view = data::quoteIdentifier("eda_selection_" + std::to_string(base->id));
    const std::string sql = "CREATE OR REPLACE VIEW " + view + " AS SELECT * FROM " + base->relation + where;
    services_.jobs->submit(
        tr("Select rows of %1").arg(qs(base->name)), JobLane::Interactive,
        [db, sql, view, rows](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_RETURN_IF_ERROR(data::executeStatement(conn, sql, jobExecOptions(ctx, "Selecting")));
            EDA_ASSIGN_OR_RETURN(std::int64_t n, data::queryInt64(conn, "SELECT count(*) FROM " + view, jobExecOptions(ctx, "Counting")));
            *rows = std::uint64_t(n);
            return Status::ok();
        },
        [self = QPointer<DataPage>(this), base, view, rows, gen](const JobSnapshot& snap) {
            if (!self || gen != self->selectionGeneration_ || snap.state != JobState::Completed) return;
            data::DatasetInfo v = *base;
            v.relation = view;
            v.mode = data::StorageMode::Linked;  // a view: pages with LIMIT/OFFSET
            v.rowCount = *rows;
            v.name = base->name + " (selection)";
            self->showingSelection_ = true;
            self->lastPageMs_ = -1.0;
            self->model_->setDataset(v);
            self->cards_->setProfiles(std::nullopt);
            self->rowSpin_->setRange(1, self->spinRows());
            self->refreshInfo();
            emit self->statusMessage(tr("Showing %1 selected rows").arg(fmtRows(*rows)), 6000);
        });
}

void DataPage::onDatasetSelected() {
    auto* item = list_->currentItem();
    std::optional<data::DatasetInfo> ds;
    if (item) ds = services_.catalog->get(item->data(Qt::UserRole).toInt());
    showingSelection_ = false;
    ++selectionGeneration_;
    lastPageMs_ = -1.0;
    model_->setDataset(ds);
    rowSpin_->setRange(1, spinRows());
    cards_->setProfiles(std::nullopt);
    if (ds) {
        const auto it = services_.profiles->find(ds->id);
        if (it != services_.profiles->end()) cards_->setProfiles(it->second);
        else loadProfiles(*ds);
    }
    refreshInfo();
    emit currentDatasetChanged(ds);
}

void DataPage::loadProfiles(const data::DatasetInfo& info) {
    auto db = services_.database;
    auto result = std::make_shared<std::optional<data::ColumnProfiles>>();
    const int id = info.id;
    services_.jobs->submit(
        tr("Profile columns of %1").arg(qs(info.name)), JobLane::Background,
        [db, info, result](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(data::ColumnProfiles p, data::profileColumns(conn, info, 16, 100000, jobExecOptions(ctx, "Profiling")));
            *result = std::move(p);
            return Status::ok();
        },
        [self = QPointer<DataPage>(this), id, result, info](const JobSnapshot& snap) {
            if (!self || snap.state != JobState::Completed || !*result) return;  // the page may be gone
            (*self->services_.profiles)[id] = **result;
            emit self->profileReady(id);
            const auto& cur = self->model_->dataset();
            if (cur && cur->id == id) self->cards_->setProfiles(**result);
            if ((*result)->sampled && !(*result)->distinctOfAllRows) self->refineDistinct(info, **result);
        });
}

// v1.5 Z2: progressive profile: the cards come from the sample at once; the distinct counts of all rows follow.
void DataPage::refineDistinct(const data::DatasetInfo& info, data::ColumnProfiles profiles) {
    auto db = services_.database;
    auto result = std::make_shared<data::ColumnProfiles>(std::move(profiles));
    const int id = info.id;
    services_.jobs->submit(
        tr("Count distinct values of %1").arg(qs(info.name)), JobLane::Background,
        [db, info, result](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            return data::countDistinctOfAllRows(conn, info, *result, jobExecOptions(ctx, "Distinct values"));
        },
        [self = QPointer<DataPage>(this), id, result](const JobSnapshot& snap) {
            if (!self || snap.state != JobState::Completed) return;
            const auto it = self->services_.profiles->find(id);
            if (it == self->services_.profiles->end()) return;  // the dataset was removed meanwhile
            // a count the user asked for exactly meanwhile (header menu) stays
            for (std::size_t i = 0; i < result->columns.size() && i < it->second.columns.size(); ++i)
                if (it->second.columns[i].distinctExact) result->columns[i] = it->second.columns[i];
            it->second = *result;
            const auto& cur = self->model_->dataset();
            if (cur && cur->id == id) self->cards_->setProfiles(*result);
        });
}

void DataPage::refreshInfo() {
    const auto& ds = model_->dataset();
    if (!ds) {
        info_->setText(tr("Select a dataset to see its details."));
        info_->setToolTip(QString());
        return;
    }
    const QString muted = theme::colors(isDarkTheme()).muted.name();
    QString cols;
    for (std::size_t i = 0; i < ds->columns.size() && i < 12; ++i)
        cols += (i ? ", " : "") + qs(ds->columns[i].name).toHtmlEscaped() + " <span style='color:" + muted + "'>" + friendlyColumnType(ds->columns[i].type) + "</span>";
    if (ds->columns.size() > 12) cols += tr(", … and %1 more").arg(ds->columns.size() - 12);
    const QString kind = ds->mode == data::StorageMode::Imported ? tr("copied into the project") : tr("read from the original file");
    QString text = QStringLiteral("<b>%1</b><br><span style='color:%2'>%3 · %4</span><br>")
                       .arg(qs(ds->name).toHtmlEscaped(), muted, QString::fromLatin1(toString(ds->format)), kind);
    text += tr("File: %1<br>").arg(QString::fromStdWString(ds->source.filename().wstring()).toHtmlEscaped());
    text += tr("Rows: <b>%1</b> &nbsp; Columns: <b>%2</b> &nbsp; File size: %3 &nbsp; Loaded in %4 s<br>")
                .arg(fmtRows(ds->rowCount))
                .arg(ds->columns.size())
                .arg(qs(formatBytes(ds->sourceBytes)))
                .arg(ds->importMs / 1000.0, 0, 'f', 2);
    if (model_->isTruncated())
        text += tr("The grid shows %1 rows at a time; Go to row reaches every row.").arg(fmtRows(QueryTableModel::kMaxViewRows)) + QStringLiteral("<br>");
    text += QStringLiteral("<span style='font-size:%1px'>").arg(theme::sizes().tiny) + cols + "</span>";
    info_->setText(text);
    // where the file is, and how the grid reads it, for whoever needs it
    info_->setToolTip(tr("%1\nThe grid reads %2 rows at a time (%3).")
                          .arg(QDir::toNativeSeparators(QString::fromStdWString(ds->source.wstring())))
                          .arg(QueryTableModel::kPageRows)
                          .arg(lastPageMs_ >= 0 ? tr("last page %1 ms").arg(lastPageMs_, 0, 'f', 1) : tr("not read yet")));
}

void DataPage::removeSelected() {
    auto* item = list_->currentItem();
    if (!item) return;
    const int id = item->data(Qt::UserRole).toInt();
    model_->setDataset(std::nullopt);
    delete list_->takeItem(list_->row(item));
    emit datasetCountChanged(list_->count());
    emit datasetRemoved(id);
    auto db = services_.database;
    auto* catalog = services_.catalog;
    services_.jobs->submit(tr("Remove dataset %1").arg(id), JobLane::Background, [db, catalog, id](JobContext&) -> Status {
        EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
        return catalog->drop(conn, id);
    });
    onDatasetSelected();
}

int DataPage::spinRows() const {  // every row of the dataset (the grid's window may be smaller), up to the spin box's int
    const auto& ds = model_->dataset();
    return ds ? static_cast<int>(std::clamp<std::uint64_t>(ds->rowCount, 1, INT_MAX)) : 1;
}

void DataPage::goToRow() {
    if (!model_->dataset()) return;
    const int column = std::max(0, table_->currentIndex().column());
    const int row = model_->showRow(static_cast<std::uint64_t>(rowSpin_->value() - 1));  // moves the grid's window if needed
    const QModelIndex idx = model_->index(row, column);
    table_->scrollTo(idx, QAbstractItemView::PositionAtTop);
    table_->setCurrentIndex(idx);
}

void DataPage::exportArrow() {
    const auto ds = model_->dataset();
    if (!ds) {
        emit statusMessage(tr("Select a dataset first."), 4000);
        return;
    }
    const QString target = QFileDialog::getSaveFileName(this, tr("Export to Arrow IPC file"), qs(ds->name) + ".arrow",
                                                        tr("Arrow IPC file (*.arrow)"));
    if (target.isEmpty()) return;
    auto db = services_.database;
    auto stats = std::make_shared<data::IpcExportStats>();
    const std::filesystem::path out = target.toStdWString();
    const data::DatasetInfo info = *ds;
    services_.jobs->submit(
        tr("Export %1 → Arrow IPC").arg(qs(ds->name)), JobLane::Background,
        [db, info, out, stats](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            // Imported tables stream directly by rowid window; linked views are materialized first.
            const auto source = info.mode == data::StorageMode::Imported
                                    ? data::StreamSource::table(info.relation)
                                    : data::StreamSource::query("SELECT * FROM " + info.relation);
            EDA_ASSIGN_OR_RETURN(*stats, data::exportToIpcFile(conn, source, out, jobExecOptions(ctx, "Streaming to Arrow IPC")));
            return Status::ok();
        },
        [this, stats, target](const JobSnapshot& snap) {
            if (snap.state == JobState::Completed) {
                const double mbps = stats->elapsedMs > 0 ? double(stats->fileBytes) / 1048576.0 / (stats->elapsedMs / 1000.0) : 0;
                QMessageBox::information(
                    this, tr("Arrow IPC export complete"),
                    tr("%1 rows in %2 record batches\n%3 written in %4 s (%5 MB/s)\n\n%6\n\nThe file can be memory-mapped "
                       "by any Arrow implementation (e.g. pyarrow.ipc.open_file).")
                        .arg(fmtRows(std::uint64_t(stats->rows)))
                        .arg(stats->batches)
                        .arg(qs(formatBytes(stats->fileBytes)))
                        .arg(stats->elapsedMs / 1000.0, 0, 'f', 2)
                        .arg(mbps, 0, 'f', 0)
                        .arg(target));
            } else if (snap.state == JobState::Failed) {
                QMessageBox::warning(this, tr("Arrow IPC export failed"), qs(snap.error));
            } else if (snap.state == JobState::Cancelled) {
                emit statusMessage(tr("Arrow export cancelled; partial file removed."), 6000);
            }
        });
}

void DataPage::summarizeColumn() {
    const auto ds = model_->dataset();
    const int colIdx = table_->currentIndex().column();
    if (!ds || colIdx < 0) {
        emit statusMessage(tr("Select a cell in a numeric column first."), 5000);
        return;
    }
    const auto& col = ds->columns[std::size_t(colIdx)];
    auto db = services_.database;
    auto report = std::make_shared<analytics::ColumnSummaryReport>();
    const std::string relation = ds->relation;
    const std::string column = col.name;
    services_.jobs->submit(
        tr("Summarize %1.%2").arg(qs(ds->name), qs(column)), JobLane::Background,
        [db, relation, column, report](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(*report, analytics::summarizeColumn(conn, relation, column, jobExecOptions(ctx, "Summarizing")));
            return Status::ok();
        },
        [this, report, column](const JobSnapshot& snap) {
            if (snap.state != JobState::Completed) {
                if (snap.state == JobState::Failed) QMessageBox::warning(this, tr("Summary failed"), qs(snap.error));
                return;
            }
            const auto& n = report->native;
            const auto& r = report->reference;
            auto row = [](const QString& k, double a, double b) {
                return QStringLiteral("<tr><td>%1</td><td align=right>%2</td><td align=right>%3</td></tr>")
                    .arg(k, QString::number(a, 'g', 12), QString::number(b, 'g', 12));
            };
            QString html = tr("<h3>%1</h3><table cellspacing=6><tr><th></th><th>Arrow → Eigen</th><th>DuckDB SQL</th></tr>")
                               .arg(qs(column));
            html += row(tr("count (finite)"), double(n.count), r.count) + row(tr("mean"), n.mean, r.mean) +
                    row(tr("variance (n−1)"), n.varianceSample, r.varianceSample) + row(tr("min"), n.min, r.min) +
                    row(tr("max"), n.max, r.max) + "</table>";
            html += tr("<p>NULL: %1 · NaN: %2 · ±inf: %3 (reported separately, excluded from moments)<br>"
                       "Max relative difference: %4<br>"
                       "Arrow fetch %5 ms (%6) · Eigen %7 ms · SQL reference %8 ms<br>"
                       "Chunks mapped zero-copy: %9 · compacted: %10</p>")
                        .arg(n.nulls).arg(n.nans).arg(n.infs)
                        .arg(report->maxRelativeDifference(), 0, 'e', 2)
                        .arg(report->fetchArrowMs, 0, 'f', 1).arg(qs(formatBytes(std::uint64_t(report->arrowBytes))))
                        .arg(report->eigenMs, 0, 'f', 1).arg(report->sqlMs, 0, 'f', 1)
                        .arg(n.zeroCopyChunks).arg(n.copiedChunks);
            QMessageBox box(QMessageBox::Information, tr("Column summary (interchange proof)"), {}, QMessageBox::Ok, this);
            box.setTextFormat(Qt::RichText);
            box.setText(html);
            box.exec();
        });
}

QMenu* DataPage::headerMenu(int logicalIndex) {
    const data::ColumnProfile* prof = cards_->profile(logicalIndex);
    const bool text = prof && prof->type == "VARCHAR";
    if (!prof || (!text && prof->distinctExact)) return nullptr;  // numbers cannot be free text; an exact count needs no re-run
    auto* m = new QMenu(this);
    m->setObjectName("headerMenu");
    const QString col = QString::fromStdString(prof->name);
    if (text) {
        QAction* a = m->addAction(prof->looksLikeText && !cards_->isTextColumn(prof->name) ? tr("Treat as free text (looks like text)")
                                                                                          : tr("Treat as free text"));
        a->setObjectName("action.header.text");
        a->setCheckable(true);
        a->setChecked(cards_->isTextColumn(prof->name));
        a->setToolTip(tr("Messages, notes, work orders: used for grouping and labelling. The data does not change."));
        connect(a, &QAction::toggled, this, [this, col](bool on) { emit textColumnToggled(col, on); });
    }
    if (!prof->distinctExact) {  // v1.5 Z2: Run exact for the estimated distinct count
        QAction* e = m->addAction(tr("Count distinct values exactly"));
        e->setObjectName("action.header.exactDistinct");
        e->setToolTip(tr("Now ≈ %1, estimated over all rows. The exact count reads every row in the background; you can cancel it in Jobs.")
                          .arg(QLocale().toString(qulonglong(prof->distinct))));
        connect(e, &QAction::triggered, this, [this, col] { countDistinctExactly(col); });
    }
    return m;
}

void DataPage::countDistinctExactly(const QString& column) {
    const auto& ds = model_->dataset();
    if (!ds) return;
    auto db = services_.database;
    const data::DatasetInfo info = *ds;
    const std::string name = column.toStdString();
    auto result = std::make_shared<std::optional<data::approx::Value>>();
    services_.jobs->submit(
        tr("Count distinct values of %1").arg(column), JobLane::Background,
        [db, info, name, result](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            EDA_ASSIGN_OR_RETURN(data::approx::Value v, data::approx::distinctExact(conn, info.relation, data::quoteIdentifier(name), jobExecOptions(ctx, "Counting")));
            *result = v;
            return Status::ok();
        },
        [self = QPointer<DataPage>(this), id = info.id, name, column, result](const JobSnapshot& snap) {
            if (!self || snap.state != JobState::Completed || !*result) return;
            auto it = self->services_.profiles->find(id);
            if (it == self->services_.profiles->end()) return;
            for (auto& p : it->second.columns)
                if (p.name == name) {
                    p.distinct = p.distinctLo = p.distinctHi = std::uint64_t((*result)->value);
                    p.distinctExact = true;
                }
            const auto& cur = self->model_->dataset();
            if (cur && cur->id == id) self->cards_->setProfiles(it->second);
            emit self->statusMessage(tr("%1 has %2 distinct values (exact)").arg(column, QLocale().toString(qulonglong((*result)->value))), 8000);
        });
}

}  // namespace eda::ui
