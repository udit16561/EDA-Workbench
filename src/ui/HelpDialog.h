#pragma once
// AI week part 5: Help (offline), Help > Help… (F1). The user types a question; the built-in Help pages
// are searched by keywords at once (always available). With the AI pack, MiniLM ranks the sections by
// meaning instead; when the best one does not match well the answer is "I don't know" with every page
// to browse. With the Assistant, the local model answers in 1-5 sentences citing the sections (Sources).
// The page of the selected section is shown on the right.

#include <QDialog>

#include <cstdint>
#include <string>
#include <vector>

#include "assistant/Help.h"
#include "ui/Services.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTextBrowser;
class QWidget;

namespace eda::ui {

class HelpDialog : public QDialog {
    Q_OBJECT
public:
    explicit HelpDialog(Services services, QWidget* parent = nullptr);

    void ask(const QString& question);
    bool isBusy() const { return busy_ > 0; }
    QString answerText() const;               // the Assistant's answer, or "I don't know…" ("" while none)
    QStringList resultIds() const;            // section ids of the result list, in order
    QString shownSectionId() const { return shown_; }
    QString modeText() const;                 // what the search uses (keywords / by meaning / with answers)
    void showSection(const QString& id);

private:
    void setResults(const std::vector<const assistant::help::Section*>& sections, const std::vector<double>& scores);
    void showAllPages();
    void answerWith(const std::vector<const assistant::help::Section*>& top);
    void setAnswer(const QString& text, const QString& state, const std::vector<const assistant::help::Section*>& sources = {});
    bool semanticAvailable() const;

    Services services_;
    std::uint64_t generation_ = 0;  // results of an older question are ignored
    int busy_ = 0;
    QString shown_;
    std::vector<const assistant::help::Section*> given_;  // the sections the Assistant answered from (H1, H2, …)
    QLineEdit* query_ = nullptr;
    QPushButton* search_ = nullptr;
    QLabel* mode_ = nullptr;
    QLabel* note_ = nullptr;     // searching / could not answer
    QLabel* answer_ = nullptr;
    QWidget* sources_ = nullptr;  // one button per cited section
    QListWidget* results_ = nullptr;
    QTextBrowser* page_ = nullptr;
};

}  // namespace eda::ui
