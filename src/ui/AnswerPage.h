#pragma once
// v1.5 L2: Explore > Answer, the analyst (assistant/Analyst.h). A question becomes at most 6 typed tool calls
// (planned by the model from column names and roles, or by the built-in rules when AI is off), the engine
// runs them in a job, and the answer cites its results ([r1]) with every number checked. Each result shows
// a chart chosen by rules (a fixed table, never queried again) and its statistical notes. The column roles
// are detected once per dataset and confirmed by the user (saved in the project); a vague word gets one
// clarifying question with a button per choice. Follow-ups, Explain simply / technically, Add to report,
// and Auto insights without a model.
#include <QWidget>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assistant/Analyst.h"
#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "ui/Services.h"

class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace eda::ui {

class SelectionModel;

class AnswerPage : public QWidget {
    Q_OBJECT
public:
    AnswerPage(Services services, SelectionModel* selection, QWidget* parent = nullptr);
    ~AnswerPage() override;

    void setDataset(std::optional<data::DatasetInfo> dataset);
    // The confirmed roles per dataset name, as saved (rolesJson); a project was opened or closed.
    void setSavedRoles(std::map<std::string, std::string> rolesByDataset);
    void ask();           // the question in the box (a follow-up when one was chosen)
    void autoInsights();  // without a model
    void editRoles();     // the roles dialog
    void confirmRoles();  // "Looks right"
    void refreshAi();     // the chip: who answers

    const std::optional<analytics::insight::RoleCard>& roles() const { return card_; }
    const std::vector<assistant::analyst::Run>& runs() const { return runs_; }
    bool busy() const { return job_ != 0; }
    QLineEdit* questionEdit() const { return question_; }
    QPushButton* answerButton() const { return answerBtn_; }
    QPushButton* autoButton() const { return autoBtn_; }
    QPushButton* rolesButton() const { return rolesBtn_; }
    QFrame* rolesBanner() const { return banner_; }
    QFrame* clarifyCard() const { return clarify_; }
    QLabel* modeChip() const { return chip_; }

    // {"confirmed": true, "roles": {column: role id}}
    static std::string rolesJson(const analytics::insight::RoleCard& card);
    static std::vector<std::pair<std::string, std::string>> rolesFromJson(const std::string& json);

signals:
    void rolesConfirmed(const QString& dataset, const QString& json);  // save in the project
    void addToReportRequested(const QJsonObject& entry);               // analyst::reportEntry
    void sampleRequested(int sample);                                  // data::samples::Sample of analystSamples()

private:
    void detectRoles();
    void start(const QString& question, bool automatic);
    void finished(assistant::analyst::Run run);
    void showClarify(const assistant::analyst::Run& run);
    QWidget* runCard(std::size_t index);
    QWidget* resultCard(const analytics::insight::Insight& r, bool withSummary);
    QWidget* chartOf(const analytics::insight::Insight& r);
    void explain(std::size_t index);
    void updateState();
    assistant::IChatBackend* backend() const;

    Services services_;
    SelectionModel* selection_;
    std::optional<data::DatasetInfo> dataset_;
    std::optional<analytics::insight::RoleCard> card_;
    std::map<std::string, std::string> saved_;
    std::vector<assistant::analyst::Run> runs_;
    std::vector<QLabel*> answerLabels_;
    std::vector<assistant::analyst::Style> styles_;
    std::optional<std::size_t> followUp_;
    int nextResult_ = 1;
    JobId job_ = 0;
    JobId rolesJob_ = 0;

    QLabel* chip_ = nullptr;
    QLineEdit* question_ = nullptr;
    QPushButton* answerBtn_ = nullptr;
    QPushButton* autoBtn_ = nullptr;
    QPushButton* rolesBtn_ = nullptr;
    QLabel* status_ = nullptr;
    QFrame* banner_ = nullptr;
    QLabel* bannerText_ = nullptr;
    QFrame* clarify_ = nullptr;
    QLabel* clarifyText_ = nullptr;
    QWidget* choices_ = nullptr;
    QWidget* samples_ = nullptr;
    QLabel* empty_ = nullptr;
    QVBoxLayout* list_ = nullptr;
};

}  // namespace eda::ui
