#include "ui/Panels.h"

#include "ui/EmptyState.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "core/Logger.h"
#include "ui/JobController.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

// ---------------------------------------------------------------- LogPanel
LogPanel::LogPanel(QWidget* parent) : QWidget(parent) {
    log_ = new QPlainTextEdit(this);
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(2000);  // bounded memory
    log_->setLineWrapMode(QPlainTextEdit::NoWrap);
    log_->setObjectName("logView");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(log_);

    // Logger sinks run on arbitrary threads: hop to the GUI thread.
    QPointer<LogPanel> self(this);
    sinkId_ = Logger::instance().addSink([self](const LogRecord& rec) {
        if (!self) return;
        const QString line = QString::fromStdString(rec.toJson());
        QMetaObject::invokeMethod(self.data(), [self, line] { if (self) self->appendLine(line); }, Qt::QueuedConnection);
    });
}

LogPanel::~LogPanel() { Logger::instance().removeSink(sinkId_); }

void LogPanel::appendLine(const QString& line) { log_->appendPlainText(line); }

// ---------------------------------------------------------------- ProblemsPanel
ProblemsPanel::ProblemsPanel(JobController* jobs, QWidget* parent) : QWidget(parent) {
    tree_ = new QTreeWidget(this);
    tree_->setObjectName("problemsList");
    tree_->setRootIsDecorated(false);
    tree_->setHeaderLabels({tr("Time"), tr("Severity"), tr("Source"), tr("Message")});
    tree_->header()->setStretchLastSection(true);
    auto sizeColumns = [this, shown = 0]() mutable {
        const int body = theme::sizes().body;
        if (shown == body) return;  // keep the widths the user chose
        shown = body;
        tree_->setColumnWidth(0, 6 * body);
        tree_->setColumnWidth(1, 6 * body);
        tree_->setColumnWidth(2, 17 * body);
    };
    sizeColumns();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, sizeColumns);
    auto* clearBtn = new QPushButton(tr("Clear"), this);
    clearBtn->setProperty("ghost", true);
    connect(clearBtn, &QPushButton::clicked, this, &ProblemsPanel::clear);
    clearBtn_ = clearBtn;
    empty_ = new EmptyState("shield-check", tr("No problems. Warnings and errors from imports and checks appear here."), this);
    auto* bar = new QHBoxLayout;
    bar->addStretch();
    bar->addWidget(clearBtn);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(bar);
    layout->addWidget(empty_, 1);
    layout->addWidget(tree_, 1);
    updateEmpty();
    if (jobs) connect(jobs, &JobController::jobUpdated, this, &ProblemsPanel::onJob);
}

int ProblemsPanel::count() const { return tree_->topLevelItemCount(); }

void ProblemsPanel::addProblem(const QString& severity, const QString& source, const QString& message) {
    auto* item = new QTreeWidgetItem({QTime::currentTime().toString("HH:mm:ss"), severity, source, message});
    item->setToolTip(3, message);
    tree_->addTopLevelItem(item);
    updateEmpty();
    emit countChanged(count());
}

void ProblemsPanel::clear() {
    tree_->clear();
    updateEmpty();
    emit countChanged(0);
}

void ProblemsPanel::updateEmpty() {
    const bool none = tree_->topLevelItemCount() == 0;
    empty_->setVisible(none);
    tree_->setVisible(!none);
    clearBtn_->setVisible(!none);
}

void ProblemsPanel::onJob(const JobSnapshot& snap) {
    if (snap.state != JobState::Failed || reported_.contains(snap.id)) return;
    reported_.insert(snap.id);
    addProblem(tr("Error"), tr("Job: %1").arg(QString::fromStdString(snap.name)), QString::fromStdString(snap.error));
}

// ---------------------------------------------------------------- StepsPanel
StepsPanel::StepsPanel(QWidget* parent) : QWidget(parent) {
    list_ = new QListWidget(this);
    list_->setObjectName("stepsList");
    empty_ = new EmptyState("file-text", tr("No steps yet. Imports and decisions are listed here; with a project open they are replayed when you reopen it."), this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(empty_, 1);
    layout->addWidget(list_, 1);
    list_->hide();
}

int StepsPanel::count() const { return list_->count(); }

void StepsPanel::addStep(const QString& description) {
    list_->addItem(QStringLiteral("%1  %2").arg(list_->count() + 1).arg(description));
    empty_->hide();
    list_->show();
    list_->scrollToBottom();
}

}  // namespace eda::ui
