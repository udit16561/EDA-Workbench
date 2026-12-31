#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

#include "core/JobManager.h"

namespace eda::ui {

// Bridges the Qt-free JobManager onto the GUI thread. Every signal is emitted
// on the thread that owns this object (the GUI thread); worker-thread callbacks
// are marshalled through queued invocations, never executed on the UI directly.
class JobController : public QObject {
    Q_OBJECT
public:
    using UiCallback = std::function<void(const JobSnapshot&)>;

    explicit JobController(std::shared_ptr<JobManager> manager, QObject* parent = nullptr);
    ~JobController() override;

    // onFinishedUi runs on the GUI thread after the job reaches a terminal state.
    JobId submit(const QString& name, JobLane lane, JobFn fn, UiCallback onFinishedUi = {});
    bool cancel(JobId id);
    void cancelAll();
    bool pause(JobId id) { return manager_->pause(id); }
    bool resume(JobId id) { return manager_->resume(id); }
    std::size_t activeCount() const;
    JobManager& manager() { return *manager_; }

signals:
    void jobUpdated(const eda::JobSnapshot& snapshot);

private:
    std::shared_ptr<JobManager> manager_;
};

}  // namespace eda::ui

Q_DECLARE_METATYPE(eda::JobSnapshot)
