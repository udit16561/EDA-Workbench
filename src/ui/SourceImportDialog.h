#pragma once

// Options before JSON files, database files or text documents are imported (data/import/SourceTables.h):
//  - JSON: nested fields as columns, or as JSON text;
//  - a database file: which tables to import (one dataset each);
//  - documents: one row per document or per paragraph, and the dataset name;
//  - log files (v1.2 U5): what the import finds (time, level, message), one dataset per file;
//  - documents as chunks and the tables of a Word file (v1.2 U6).

#include <QDialog>

#include <filesystem>
#include <vector>

#include "data/import/SourceTables.h"

class QCheckBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QRadioButton;

namespace eda::ui {

class SourceImportDialog : public QDialog {
    Q_OBJECT
public:
    // `tables` is for databases. All files have the same kind.
    SourceImportDialog(data::SourceKind kind, const std::vector<std::filesystem::path>& files,
                       const std::vector<data::DatabaseTable>& tables = {}, QWidget* parent = nullptr);
    // One import per dataset.
    std::vector<data::TableSource> sources() const;
    // Shows why these files cannot be imported here and disables Import.
    void lock(const QString& reason);

    QCheckBox* flattenBox() const { return flatten_; }
    QLineEdit* explodeEdit() const { return explode_; }
    QListWidget* tableList() const { return list_; }
    QRadioButton* paragraphsButton() const { return paragraphs_; }
    QRadioButton* chunksButton() const { return chunks_; }
    QLineEdit* nameEdit() const { return name_; }
    QPushButton* importButton() const { return import_; }

private:
    data::SourceKind kind_;
    std::vector<std::filesystem::path> files_;
    std::vector<data::DatabaseTable> tables_;
    QCheckBox* flatten_ = nullptr;
    QLineEdit* explode_ = nullptr;
    QListWidget* list_ = nullptr;
    QRadioButton* paragraphs_ = nullptr;
    QRadioButton* chunks_ = nullptr;
    QLineEdit* name_ = nullptr;
    QPushButton* import_ = nullptr;
};

}  // namespace eda::ui
