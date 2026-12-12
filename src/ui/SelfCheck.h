#pragma once
// System check (Help > System check… and EDAWorkbench.exe --selfcheck): what this PC offers, whether the
// installation is complete, and which features are locked and why. The report is meant to be shared: it
// holds no data, file names of the user or computer name, and the user's folder appears as %USERPROFILE%.

#include <QDialog>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <vector>

#include "ui/Services.h"

class QPlainTextEdit;
class QLabel;
class QPushButton;

namespace eda::ui {

struct SelfCheckFolder {
    QString name;
    std::filesystem::path path;
    bool required = true;  // the app cannot work without writing there
};

// Collected on the GUI thread; the check itself then runs in a job.
struct SelfCheckInput {
    QString appVersion;
    std::filesystem::path appDir;
    std::filesystem::path assistantDir;  // llama.cpp, empty = not installed
    std::vector<SelfCheckFolder> folders;
    QStringList screens;
    QStringList locked;    // "feature: reason"
    QStringList unlocked;
    QString databaseError;  // empty = the database opened
};

struct SelfCheckResult {
    bool passed = false;
    QStringList problems;
    QString report;  // plain text
};

SelfCheckInput collectSelfCheck(const Services& services, const QString& databaseError = {});
SelfCheckResult runSelfCheck(const SelfCheckInput& input);

// `text` with the folder `home` (either slash, any case) shown as %USERPROFILE%.
QString hideHomeFolder(QString text, const QString& home);

class SelfCheckDialog : public QDialog {
    Q_OBJECT
public:
    SelfCheckDialog(Services services, QWidget* parent = nullptr);
    QString reportText() const;

signals:
    void finished(bool passed);

private:
    void saveReport();

    Services services_;
    QLabel* summary_;
    QPlainTextEdit* text_;
    QPushButton* save_;
};

}  // namespace eda::ui
