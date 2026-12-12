#pragma once
// v1.1 D: Explore as a dashboard. Pages of tiles on a 12-column grid: gallery charts and slicers, dragged
// by their title bar and resized by the corner grip, snapping to the grid (a tile pushes the ones it
// covers down; KPI cards stay on top). Each page keeps its own filters. All of it is saved in the
// project (per dataset); a page exports as PNG or PDF and goes into the HTML report.

#include <QJsonObject>
#include <QWidget>

#include <functional>
#include <map>
#include <optional>

#include "ui/DashboardModel.h"
#include "ui/Services.h"

class QLabel;
class QPushButton;
class QScrollArea;
class QTabBar;
class QTimer;

namespace eda::ui {

class ChartView;
class EmptyState;
class SelectionModel;
class DashboardTileFrame;

class DashboardView : public QWidget {
    Q_OBJECT
public:
    DashboardView(Services services, SelectionModel* selection, QWidget* parent = nullptr);

    void setDataset(const std::optional<data::DatasetInfo>& dataset);
    void activate();  // shown again: the page's filters become the selection
    // Every dataset's dashboard (the project setting "dashboards": dataset name -> dashboard).
    QJsonObject json() const;
    void load(const QJsonObject& all);
    int lastSkipped() const { return skipped_; }  // tiles and filters left out by the last load

    const Dashboard& dashboard() const { return dash_; }
    int currentPage() const { return dash_.current; }
    void setCurrentPage(int index);
    int addPage(const QString& name = {});
    void renamePage(int index, const QString& name);
    void removePage(int index);

    ChartView* addChartTile(const data::charts::GallerySpec& spec, const std::string& note = {});
    ChartView* addSlicerTile(const std::string& column = {});
    void removeTile(std::size_t index);
    // Final night O2: the last removed tile comes back (the "Tile removed · Undo" bar, or Ctrl+Z while it shows).
    bool undoRemoveTile();
    bool canUndo() const { return removed_.has_value(); }
    // As a drag or a resize would (grid cells); other tiles move down out of the way.
    void moveTile(std::size_t index, int x, int y);
    void resizeTile(std::size_t index, int w, int h);
    void nudgeTile(std::size_t index, int dx, int dy, bool resize);  // the keyboard: one cell
    std::vector<ChartView*> tileViews() const;
    QRect tileRect(std::size_t index) const;  // pixels in the canvas

    int autoDashboard();  // a page of 4-6 tiles from the column roles; the number added
    QImage pageImage();   // the current page as it shows (animations finished)
    bool exportPage(const QString& path);  // .png or .pdf
    QWidget* canvas() const { return canvas_; }

signals:
    void edited();
    void chartStyleRequested(ChartView* chart);

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    friend class DashboardTileFrame;
    DashboardPage* page();
    void rebuild();      // the current page's tiles
    void layoutTiles();  // the grid in pixels
    void refreshPages();
    void storeFilter();
    void tileDragged(DashboardTileFrame* f, QPoint delta, bool done);
    void tileResized(DashboardTileFrame* f, QPoint delta, bool done);
    // One tile at a time (each a local model call), so a user's job waits for at most one of them.
    void askAssistant(std::vector<std::size_t> indices);
    double cellWidth() const;
    void hideUndo();
    void fitSlicer(DashboardTileFrame* f);

    Services services_;
    SelectionModel* selection_;
    std::optional<data::DatasetInfo> dataset_;
    Dashboard dash_;
    std::map<std::string, QJsonObject> others_;  // the dashboards of the other datasets, kept as they are
    int skipped_ = 0;
    bool switching_ = false;
    QTabBar* pages_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QWidget* canvas_ = nullptr;
    EmptyState* empty_ = nullptr;
    std::vector<QPushButton*> actions_;
    std::vector<DashboardTileFrame*> frames_;
    struct Removed {
        int page;
        std::size_t index;
        DashboardTile tile;
    };
    std::optional<Removed> removed_;
    QWidget* undoBar_ = nullptr;
    QLabel* undoLabel_ = nullptr;
    QTimer* undoTimer_ = nullptr;
    std::vector<std::size_t> fitPending_;  // new slicer tiles of this page: their height follows their rows once
};

}  // namespace eda::ui
