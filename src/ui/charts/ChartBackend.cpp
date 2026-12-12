#include "ui/charts/ChartBackend.h"

#include <QCoreApplication>

#include <algorithm>
#include <cctype>

#include "ui/charts/CategoryViews.h"
#include "ui/charts/CorrelationView.h"
#include "ui/charts/DensityView.h"
#include "ui/charts/HistogramView.h"
#include "ui/charts/TimeSeriesExplorer.h"

namespace eda::ui {

const char* toString(ChartKind k) noexcept {
    switch (k) {
        case ChartKind::TimeSeries: return "time series";
        case ChartKind::Histogram: return "histogram";
        case ChartKind::Density: return "scatter / density";
        case ChartKind::Correlation: return "correlation";
        case ChartKind::Bars: return "bars";
        case ChartKind::Box: return "box / violin";
        case ChartKind::Crosstab: return "crosstab";
        case ChartKind::ScatterMatrix: return "scatter matrix";
        case ChartKind::Missing: return "missing values";
        case ChartKind::SmallMultiples: return "small multiples";
        case ChartKind::Calendar: return "calendar heatmap";
        case ChartKind::Polar: return "polar chart";
    }
    return "chart";
}

const std::vector<ChartKind>& allChartKinds() {
    static const std::vector<ChartKind> k = {ChartKind::TimeSeries, ChartKind::Histogram,     ChartKind::Density, ChartKind::Correlation,
                                             ChartKind::Bars,       ChartKind::Box,           ChartKind::Crosstab, ChartKind::ScatterMatrix,
                                             ChartKind::Missing,    ChartKind::SmallMultiples, ChartKind::Calendar, ChartKind::Polar};
    return k;
}

std::vector<std::string> angleColumns(const data::rules::Roles& r) {
    static const char* words[] = {"direction", "angle", "bearing", "heading", "azimuth", "yaw"};
    std::vector<std::string> out;
    for (const auto& c : r.values) {
        std::string l = c;
        std::transform(l.begin(), l.end(), l.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        for (const char* w : words)
            if (l.find(w) != std::string::npos) {
                out.push_back(c);
                break;
            }
    }
    return out;
}

bool chartPossible(ChartKind kind, const data::rules::Roles& r) {
    const std::size_t measures = r.values.size(), groups = r.categories.size() + (r.entity.empty() ? 0 : 1);
    switch (kind) {
        case ChartKind::TimeSeries: return !r.time.empty() && measures >= 1;
        case ChartKind::Histogram: return measures >= 1 || !r.time.empty();
        case ChartKind::Box: return measures >= 1;
        case ChartKind::Density:
        case ChartKind::Correlation:
        case ChartKind::ScatterMatrix: return measures >= 2;
        case ChartKind::Bars: return groups + r.ids.size() + measures >= 1;
        case ChartKind::Crosstab: return groups >= 2;
        case ChartKind::SmallMultiples: return measures >= 1 && groups >= 1;
        case ChartKind::Missing: return true;
        case ChartKind::Calendar: return !r.time.empty();
        case ChartKind::Polar: return !angleColumns(r).empty();
    }
    return false;
}

std::vector<ChartAdvice> adviseCharts(const data::rules::Roles& r) {
    const auto tr = [](const char* s) { return QCoreApplication::translate("eda::ui::ChartAdvice", s); };
    std::vector<ChartAdvice> out;
    const auto add = [&](ChartKind kind, const std::string& x, const std::string& y, const QString& reason) {
        const bool there = std::any_of(out.begin(), out.end(), [&](const ChartAdvice& a) { return a.kind == kind; });
        if (!there && chartPossible(kind, r)) out.push_back({kind, x, y, reason});
    };
    const auto q = [](const std::string& s) { return QString::fromStdString(s); };
    const std::string group = !r.entity.empty() ? r.entity : r.categories.empty() ? std::string() : r.categories.front();
    const bool classTarget = !r.target.empty() && std::find(r.categories.begin(), r.categories.end(), r.target) != r.categories.end();
    std::vector<std::string> features;  // measures other than the target
    for (const auto& v : r.values)
        if (v != r.target) features.push_back(v);
    const std::string measure = features.empty() ? r.target : features.front();

    if (!r.time.empty() && !measure.empty()) {
        add(ChartKind::TimeSeries, {}, {}, tr("How the measures change over time (%1)").arg(q(r.time)));
        if (!group.empty()) add(ChartKind::SmallMultiples, group, measure, tr("%1 over time, one panel per %2").arg(q(measure), q(group)));
    }
    if (classTarget) {
        add(ChartKind::Bars, r.target, {}, tr("How many rows each class of the target %1 has").arg(q(r.target)));
        if (!features.empty()) add(ChartKind::Box, r.target, features.front(), tr("How %1 differs between the classes").arg(q(features.front())));
    } else if (!r.target.empty() && !features.empty()) {
        add(ChartKind::Density, features.front(), r.target, tr("The target %1 against %2").arg(q(r.target), q(features.front())));
        if (!group.empty()) add(ChartKind::Box, group, r.target, tr("The target %1 per %2").arg(q(r.target), q(group)));
    }
    if (!group.empty()) {
        if (!measure.empty()) add(ChartKind::Box, group, measure, tr("How %1 differs per %2").arg(q(measure), q(group)));
        add(ChartKind::Bars, group, {}, tr("How many rows each %1 has").arg(q(group)));
    }
    if (!measure.empty()) add(ChartKind::Histogram, measure, {}, tr("How the values of %1 are distributed").arg(q(measure)));
    std::vector<std::string> groups = r.categories;
    if (!r.entity.empty()) groups.insert(groups.begin(), r.entity);
    if (groups.size() >= 2) add(ChartKind::Crosstab, groups[1], groups[0], tr("How %1 and %2 occur together").arg(q(groups[0]), q(groups[1])));
    if (r.values.size() >= 3) add(ChartKind::ScatterMatrix, {}, {}, tr("Every pair of the first measures"));
    add(ChartKind::Correlation, {}, {}, tr("Which measures move together"));
    if (out.size() > 5) out.resize(5);
    add(ChartKind::Missing, {}, {}, tr("Where values are missing"));
    return out;
}

namespace {
class QwtBackend final : public IChartBackend {
public:
    const char* name() const override { return "Qwt 6.3.0"; }
    ChartView* create(ChartKind kind, Services services, SelectionModel* selection, const data::DatasetInfo& dataset,
                      const std::string& x, const std::string& y, QWidget* parent) override {
        switch (kind) {
            case ChartKind::TimeSeries: return new TimeSeriesExplorer(std::move(services), selection, dataset, parent);
            case ChartKind::Histogram: return new HistogramView(std::move(services), selection, dataset, x, parent);
            case ChartKind::Density: return new DensityView(std::move(services), selection, dataset, x, y, parent);
            case ChartKind::Correlation: return new CorrelationView(std::move(services), selection, dataset, parent);
            case ChartKind::Bars: return new BarView(std::move(services), selection, dataset, x, y, parent);
            case ChartKind::Box: return new BoxView(std::move(services), selection, dataset, y, x, parent);
            case ChartKind::Crosstab: return new CrosstabView(std::move(services), selection, dataset, y, x, parent);
            case ChartKind::ScatterMatrix: return new ScatterMatrixView(std::move(services), selection, dataset, parent);
            case ChartKind::Missing: return new MissingView(std::move(services), selection, dataset, parent);
            case ChartKind::SmallMultiples: return new SmallMultiplesView(std::move(services), selection, dataset, y, x, parent);
            case ChartKind::Calendar: return new CalendarView(std::move(services), selection, dataset, y, parent);
            case ChartKind::Polar: return new PolarView(std::move(services), selection, dataset, x, parent);
        }
        return nullptr;
    }
};
}  // namespace

std::unique_ptr<IChartBackend> makeQwtBackend() { return std::make_unique<QwtBackend>(); }

}  // namespace eda::ui
