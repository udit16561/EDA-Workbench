#pragma once
// v1.2 U2: Discover's Anomalies tab. Without `anomaly_score` and `is_anomaly` in the current dataset:
// an empty state with the one primary button "Find unusual rows…" and a "Try with a sample" link.
// With them: the card (made on first use): how many rows are flagged, the most unusual rows with, for
// each, the columns that make it unusual (computed by a job over all rows), and the actions Show rows
// (the grid lists the flagged rows), Show on charts (the flagged rows become the linked selection, so
// every chart highlights them) and Add to dashboard.

#include <QWidget>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "analytics/Anomalies.h"
#include "core/JobManager.h"
#include "data/charts/Gallery.h"
#include "ui/Services.h"

class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace eda::ui {

class EmptyState;

class AnomaliesView : public QWidget {
    Q_OBJECT
public:
    explicit AnomaliesView(Services services, QWidget* parent = nullptr);
    ~AnomaliesView() override;

    void setDataset(const std::optional<data::DatasetInfo>& dataset);
    // The columns an anomaly step used, so the card explains with them (also after a replay).
    void rememberColumns(int datasetId, const std::vector<std::string>& columns);

    EmptyState* empty() const { return empty_; }
    QTableWidget* table() const { return table_; }
    QPushButton* showRowsButton() const { return showRows_; }
    QPushButton* highlightButton() const { return highlight_; }
    QPushButton* tileButton() const { return tile_; }
    QString summary() const;
    const analytics::AnomalyProfile& profile() const { return profile_; }
    bool ready() const { return ready_; }
    data::charts::GallerySpec tileSpec() const;
    // The columns the card explains for `ds` (also the report's, v1.2 U8).
    std::vector<std::string> columnsFor(const data::DatasetInfo& ds) const;

signals:
    void findRequested();
    void trySampleRequested();
    void showRowsRequested();
    void highlightRequested(int datasetId);
    void dashboardTileRequested(const data::charts::GallerySpec& spec, const QString& note);

private:
    void ensureCard();
    void load();
    void showProfile();

    Services services_;
    std::optional<data::DatasetInfo> dataset_;
    std::map<int, std::vector<std::string>> columns_;
    analytics::AnomalyProfile profile_;
    QStackedWidget* stack_ = nullptr;
    EmptyState* empty_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* summary_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton* showRows_ = nullptr;
    QPushButton* highlight_ = nullptr;
    QPushButton* tile_ = nullptr;
    JobId job_{};
    bool running_ = false, ready_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
