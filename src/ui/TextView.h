#pragma once
// v1.2 U4 a+b: Discover's Text tab. Without a text column: an empty state with "Try with a sample" (the
// support tickets). With one: the text column to work on, then two cards. "Text features" adds the
// chosen numbers and flags per row (text.extract, kind features). "Extract a pattern" takes the first
// match of a built-in pattern or of the user's own regular expression into a new typed column, with a
// live preview of the first 50 texts and how many texts match (a job, the SQL gate and DuckDB's own
// check of the pattern). Each action is a recipe step that makes a new dataset version.
// U4d/e (AI pack, locked with the reason without it): "Near-duplicates" finds texts at least as similar as
// the chosen cosine similarity (text.neardup, near_dup_group) and lists the groups (a click selects
// their rows); "Find rows like this" searches the texts by meaning (typed, or double-click a found row)
// and shows the top 50 with their scores. MainWindow runs both.
// U4f: "Fields (Assistant)" opens Extract fields… (FieldsDialog), locked with the reason without the Assistant.

#include <QWidget>

#include <map>
#include <optional>

#include "core/JobManager.h"
#include "data/transform/TextExtract.h"
#include "data/transform/TextSimilar.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTimer;

namespace eda::ui {

class EmptyState;
class SelectionModel;

class TextView : public QWidget {
    Q_OBJECT
public:
    TextView(Services services, SelectionModel* selection, QWidget* parent = nullptr);
    ~TextView() override;

    void setDataset(const std::optional<data::DatasetInfo>& dataset);

    EmptyState* empty() const { return empty_; }
    QComboBox* columnBox() const { return column_; }
    QTabWidget* sections() const { return sections_; }  // Structure, Similar texts, Fields (Assistant)
    QPushButton* fieldsButton() const { return fieldsBtn_; }
    QPushButton* documentsSampleLink() const { return docsSample_; }  // v1.2 U7
    QComboBox* patternBox() const { return pattern_; }
    QLineEdit* regexEdit() const { return regex_; }
    QComboBox* typeBox() const { return type_; }
    QLineEdit* outputEdit() const { return output_; }
    QPushButton* addFeaturesButton() const { return addFeatures_; }
    QPushButton* addPatternButton() const { return addPattern_; }
    QTableWidget* previewTable() const { return preview_; }
    // v1.4 S2: Extract a pattern with this column and regular expression (the preview runs; nothing is added)
    void usePattern(const QString& column, const QString& regex);
    QString previewSummary() const;
    bool previewReady() const { return ready_; }
    QCheckBox* featureBox(const std::string& id) const;
    data::transform::TextExtractSpec featureSpec() const;
    data::transform::TextExtractSpec patternSpec() const;

    // U4d/e
    struct Found {
        std::int64_t id = 0;  // rowid
        double score = 0;
        QString text;
    };
    QString similarLocked() const { return similarLocked_; }  // empty: the AI pack can compare texts
    QDoubleSpinBox* thresholdBox() const { return threshold_; }
    QPushButton* nearDupButton() const { return nearDupBtn_; }
    QTableWidget* nearDupTable() const { return dupTable_; }
    QString nearDupSummary() const;
    bool nearDupReady() const { return dupReady_; }
    void selectNearDupGroup(int row);
    // the text column a dataset's near_dup_group was made from (for the example texts)
    void setNearDupColumn(int datasetId, const std::string& column, double threshold);
    QLineEdit* searchEdit() const { return query_; }
    QPushButton* searchButton() const { return searchBtn_; }
    QTableWidget* searchTable() const { return found_; }
    QString searchSummary() const;
    void searchLike(int row);  // "Find rows like this": the text of a found row is the query
    void setSearchResults(const QString& message, const std::vector<Found>& found);

signals:
    void addRequested(const data::transform::TextExtractSpec& spec);
    void trySampleRequested();
    void tryDocumentsRequested();  // v1.2 U7: the sample documents, read as chunks
    void nearDupRequested(const data::transform::NearDupSpec& spec);
    void searchRequested(const std::string& column, const QString& query, std::optional<std::int64_t> rowId);
    void fieldsRequested(const std::string& column);

protected:
    void showEvent(QShowEvent* e) override;

private:
    void ensureCards();
    void patternChanged();
    void runPreview();
    void loadNearDuplicates();
    QWidget* buildSimilarCards();
    QWidget* buildFieldsCard();

    Services services_;
    SelectionModel* selection_ = nullptr;
    std::optional<data::DatasetInfo> dataset_;
    QStackedWidget* stack_ = nullptr;
    EmptyState* empty_ = nullptr;
    QPushButton* docsSample_ = nullptr;
    QWidget* cards_ = nullptr;
    QComboBox* column_ = nullptr;
    QTabWidget* sections_ = nullptr;
    std::vector<QCheckBox*> features_;
    QPushButton* addFeatures_ = nullptr;
    QComboBox* pattern_ = nullptr;
    QFormLayout* form_ = nullptr;
    QWidget* ownRow_ = nullptr;
    QLineEdit* regex_ = nullptr;
    QComboBox* type_ = nullptr;
    QLineEdit* output_ = nullptr;
    QLabel* problem_ = nullptr;
    QLabel* summary_ = nullptr;
    QTableWidget* preview_ = nullptr;
    QPushButton* addPattern_ = nullptr;
    QTimer* timer_ = nullptr;
    QString similarLocked_;
    QDoubleSpinBox* threshold_ = nullptr;
    QPushButton* nearDupBtn_ = nullptr;
    QLabel* dupSummary_ = nullptr;
    QTableWidget* dupTable_ = nullptr;
    bool dupReady_ = false;
    std::map<int, std::pair<std::string, double>> nearDupColumns_;
    QLineEdit* query_ = nullptr;
    QPushButton* searchBtn_ = nullptr;
    QLabel* searchSummary_ = nullptr;
    QTableWidget* found_ = nullptr;
    std::vector<Found> foundRows_;
    QPushButton* fieldsBtn_ = nullptr;
    JobId job_{};
    bool running_ = false;
    bool ready_ = false;
    bool outputEdited_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
