#include "ui/JobsPage.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableView>
#include <QVBoxLayout>

#include "ui/JobController.h"
#include "ui/JobListModel.h"

namespace eda::ui {

JobsPage::JobsPage(Services services, QWidget* parent) : QWidget(parent), services_(std::move(services)) {
    model_ = new JobListModel(this);
    connect(services_.jobs, &JobController::jobUpdated, model_, &JobListModel::upsert);

    table_ = new QTableView(this);
    table_->setModel(model_);
    table_->setItemDelegateForColumn(JobListModel::Progress, new ProgressDelegate(table_));
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setColumnHidden(JobListModel::Lane, true);  // a scheduling detail (Diagnostics)
    table_->setColumnWidth(JobListModel::Id, 50);
    table_->setColumnWidth(JobListModel::Name, 300);
    table_->setColumnWidth(JobListModel::Lane, 90);
    table_->setColumnWidth(JobListModel::State, 90);
    table_->setColumnWidth(JobListModel::Progress, 140);
    table_->setColumnWidth(JobListModel::Rows, 110);
    table_->setColumnWidth(JobListModel::Time, 150);

    auto* pauseBtn = new QPushButton(tr("Pause / resume selected"), this);
    pauseBtn->setToolTip(tr("Long jobs that run in batches stop after the current batch and continue where they stopped"));
    connect(pauseBtn, &QPushButton::clicked, this, &JobsPage::togglePauseSelected);
    auto* cancelBtn = new QPushButton(tr("Cancel selected"), this);
    auto* cancelAllBtn = new QPushButton(tr("Cancel all"), this);
    connect(cancelBtn, &QPushButton::clicked, this, &JobsPage::cancelSelected);
    connect(cancelAllBtn, &QPushButton::clicked, services_.jobs, &JobController::cancelAll);
    auto* buttons = new QHBoxLayout;
    auto* jobsHeader = new QLabel(tr("BACKGROUND JOBS"), this);
    jobsHeader->setObjectName("sectionHeader");
    buttons->addWidget(jobsHeader);
    buttons->addStretch();
    buttons->addWidget(pauseBtn);
    buttons->addWidget(cancelBtn);
    buttons->addWidget(cancelAllBtn);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(buttons);
    layout->addWidget(table_, 1);
}

void JobsPage::togglePauseSelected() {
    const auto rows = table_->selectionModel()->selectedRows();
    for (const QModelIndex& idx : rows) {
        const JobId id = model_->jobIdAt(idx.row());
        if (const auto s = services_.jobs->manager().snapshot(id)) {
            if (s->paused) services_.jobs->resume(id);
            else services_.jobs->pause(id);
        }
    }
}

void JobsPage::cancelSelected() {
    const auto rows = table_->selectionModel()->selectedRows();
    for (const QModelIndex& idx : rows) services_.jobs->cancel(model_->jobIdAt(idx.row()));
}

}  // namespace eda::ui
