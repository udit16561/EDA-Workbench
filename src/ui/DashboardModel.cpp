#include "ui/DashboardModel.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>

#include "assistant/ChartSpec.h"

namespace eda::ui {

namespace charts = data::charts;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

const data::ColumnInfo* columnOf(const data::DatasetInfo& ds, const std::string& name) {
    for (const auto& c : ds.columns)
        if (c.name == name) return &c;
    return nullptr;
}
bool isTimeType(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }

// A ValueSet kind that a chart can write: names, numbers, a time bucket, rose sectors
bool validKind(const std::string& k) {
    static const char* fixed[] = {"", "number", "hour", "day", "week", "month", "quarter", "year"};
    if (std::find(std::begin(fixed), std::end(fixed), k) != std::end(fixed)) return true;
    if (k.rfind("sectors:", 0) != 0 || k.size() > 10) return false;
    const std::string n = k.substr(8);
    if (n.empty() || !std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    const int v = std::stoi(n);
    return v >= 4 && v <= 72;
}

QJsonObject filterJson(const charts::Filter& f) {
    QJsonArray ranges, values;
    for (const auto& r : f.ranges) ranges.append(QJsonObject{{"column", qs(r.column)}, {"time", r.time}, {"lo", r.lo}, {"hi", r.hi}});
    for (const auto& v : f.values) {
        QJsonArray vals;
        for (const auto& x : v.values) vals.append(qs(x));
        values.append(QJsonObject{{"column", qs(v.column)}, {"kind", qs(v.kind)}, {"values", vals}});
    }
    return {{"ranges", ranges}, {"values", values}};
}

charts::Filter filterFromJson(const QJsonObject& o, const data::DatasetInfo& ds, int& skipped) {
    charts::Filter f;
    for (const auto& rv : o.value("ranges").toArray()) {
        const QJsonObject r = rv.toObject();
        const auto* c = columnOf(ds, r.value("column").toString().toStdString());
        const double lo = r.value("lo").toDouble(NAN), hi = r.value("hi").toDouble(NAN);
        if (!c || !r.value("time").isBool() || !std::isfinite(lo) || !std::isfinite(hi) || lo > hi || f.ranges.size() >= 16) {
            ++skipped;
            continue;
        }
        f.ranges.push_back({c->name, r.value("time").toBool(), lo, hi});
    }
    for (const auto& vv : o.value("values").toArray()) {
        const QJsonObject v = vv.toObject();
        const auto* c = columnOf(ds, v.value("column").toString().toStdString());
        const std::string kind = v.value("kind").toString().toStdString();
        const QJsonArray vals = v.value("values").toArray();
        bool ok = c && v.value("kind").isString() && validKind(kind) && !vals.isEmpty() && vals.size() <= 1000 && f.values.size() < 16;
        charts::ValueSet set{c ? c->name : std::string(), kind, {}};
        for (const auto& x : vals) {
            ok = ok && x.isString() && x.toString().size() <= 1000;
            set.values.push_back(x.toString().toStdString());
        }
        if (!ok) {
            ++skipped;
            continue;
        }
        f.values.push_back(std::move(set));
    }
    return f;
}

QJsonObject tileJson(const DashboardTile& t) {
    QJsonObject o{{"x", t.x}, {"y", t.y}, {"w", t.w}, {"h", t.h}};
    if (!t.note.empty()) o.insert("note", qs(t.note));
    if (t.kind == DashboardTile::Kind::Slicer) {
        o.insert("type", "slicer");
        o.insert("column", qs(t.column));
    } else {
        o.insert("type", "chart");
        QJsonObject spec = assistant::chartSpecJson(t.spec);
        spec.insert("top_n", t.spec.topN);
        spec.insert("sort", qs(t.spec.sort));
        spec.insert("sectors", t.spec.sectors);
        o.insert("spec", spec);
    }
    return o;
}

std::optional<DashboardTile> tileFromJson(const QJsonObject& o, const data::DatasetInfo& ds) {
    DashboardTile t;
    for (const char* k : {"x", "y", "w", "h"})
        if (!o.value(k).isDouble()) return std::nullopt;
    t.x = o.value("x").toInt(-1);
    t.y = o.value("y").toInt(-1);
    t.w = o.value("w").toInt(0);
    t.h = o.value("h").toInt(0);
    if (t.x < 0 || t.w < 1 || t.x + t.w > kDashColumns || t.y < 0 || t.h < 1 || t.h > 12 || t.y + t.h > kDashMaxRows) return std::nullopt;
    t.note = o.value("note").toString().left(500).toStdString();
    const QString type = o.value("type").toString();
    if (type == QLatin1String("slicer")) {
        t.kind = DashboardTile::Kind::Slicer;
        const auto* c = columnOf(ds, o.value("column").toString().toStdString());
        if (!c) return std::nullopt;
        t.column = c->name;
        return t;
    }
    if (type != QLatin1String("chart") || !o.value("spec").isObject()) return std::nullopt;
    const QJsonObject so = o.value("spec").toObject();
    const auto spec = assistant::parseChartSpec(QJsonDocument(so).toJson(QJsonDocument::Compact).toStdString());
    if (!spec || !assistant::validateChartSpec(*spec, ds).empty()) return std::nullopt;  // the same checks as the Assistant's specs
    t.spec = *spec;
    const int top = so.value("top_n").toInt(t.spec.topN);
    t.spec.topN = std::clamp(top, 1, 100);
    const std::string sort = so.value("sort").toString().toStdString();
    if (sort == "auto" || sort == "value" || sort == "name") t.spec.sort = sort;
    const int sectors = so.value("sectors").toInt(t.spec.sectors);
    if (sectors == 8 || sectors == 12 || sectors == 16 || sectors == 36) t.spec.sectors = sectors;
    return t;
}

}  // namespace

QJsonObject toJson(const Dashboard& d) {
    QJsonArray pages;
    for (const auto& p : d.pages) {
        QJsonArray tiles;
        for (const auto& t : p.tiles) tiles.append(tileJson(t));
        pages.append(QJsonObject{{"name", qs(p.name)}, {"tiles", tiles}, {"filter", filterJson(p.filter)}});
    }
    return {{"version", 1}, {"dataset", qs(d.dataset)}, {"current", d.current}, {"pages", pages}};
}

std::optional<Dashboard> dashboardFromJson(const QJsonObject& o, const data::DatasetInfo& ds, int* skippedOut) {
    int skipped = 0;
    if (o.value("version").toInt(0) != 1 || !o.value("pages").isArray() || !o.value("dataset").isString()) return std::nullopt;
    Dashboard d;
    d.dataset = o.value("dataset").toString().toStdString();
    for (const auto& pv : o.value("pages").toArray()) {
        if (static_cast<int>(d.pages.size()) >= kDashMaxPages) {
            ++skipped;
            continue;
        }
        const QJsonObject po = pv.toObject();
        if (!po.value("name").isString() || !po.value("tiles").isArray()) {
            ++skipped;
            continue;
        }
        DashboardPage p;
        p.name = po.value("name").toString().left(100).toStdString();
        for (const auto& tv : po.value("tiles").toArray()) {
            auto t = static_cast<int>(p.tiles.size()) < kDashMaxTiles ? tileFromJson(tv.toObject(), ds) : std::nullopt;
            if (!t) {
                ++skipped;
                continue;
            }
            p.tiles.push_back(std::move(*t));
        }
        // two tiles in one place (an edited file): the later ones move down
        for (std::size_t i = 0; i < p.tiles.size(); ++i) resolveOverlaps(p, i);
        p.filter = filterFromJson(po.value("filter").toObject(), ds, skipped);
        d.pages.push_back(std::move(p));
    }
    d.current = std::clamp(o.value("current").toInt(0), 0, std::max(0, static_cast<int>(d.pages.size()) - 1));
    if (skippedOut) *skippedOut = skipped;
    return d;
}

bool overlaps(const DashboardTile& a, const DashboardTile& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void placeTile(const DashboardPage& page, DashboardTile& tile) {
    tile.w = std::clamp(tile.w, 1, kDashColumns);
    int top = 0;
    if (!tile.isKpi())  // KPI cards stay on top: the others start under them
        for (const auto& t : page.tiles)
            if (t.isKpi()) top = std::max(top, t.y + t.h);
    for (int y = top; y + tile.h <= kDashMaxRows; ++y)
        for (int x = 0; x + tile.w <= kDashColumns; ++x) {
            tile.x = x;
            tile.y = y;
            if (std::none_of(page.tiles.begin(), page.tiles.end(), [&](const DashboardTile& t) { return overlaps(t, tile); })) return;
        }
    tile.x = 0;
    tile.y = kDashMaxRows - tile.h;
}

void resolveOverlaps(DashboardPage& page, std::size_t moved) {
    if (moved >= page.tiles.size()) return;
    std::vector<std::size_t> todo{moved};
    for (int guard = 0; !todo.empty() && guard < 10000; ++guard) {
        const std::size_t m = todo.back();
        todo.pop_back();
        for (std::size_t i = 0; i < page.tiles.size(); ++i) {
            if (i == m || !overlaps(page.tiles[i], page.tiles[m])) continue;
            page.tiles[i].y = std::min(page.tiles[m].y + page.tiles[m].h, kDashMaxRows - page.tiles[i].h);
            todo.push_back(i);
        }
    }
}

}  // namespace eda::ui
