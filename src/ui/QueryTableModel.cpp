#include "ui/QueryTableModel.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

#include <QBrush>
#include <QColor>
#include <QFont>
#include <QPointer>

#include <algorithm>
#include <climits>

#include "core/Logger.h"
#include "core/SafeText.h"
#include "ui/JobController.h"

namespace eda::ui {

QueryTableModel::QueryTableModel(Services services, QObject* parent)
    : QAbstractTableModel(parent), services_(std::move(services)) {}

void QueryTableModel::setDataset(std::optional<data::DatasetInfo> dataset) {
    beginResetModel();
    dataset_ = std::move(dataset);
    truncated_ = dataset_ && dataset_->rowCount > kMaxViewRows;
    windowStart_ = 0;
    cache_.clear();
    lru_.clear();
    pending_.clear();
    failed_.clear();
    ++generation_;  // any in-flight result now belongs to a previous dataset
    inFlight_.reset();
    endResetModel();
}

int QueryTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid() || !dataset_) return 0;
    return static_cast<int>(std::min(dataset_->rowCount - std::min(windowStart_, dataset_->rowCount), kMaxViewRows));
}

int QueryTableModel::showRow(std::uint64_t row) {
    if (!dataset_ || dataset_->rowCount == 0) return 0;
    row = std::min(row, dataset_->rowCount - 1);
    if (row < windowStart_ || row >= windowStart_ + kMaxViewRows) {
        // the row near the middle of the new window, so scrolling either way stays inside it (pages are cached by
        // dataset row, so they stay valid)
        const std::uint64_t half = kMaxViewRows / 2;
        std::uint64_t start = row > half ? row - half : 0;
        start = std::min(start, dataset_->rowCount > kMaxViewRows ? dataset_->rowCount - kMaxViewRows : 0);
        beginResetModel();
        windowStart_ = start - start % kPageRows;
        endResetModel();
    }
    return static_cast<int>(row - windowStart_);
}

int QueryTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid() || !dataset_) return 0;
    return static_cast<int>(dataset_->columns.size());
}

bool QueryTableModel::isNumericColumn(int column) const {
    const std::string& t = dataset_->columns[static_cast<std::size_t>(column)].type;
    for (const char* p : {"INT", "DOUBLE", "FLOAT", "DECIMAL", "REAL", "NUMERIC"})
        if (t.find(p) != std::string::npos) return true;
    return false;
}

const data::PreviewPage* QueryTableModel::lookup(qint64 page) const {
    auto it = cache_.find(page);
    if (it == cache_.end()) return nullptr;
    lru_.splice(lru_.begin(), lru_, it->second.second);  // mark as most recently used
    return it->second.first.get();
}

QVariant QueryTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || !dataset_) return {};
    const std::uint64_t row = windowStart_ + static_cast<std::uint64_t>(index.row());
    const qint64 page = static_cast<qint64>(row / kPageRows);
    const auto rowInPage = static_cast<std::uint32_t>(row % kPageRows);
    const auto col = static_cast<std::uint32_t>(index.column());

    switch (role) {
        case Qt::DisplayRole: {
            if (const auto* p = lookup(page)) {
                if (rowInPage >= p->rowCount) return {};
                return p->isNull(rowInPage, col) ? QStringLiteral("NULL")
                                                 : QString::fromUtf8(p->cell(rowInPage, col));
            }
            if (failed_.contains(page)) return QStringLiteral("⚠ error");
            request(page);
            return QStringLiteral("…");
        }
        case Qt::ForegroundRole: {
            const auto* p = lookup(page);
            if (!p || (rowInPage < p->rowCount && p->isNull(rowInPage, col))) return QBrush(theme::colors(isDarkTheme()).muted);
            return {};
        }
        case Qt::FontRole: {
            const auto* p = lookup(page);
            if (p && rowInPage < p->rowCount && p->isNull(rowInPage, col)) {
                QFont f;
                f.setItalic(true);
                return f;
            }
            return {};
        }
        case Qt::TextAlignmentRole:
            return int(isNumericColumn(index.column()) ? (Qt::AlignRight | Qt::AlignVCenter)
                                                       : (Qt::AlignLeft | Qt::AlignVCenter));
        default: return {};
    }
}

