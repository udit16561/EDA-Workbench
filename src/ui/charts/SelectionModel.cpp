#include "ui/charts/SelectionModel.h"

#include <QDateTime>
#include <QLocale>
#include <QTimeZone>

#include <algorithm>

namespace eda::ui {

SelectionModel::SelectionModel(QObject* parent) : QObject(parent) {}

std::optional<data::charts::Filter> SelectionModel::selection() const {
    if (filter_.empty()) return std::nullopt;
    return filter_;
}

void SelectionModel::setRange(int datasetId, const data::charts::Range& range) {
    if (datasetId != datasetId_) filter_ = {};
    datasetId_ = datasetId;
    auto it = std::find_if(filter_.ranges.begin(), filter_.ranges.end(), [&](const auto& r) { return r.column == range.column; });
    if (it != filter_.ranges.end()) *it = range;
    else filter_.ranges.push_back(range);
    emit changed();
}

void SelectionModel::setRanges(int datasetId, std::vector<data::charts::Range> ranges) {
    if (datasetId != datasetId_) filter_ = {};
    datasetId_ = datasetId;
    filter_.ranges = std::move(ranges);  // picked categories stay
    emit changed();
}

void SelectionModel::pickValue(int datasetId, const std::string& column, const std::string& kind, const std::string& value, bool add) {
    if (datasetId != datasetId_) filter_ = {};
    datasetId_ = datasetId;
    auto& sets = filter_.values;
    auto it = std::find_if(sets.begin(), sets.end(), [&](const auto& v) { return v.column == column && v.kind == kind; });
    if (!add) {
        const bool onlyThis = sets.size() == 1 && it != sets.end() && it->values == std::vector<std::string>{value};
        sets.clear();
        if (!onlyThis) sets.push_back({column, kind, {value}});
    } else if (it == sets.end()) {
        sets.push_back({column, kind, {value}});
    } else if (auto v = std::find(it->values.begin(), it->values.end(), value); v != it->values.end()) {
        it->values.erase(v);
        if (it->values.empty()) sets.erase(it);
    } else {
        it->values.push_back(value);
    }
    emit changed();
}

void SelectionModel::setValues(int datasetId, const std::string& column, const std::string& kind, std::vector<std::string> values) {
    if (datasetId != datasetId_) filter_ = {};
    datasetId_ = datasetId;
    auto& sets = filter_.values;
    auto it = std::find_if(sets.begin(), sets.end(), [&](const auto& v) { return v.column == column && v.kind == kind; });
    if (it != sets.end() && it->values == values) return;
    if (values.empty()) {
        if (it == sets.end()) return;
        sets.erase(it);
    } else if (it != sets.end()) {
        it->values = std::move(values);
    } else {
        sets.push_back({column, kind, std::move(values)});
    }
    emit changed();
}

void SelectionModel::setColumnRange(int datasetId, const std::string& column, std::optional<data::charts::Range> range) {
    if (range) {
        range->column = column;
        setRange(datasetId, *range);
        return;
    }
    if (datasetId != datasetId_) return;
    auto& rs = filter_.ranges;
    const auto n = rs.size();
    std::erase_if(rs, [&](const auto& r) { return r.column == column; });
    if (rs.size() != n) emit changed();
}

std::optional<data::charts::Range> SelectionModel::range(const std::string& column) const {
    for (const auto& r : filter_.ranges)
        if (r.column == column) return r;
    return std::nullopt;
}

std::vector<std::string> SelectionModel::picked(const std::string& column, const std::string& kind) const {
    for (const auto& v : filter_.values)
        if (v.column == column && v.kind == kind) return v.values;
    return {};
}

void SelectionModel::setFilter(int datasetId, const data::charts::Filter& filter) {
    if (datasetId == datasetId_ && data::charts::whereSql(filter) == data::charts::whereSql(filter_)) return;
    datasetId_ = datasetId;
    filter_ = filter;
    emit changed();
}

void SelectionModel::clear() {
    if (filter_.empty()) return;
    filter_ = {};
    emit changed();
}

QString SelectionModel::describe() const {
    QStringList parts;
    const QLocale loc;
    for (const auto& r : filter_.ranges) {
        auto fmt = [&](double v) {
            return r.time ? QDateTime::fromSecsSinceEpoch(qint64(v), QTimeZone::UTC).toString("yyyy-MM-dd HH:mm") : loc.toString(v, 'g', 4);
        };
        parts << QStringLiteral("%1 %2 – %3").arg(QString::fromStdString(r.column), fmt(r.lo), fmt(r.hi));
    }
    for (const auto& v : filter_.values) {
        QStringList vals;
        for (const auto& x : v.values) vals << QString::fromStdString(x);
        QString what = vals.join(QStringLiteral(", "));
        if (v.kind.rfind("sectors:", 0) == 0) what = tr("sector %1").arg(what);
        parts << QStringLiteral("%1: %2").arg(QString::fromStdString(v.column), what);
    }
    return parts.join(QStringLiteral(" · "));
}

}  // namespace eda::ui
