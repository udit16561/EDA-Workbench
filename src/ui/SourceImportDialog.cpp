#include "ui/SourceImportDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace eda::ui {

using data::SourceKind;

namespace {
QString tableLabel(const data::DatabaseTable& t) {
    return QString::fromStdString(t.schema.empty() ? t.name : t.schema + "." + t.name);
}
QString wordTableLabel(const data::DatabaseTable& t) {
    return QObject::tr("Table %1 (%2)").arg(QString::fromStdString(t.name), QString::fromStdString(t.note));
}
}  // namespace

SourceImportDialog::SourceImportDialog(SourceKind kind, const std::vector<std::filesystem::path>& files,
                                       const std::vector<data::DatabaseTable>& tables, QWidget* parent)
    : QDialog(parent), kind_(kind), files_(files), tables_(tables) {
    setObjectName("sourceImport");
    setWindowTitle(kind == SourceKind::Json       ? tr("Import JSON")
                   : kind == SourceKind::Database ? tr("Import from a database file")
                   : kind == SourceKind::Log      ? tr("Import log files")
                   : kind == SourceKind::WordTable ? tr("Import tables from a Word file")
                                                  : tr("Import documents"));
    auto* layout = new QVBoxLayout(this);
    const QString first = files.empty() ? QString() : QString::fromStdWString(files.front().filename().wstring());
    auto* intro = new QLabel(files.size() == 1 ? first : tr("%1 files, the first is %2").arg(files.size()).arg(first), this);
    intro->setObjectName("sectionHeader");
    layout->addWidget(intro);
    const auto hint = [&](const QString& text) {
        auto* l = new QLabel(text, this);
        l->setObjectName("muted");
        l->setWordWrap(true);
        layout->addWidget(l);
    };
    if (kind == SourceKind::Json) {
        flatten_ = new QCheckBox(tr("Turn nested fields into columns"), this);
        flatten_->setObjectName("source.flatten");
        flatten_->setChecked(true);
        layout->addWidget(flatten_);
        hint(tr("For example address.city. Lists, and nested fields when this is off, stay as JSON text."));
        auto* form = new QFormLayout;
        explode_ = new QLineEdit(this);
        explode_->setObjectName("source.explode");
        explode_->setPlaceholderText(tr("optional, such as items"));
        explode_->setToolTip(tr("The name of a top-level list field: each of its items becomes a row, with the other fields repeated"));
        form->addRow(tr("One row per item of the list"), explode_);
        layout->addLayout(form);
    } else if (kind == SourceKind::Log) {
        hint(tr("Each entry becomes a row with line, time, level and message. Lines without a time (such as a stack trace) "
                "stay with the entry above them. Discover > Logs then finds the message templates."));
    } else if (kind == SourceKind::Database || kind == SourceKind::WordTable) {
        hint(kind == SourceKind::WordTable
                 ? (tables.empty() ? tr("This document has no tables.") : tr("Choose the tables to import; each one becomes a dataset. The first row is the header."))
                 : tr("Choose the tables to import; each one becomes a dataset."));
        list_ = new QListWidget(this);
        list_->setObjectName("source.tables");
        for (const auto& t : tables) {
            auto* item = new QListWidgetItem(kind == SourceKind::WordTable ? wordTableLabel(t) : tableLabel(t), list_);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(tables.size() == 1 ? Qt::Checked : Qt::Unchecked);
        }
        layout->addWidget(list_, 1);
    } else {
        auto* form = new QFormLayout;
        name_ = new QLineEdit(files.size() == 1 ? QString::fromStdWString(files.front().stem().wstring()) : tr("Documents"), this);
        name_->setObjectName("source.name");
        form->addRow(tr("Dataset name"), name_);
        layout->addLayout(form);
        auto* whole = new QRadioButton(tr("One row per document"), this);
        whole->setObjectName("source.documents");
        whole->setChecked(true);
        paragraphs_ = new QRadioButton(tr("One row per paragraph"), this);
        paragraphs_->setObjectName("source.paragraphs");
        chunks_ = new QRadioButton(tr("One row per chunk, with page and section"), this);
        chunks_->setObjectName("source.chunks");
        chunks_->setToolTip(tr("Paragraphs (long ones cut after a sentence, at most 1,500 characters) with the document, PDF page and the heading above them"));
        layout->addWidget(whole);
        layout->addWidget(paragraphs_);
        layout->addWidget(chunks_);
        hint(tr("The text goes into the column \"text\", ready for Data → Group similar texts… Scanned pages (pictures of text) are not read."));
    }
    hint(tr("The data is copied into the project; the files are never changed."));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    import_ = buttons->button(QDialogButtonBox::Ok);
    import_->setText(tr("Import"));
    import_->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    if (list_) {
        const auto update = [this] { import_->setEnabled(!sources().empty()); };
        connect(list_, &QListWidget::itemChanged, this, update);
        update();
    }
    resize(460, sizeHint().height());
}

void SourceImportDialog::lock(const QString& reason) {
    auto* l = new QLabel(tr("Locked: %1").arg(reason), this);
    l->setObjectName("source.locked");
    l->setWordWrap(true);
    static_cast<QVBoxLayout*>(layout())->insertWidget(layout()->count() - 1, l);
    import_->setEnabled(false);
    import_->setToolTip(l->text());
}

std::vector<data::TableSource> SourceImportDialog::sources() const {
    std::vector<data::TableSource> out;
    data::TableSource s;
    s.kind = kind_;
    if (kind_ == SourceKind::Json) {
        s.flatten = flatten_->isChecked();
        s.explode = explode_->text().trimmed().toStdString();
        for (const auto& f : files_) {
            s.files = {f};
            s.name = QString::fromStdWString(f.stem().wstring()).toStdString();
            out.push_back(s);
        }
    } else if (kind_ == SourceKind::Log) {
        for (const auto& f : files_) {
            s.files = {f};
            s.name = QString::fromStdWString(f.stem().wstring()).toStdString();
            out.push_back(s);
        }
    } else if (kind_ == SourceKind::Database || kind_ == SourceKind::WordTable) {
        s.files = files_;
        for (int i = 0; i < list_->count(); ++i) {
            if (list_->item(i)->checkState() != Qt::Checked) continue;
            s.table = tables_[std::size_t(i)];
            s.name = kind_ == SourceKind::WordTable ? QString::fromStdWString(files_.front().stem().wstring()).toStdString() + " table " + s.table.name
                                                    : tableLabel(s.table).toStdString();
            out.push_back(s);
        }
    } else {
        s.files = files_;
        s.paragraphs = paragraphs_->isChecked();
        s.chunks = chunks_->isChecked();
        s.name = name_->text().trimmed().toStdString();
        out.push_back(s);
    }
    return out;
}

}  // namespace eda::ui
