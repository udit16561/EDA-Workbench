#include "ui/MapView.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/EmptyState.h"
#include "ui/charts/DensityView.h"

namespace eda::ui {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

const data::ColumnInfo* column(const data::DatasetInfo& ds, const std::string& name) {
    const auto it = std::find_if(ds.columns.begin(), ds.columns.end(), [&](const data::ColumnInfo& c) { return c.name == name; });
    return it == ds.columns.end() ? nullptr : &*it;
}

}  // namespace

MapView::MapView(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection) {
    setObjectName("discoverMap");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    lay->addWidget(stack_);
    auto* empty = new QWidget(stack_);
    auto* el = new QVBoxLayout(empty);
    el->addStretch(1);
    empty_ = new EmptyState(QStringLiteral("chart-scatter"),
                            tr("Draw the rows on a 2-D map: rows that are alike land close together. Colour it by cluster or unusual rows, "
                               "and select on it to see the rows."),
                            empty);
    empty_->setObjectName("discoverMapEmpty");
    empty_->setAction(tr("Make a map…"));
    connect(empty_, &EmptyState::actionTriggered, this, &MapView::findRequested);
    el->addWidget(empty_);
    auto* sample = new QPushButton(tr("Try with a sample"), empty);
    sample->setObjectName("discoverMapSample");
    sample->setProperty("ghost", true);
    sample->setToolTip(tr("Loads the built-in Customers sample and opens Make a map for it"));
    connect(sample, &QPushButton::clicked, this, &MapView::trySampleRequested);
    el->addWidget(sample, 0, Qt::AlignHCenter);
    el->addStretch(2);
    stack_->addWidget(empty);
    setDataset(std::nullopt);
}

std::pair<std::string, std::string> MapView::mapColumns(const data::DatasetInfo& ds) {
    if (column(ds, "map_x") && column(ds, "map_y")) return {"map_x", "map_y"};
    if (column(ds, "pc1") && column(ds, "pc2")) return {"pc1", "pc2"};
    return {};
}

// Made when a dataset with a map is first shown (a theme switch restyles every widget).
void MapView::ensureCard() {
    if (card_) return;
    card_ = new QWidget(stack_);
    cardLayout_ = new QVBoxLayout(card_);
    cardLayout_->setContentsMargins(0, 0, 0, 0);
    auto* head = new QHBoxLayout;
    title_ = new QLabel(card_);
    title_->setObjectName("sectionHeader");
    head->addWidget(title_, 1);
    auto* again = new QPushButton(tr("Make a map again…"), card_);
    again->setObjectName("discoverMapAgain");
    again->setProperty("ghost", true);
    again->setToolTip(tr("Other columns or method: makes a new dataset version from the current one"));
    connect(again, &QPushButton::clicked, this, &MapView::findRequested);
    head->addWidget(again);
    tile_ = new QPushButton(tr("Add to dashboard"), card_);
    tile_->setObjectName("discoverMapTile");
    tile_->setProperty("ghost", true);
    connect(tile_, &QPushButton::clicked, this, [this] {
        if (tile_->isEnabled()) emit dashboardTileRequested(tileSpec(), tr("Map made in Discover"));
    });
    head->addWidget(tile_);
    cardLayout_->addLayout(head);
    stack_->addWidget(card_);
}

std::string MapView::defaultColour() const {
    for (const char* c : {"cluster", "is_anomaly"})
        if (column(*dataset_, c)) return c;
    const auto roles = rolesOf(services_, *dataset_);
    for (const auto& c : dataset_->columns)
        if (roles.of(c.name) == data::rules::ColumnRole::Target) return c.name;
    return {};
}

data::charts::GallerySpec MapView::tileSpec() const {
    data::charts::GallerySpec spec;
    spec.kind = data::charts::GalleryKind::Bubble;
    spec.x = chart_ ? chart_->colorColumn() : std::string();
    spec.measures = {x_, y_};
    spec.agg = "avg";
    spec.sort = "name";
    return spec;
}

void MapView::updateTile() {
    const data::ColumnInfo* c = chart_ && dataset_ ? column(*dataset_, chart_->colorColumn()) : nullptr;
    const bool category = c && (c->type == "VARCHAR" || c->type == "BOOLEAN");
    tile_->setEnabled(category);
    tile_->setToolTip(category ? tr("Adds one bubble per %1 at its average place on the map to the dashboard (Explore > Dashboard)").arg(qs(c->name))
                               : tr("Colour the map by a category (for example cluster) to add it to the dashboard"));
}

void MapView::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    dataset_ = dataset;
    empty_->button()->setEnabled(dataset_.has_value());
    empty_->button()->setToolTip(dataset_ ? QString() : tr("Open or import a dataset first, or try a sample"));
    std::tie(x_, y_) = dataset_ ? mapColumns(*dataset_) : std::pair<std::string, std::string>{};
    const bool mapped = !x_.empty();
    if (chart_) {  // a chart belongs to one dataset version
        chart_->deleteLater();
        chart_ = nullptr;
    }
    if (mapped) {
        ensureCard();
        title_->setText(tr("Map of %1").arg(qs(dataset_->name)));
        chart_ = new DensityView(services_, selection_, *dataset_, x_, y_, card_);
        chart_->setObjectName("discoverMapChart");
        chart_->setColorColumn(defaultColour());
        connect(chart_, &DensityView::colorColumnChanged, this, &MapView::updateTile);
        cardLayout_->addWidget(chart_, 1);
        updateTile();
    }
    stack_->setCurrentIndex(mapped ? 1 : 0);
}

}  // namespace eda::ui
