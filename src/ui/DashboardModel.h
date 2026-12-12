#pragma once
// v1.1 D: a dashboard of a dataset: pages of tiles on a 12-column grid (gallery charts and slicers),
// each page with its own filters (picked categories and ranges). Saved in the project per dataset;
// read strictly: a tile or filter that does not fit the dataset (unknown column, wrong type, damaged
// value) is left out and counted, never drawn.

#include <QJsonObject>

#include <optional>
#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/charts/ChartData.h"
#include "data/charts/Gallery.h"

namespace eda::ui {

inline constexpr int kDashColumns = 12;   // grid columns
inline constexpr int kDashMaxRows = 200;
inline constexpr int kDashMaxPages = 20;
inline constexpr int kDashMaxTiles = 48;  // per page

struct DashboardTile {
    enum class Kind { Gallery, Slicer } kind = Kind::Gallery;
    data::charts::GallerySpec spec;  // Gallery
    std::string column;              // Slicer
    int x = 0, y = 0, w = 4, h = 4;  // grid cells
    std::string note;                // why the tile is there (Auto dashboard), "" = none
    bool isKpi() const { return kind == Kind::Gallery && spec.kind == data::charts::GalleryKind::Kpi; }
};

struct DashboardPage {
    std::string name;
    std::vector<DashboardTile> tiles;
    data::charts::Filter filter;  // the page's picked categories and ranges
};

struct Dashboard {
    std::string dataset;  // the dataset's name
    std::vector<DashboardPage> pages;
    int current = 0;
};

QJsonObject toJson(const Dashboard& d);
// nullopt: not a dashboard (wrong version or shape). Tiles and filters that do not fit `ds` are left out
// and counted in `skipped`.
std::optional<Dashboard> dashboardFromJson(const QJsonObject& o, const data::DatasetInfo& ds, int* skipped = nullptr);

bool overlaps(const DashboardTile& a, const DashboardTile& b);
// Puts a new tile in the first free place: KPI cards in the top band, the rest below them.
void placeTile(const DashboardPage& page, DashboardTile& tile);
// After tile `moved` was moved or resized: the tiles it now covers move down, until none overlap.
void resolveOverlaps(DashboardPage& page, std::size_t moved);

}  // namespace eda::ui
