#include "ui/DiagnosticsDialog.h"

#include "ui/Icons.h"

#include <QAction>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <arrow/config.h>

#include "core/ProcessMetrics.h"
#include "data/duckdb/DuckDb.h"
#include "ui/JobController.h"

namespace eda::ui {

DiagnosticsDialog::DiagnosticsDialog(Services services, QWidget* parent)
    : QDialog(parent), services_(std::move(services)) {
    setObjectName("diagnosticsDialog");
    setWindowTitle(tr("Diagnostics"));
    resize(640, 420);

    const SystemInfo si = querySystemInfo();
    env_ = new QLabel(this);
    env_->setObjectName("diagnosticsEnvironment");
    env_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    env_->setWordWrap(true);
    env_->setText(tr("<b>Environment</b><br>%1 · %2 (%3 cores / %4 threads) · RAM %5 · %6<br>"
                     "DuckDB %7 (C API) · Arrow %8 · Qt %9<br>Workspace: <code>%10</code><br>Log: <code>%11</code>")
                      .arg(QString::fromStdString(si.osName), QString::fromStdString(si.cpuName))
                      .arg(si.physicalCores)
                      .arg(si.logicalCores)
                      .arg(QString::fromStdString(formatBytes(si.totalRamBytes)), QString::fromStdString(si.compiler),
                           QString::fromStdString(data::Database::libraryVersion()),
                           QString::fromLatin1(ARROW_VERSION_STRING), QString::fromLatin1(qVersion()),
                           QString::fromStdWString(services_.workspaceDir.wstring()).toHtmlEscaped(),
                           QString::fromStdWString(services_.logFile.wstring()).toHtmlEscaped()));

    metrics_ = new QLabel(tr("<b>Process</b><br>waiting for the first sample…"), this);
    metrics_->setObjectName("diagnosticsMetrics");
    metrics_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* header = new QLabel(tr("<b>Checks and interchange proofs</b> (background jobs; progress in Jobs)"), this);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(env_);
    layout->addSpacing(8);
    layout->addWidget(metrics_);
    layout->addSpacing(8);
    layout->addWidget(header);
}

void DiagnosticsDialog::setActions(const QList<QAction*>& actions) {
    auto* layout = static_cast<QVBoxLayout*>(this->layout());
    for (QAction* a : actions) {
        auto* btn = new QPushButton(a->text().remove(QLatin1Char('&')), this);
        btn->setObjectName(QStringLiteral("diag.") + a->objectName());
        btn->setToolTip(a->toolTip());
        icons::set(btn, a->property(icons::kProperty).toString());
        btn->setEnabled(a->isEnabled());
        btn->setMaximumWidth(420);
        connect(a, &QAction::enabledChanged, btn, &QPushButton::setEnabled);
        connect(btn, &QPushButton::clicked, a, &QAction::trigger);
        layout->addWidget(btn);
    }
    layout->addStretch(1);
}

QString DiagnosticsDialog::environmentText() const { return env_->text(); }
QString DiagnosticsDialog::metricsText() const { return metrics_->text(); }

void DiagnosticsDialog::setMetrics(const MetricsSample& s) {
    metrics_->setText(tr("<b>Process</b><br>RSS %1 (peak %2) · private %3<br>UI lag p95 %4 ms · max %5 ms<br>"
                         "Resource profile: %6 · DuckDB threads %7 · memory limit %8")
                          .arg(QString::fromStdString(formatBytes(s.memory.workingSetBytes)),
                               QString::fromStdString(formatBytes(s.memory.peakWorkingSetBytes)),
                               QString::fromStdString(formatBytes(s.memory.privateBytes)))
                          .arg(s.uiLagP95Ms, 0, 'f', 1)
                          .arg(s.uiLagMaxMs, 0, 'f', 1)
                          .arg(QString::fromStdString(services_.resourceProfile.empty() ? std::string("auto") : services_.resourceProfile))
                          .arg(services_.database ? services_.database->config().threads : 0)
                          .arg(QString::fromStdString(services_.database ? services_.database->config().memoryLimit : std::string())));
}

bool DiagnosticsDialog::workerAvailable() const { return workers::checkAvailability(services_.worker).available; }

QString DiagnosticsDialog::workerUnavailableReason() const {
    return QString::fromStdString(workers::checkAvailability(services_.worker).reason);
}

void DiagnosticsDialog::runWorkerCheck(WorkerCheckDone done) {
    auto report = std::make_shared<workers::WorkerCheckReport>();
    auto db = services_.database;
    const workers::WorkerConfig cfg = services_.worker;
    emit workerCheckRunning(true);
    services_.jobs->submit(
        tr("Worker integration check"), JobLane::Background,
        [db, cfg, report](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(*report, workers::runWorkerIntegrationCheck(db, cfg, &ctx.token(), ctx.progressFn()));
            return report->passed ? Status::ok() : Status(ErrorCode::Internal, "worker integration check failed");
        },
        [this, report, done](const JobSnapshot& snap) {
            emit workerCheckRunning(false);
            if (done) {
                done(*report, snap);
                return;
            }
            QString text;
            for (const auto& s : report->steps)
                text += QStringLiteral("%1  %2  %3\n").arg(s.passed ? "PASS" : "FAIL", QString::fromStdString(s.name),
                                                           QString::fromStdString(s.detail));
            QMessageBox box(report->passed ? QMessageBox::Information : QMessageBox::Warning, tr("Worker integration check"),
                            report->passed ? tr("The Python worker ran both jobs and returned valid results.")
                                           : tr("The worker check did not pass (%1).").arg(QString::fromLatin1(toString(snap.state))),
                            QMessageBox::Ok, this);
            box.setDetailedText(text + "\n" + QString::fromStdString(report->toJson()));
            box.exec();
        });
}

}  // namespace eda::ui
