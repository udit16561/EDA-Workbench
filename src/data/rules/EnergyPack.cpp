#include "data/rules/EnergyPack.h"
#include "data/catalog/Approx.h"

#include <cmath>

#include "data/rules/Rules.h"
#include "data/rules/RulesInternal.h"

namespace eda::data::rules::energy {

using namespace detail;

const std::vector<std::string>& ruleKinds() {
    static const std::vector<std::string> k = {"power_above_rated", "power_without_wind"};
    return k;
}

Columns columns(const DatasetInfo& info, const Settings& s) {
    Columns r;
    if (!s.enabled) return r;
    for (const auto& c : info.columns) {
        if (!isNumericType(c.type)) continue;
        if (r.status.empty() && (has(c.name, "status") || has(c.name, "state"))) {
            r.status = c.name;
            continue;
        }
        if (r.power.empty() && has(c.name, "power") && !has(c.name, "reactive") && !has(c.name, "factor") && !has(c.name, "potential"))
            r.power = c.name;
        if (r.wind.empty() && has(c.name, "wind") && !has(c.name, "dir") && !has(c.name, "std") && !has(c.name, "deviation"))
            r.wind = c.name;
        if (r.direction.empty() && (has(c.name, "direction") || has(c.name, "wind dir") || has(c.name, "wind_dir")) && !has(c.name, "std") &&
            !has(c.name, "deviation"))
            r.direction = c.name;
    }
    const auto take = [&](std::string& slot, const std::string& name) {
        for (const auto& c : info.columns)
            if (!name.empty() && c.name == name) slot = name;
    };
    take(r.wind, s.wind);
    take(r.power, s.power);
    take(r.direction, s.direction);
    take(r.status, s.status);
    return r;
}

bool limits(const std::string& column, const Settings& s, double& lo, double& hi, std::string& why) {
    if (!s.enabled) return false;
    if (has(column, "wind") && has(column, "speed") && !has(column, "dev")) {
        lo = 0;
        hi = 60;
        why = "wind speed 0–60 m/s";
        return true;
    }
    if ((has(column, "nacelle") && has(column, "position")) || has(column, "yaw")) {
        lo = 0;
        hi = 360;
        why = "angle 0–360°";
        return true;
    }
    return false;
}

Status run(Connection& conn, const DatasetInfo& info, const Settings& o, RuleRun& out, const ExecuteOptions& exec) {
    if (!o.enabled) return Status::ok();
    const Columns r = columns(info, o);
    const std::string rel = info.relation;
    if (r.power.empty()) {
        for (const auto& k : ruleKinds()) out.notApplicable.push_back(k + ": no power column");
        return Status::ok();
    }
    double rated = o.ratedKw;
    bool estimated = false;
    if (rated <= 0) {
        EDA_ASSIGN_OR_RETURN(auto p, row(conn, "SELECT " + approx::quantileSql(finite(r.power), 0.999, info.rowCount) + " FROM " + rel, exec));
        rated = p.empty() || std::isnan(p[0]) ? 0 : p[0];
        estimated = true;
    }
    if (rated <= 0) return Status::ok();
    const std::string cond = "(" + finite(r.power) + " > " + num(rated * 1.02) + ")";
    EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(max(" + finite(r.power) + ") AS DOUBLE) FROM " + rel + " WHERE " + cond, exec));
    if (!v.empty() && v[0] > 0) {
        Suggestion s;
        s.kind = "power_above_rated";
        s.column = r.power;
        s.severity = "warning";
        s.title = r.power + " above rated power";
        s.evidence = thousands(std::uint64_t(v[0])) + " rows exceed the rated power of " + fmt(rated, 0) + " kW by more than 2 % (maximum " +
                     fmt(v[1], 0) + " kW)" + (estimated ? "; rated power estimated as the 99.9th percentile of the data — set it in the project settings." : ".");
        s.action = "flag_rows";
        s.predicate = cond;
        out.suggestions.push_back(s);
    }
    if (r.wind.empty()) {
        out.notApplicable.push_back("power_without_wind: no wind speed column");
        return Status::ok();
    }
    std::string statusOk;
    if (!r.status.empty()) {
        EDA_ASSIGN_OR_RETURN(auto m, row(conn, "SELECT CAST(mode(" + x(r.status) + ") AS DOUBLE) FROM " + rel, exec));
        if (!m.empty() && !std::isnan(m[0])) statusOk = " AND " + x(r.status) + " = " + num(m[0]);
    }
    const std::string cond2 = "(" + finite(r.power) + " > " + num(0.05 * rated) + " AND " + finite(r.wind) + " < " + num(o.cutInWind) + statusOk + ")";
    EDA_ASSIGN_OR_RETURN(auto v2, row(conn, "SELECT CAST(count(*) AS DOUBLE) FROM " + rel + " WHERE " + cond2, exec));
    if (!v2.empty() && v2[0] > 0) {
        Suggestion s;
        s.kind = "power_without_wind";
        s.column = r.power;
        s.severity = "warning";
        s.title = "Power produced below cut-in wind speed";
        s.evidence = thousands(std::uint64_t(v2[0])) + " rows report more than 5 % of rated power (" + fmt(0.05 * rated, 0) + " kW) while " + r.wind +
                     " is below " + fmt(o.cutInWind, 1) + " m/s" + (statusOk.empty() ? "" : " and the status is normal") +
                     ": a sensor or time-stamp misalignment.";
        s.action = "flag_rows";
        s.predicate = cond2;
        out.suggestions.push_back(s);
    }
    return Status::ok();
}

}  // namespace eda::data::rules::energy
