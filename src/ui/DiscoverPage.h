#pragma once
// v1.2 U1/U7: the Discover stage (after Explore): structure found without labels. One tab per kind of
// result (Clusters, Anomalies: ui/AnomaliesView.h); a tab whose feature is not there yet is locked (lock icon, tooltip). Clusters: without a `cluster`
// column in the current dataset an empty state with the one primary button "Find clusters…" and a
// "Try with a sample" link; with one, the cluster profile card: each cluster's size and how its
// columns differ from the average (a table and a radar chart), computed by a job over all rows.

#include <QWidget>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "analytics/Clusters.h"
#include "core/JobManager.h"
#include "data/charts/Gallery.h"
#include "ui/Services.h"

class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QTabWidget;
class QVBoxLayout;

namespace eda::ui {

class AnomaliesView;
class MapView;
class TextView;
class TextHealthView;
class LogsView;
class EmptyState;
class GalleryChart;
class SelectionModel;

class DiscoverPage : public QWidget {
    Q_OBJECT
public:
    DiscoverPage(Services services, SelectionModel* selection, QWidget* parent = nullptr);
    ~DiscoverPage() override;

    void setDataset(const std::optional<data::DatasetInfo>& dataset);
    // The columns a cluster.assign step used, so the profile shows them (also after a replay).
    void rememberClusterColumns(int datasetId, const std::vector<std::string>& columns);

    // The tabs and their views (made on first use: see build()).
    QTabWidget* tabs() const { return built()->tabs_; }
    AnomaliesView* anomalies() const { return built()->anomalies_; }
    MapView* map() const { return built()->map_; }
    TextView* text() const { return built()->text_; }
    TextHealthView* textHealth() const { return built()->textHealth_; }  // v1.4 S2
    LogsView* logs() const { return built()->logs_; }
    const std::optional<data::DatasetInfo>& dataset() const { return dataset_; }
    // The columns the cluster profile shows for `ds` (also the report's, v1.2 U8).
    std::vector<std::string> profileColumns(const data::DatasetInfo& ds) const;
    EmptyState* clustersEmpty() const { return built()->clustersEmpty_; }
    QPushButton* sampleLink() const { return built()->sampleLink_; }
    QTableWidget* profileTable() const { return table_; }
    GalleryChart* radar() const { return radar_; }
    QString profileSummary() const;
    const analytics::ClusterProfile& profile() const { return profile_; }
    bool profileReady() const { return ready_; }
    QPushButton* explainButton() const { return explain_; }
    QLabel* explanation() const { return explanation_; }
    QPushButton* tileButton() const { return tile_; }
    // The dashboard tile of the profile: a radar of the cluster averages over the profile columns (each
    // axis from the lowest to the highest cluster), or the rows per cluster with fewer than 3 columns.
    data::charts::GallerySpec tileSpec() const;

signals:
    void findClustersRequested();
    void trySampleRequested();
    void dashboardTileRequested(const data::charts::GallerySpec& spec, const QString& note);
    void viewsBuilt();  // once, when the tabs are made: connect to anomalies() here

protected:
    void showEvent(QShowEvent* e) override;

private:
    void build();
    DiscoverPage* built() const {
        const_cast<DiscoverPage*>(this)->build();
        return const_cast<DiscoverPage*>(this);
    }
    void apply();  // the current dataset into the built page
    QWidget* buildClustersTab();
    void ensureCard();
    void loadProfile();
    void showProfile();
    void explainClusters();
    void clearExplanation();

    Services services_;
    SelectionModel* selection_ = nullptr;
    std::optional<data::DatasetInfo> dataset_;
    std::map<int, std::vector<std::string>> clusterColumns_;
    analytics::ClusterProfile profile_;
    QTabWidget* tabs_ = nullptr;
    AnomaliesView* anomalies_ = nullptr;
    MapView* map_ = nullptr;
    TextView* text_ = nullptr;
    TextHealthView* textHealth_ = nullptr;
    LogsView* logs_ = nullptr;
    QStackedWidget* clustersStack_ = nullptr;
    EmptyState* clustersEmpty_ = nullptr;
    QPushButton* sampleLink_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* summary_ = nullptr;
    QTableWidget* table_ = nullptr;
    QVBoxLayout* radarBox_ = nullptr;
    GalleryChart* radar_ = nullptr;
    QPushButton* again_ = nullptr;
    QPushButton* explain_ = nullptr;
    QPushButton* tile_ = nullptr;
    QLabel* explainLocked_ = nullptr;
    QLabel* explanation_ = nullptr;
    QLabel* cited_ = nullptr;
    JobId job_{};
    bool running_ = false, ready_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
