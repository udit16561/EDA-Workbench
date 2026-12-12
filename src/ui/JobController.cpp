#include "ui/JobController.h"

#include <QMetaObject>
#include <QPointer>

namespace eda::ui {

JobController::JobController(std::shared_ptr<JobManager> manager, QObject* parent)
    : QObject(parent), manager_(std::move(manager)) {
    qRegisterMetaType<eda::JobSnapshot>();
    QPointer<JobController> self(this);
    manager_->setListener([self](const JobSnapshot& snap) {
        // Worker thread: hop to the GUI thread. QPointer guards against teardown.
        if (!self) return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, snap] {
                if (self) emit self->jobUpdated(snap);
            },
            Qt::QueuedConnection);
    });
}

JobController::~JobController() { manager_->setListener({}); }

JobId JobController::submit(const QString& name, JobLane lane, JobFn fn, UiCallback onFinishedUi) {
    QPointer<JobController> self(this);
    JobCallback onFinished;
    if (onFinishedUi) {
        onFinished = [self, cb = std::move(onFinishedUi)](const JobSnapshot& snap) {
            if (!self) return;
            QMetaObject::invokeMethod(
                self.data(),
                [self, cb, snap] {
                    if (self) cb(snap);
                },
                Qt::QueuedConnection);
        };
    }
    return manager_->submit(name.toStdString(), lane, std::move(fn), std::move(onFinished));
}

bool JobController::cancel(JobId id) { return manager_->cancel(id); }
void JobController::cancelAll() { manager_->cancelAll(); }
std::size_t JobController::activeCount() const { return manager_->activeCount(); }

}  // namespace eda::ui
