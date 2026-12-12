#pragma once
// IChartBackend (ADR-013): the only place that knows which chart library draws. Analytics and
// pages ask the backend for chart views; replacing Qwt means writing another backend.

#include <memory>
#include <string>
#include <vector>

#include "ui/charts/ChartView.h"

namespace eda::ui {

enum class ChartKind { TimeSeries, Histogram, Density, Correlation, Bars, Box, Crosstab, ScatterMatrix, Missing, SmallMultiples, Calendar, Polar };
const char* toString(ChartKind k) noexcept;
const std::vector<ChartKind>& allChartKinds();
// Does the dataset have the columns this chart needs? (a time series needs the timestamp role)
bool chartPossible(ChartKind kind, const data::rules::Roles& roles);
// Measures that look like an angle in degrees by their name (direction, angle, bearing, heading, azimuth, yaw).
std::vector<std::string> angleColumns(const data::rules::Roles& roles);

// Charts that suit the column roles, the most useful first (at most 6, one per kind). Rules only.
struct ChartAdvice {
    ChartKind kind;
    std::string x, y;  // as for IChartBackend::create
    QString reason;
};
std::vector<ChartAdvice> adviseCharts(const data::rules::Roles& roles);

class IChartBackend {
public:
    virtual ~IChartBackend() = default;
    virtual const char* name() const = 0;
    // x/y are optional hints: density x, y; histogram x = column; bars x = category, y = value; box
    // and small multiples x = group, y = value; crosstab x = columns, y = rows.
    virtual ChartView* create(ChartKind kind, Services services, SelectionModel* selection, const data::DatasetInfo& dataset,
                              const std::string& x = {}, const std::string& y = {}, QWidget* parent = nullptr) = 0;
};

std::unique_ptr<IChartBackend> makeQwtBackend();

}  // namespace eda::ui
