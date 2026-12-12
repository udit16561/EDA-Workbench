#pragma once

#include <QAbstractTableModel>
#include <QStyledItemDelegate>

#include <vector>

#include "core/JobManager.h"

namespace eda::ui {

// Table of recent jobs (newest first), updated from JobController::jobUpdated.
class JobListModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Id, Name, Lane, State, Progress, Rows, Time, Message, ColumnCount };
    static constexpr int kMaxRows = 200;

    explicit JobListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    JobId jobIdAt(int row) const;

public slots:
    void upsert(const eda::JobSnapshot& snapshot);

private:
    std::vector<JobSnapshot> rows_;  // index 0 = newest
};

// Paints the Progress column as a progress bar (indeterminate when unknown).
class ProgressDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

}  // namespace eda::ui