QVariant QueryTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (!dataset_) return {};
    if (orientation == Qt::Horizontal) {
        if (section < 0 || section >= columnCount()) return {};
        const auto& c = dataset_->columns[static_cast<std::size_t>(section)];
        if (role == Qt::DisplayRole) return QString::fromStdString(c.name);
        if (role == Qt::ToolTipRole) return QString::fromStdString(c.name + " : " + c.type);
        return {};
    }
    if (role == Qt::DisplayRole) return QString::number(static_cast<qulonglong>(windowStart_ + static_cast<std::uint64_t>(section) + 1));
    return {};
}

void QueryTableModel::request(qint64 page) const {
    if (inFlight_ == page) return;
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (*it == page) {  // already wanted: move to the back (most recent)
            pending_.erase(it);
            break;
        }
    }
    pending_.push_back(page);
    while (pending_.size() > kMaxPendingPages) pending_.pop_front();  // drop the oldest (scrolled past)
    pump();
}

void QueryTableModel::pump() const {
    if (inFlight_ || pending_.empty() || !dataset_ || !services_.jobs) return;
    const qint64 page = pending_.back();  // LIFO: newest viewport first
    pending_.pop_back();
    if (cache_.count(page)) {
        pump();
        return;
    }
    inFlight_ = page;

    const std::uint64_t gen = generation_;
    const data::DatasetInfo ds = *dataset_;
    auto db = services_.database;
    auto holder = std::make_shared<std::pair<PagePtr, QString>>();
    QPointer<QueryTableModel> self(const_cast<QueryTableModel*>(this));  // model may be destroyed mid-fetch

    services_.jobs->submit(
        tr("Load rows of %1").arg(QString::fromStdString(ds.name)), JobLane::Interactive,
        [db, ds, page, holder](JobContext& ctx) -> Status {
            auto conn = data::Connection::connect(db);
            if (!conn) return conn.status();
            data::ExecuteOptions opts;
            opts.token = &ctx.token();
            auto result = data::fetchPreviewPage(*conn, ds, static_cast<std::uint64_t>(page) * kPageRows, kPageRows, opts);
            if (!result) {
                holder->second = QString::fromStdString(result.status().toString());
                return result.status();
            }
            holder->first = std::make_shared<const data::PreviewPage>(std::move(*result));
            return Status::ok();
        },
        [self, gen, page, holder](const JobSnapshot&) {
            if (self) self->onPage(gen, page, holder->first, holder->second);
        });
}

void QueryTableModel::onPage(std::uint64_t generation, qint64 page, PagePtr result, const QString& error) const {
    if (generation != generation_) {  // dataset changed while fetching
        ++staleDropped_;
        return;
    }
    inFlight_.reset();
    if (!result) {
        failed_.insert(page);
        logWarn("ui", "Preview page fetch failed", {field("page", static_cast<std::int64_t>(page)), field("error", logSafeError(error.toStdString()))});
        emit const_cast<QueryTableModel*>(this)->fetchFailed(error);
    } else {
        lru_.push_front(page);
        cache_[page] = {result, lru_.begin()};
        ++pagesFetched_;
        while (cache_.size() > kMaxCachedPages) {
            cache_.erase(lru_.back());
            lru_.pop_back();
        }
        auto* self = const_cast<QueryTableModel*>(this);
        const qint64 firstRow = page * static_cast<qint64>(kPageRows) - static_cast<qint64>(windowStart_);  // view row
        const int first = static_cast<int>(std::clamp<qint64>(firstRow, 0, rowCount()));
        const int last = static_cast<int>(std::min<qint64>(rowCount() - 1, firstRow + static_cast<qint64>(kPageRows) - 1));
        if (firstRow >= 0 && last >= first && columnCount() > 0)
            emit self->dataChanged(index(first, 0), index(last, columnCount() - 1),
                                   {Qt::DisplayRole, Qt::ForegroundRole, Qt::FontRole});
        emit self->pageLoaded(page, result->fetchMs);
    }
    pump();
}

}  // namespace eda::ui
