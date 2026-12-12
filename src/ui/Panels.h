#pragma once

// Dock panels of the main window (UPGRADE_PLAN §4.1): Log, Problems and Steps.

#include <QSet>
#include <QWidget>

#include "core/JobManager.h"

class QListWidget;
class QPlainTextEdit;
class QTreeWidget;

namespace eda::ui {

class JobController;

// Live structured log (JSON Lines) from the Logger, bounded to 2000 lines.
class LogPanel : public QWidget {
    Q_OBJECT
public:
    explicit LogPanel(QWidget* parent = nullptr);
    ~LogPanel() override;

public slots:
    void appendLine(const QString& line);

private:
    QPlainTextEdit* log_ = nullptr;
    int sinkId_ = 0;
};

// Every warning and error as one row: time, severity, source, message. Failed jobs are added
// automatically; later phases add import, timestamp, join and leakage findings with "Fix…".
class EmptyState;

class ProblemsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ProblemsPanel(JobController* jobs, QWidget* parent = nullptr);
    int count() const;

public slots:
    void addProblem(const QString& severity, const QString& source, const QString& message);
    void clear();

signals:
    void countChanged(int count);

private:
    void onJob(const eda::JobSnapshot& snap);
    void updateEmpty();
    QTreeWidget* tree_ = nullptr;
    EmptyState* empty_ = nullptr;
    QWidget* clearBtn_ = nullptr;
    QSet<JobId> reported_;
};

// Read-only list of what was done in this session. Editable, replayable recipe steps replace it in
// Phase 1 (projects and recipe).
class StepsPanel : public QWidget {
    Q_OBJECT
public:
    explicit StepsPanel(QWidget* parent = nullptr);
    int count() const;

public slots:
    void addStep(const QString& description);

private:
    QListWidget* list_ = nullptr;
    EmptyState* empty_ = nullptr;
};

}  // namespace eda::ui
