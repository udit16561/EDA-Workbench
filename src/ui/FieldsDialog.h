#pragma once
// v1.2 U4f: Discover > Text > Fields > Extract fields… (assistant/FieldExtract.h, the text.fields step).
// The user lists fields (name, type, what to take, allowed values for a category). A one-time note says
// that this reads the text of each row with the local Assistant and that nothing leaves the PC. Preview
// runs the first 50 texts (a job, cancellable) and shows what the Assistant filled in; OK then fills in
// the fields of up to `rows` texts (5,000 by default) as a background job with progress and time left.

#include <QDialog>
#include <QJsonArray>

#include <string>
#include <vector>

#include "assistant/FieldExtract.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace eda::ui {

class FieldsDialog : public QDialog {
    Q_OBJECT
public:
    FieldsDialog(Services services, const data::DatasetInfo& base, const std::string& column, QWidget* parent = nullptr);
    ~FieldsDialog() override;
    static constexpr const char* kNoteKey = "assistant/fields-note-shown";
    static constexpr int kPreviewRows = 50;

    const data::DatasetInfo& base() const { return base_; }
    const std::string& column() const { return column_; }
    std::vector<assistant::FieldDef> fields() const;
    QJsonArray fieldsJson() const;  // as stored in the step
    int maxRows() const;
    std::string datasetName() const;

    QTableWidget* fieldTable() const { return table_; }
    void addField(const QString& name, const QString& type, const QString& description, const QString& allowed = {});
    QPushButton* previewButton() const { return preview_; }
    QPushButton* okButton() const { return ok_; }
    QSpinBox* rowsBox() const { return rows_; }
    QLabel* note() const { return note_; }
    QTableWidget* previewTable() const { return result_; }
    QString problem() const;
    QString summary() const;
    bool previewDone() const { return done_; }

private:
    void changed();
    void runPreview();
    void cancelPreview();

    Services services_;
    data::DatasetInfo base_;
    std::string column_;
    QLabel* note_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton* preview_ = nullptr;
    QSpinBox* rows_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* summary_ = nullptr;
    QTableWidget* result_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* ok_ = nullptr;
    JobId job_{};
    bool running_ = false;
    bool done_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
