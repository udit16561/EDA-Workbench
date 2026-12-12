#pragma once

// Help → Diagnostics (UPGRADE_PLAN §4.1): environment, the Python worker integration check and the
// Arrow/Eigen interchange proofs. These stay available but no longer compete with user tasks on
// the Data toolbar or in the Jobs dock. Buttons are built from the Help → Diagnostics actions, so
// the menu, the command palette and this dialog run the same code.

#include <QDialog>
#include <QList>

#include <functional>

#include "core/JobManager.h"
#include "ui/MetricsMonitor.h"
#include "ui/Services.h"
#include "workers/WorkerCheck.h"

class QAction;
class QLabel;

namespace eda::ui {

class DiagnosticsDialog : public QDialog {
    Q_OBJECT
public:
    DiagnosticsDialog(Services services, QWidget* parent = nullptr);

    // Adds one button per action (call once, after the Help → Diagnostics actions exist).
    void setActions(const QList<QAction*>& actions);
    // Live process numbers (moved here from the status bar in v0.1.1): memory, UI lag, profile.
    void setMetrics(const MetricsSample& sample);
    QString metricsText() const;
    QString environmentText() const;
    // True if the configured Python worker can be started (venv present).
    bool workerAvailable() const;
    QString workerUnavailableReason() const;

    using WorkerCheckDone = std::function<void(const workers::WorkerCheckReport&, const JobSnapshot&)>;
    // Runs the native<->worker integration check as a background job (same path for the menu
    // action and for `--worker-check`). `done` runs on the GUI thread; without it a result box opens.
    void runWorkerCheck(WorkerCheckDone done = {});

signals:
    void workerCheckRunning(bool running);

private:
    Services services_;
    QLabel* env_ = nullptr;
    QLabel* metrics_ = nullptr;
};

}  // namespace eda::ui
