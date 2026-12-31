#pragma once

#include <QAbstractTableModel>
#include <QSet>
#include <QString>

#include <cstdint>
#include <deque>
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>

#include "data/catalog/DatasetCatalog.h"
#include "data/catalog/PreviewPage.h"
#include "ui/Services.h"

namespace eda::ui {

// Virtualized, query-backed table model.
//
// - rowCount() reports the dataset's row count, but no rows are held up front.
// - data() serves cells from a bounded LRU cache of fixed-size pages. A miss
//   returns a placeholder and schedules an asynchronous page fetch on the
//   *interactive* job lane; the view is refreshed with dataChanged() when the
//   page arrives.
// - At most one fetch is in flight. Pending page requests are LIFO and bounded,
//   so fast scrolling never queues a backlog of stale queries; requests for a
//   previous dataset are discarded by a generation counter.
class QueryTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    static constexpr std::uint32_t kPageRows = 256;
    static constexpr std::size_t kMaxCachedPages = 64;   // ~16K rows resident at most
    static constexpr std::size_t kMaxPendingPages = 6;
    // v1.5 Z6: Qt's item views keep their total height in pixels as an int, so rows x row height must stay
    // under 2^31 (at 100M rows a header painted rows without end). The view gets a window of this many rows
    // at most (x 50 px = 2.0e9); Go to row moves the window. Row numbers in the header stay the dataset's own.
    static constexpr std::uint64_t kMaxViewRows = 40'000'000;

    explicit QueryTableModel(Services services, QObject* parent = nullptr);

    void setDataset(std::optional<data::DatasetInfo> dataset);
    const std::optional<data::DatasetInfo>& dataset() const { return dataset_; }

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    // Introspection for diagnostics and tests.
    std::size_t cachedPageCount() const { return cache_.size(); }
    std::uint64_t pagesFetched() const { return pagesFetched_; }
    std::uint64_t staleResultsDropped() const { return staleDropped_; }
    bool isTruncated() const { return truncated_; }  // more rows than one window (kMaxViewRows)
    std::uint64_t windowStart() const { return windowStart_; }
    // The view row of a dataset row (0-based); moves the window (a model reset) when the row is outside it.
    int showRow(std::uint64_t row);
    bool isIdle() const { return !inFlight_ && pending_.empty(); }  // no fetch running or wanted

signals:
    void pageLoaded(qint64 page, double fetchMs);
    void fetchFailed(const QString& message);

private:
    using PagePtr = std::shared_ptr<const data::PreviewPage>;

    const data::PreviewPage* lookup(qint64 page) const;
    void request(qint64 page) const;
    void pump() const;
    void onPage(std::uint64_t generation, qint64 page, PagePtr result, const QString& error) const;
    bool isNumericColumn(int column) const;

    Services services_;
    std::optional<data::DatasetInfo> dataset_;
    bool truncated_ = false;          // dataset larger than one window of kMaxViewRows rows
    std::uint64_t windowStart_ = 0;   // the dataset row of view row 0 (a multiple of kPageRows)

    // Mutable: data() is const in Qt's API but drives the cache.
    mutable std::unordered_map<qint64, std::pair<PagePtr, std::list<qint64>::iterator>> cache_;
    mutable std::list<qint64> lru_;  // front = most recently used
    mutable std::deque<qint64> pending_;
    mutable QSet<qint64> failed_;
    mutable std::optional<qint64> inFlight_;
    mutable std::uint64_t generation_ = 0;
    mutable std::uint64_t pagesFetched_ = 0;
    mutable std::uint64_t staleDropped_ = 0;
};

}  // namespace eda::ui
