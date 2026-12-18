#pragma once
// v1.2 U3: Discover's Map tab. Without map columns in the current dataset (map_x and map_y from UMAP or
// t-SNE, or pc1 and pc2 from PCA): an empty state with the one primary button "Make a map…" and a "Try
// with a sample" link. With them: the map, the scatter / density chart of the two columns (bins counted
// in DuckDB over all rows), coloured by cluster, unusual rows or the target when the dataset has them, or
// by any column; a click or a dragged box selects rows (linked with the grid and every chart). "Add to
// dashboard" adds one bubble per value of the colour column at its average place on the map.

#include <QWidget>

#include <optional>
#include <string>
#include <utility>

#include "data/charts/Gallery.h"
#include "ui/Services.h"

class QLabel;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

namespace eda::ui {

class DensityView;
class EmptyState;
class SelectionModel;

class MapView : public QWidget {
    Q_OBJECT
public:
    MapView(Services services, SelectionModel* selection, QWidget* parent = nullptr);

    void setDataset(const std::optional<data::DatasetInfo>& dataset);
    // The map columns of a dataset: map_x / map_y, else pc1 / pc2 (empty when it has neither).
    static std::pair<std::string, std::string> mapColumns(const data::DatasetInfo& ds);

    EmptyState* empty() const { return empty_; }
    DensityView* chart() const { return chart_; }
    QPushButton* tileButton() const { return tile_; }
    data::charts::GallerySpec tileSpec() const;

signals:
    void findRequested();
    void trySampleRequested();
    void dashboardTileRequested(const data::charts::GallerySpec& spec, const QString& note);

private:
    void ensureCard();
    std::string defaultColour() const;
    void updateTile();

    Services services_;
    SelectionModel* selection_;
    std::optional<data::DatasetInfo> dataset_;
    std::string x_, y_;
    QStackedWidget* stack_ = nullptr;
    EmptyState* empty_ = nullptr;
    QWidget* card_ = nullptr;
    QVBoxLayout* cardLayout_ = nullptr;
    QLabel* title_ = nullptr;
    QPushButton* tile_ = nullptr;
    DensityView* chart_ = nullptr;
};

}  // namespace eda::ui
