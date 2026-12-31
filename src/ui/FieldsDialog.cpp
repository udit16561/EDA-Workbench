#include "ui/FieldsDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cctype>

#include "data/duckdb/DuckDb.h"
#include "data/transform/TextSimilar.h"
#include "ui/JobController.h"

namespace eda::ui {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

enum Col { Name, Type, What, Allowed };

QStringList typeLabels() { return {QObject::tr("Text"), QObject::tr("Number"), QObject::tr("Date"), QObject::tr("Yes/no"), QObject::tr("Category")}; }

}  // namespace

FieldsDialog::FieldsDialog(Services services, const data::DatasetInfo& base, const std::string& column, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base), column_(column) {
    setObjectName("fieldsDialog");
    setWindowTitle(tr("Extract fields with the Assistant"));
    auto* lay = new QVBoxLayout(this);
    note_ = new QLabel(tr("This reads the text of each row with the local Assistant. Nothing leaves this PC."), this);
    note_->setObjectName("fieldsNote");
    note_->setWordWrap(true);
    note_->setProperty("severity", "info");
    note_->setVisible(!QSettings(QString::fromStdWString(services_.layoutFile.wstring()), QSettings::IniFormat).value(kNoteKey).toBool());
    lay->addWidget(note_);
    auto* intro = new QLabel(tr("Describe what to take from %1. Each field becomes a column; a text that does not give a field leaves it empty.").arg(qs(column_)), this);
    intro->setWordWrap(true);
    lay->addWidget(intro);

    table_ = new QTableWidget(0, 4, this);
    table_->setObjectName("fieldsTable");
    table_->setAccessibleName(tr("Fields to fill in"));
    table_->setHorizontalHeaderLabels({tr("Name"), tr("Type"), tr("What to take"), tr("Allowed values (comma-separated)")});
    table_->verticalHeader()->setVisible(false);
    table_->setColumnWidth(Name, fontMetrics().horizontalAdvance(QStringLiteral("wants_refund_x")) + 16);
    table_->horizontalHeader()->setSectionResizeMode(What, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(Allowed, QHeaderView::Stretch);
    table_->setMinimumHeight(fontMetrics().height() * 7);
    lay->addWidget(table_);
    auto* tools = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add field"), this);
    add->setObjectName("fieldsAdd");
    connect(add, &QPushButton::clicked, this, [this] { addField({}, QStringLiteral("text"), {}); });
    auto* remove = new QPushButton(tr("Remove field"), this);
    remove->setObjectName("fieldsRemove");
    connect(remove, &QPushButton::clicked, this, [this] {
        if (table_->currentRow() >= 0) table_->removeRow(table_->currentRow());
        changed();
    });
    tools->addWidget(add);
    tools->addWidget(remove);
    tools->addStretch(1);
    preview_ = new QPushButton(tr("Preview on %1 rows").arg(kPreviewRows), this);
    preview_->setObjectName("fieldsPreview");
    preview_->setToolTip(tr("The Assistant fills in the fields of the first %1 texts, so you can check them before the whole run").arg(kPreviewRows));
    connect(preview_, &QPushButton::clicked, this, &FieldsDialog::runPreview);
    tools->addWidget(preview_);
    lay->addLayout(tools);

    summary_ = new QLabel(this);
    summary_->setObjectName("fieldsSummary");
    summary_->setWordWrap(true);
    lay->addWidget(summary_);
    result_ = new QTableWidget(0, 1, this);
    result_->setObjectName("fieldsPreviewTable");
    result_->setAccessibleName(tr("Preview of the filled fields"));
    result_->setHorizontalHeaderLabels({tr("Text")});
    result_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    result_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    result_->verticalHeader()->setVisible(false);
    result_->setMinimumHeight(fontMetrics().height() * 8);
    lay->addWidget(result_, 1);

    auto* form = new QFormLayout;
    rows_ = new QSpinBox(this);
    rows_->setObjectName("fieldsRows");
    rows_->setRange(1, 100000);
    rows_->setGroupSeparatorShown(true);
    rows_->setValue(data::transform::kDefaultFieldRows);
    rows_->setToolTip(tr("The first texts in row order; the others stay empty. The Assistant takes a few seconds per text."));
    form->addRow(tr("Texts to fill in, at most"), rows_);
    name_ = new QLineEdit(qs(base_.name) + tr(" · fields"), this);
    name_->setObjectName("fieldsName");
    form->addRow(tr("New dataset"), name_);
    lay->addLayout(form);
    problem_ = new QLabel(this);
    problem_->setObjectName("fieldsProblem");
    problem_->setTextFormat(Qt::PlainText);
    problem_->setWordWrap(true);
    problem_->setProperty("severity", "warning");
    lay->addWidget(problem_);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = bb->button(QDialogButtonBox::Ok);
    ok_->setText(tr("Fill in the fields"));
    ok_->setObjectName("fieldsOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
    connect(table_, &QTableWidget::itemChanged, this, &FieldsDialog::changed);
    connect(name_, &QLineEdit::textChanged, this, &FieldsDialog::changed);
    addField({}, QStringLiteral("text"), {});
    resize(900, 640);
    changed();
}

FieldsDialog::~FieldsDialog() { cancelPreview(); }

void FieldsDialog::addField(const QString& name, const QString& type, const QString& description, const QString& allowed) {
    const QSignalBlocker block(table_);
    const int r = table_->rowCount();
    table_->insertRow(r);
    table_->setItem(r, Name, new QTableWidgetItem(name));
    auto* box = new QComboBox(table_);
    box->setObjectName(QStringLiteral("fieldsType%1").arg(r));
    const auto& ids = assistant::fieldTypes();
    const QStringList labels = typeLabels();
    for (std::size_t i = 0; i < ids.size(); ++i) box->addItem(labels[int(i)], qs(ids[i]));
    box->setCurrentIndex(std::max(0, box->findData(type)));
    connect(box, &QComboBox::currentIndexChanged, this, &FieldsDialog::changed);
    table_->setCellWidget(r, Type, box);
    table_->setItem(r, What, new QTableWidgetItem(description));
    table_->setItem(r, Allowed, new QTableWidgetItem(allowed));
    changed();
}

std::vector<assistant::FieldDef> FieldsDialog::fields() const {
    std::vector<assistant::FieldDef> out;
    for (int r = 0; r < table_->rowCount(); ++r) {
        assistant::FieldDef f;
        f.name = table_->item(r, Name) ? table_->item(r, Name)->text().trimmed().toStdString() : std::string();
        if (auto* box = qobject_cast<QComboBox*>(table_->cellWidget(r, Type))) f.type = box->currentData().toString().toStdString();
        f.description = table_->item(r, What) ? table_->item(r, What)->text().trimmed().toStdString() : std::string();
        if (f.type == "category" && table_->item(r, Allowed))
            for (const QString& v : table_->item(r, Allowed)->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
                if (!v.trimmed().isEmpty()) f.allowed.push_back(v.trimmed().toStdString());
        out.push_back(std::move(f));
    }
    return out;
}

QJsonArray FieldsDialog::fieldsJson() const {
    QJsonArray a;
    for (const auto& f : fields()) {
        QJsonArray allowed;
        for (const auto& v : f.allowed) allowed.append(qs(v));
        a.append(QJsonObject{{"name", qs(f.name)}, {"type", qs(f.type)}, {"description", qs(f.description)}, {"allowed", allowed}});
    }
    return a;
}

int FieldsDialog::maxRows() const { return rows_->value(); }
std::string FieldsDialog::datasetName() const { return name_->text().trimmed().toStdString(); }
QString FieldsDialog::problem() const { return problem_->text(); }
QString FieldsDialog::summary() const { return summary_->text(); }

void FieldsDialog::changed() {
    if (!ok_) return;  // still building
    cancelPreview();
    done_ = false;
    std::vector<std::string> taken;
    for (const auto& c : base_.columns) taken.push_back(c.name);
    std::string why = assistant::fieldsProblem(fields(), taken);
    for (const auto& f : fields())
        if (why.empty() && f.description.empty()) why = "'" + f.name + "': say what to take";
    if (why.empty() && datasetName().empty()) why = "give the new dataset a name";
    if (!why.empty()) why[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(why[0])));
    problem_->setText(qs(why));
    problem_->setVisible(!why.empty());
    preview_->setEnabled(why.empty() && services_.assistant != nullptr);
    ok_->setEnabled(false);
    ok_->setToolTip(tr("Preview first: check what the Assistant fills in"));
    summary_->setText(why.empty() ? tr("Preview the first %1 texts to check the fields.").arg(kPreviewRows) : QString());
}

void FieldsDialog::cancelPreview() {
    ++generation_;
    if (running_ && services_.jobs) services_.jobs->cancel(job_);
    running_ = false;
}

void FieldsDialog::runPreview() {
    if (!services_.assistant || !services_.jobs || !services_.database) return;
    cancelPreview();
    QSettings(QString::fromStdWString(services_.layoutFile.wstring()), QSettings::IniFormat).setValue(kNoteKey, true);  // the note was shown once
    data::transform::TextFieldsSpec spec;
    spec.column = column_;
    spec.maxRows = kPreviewRows;
    const auto defs = fields();
    for (const auto& f : defs) spec.fields.emplace_back(f.name, f.type);
    auto sql = data::transform::textFieldsInputSql(spec, base_);
    if (!sql) {
        problem_->setText(qs(sql.status().message()));
        problem_->show();
        return;
    }
    running_ = true;
    preview_->setEnabled(false);
    summary_->setText(tr("The Assistant is reading the first texts…"));
    struct Row {
        std::string text;
        assistant::FieldRow fields;
    };
    auto out = std::make_shared<std::vector<Row>>();
    job_ = services_.jobs->submit(
        tr("Preview of fields in %1").arg(qs(base_.name)), JobLane::Background,
        [db = services_.database, backend = services_.assistant, sql = *sql, defs, out, column = column_](JobContext& ctx) -> Status {
            std::vector<std::string> texts;
            {
                EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
                data::ExecuteOptions ex;
                ex.token = &ctx.token();
                EDA_ASSIGN_OR_RETURN(data::QueryResult qr, data::execute(conn, sql, ex));
                for (;;) {
                    EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
                    if (!c.valid()) break;
                    auto* ts = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(1)));
                    for (std::uint64_t r = 0; r < c.size(); ++r) texts.emplace_back(duckdb_string_t_data(&ts[r]), duckdb_string_t_length(ts[r]));
                }
            }
            for (std::size_t i = 0; i < texts.size(); ++i) {
                EDA_ASSIGN_OR_RETURN(assistant::FieldRow row, assistant::extractFields(*backend, defs, texts[i], &ctx.token(), column));
                out->push_back({texts[i], std::move(row)});
                ProgressUpdate u;
                u.fraction = double(i + 1) / double(texts.size());
                u.rowsProcessed = i + 1;
                u.rowsTotal = texts.size();
                u.stage = "Text " + std::to_string(i + 1) + " of " + std::to_string(texts.size());
                ctx.reportProgress(u);
            }
            return Status::ok();
        },
        [self = QPointer<FieldsDialog>(this), generation = generation_, out, defs](const JobSnapshot& snap) {
            if (!self || self->generation_ != generation) return;
            self->running_ = false;
            self->preview_->setEnabled(true);
            if (snap.state != JobState::Completed) {
                self->summary_->setText(snap.state == JobState::Cancelled ? tr("Preview stopped.") : tr("The preview failed: %1").arg(qs(snap.error)));
                return;
            }
            QStringList headers{tr("Text")};
            for (const auto& f : defs) headers << qs(f.name);
            self->result_->clear();
            self->result_->setColumnCount(int(headers.size()));
            self->result_->setHorizontalHeaderLabels(headers);
            self->result_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
            self->result_->setRowCount(int(out->size()));
            int invalid = 0;
            double ms = 0;
            for (int r = 0; r < int(out->size()); ++r) {
                const Row& x = (*out)[std::size_t(r)];
                auto* text = new QTableWidgetItem(qs(x.text));
                text->setToolTip(qs(x.text.substr(0, 1000)));
                self->result_->setItem(r, 0, text);
                for (std::size_t j = 0; j < defs.size(); ++j) {
                    auto* v = new QTableWidgetItem(x.fields.values[j] ? qs(*x.fields.values[j]) : QString());
                    if (x.fields.invalid) v->setToolTip(tr("The answer could not be read fully: %1").arg(qs(x.fields.problem)));
                    self->result_->setItem(r, int(j) + 1, v);
                }
                invalid += x.fields.invalid ? 1 : 0;
                ms += x.fields.ms;
            }
            const double perText = out->empty() ? 0 : ms / 1000.0 / double(out->size());
            QString text = perText < 0.05 ? tr("%1 texts read, under 0.1 s each.").arg(out->size())
                                          : tr("%1 texts read, about %2 s each.").arg(out->size()).arg(QLocale().toString(perText, 'f', 1));
            if (invalid) text += QLatin1Char(' ') + tr("%1 answers could not be read fully; their fields stay empty.").arg(invalid);
            self->summary_->setText(text);
            self->done_ = !out->empty();
            self->ok_->setEnabled(self->done_);
            self->ok_->setToolTip(tr("Fills in the fields of up to %1 texts as a background job (Jobs shows the time left)")
                                      .arg(QLocale().toString(self->maxRows())));
        });
}

}  // namespace eda::ui
