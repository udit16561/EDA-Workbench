#include "ui/JobListModel.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

#include <QApplication>
#include <QColor>
#include <QLocale>
#include <QPainter>
#include <QStyleOptionProgressBar>

namespace eda::ui {

JobListModel::JobListModel(QObject* parent) : QAbstractTableModel(parent) {}

int JobListModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(rows_.size()); }
int JobListModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

JobId JobListModel::jobIdAt(int row) const {
    return row >= 0 && row < int(rows_.size()) ? rows_[std::size_t(row)].id : 0;
}

void JobListModel::upsert(const eda::JobSnapshot& s) {
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].id == s.id) {
            rows_[i] = s;
            emit dataChanged(index(int(i), 0), index(int(i), ColumnCount - 1));
            return;
        }
    }
    beginInsertRows({}, 0, 0);
    rows_.insert(rows_.begin(), s);
    endInsertRows();
    if (int(rows_.size()) > kMaxRows) {
        beginRemoveRows({}, kMaxRows, int(rows_.size()) - 1);
        rows_.resize(kMaxRows);
        endRemoveRows();
    }
}

QVariant JobListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const JobSnapshot& s = rows_[std::size_t(index.row())];
    if (role == Qt::UserRole && index.column() == Progress) {
        if (s.state == JobState::Completed) return 1.0;
        return s.progress.fraction;  // may be negative (indeterminate)
    }
    if (role == Qt::ForegroundRole && index.column() == State) {
        switch (s.state) {
            case JobState::Failed: return theme::colors(isDarkTheme()).dangerText;
            case JobState::Cancelled: return theme::colors(isDarkTheme()).warningText;
            case JobState::Completed: return theme::colors(isDarkTheme()).successText;
            default: return {};
        }
    }
    if (role == Qt::ToolTipRole && index.column() == Message) return QString::fromStdString(s.error);
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
        case Id: return QString::number(s.id);
        case Name: return QString::fromStdString(s.name);
        case Lane: return QString::fromLatin1(toString(s.lane));
        case State: return s.paused ? tr("Paused") : QString::fromLatin1(toString(s.state));
        case Progress: return {};
        case Rows:
            return s.progress.rowsProcessed ? QLocale().toString(qulonglong(s.progress.rowsProcessed)) : QString();
        case Time: {
            QString t = QString::number(s.runMs / 1000.0, 'f', 2) + " s";
            if (s.cancelLatencyMs >= 0) t += QStringLiteral(" (cancel %1 ms)").arg(s.cancelLatencyMs, 0, 'f', 0);
            // Time left from the rate so far, once there is enough progress to judge it.
            const double f = s.progress.fraction;
            if (!isTerminal(s.state) && !s.paused && f >= 0.02 && f < 1.0) {
                const double left = s.runMs / 1000.0 * (1.0 - f) / f;
                t += left < 90 ? tr(" · about %1 s left").arg(left, 0, 'f', 0)
                               : tr(" · about %1 min left").arg(left / 60.0, 0, 'f', 0);
            }
            return t;
        }
        case Message:
            return s.error.empty() ? QString::fromStdString(s.progress.stage) : QString::fromStdString(s.error);
        default: return {};
    }
}

QVariant JobListModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const char* names[] = {"ID", "Job", "Lane", "State", "Progress", "Rows", "Time", "Stage / message"};
    return section >= 0 && section < ColumnCount ? QString::fromLatin1(names[section]) : QVariant();
}

void ProgressDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const double f = index.data(Qt::UserRole).toDouble();
    QStyleOptionProgressBar bar;
    bar.rect = option.rect.adjusted(2, 3, -2, -3);
    bar.minimum = 0;
    bar.maximum = f < 0 ? 0 : 1000;  // 0/0 renders as indeterminate (busy)
    bar.progress = f < 0 ? 0 : int(f * 1000);
    bar.textVisible = f >= 0;
    bar.text = f >= 0 ? QString::number(f * 100.0, 'f', 0) + "%" : QString();
    bar.state = option.state | QStyle::State_Horizontal;
    QApplication::style()->drawControl(QStyle::CE_ProgressBar, &bar, painter);
}

}  // namespace eda::ui
