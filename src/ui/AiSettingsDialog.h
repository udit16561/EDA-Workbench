#pragma once
// v1.3 K2/K1b/K7: Settings > AI. How the Assistant runs (Off, the default / Local / Cloud with the
// user's own key), the cloud provider (presets with a "Get a key" link and a dated note on free
// limits and training), model, base URL, key (masked; stored in Windows Credential Manager, never
// shown again), Test connection, the cloud extras, cost (session cap, prices), the call log, the
// network (proxy) and a read-only view of the Assistant's instructions (the charter).
// Also: the app-wide and per-project storage of the AI settings, the confirmation dialogs the router
// asks for (payload preview, level 3, cost cap), the call log and the first-run choice.

#include <QDialog>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "assistant/AiClient.h"
#include "assistant/AiRouter.h"
#include "ui/Services.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;

namespace eda::ui {

// App-wide (the settings file of the window, no key in it).
assistant::AiSettings loadAiSettings(const QString& iniPath);
void saveAiSettings(const QString& iniPath, const assistant::AiSettings& s);
bool aiModeChosen(const QString& iniPath);  // the first-run choice was made
assistant::NetworkOptions loadNetworkOptions(const QString& iniPath);
void saveNetworkOptions(const QString& iniPath, const assistant::NetworkOptions& o);
QString callLogPath(const QString& iniPath);  // next to the settings file

// Per project (project settings keys ai.*).
assistant::ProjectAi projectAiFrom(const std::map<std::string, std::string>& settings);
std::vector<std::pair<std::string, std::string>> projectAiValues(const assistant::ProjectAi& p);

// "1 · Schema and aggregates" … for the chip and the menus.
QString levelName(int level);
QString levelDetail(int level);

// The router's confirmations, shown on the GUI thread (the router calls them from a job thread).
void installAiHooks(assistant::AiRouter& router, QWidget* window);

class AiSettingsDialog : public QDialog {
    Q_OBJECT
public:
    // localState: "" = installed; else why Local cannot run (shown next to it).
    AiSettingsDialog(Services services, const QString& iniPath, const QString& localState, QWidget* parent = nullptr);
    assistant::AiSettings settings() const;
    assistant::NetworkOptions network() const;
    bool modeChanged() const;

    // For tests and screenshots.
    QComboBox* presetBox() const { return preset_; }
    QComboBox* tierBox() const { return tier_; }
    QComboBox* modelBox() const { return model_; }
    QLabel* estimateLabel() const { return estimate_; }
    QLabel* presetNote() const { return presetNote_; }
    QLineEdit* keyEdit() const { return key_; }
    QPushButton* testButton() const { return test_; }
    QLabel* testResult() const { return testResult_; }
    QRadioButton* modeButton(assistant::AiMode m) const;
    QTabWidget* tabs() const { return tabs_; }

protected:
    void changeEvent(QEvent* e) override;

private:
    void fill(const assistant::AiSettings& s);
    void presetChosen();
    void updateState();
    void saveKey();
    void removeKey();
    void testConnection();
    void showCharter();
    void showCallLog();
    assistant::ProviderSpec spec() const;
    void refreshKeySource();

    Services services_;
    QString ini_;
    assistant::AiSettings original_;
    assistant::AiSettings edited_;
    QTabWidget* tabs_ = nullptr;
    QButtonGroup* mode_ = nullptr;
    QRadioButton* off_ = nullptr;
    QRadioButton* local_ = nullptr;
    QRadioButton* cloud_ = nullptr;
    QWidget* cloudBox_ = nullptr;
    QComboBox* preset_ = nullptr;
    QLabel* presetNote_ = nullptr;
    QLabel* keyLink_ = nullptr;
    QComboBox* model_ = nullptr;
    QComboBox* tier_ = nullptr;      // v1.5 L3: Economy / Balanced / Best
    QLabel* tierLabel_ = nullptr;
    QLabel* estimate_ = nullptr;     // about USD x per analyst question
    QLineEdit* baseUrl_ = nullptr;
    QLabel* baseUrlLabel_ = nullptr;
    QLineEdit* key_ = nullptr;
    QLabel* keySource_ = nullptr;
    QPushButton* saveKey_ = nullptr;
    QPushButton* removeKey_ = nullptr;
    QPushButton* test_ = nullptr;
    QLabel* testResult_ = nullptr;
    QCheckBox* fallbackOn_ = nullptr;
    QLabel* fallbackNote_ = nullptr;
    QCheckBox* story_ = nullptr;
    QCheckBox* tools_ = nullptr;
    QCheckBox* review_ = nullptr;
    QCheckBox* images_ = nullptr;
    QDoubleSpinBox* cap_ = nullptr;
    QTableWidget* prices_ = nullptr;
    QCheckBox* contentLog_ = nullptr;
    QLineEdit* proxyHost_ = nullptr;
    QSpinBox* proxyPort_ = nullptr;
    QLineEdit* proxyUser_ = nullptr;
    QLineEdit* proxyPass_ = nullptr;
    QLineEdit* noProxy_ = nullptr;
    bool testing_ = false;
};

// The call log (Settings > AI > Call log…): one row per cloud call, no content; Export CSV.
class AiCallLogDialog : public QDialog {
    Q_OBJECT
public:
    AiCallLogDialog(const QString& logPath, QWidget* parent = nullptr);
    QTableWidget* table() const { return table_; }

private:
    QTableWidget* table_ = nullptr;
};

// First start: "How do you want to use the Assistant?" Off / Local / Cloud.
class AiFirstRunDialog : public QDialog {
    Q_OBJECT
public:
    AiFirstRunDialog(bool localInstalled, QWidget* parent = nullptr);
    assistant::AiMode choice() const { return choice_; }

private:
    assistant::AiMode choice_ = assistant::AiMode::Off;
};

}  // namespace eda::ui
