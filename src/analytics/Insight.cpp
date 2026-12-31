#include "analytics/Insight.h"

#include <Eigen/Dense>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numeric>
#include <set>

#include "analytics/StatEngine.h"
#include "analytics/StatMath.h"
#include "analytics/StatSql.h"
#include "data/catalog/Approx.h"

namespace eda::analytics::insight {

namespace {

using stats::detail::fetch;
using stats::detail::Row;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr std::uint64_t kRoleSampleRows = 100'000;
constexpr std::uint64_t kRankSampleRows = 1'000'000;  // rank statistics (Spearman, Mann-Whitney, mutual information)
const char* const kCausation = "Correlation is not causation: this shows that the columns move together, not that one changes the other.";

std::string q(const std::string& c) { return data::quoteIdentifier(c); }
std::string lit(const std::string& s) { return data::quoteLiteral(s); }
std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string lower(std::string s) {
    for (auto& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
// Words of a column name or a question: lower case, split on anything but letters and digits and on camelCase.
std::vector<std::string> wordsOf(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    char prev = 0;
    for (char ch : text) {
        const auto u = static_cast<unsigned char>(ch);
        const bool alnum = std::isalnum(u) || u >= 0x80;
        const bool camel = std::isupper(u) && std::islower(static_cast<unsigned char>(prev));
        if (!alnum || camel) {
            if (!cur.empty()) out.push_back(lower(cur));
            cur.clear();
        }
        if (alnum) cur += ch;
        prev = ch;
    }
    if (!cur.empty()) out.push_back(lower(cur));
    return out;
}
bool has(const std::vector<std::string>& w, std::initializer_list<const char*> any) {
    for (const auto& x : w)
        for (const char* a : any)
            if (x == a) return true;
    return false;
}
bool isNumeric(const std::string& t) {
    static const std::set<std::string> n = {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER",
                                            "UBIGINT", "FLOAT",   "DOUBLE",  "REAL",    "DECIMAL"};
    return n.count(t) || t.rfind("DECIMAL", 0) == 0;
}
bool isTime(const std::string& t) { return t == "DATE" || t.rfind("TIMESTAMP", 0) == 0; }
bool isText(const std::string& t) { return t == "VARCHAR"; }
std::string fx(const std::string& c) { return "(CASE WHEN isfinite(CAST(" + q(c) + " AS DOUBLE)) THEN CAST(" + q(c) + " AS DOUBLE) END)"; }
std::string str(const std::string& c) { return "CAST(" + q(c) + " AS VARCHAR)"; }

// "1,234,567", "12.3", "0.0412": what the summaries and the answer print (the number check reads them back).
std::string fmt(double v) {
    if (!std::isfinite(v)) return "n/a";
    const double a = std::abs(v);
    char b[64];
    if (a >= 1000 || (a >= 100 && std::abs(v - std::round(v)) < 1e-9)) {
        std::snprintf(b, sizeof b, "%.0f", v);
        std::string s = b, out;
        const bool neg = !s.empty() && s[0] == '-';
        if (neg) s.erase(0, 1);
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (i && (s.size() - i) % 3 == 0) out += ',';
            out += s[i];
        }
        return neg ? "-" + out : out;
    }
    if (a >= 100) std::snprintf(b, sizeof b, "%.1f", v);
    else if (a >= 1) std::snprintf(b, sizeof b, "%.2f", v);
    else if (a == 0) return "0";
    else std::snprintf(b, sizeof b, "%.3g", v);
    std::string s = b;
    if (s.find('.') != std::string::npos && s.find('e') == std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}
std::string pct(double share) { return fmt(100 * share) + "%"; }
std::string withUnit(double v, const std::string& unit) {
    if (unit.empty() || unit == "money" || unit == "share") return fmt(v);
    if (unit == "%") return fmt(v) + "%";
    return fmt(v) + " " + unit;
}

struct Ctx {
    data::Connection& conn;
    const data::DatasetInfo& ds;
    const RoleCard& card;
    const data::ExecuteOptions& exec;
    std::string rel;
    std::uint64_t rows;
};

Result<std::vector<Row>> rowsOf(Ctx& c, const std::string& sql, std::size_t keys = 0) { return fetch(c.conn, sql, keys, c.exec); }
Result<std::vector<double>> one(Ctx& c, const std::string& sql) {
    EDA_ASSIGN_OR_RETURN(auto r, fetch(c.conn, sql, 0, c.exec));
    if (r.empty()) return Status(ErrorCode::QueryError, "no row");
    return r[0].v;
}
std::string sampled(const std::string& rel, std::uint64_t rows, std::uint64_t n) {
    return rows > n ? "(SELECT * FROM " + rel + " USING SAMPLE " + std::to_string(n) + " ROWS (reservoir, 42))" : rel;
}
std::string unitOf(const Ctx& c, const std::string& col) {
    const RoleColumn* r = c.card.find(col);
    return r ? r->unit : std::string();
}
const std::string& typeOf(const data::DatasetInfo& ds, const std::string& col) {
    static const std::string none;
    for (const auto& x : ds.columns)
        if (x.name == col) return x.type;
    return none;
}
// The indicator of a binary outcome as SQL (1 = the event).
std::string eventSql(const RoleCard& card, const std::string& col) {
    const RoleColumn* r = card.find(col);
    const std::string pos = r && !r->positive.empty() ? r->positive : "1";
    if (r && isNumeric(r->type))
        return "(CASE WHEN " + q(col) + " IS NULL THEN NULL WHEN CAST(" + q(col) + " AS DOUBLE) = TRY_CAST(" + lit(pos) + " AS DOUBLE) THEN 1.0 ELSE 0.0 END)";
    return "(CASE WHEN " + q(col) + " IS NULL THEN NULL WHEN lower(" + str(col) + ") = lower(" + lit(pos) + ") THEN 1.0 ELSE 0.0 END)";
}
bool binaryOutcome(const RoleCard& card, const std::string& col) {
    const RoleColumn* r = card.find(col);
    return r && r->role == Role::Outcome && r->outcome == OutcomeKind::Binary;
}
bool numericCol(const Ctx& c, const std::string& col) { return isNumeric(typeOf(c.ds, col)); }

// "x of N rows (p %) have no value in a or b and were left out." ("" when none)
Result<std::string> missingNote(Ctx& c, const std::vector<std::string>& cols) {
    if (cols.empty()) return std::string();
    std::string cond;
    for (const auto& col : cols)
        cond += (cond.empty() ? "" : " OR ") + q(col) + " IS NULL" + (numericCol(c, col) ? " OR NOT isfinite(CAST(" + q(col) + " AS DOUBLE))" : "");
    EDA_ASSIGN_OR_RETURN(auto v, one(c, "SELECT CAST(count(*) FILTER (WHERE " + cond + ") AS DOUBLE), CAST(count(*) AS DOUBLE) FROM " + c.rel));
    if (!(v[0] > 0)) return std::string();
    std::string names;
    for (std::size_t i = 0; i < cols.size(); ++i) names += (i ? (i + 1 == cols.size() ? " or " : ", ") : "") + cols[i];
    return fmt(v[0]) + " of " + fmt(v[1]) + " rows (" + pct(v[0] / v[1]) + ") have no value in " + names + " and were left out.";
}
void addNote(Insight& r, const std::string& n) {
    if (!n.empty()) r.notes.push_back(n);
}
void addNumber(Insight& r, const std::string& key, double v, const std::string& unit = {}) {
    if (std::isfinite(v)) r.numbers.push_back({key, v, unit});
}
std::string approxNote(std::uint64_t rows) {
    return "Quantiles are ≈ (t-digest over all " + fmt(double(rows)) + " rows, within half a percentile point).";
}
std::string sampleNote(std::uint64_t n) { return "Rank statistics are ≈ from a random sample of " + fmt(double(n)) + " rows (seed 42)."; }

// Gaussian smoothing of bin counts (sigma 1.5 bins): the density line drawn over the histogram, in rows.
std::vector<double> smooth(const std::vector<double>& counts) {
    std::vector<double> out(counts.size(), 0.0);
    const double s = 1.5;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        double w = 0, sum = 0;
        for (std::size_t j = 0; j < counts.size(); ++j) {
            const double d = (double(i) - double(j)) / s, k = std::exp(-0.5 * d * d);
            w += k, sum += k * counts[j];
        }
        out[i] = w > 0 ? sum / w : 0;
    }
    return out;
}

// The main group for the Simpson check: a group (not `except`) with 2..20 values in the card.
std::string mainGroup(const RoleCard& card, const std::vector<std::string>& except) {
    for (const auto& col : card.columns)
        if ((col.role == Role::Group || col.role == Role::Condition) && col.distinct >= 2 && col.distinct <= 20 &&
            std::find(except.begin(), except.end(), col.name) == except.end())
            return col.name;
    return {};
}

}  // namespace

// ---- roles -------------------------------------------------------------------------------------------------

const char* roleId(Role r) {
    switch (r) {
        case Role::Measure: return "measure";
        case Role::Count: return "count";
        case Role::Rate: return "rate";
        case Role::Outcome: return "outcome";
        case Role::Entity: return "entity";
        case Role::Record: return "record";
        case Role::Time: return "time";
        case Role::Group: return "group";
        case Role::Condition: return "condition";
        case Role::Location: return "location";
        case Role::Direction: return "direction";
        case Role::Text: return "text";
        case Role::Ignore: return "ignore";
    }
    return "ignore";
}
const char* roleTitle(Role r) {
    switch (r) {
        case Role::Measure: return "Measure";
        case Role::Count: return "Count";
        case Role::Rate: return "Rate or share";
        case Role::Outcome: return "Outcome / target";
        case Role::Entity: return "Entity id";
        case Role::Record: return "Record id";
        case Role::Time: return "Time";
        case Role::Group: return "Group / category";
        case Role::Condition: return "Condition / treatment / batch";
        case Role::Location: return "Location";
        case Role::Direction: return "Direction / angle";
        case Role::Text: return "Free text";
        case Role::Ignore: return "Ignore";
    }
    return "Ignore";
}
std::optional<Role> roleFromId(const std::string& id) {
    for (Role r : allRoles())
        if (id == roleId(r)) return r;
    return std::nullopt;
}
const std::vector<Role>& allRoles() {
    static const std::vector<Role> all = {Role::Measure, Role::Count,     Role::Rate,     Role::Outcome,   Role::Entity, Role::Record, Role::Time,
                                          Role::Group,   Role::Condition, Role::Location, Role::Direction, Role::Text,   Role::Ignore};
    return all;
}
const char* outcomeKindId(OutcomeKind k) {
    switch (k) {
        case OutcomeKind::Binary: return "binary";
        case OutcomeKind::Categorical: return "categorical";
        case OutcomeKind::Numeric: return "numeric";
        case OutcomeKind::None: break;
    }
    return "none";
}

const RoleColumn* RoleCard::find(const std::string& name) const {
    for (const auto& c : columns)
        if (c.name == name) return &c;
    return nullptr;
}
std::vector<std::string> RoleCard::of(Role r) const {
    std::vector<std::string> out;
    for (const auto& c : columns)
        if (c.role == r) out.push_back(c.name);
    return out;
}

const std::vector<VocabPack>& vocabularies() {
    using R = Role;
    static const std::vector<VocabPack> packs = {
        {"general", "General", {}},
        {"business", "Business and sales",
         {{"revenue", R::Measure, "money"}, {"sales", R::Measure, "money"}, {"amount", R::Measure, "money"}, {"price", R::Measure, "money"},
          {"cost", R::Measure, "money"},    {"spend", R::Measure, "money"}, {"profit", R::Measure, "money"}, {"income", R::Measure, "money"},
          {"turnover", R::Measure, "money"}, {"discount", R::Rate, "discount"}, {"quantity", R::Count, "quantity"}, {"qty", R::Count, "quantity"},
          {"units", R::Count, "quantity"},  {"orders", R::Count, "orders"}, {"order", R::Record, "order"}, {"customer", R::Entity, "customer"},
          {"client", R::Entity, "customer"}, {"product", R::Group, "product"}, {"sku", R::Group, "product"}, {"store", R::Group, "store"},
          {"region", R::Group, "place"},    {"channel", R::Group, "channel"}, {"plan", R::Group, "plan"}, {"churned", R::Outcome, "churn"},
          {"churn", R::Outcome, "churn"},   {"converted", R::Outcome, "conversion"}, {"tenure", R::Measure, "duration"}}},
        {"operations", "Operations and sensors",
         {{"machine", R::Entity, "machine"}, {"device", R::Entity, "device"}, {"sensor", R::Entity, "sensor"}, {"asset", R::Entity, "machine"},
          {"line", R::Group, "line"},        {"temperature", R::Measure, "temperature"}, {"pressure", R::Measure, "pressure"},
          {"vibration", R::Measure, "vibration"}, {"flow", R::Measure, "flow"}, {"failed", R::Outcome, "failure"}, {"failure", R::Outcome, "failure"},
          {"fault", R::Outcome, "failure"},  {"downtime", R::Measure, "duration"}, {"state", R::Group, "state"}}},
        {"experiments", "Experiments and science",
         {{"treatment", R::Condition, "treatment"}, {"control", R::Condition, "treatment"}, {"arm", R::Condition, "treatment"},
          {"batch", R::Condition, "batch"},  {"variant", R::Condition, "treatment"}, {"yield", R::Measure, "yield"}, {"dose", R::Measure, "dose"},
          {"sample", R::Record, "sample"},   {"replicate", R::Group, "replicate"}, {"temperature", R::Measure, "temperature"},
          {"concentration", R::Measure, "concentration"}}},
        {"people", "People, education and HR",
         {{"student", R::Entity, "student"}, {"employee", R::Entity, "employee"}, {"school", R::Group, "school"}, {"class", R::Group, "class"},
          {"department", R::Group, "department"}, {"score", R::Measure, "score"}, {"grade", R::Measure, "score"}, {"marks", R::Measure, "score"},
          {"attendance", R::Rate, "attendance"}, {"passed", R::Outcome, "pass"}, {"dropped", R::Outcome, "dropout"}, {"dropout", R::Outcome, "dropout"},
          {"salary", R::Measure, "money"},   {"hours", R::Measure, "duration"}}},
        {"health", "Health-style records",
         {{"patient", R::Entity, "patient"}, {"visit", R::Record, "visit"}, {"visits", R::Count, "visits"}, {"treatment", R::Condition, "treatment"},
          {"recovery", R::Measure, "duration"}, {"recovered", R::Outcome, "recovery"}, {"readmitted", R::Outcome, "readmission"},
          {"clinic", R::Group, "clinic"},    {"age", R::Measure, "age"}, {"band", R::Group, "band"}}},
        {"logs", "Logs and IT",
         {{"service", R::Group, "service"}, {"host", R::Group, "host"}, {"level", R::Group, "level"}, {"error", R::Count, "errors"},
          {"errors", R::Count, "errors"},   {"latency", R::Measure, "duration"}, {"status", R::Group, "status"}, {"message", R::Text, "message"},
          {"endpoint", R::Group, "endpoint"}}},
    };
    return packs;
}
const VocabPack* vocabulary(const std::string& id) {
    for (const auto& p : vocabularies())
        if (id == p.id) return &p;
    return nullptr;
}

namespace {
// The unit in a column name: suffixes and words (eur, usd, c, kg, bar, pct, days, ...).
std::string unitFromName(const std::vector<std::string>& w) {
    static const std::vector<std::pair<const char*, const char*>> units = {
        {"eur", "EUR"}, {"usd", "USD"}, {"gbp", "GBP"},  {"inr", "INR"},     {"c", "°C"},      {"celsius", "°C"}, {"f", "°F"},
        {"kg", "kg"},   {"g", "g"},     {"bar", "bar"},  {"kpa", "kPa"},     {"pct", "%"},     {"percent", "%"},  {"percentage", "%"},
        {"days", "days"}, {"day", "days"}, {"hours", "h"}, {"hrs", "h"},     {"h", "h"},       {"min", "min"},    {"minutes", "min"},
        {"s", "s"},     {"sec", "s"},   {"seconds", "s"}, {"ms", "ms"},      {"months", "months"}, {"years", "years"}, {"km", "km"},
        {"m", "m"},     {"mm", "mm"},   {"kw", "kW"},    {"kwh", "kWh"},     {"rpm", "rpm"},   {"l", "l"},        {"deg", "°"}};
    for (auto it = w.rbegin(); it != w.rend(); ++it)
        for (const auto& [k, u] : units)
            if (*it == k && w.size() > 1) return u;
    if (has(w, {"price", "revenue", "sales", "amount", "cost", "spend", "profit", "income", "salary", "turnover"})) return "money";
    if (has(w, {"age"})) return "years";
    return {};
}
const std::set<std::string>& entityWords() {
    static const std::set<std::string> s = {"customer", "client", "user", "account", "member", "patient", "student", "employee", "machine",
                                            "device", "sensor", "asset", "unit", "subscriber", "person", "pupil", "vehicle", "host"};
    return s;
}
bool positiveWord(const std::string& v) {
    static const std::set<std::string> s = {"1", "true", "yes", "y", "t", "churned", "churn", "failed", "fail", "failure", "left", "defect",
                                            "defective", "dropped", "dropout", "converted", "recovered", "readmitted", "passed", "pass",
                                            "success", "won", "fraud", "default", "event", "positive", "cancelled", "canceled"};
    return s.count(lower(v)) > 0;
}
bool entityName(const std::vector<std::string>& w) {
    return std::any_of(w.begin(), w.end(), [](const std::string& x) { return entityWords().count(x) > 0; });
}
}  // namespace

Result<RoleCard> detectRoles(data::Connection& conn, const data::DatasetInfo& ds, const data::ExecuteOptions& exec) {
    RoleCard card;
    card.rows = ds.rowCount;
    const std::string table = "eda_roles_sample";
    std::string cols;
    const std::size_t maxCols = std::min<std::size_t>(ds.columns.size(), 200);
    for (std::size_t i = 0; i < maxCols; ++i) cols += (i ? ", " : "") + q(ds.columns[i].name);
    if (cols.empty()) return card;
    EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP TABLE " + table + " AS SELECT " + cols + " FROM " + ds.relation +
                                                         (ds.rowCount > kRoleSampleRows ? " USING SAMPLE " + std::to_string(kRoleSampleRows) + " ROWS (reservoir, 42)" : ""),
                                               exec));
    struct Drop {
        data::Connection& c;
        std::string t;
        ~Drop() { (void)data::executeStatement(c, "DROP TABLE IF EXISTS " + t); }
    } drop{conn, table};

    // the vocabulary pack with the most words in the column names (labels only)
    std::map<std::string, int> hits;
    for (std::size_t i = 0; i < maxCols; ++i) {
        const auto w = wordsOf(ds.columns[i].name);
        for (const auto& p : vocabularies())
            for (const auto& vw : p.words)
                if (std::find(w.begin(), w.end(), vw.word) != w.end()) ++hits[p.id];
    }
    int best = 0;
    for (const auto& [id, h] : hits)
        if (h > best) best = h, card.vocabulary = id;
    const VocabPack* pack = vocabulary(card.vocabulary);

    double timeSpan = 0;
    for (std::size_t i = 0; i < maxCols; ++i) {
        const auto& col = ds.columns[i];
        RoleColumn rc;
        rc.name = col.name;
        rc.type = col.type;
        const auto w = wordsOf(col.name);
        const std::string x = q(col.name);
        rc.unit = unitFromName(w);
        if (pack)
            for (const auto& vw : pack->words)
                if (std::find(w.begin(), w.end(), vw.word) != w.end()) rc.label = vw.label;
        const bool outcomeName = has(w, {"churn", "churned", "failed", "failure", "fail", "defect", "defective", "passed", "pass", "outcome", "target",
                                         "label", "converted", "conversion", "default", "dropped", "dropout", "recovered", "survived", "attrition",
                                         "readmitted", "fraud", "success", "won", "left", "event"});
        const bool conditionName = has(w, {"treatment", "treated", "control", "arm", "variant", "batch", "condition", "experiment", "trial", "cohort"});
        const bool idName = (!w.empty() && (w.back() == "id" || w.back() == "uuid" || w.back() == "guid" || w.back() == "key" || w.back() == "no")) ||
                            lower(col.name) == "id";
        if (isTime(col.type)) {
            rc.role = Role::Time;
            EDA_ASSIGN_OR_RETURN(auto t, fetch(conn, "SELECT CAST(count(DISTINCT " + x + ") AS DOUBLE), CAST(epoch(max(" + x + ")) - epoch(min(" + x + ")) AS DOUBLE) FROM " + table, 0, exec));
            rc.distinct = std::uint64_t(t[0].v[0]);
            if (card.of(Role::Time).empty()) timeSpan = t[0].v[1];
            rc.why = "a date or time column";
        } else if (col.type == "BOOLEAN") {
            rc.distinct = 2;
            rc.role = outcomeName ? Role::Outcome : Role::Group;
            if (outcomeName) rc.outcome = OutcomeKind::Binary, rc.positive = "true";
            rc.why = outcomeName ? "yes/no column named like an outcome" : "a yes/no column";
        } else if (isNumeric(col.type)) {
            EDA_ASSIGN_OR_RETURN(auto s, fetch(conn, "SELECT CAST(approx_count_distinct(" + x + ") AS DOUBLE), CAST(min(" + fx(col.name) + ") AS DOUBLE), CAST(max(" + fx(col.name) +
                                                         ") AS DOUBLE), CAST(avg(CASE WHEN " + fx(col.name) + " = floor(" + fx(col.name) + ") THEN 1.0 ELSE 0.0 END) AS DOUBLE), CAST(count(" +
                                                         fx(col.name) + ") AS DOUBLE) FROM " + table,
                                               0, exec));
            const auto& v = s[0].v;
            rc.distinct = std::uint64_t(v[0]);
            const double lo = v[1], hi = v[2], intShare = v[3], filled = v[4];
            const bool integer = intShare > 0.999;
            const bool zeroOne = integer && lo >= 0 && hi <= 1 && rc.distinct <= 2;
            if (filled == 0 || rc.distinct <= 1) {
                rc.role = Role::Ignore;
                rc.why = "the same value in every row";
            } else if (idName) {
                rc.role = entityName(w) || double(rc.distinct) < 0.95 * filled ? Role::Entity : Role::Record;
                rc.why = rc.role == Role::Entity ? "an id that repeats or names an entity" : "an id, one per row";
            } else if (outcomeName && (zeroOne || rc.distinct == 2)) {
                rc.role = Role::Outcome;
                rc.outcome = OutcomeKind::Binary;
                rc.positive = zeroOne ? "1" : num(hi);
                rc.why = "a two-value column named like an outcome";
            } else if (outcomeName) {
                rc.role = Role::Outcome;
                rc.outcome = OutcomeKind::Numeric;
                rc.why = "a number named like an outcome";
            } else if (conditionName && rc.distinct <= 20) {
                rc.role = Role::Condition;
                rc.why = "named like a treatment, batch or condition";
            } else if (has(w, {"lat", "latitude", "lon", "lng", "longitude"})) {
                rc.role = Role::Location;
                rc.why = "latitude or longitude";
            } else if (has(w, {"direction", "heading", "bearing", "angle", "azimuth", "deg", "degrees"})) {
                rc.role = Role::Direction;
                rc.unit = "°";
                rc.why = "an angle or direction";
            } else if (has(w, {"rate", "ratio", "pct", "percent", "percentage", "share", "proportion", "fraction", "margin", "attendance", "discount"})) {
                rc.role = Role::Rate;
                if (rc.unit.empty() || rc.unit == "money") rc.unit = hi <= 1.0 ? "share" : "%";
                rc.why = "named like a rate or share";
            } else if (integer && lo >= 0 &&
                       has(w, {"count", "number", "num", "qty", "quantity", "visits", "orders", "sessions", "clicks", "calls", "errors", "events",
                               "items", "attempts", "logins", "tickets", "n", "units", "purchases", "absences"})) {
                rc.role = Role::Count;
                rc.why = "whole numbers named like a count";
            } else if (zeroOne) {
                rc.role = Role::Group;
                rc.why = "a 0/1 flag";
            } else if (integer && rc.distinct <= 10 && rc.unit.empty()) {
                rc.role = Role::Group;
                rc.why = "whole numbers with few values (a level or rating)";
            } else {
                rc.role = Role::Measure;
                rc.why = "a numeric quantity";
            }
        } else if (isText(col.type)) {
            EDA_ASSIGN_OR_RETURN(auto s, fetch(conn, "SELECT CAST(approx_count_distinct(" + x + ") AS DOUBLE), CAST(avg(length(" + x + ")) AS DOUBLE), CAST(count(" + x + ") AS DOUBLE) FROM " + table, 0, exec));
            rc.distinct = std::uint64_t(s[0].v[0]);
            const double avgLen = s[0].v[1], filled = s[0].v[2];
            if (filled == 0 || rc.distinct <= 1) {
                rc.role = Role::Ignore;
                rc.why = "empty or the same text everywhere";
            } else if (idName) {
                rc.role = entityName(w) || double(rc.distinct) < 0.95 * filled ? Role::Entity : Role::Record;
                rc.why = rc.role == Role::Entity ? "an id that repeats or names an entity" : "an id, one per row";
            } else if (outcomeName && rc.distinct == 2) {
                rc.role = Role::Outcome;
                rc.outcome = OutcomeKind::Binary;
                EDA_ASSIGN_OR_RETURN(auto vals, fetch(conn, "SELECT " + str(col.name) + ", CAST(count(*) AS DOUBLE) FROM " + table + " WHERE " + x + " IS NOT NULL GROUP BY 1 ORDER BY 2, 1", 1, exec));
                for (const auto& r : vals)
                    if (positiveWord(r.k[0])) rc.positive = r.k[0];
                if (rc.positive.empty() && !vals.empty()) rc.positive = vals.front().k[0];  // the rarer value
                rc.why = "a two-value text named like an outcome";
            } else if (outcomeName && rc.distinct <= 20) {
                rc.role = Role::Outcome;
                rc.outcome = OutcomeKind::Categorical;
                rc.why = "a few values, named like an outcome";
            } else if (conditionName && rc.distinct <= 20) {
                rc.role = Role::Condition;
                rc.why = "named like a treatment, batch or condition";
            } else if (avgLen >= 25 && double(rc.distinct) > 0.2 * filled) {
                rc.role = Role::Text;
                rc.why = "long texts that differ";
            } else if (double(rc.distinct) <= std::max(50.0, 0.05 * filled)) {
                rc.role = Role::Group;
                if (rc.label.empty() && has(w, {"city", "country", "place", "location", "site", "town", "state", "province", "region", "area"})) rc.label = "place";
                rc.why = "a few repeated values";
            } else if (double(rc.distinct) >= 0.95 * filled) {
                rc.role = Role::Record;
                rc.why = "a different short text in nearly every row";
            } else {
                rc.role = Role::Ignore;
                rc.why = "many different short texts";
            }
        } else {
            rc.role = Role::Ignore;
            rc.why = "type " + col.type;
        }
        card.columns.push_back(std::move(rc));
    }
    for (std::size_t i = maxCols; i < ds.columns.size(); ++i)
        card.columns.push_back({ds.columns[i].name, ds.columns[i].type, Role::Ignore, {}, {}, {}, {}, {}, 0, "past the first 200 columns"});

    // hierarchy: a group whose every value lies in one value of a coarser group (city -> region)
    std::vector<RoleColumn*> groups;
    for (auto& c : card.columns)
        if (c.role == Role::Group && c.distinct >= 2 && groups.size() < 8) groups.push_back(&c);
    for (auto* fine : groups)
        for (auto* coarse : groups) {
            if (fine == coarse || coarse->distinct >= fine->distinct) continue;
            auto r = fetch(conn, "SELECT CAST(coalesce(max(k), 0) AS DOUBLE) FROM (SELECT count(DISTINCT " + q(coarse->name) + ") AS k FROM " + table + " WHERE " +
                                     q(fine->name) + " IS NOT NULL GROUP BY " + q(fine->name) + ")",
                           0, exec);
            if (r && !r->empty() && (*r)[0].v[0] == 1 && (fine->parent.empty() || card.find(fine->parent)->distinct < coarse->distinct)) fine->parent = coarse->name;
        }
    if (timeSpan > 0) {
        const double days = timeSpan / 86400;
        card.timeGrain = days > 3 * 365 ? "month" : days > 120 ? "week" : days > 3 ? "day" : "hour";
    }
    return card;
}

void applyOverrides(RoleCard& card, const std::vector<std::pair<std::string, std::string>>& roles, const std::string& positiveOf, const std::string& positive) {
    for (const auto& [name, id] : roles) {
        auto r = roleFromId(id);
        if (!r) continue;
        for (auto& c : card.columns)
            if (c.name == name && c.role != *r) {
                c.role = *r;
                c.why = "chosen by you";
                if (*r == Role::Outcome && c.outcome == OutcomeKind::None)
                    c.outcome = c.distinct == 2 ? OutcomeKind::Binary : isNumeric(c.type) ? OutcomeKind::Numeric : OutcomeKind::Categorical;
            }
    }
    for (auto& c : card.columns)
        if (c.name == positiveOf && !positive.empty()) c.positive = positive, c.outcome = OutcomeKind::Binary;
}

// ---- the catalogue ----------------------------------------------------------------------------------------

const std::vector<std::string>& toolIds() {
    static const std::vector<std::string> ids = {"distribution", "ranking", "compare", "relationship", "correlations", "drivers",
                                                 "time_trend", "lifecycle", "what_changed", "segments", "location", "text_terms"};
    return ids;
}
std::string toolTitle(const std::string& t) {
    static const std::map<std::string, std::string> m = {{"distribution", "Distribution"},          {"ranking", "Ranking"},
                                                         {"compare", "Comparison"},                 {"relationship", "Relationship"},
                                                         {"correlations", "Correlations"},          {"drivers", "Drivers"},
                                                         {"time_trend", "Over time"},               {"lifecycle", "Time to event"},
                                                         {"what_changed", "What changed"},          {"segments", "Segments and unusual rows"},
                                                         {"location", "By place"},                  {"text_terms", "Words in a text column"}};
    const auto it = m.find(t);
    return it == m.end() ? t : it->second;
}

const Number* Insight::number(const std::string& key) const {
    for (const auto& n : numbers)
        if (n.key == key) return &n;
    return nullptr;
}

std::vector<double> benjaminiHochberg(const std::vector<double>& p) {
    const std::size_t m = p.size();
    std::vector<std::size_t> idx(m);
    std::iota(idx.begin(), idx.end(), 0);
    std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return p[a] < p[b]; });
    std::vector<double> out(m, 1.0);
    double prev = 1.0;
    for (std::size_t k = m; k-- > 0;) {
        const double v = std::min(prev, p[idx[k]] * double(m) / double(k + 1));
        prev = v;
        out[idx[k]] = std::min(1.0, v);
    }
    return out;
}

Status validate(const Call& c, const RoleCard& card, const data::DatasetInfo& ds) {
    if (std::find(toolIds().begin(), toolIds().end(), c.tool) == toolIds().end()) return Status(ErrorCode::InvalidArgument, "unknown tool '" + c.tool + "'");
    const auto exists = [&](const std::string& col) { return col.empty() || std::any_of(ds.columns.begin(), ds.columns.end(), [&](const auto& x) { return x.name == col; }); };
    for (const std::string* col : {&c.measure, &c.group, &c.outcome, &c.x, &c.y, &c.time, &c.entity, &c.column})
        if (!exists(*col)) return Status(ErrorCode::InvalidArgument, "there is no column '" + *col + "'");
    for (const auto& col : c.controls)
        if (!exists(col)) return Status(ErrorCode::InvalidArgument, "there is no column '" + col + "'");
    const auto numeric = [&](const std::string& col) { return isNumeric(typeOf(ds, col)) || binaryOutcome(card, col) || typeOf(ds, col) == "BOOLEAN"; };
    const auto need = [&](bool ok, const std::string& what) { return ok ? Status::ok() : Status(ErrorCode::InvalidArgument, c.tool + " needs " + what); };
    // roles (v1.5 L2): a model's plan may name real columns in the wrong place (a number as a group, a name as an outcome)
    const auto roleOf = [&](const std::string& col) { const RoleColumn* r = card.find(col); return r ? r->role : Role::Ignore; };
    const auto groupLike = [&](const std::string& col) {
        const Role r = roleOf(col);
        return col.empty() || !(r == Role::Measure || r == Role::Rate || r == Role::Time || r == Role::Text || r == Role::Record);
    };
    const auto axisLike = [&](const std::string& col) {
        const Role r = roleOf(col);
        return !(r == Role::Time || r == Role::Text || r == Role::Record || r == Role::Ignore);
    };
    if (!groupLike(c.group)) return Status(ErrorCode::InvalidArgument, c.tool + ": " + c.group + " is a " + roleId(roleOf(c.group)) + ", not a group");
    if (c.tool == "drivers") {
        const Role r = roleOf(c.outcome);
        if (!(r == Role::Outcome || r == Role::Measure || r == Role::Rate || r == Role::Count))
            return Status(ErrorCode::InvalidArgument, "drivers: " + c.outcome + " is a " + roleId(r) + ", not an outcome or a measure");
    }
    if (c.tool == "relationship" && (!axisLike(c.x) || !axisLike(c.y))) return Status(ErrorCode::InvalidArgument, "relationship needs two columns with values to relate");
    if (c.tool == "correlations") {
        std::size_t nums = 0;
        for (const auto& col : c.controls.empty() ? card.of(Role::Measure) : c.controls) nums += numeric(col);
        if (c.controls.empty()) nums += card.of(Role::Rate).size() + card.of(Role::Count).size();
        return need(nums >= 2, "two numeric columns or more");
    }
    if (c.tool == "distribution") return need(!c.measure.empty() && isNumeric(typeOf(ds, c.measure)), "a numeric measure");
    if (c.tool == "ranking") return need(!c.group.empty() && (c.measure.empty() || numeric(c.measure)), "a group and, optionally, a numeric measure");
    if (c.tool == "compare")
        return need(!c.group.empty() && (!c.measure.empty() || !c.outcome.empty()) && (c.measure.empty() || numeric(c.measure)), "a group and a measure or outcome");
    if (c.tool == "relationship") return need(!c.x.empty() && !c.y.empty() && c.x != c.y, "two different columns x and y");
    if (c.tool == "drivers") return need(!c.outcome.empty(), "an outcome");
    if (c.tool == "time_trend") return need(!c.time.empty() && isTime(typeOf(ds, c.time)) && (c.measure.empty() || numeric(c.measure)), "a time column");
    if (c.tool == "lifecycle")
        return need(!c.outcome.empty() && ((!c.entity.empty() && !c.time.empty()) || (!c.column.empty() && isNumeric(typeOf(ds, c.column)))),
                    "an outcome and either an entity with a time column or a duration column");
    if (c.tool == "what_changed")
        return need(!c.measure.empty() && numeric(c.measure) && (!c.time.empty() || !c.column.empty()), "a measure and a time or condition column");
    if (c.tool == "location") return need(!c.column.empty() || card.of(Role::Location).size() >= 2, "a place column or latitude and longitude");
    if (c.tool == "text_terms") return need(!c.column.empty() && isText(typeOf(ds, c.column)), "a text column");
    return Status::ok();
}

namespace {

// ---- distribution ----
Result<Insight> distribution(Ctx& c, const Call& call, Insight r) {
    const std::string m = call.measure, x = fx(m), unit = unitOf(c, m);
    r.columns = {m};
    r.title = "Distribution of " + m + (unit.empty() || unit == "money" || unit == "share" ? "" : " (" + unit + ")");
    EDA_ASSIGN_OR_RETURN(auto s, one(c, "SELECT CAST(count(x) AS DOUBLE), CAST(avg(x) AS DOUBLE), CAST(stddev_samp(x) AS DOUBLE), CAST(min(x) AS DOUBLE), CAST(max(x) AS DOUBLE), "
                                        "CAST(skewness(x) AS DOUBLE), CAST(kurtosis(x) AS DOUBLE) FROM (SELECT " + x + " AS x FROM " + c.rel + ")"));
    const double n = s[0], mean = s[1], sd = s[2], mn = s[3], mx = s[4], skew = s[5], kurt = s[6];
    if (!(n > 0)) return Status(ErrorCode::InvalidArgument, m + " has no numeric values");
    r.rowsUsed = std::uint64_t(n);
    const std::uint64_t rows = std::uint64_t(n);
    std::string qs;
    for (double p : {0.01, 0.05, 0.25, 0.5, 0.75, 0.95, 0.99}) qs += (qs.empty() ? "" : ", ") + data::approx::quantileSql("x", p, rows);
    EDA_ASSIGN_OR_RETURN(auto qv, one(c, "SELECT " + qs + " FROM (SELECT " + x + " AS x FROM " + c.rel + ") WHERE x IS NOT NULL"));
    const double p1 = qv[0], p5 = qv[1], q1 = qv[2], med = qv[3], q3 = qv[4], p95 = qv[5], p99 = qv[6], iqr = q3 - q1;
    if (!data::approx::exactQuantiles(rows)) r.approx = true, addNote(r, approxNote(rows));
    EDA_ASSIGN_OR_RETURN(auto o, one(c, "SELECT CAST(count(*) FILTER (WHERE x < " + num(q1 - 1.5 * iqr) + " OR x > " + num(q3 + 1.5 * iqr) + ") AS DOUBLE) FROM (SELECT " + x + " AS x FROM " + c.rel + ")"));
    const double outliers = o[0];
    for (auto [k, v] : std::vector<std::pair<std::string, double>>{{"n", n}, {"mean", mean}, {"sd", sd}, {"min", mn}, {"p5", p5}, {"q1", q1}, {"median", med},
                                                                   {"q3", q3}, {"p95", p95}, {"max", mx}, {"skewness", skew}})
        addNumber(r, k, v, k == "n" || k == "skewness" ? "" : unit);
    addNumber(r, "outliers", outliers);
    addNumber(r, "outlier_share", 100 * outliers / n, "%");
    if (!call.group.empty()) {
        const std::string g = str(call.group);
        EDA_ASSIGN_OR_RETURN(auto gr, rowsOf(c, "SELECT " + g + ", CAST(count(x) AS DOUBLE), " + data::approx::quantileSql("x", 0.25, rows) + ", " + data::approx::medianSql("x", rows) + ", " +
                                                  data::approx::quantileSql("x", 0.75, rows) + ", CAST(avg(x) AS DOUBLE) FROM (SELECT " + q(call.group) + ", " + x + " AS x FROM " + c.rel +
                                                  ") WHERE x IS NOT NULL AND " + q(call.group) + " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC LIMIT 12",
                                              1));
        r.chart = "column";
        r.xLabel = call.group;
        r.yLabel = "median " + m;
        r.series = {"median " + m};
        r.values.assign(1, {});
        for (const auto& row : gr) {
            r.categories.push_back(row.k[0]);
            r.values[0].push_back(row.v[2]);
            r.bandLo.push_back(row.v[1]);
            r.bandHi.push_back(row.v[3]);
            addNumber(r, "median_" + row.k[0], row.v[2], unit);
        }
        r.columns.push_back(call.group);
        addNote(r, "The bars are medians; the band is the middle half (25th to 75th percentile) of each group.");
    } else {
        const int bins = 30;
        double lo = p1, hi = p99;
        if (!(hi > lo)) lo = mn, hi = mx;
        if (!(hi > lo)) hi = lo + 1;
        const double width = (hi - lo) / bins;
        EDA_ASSIGN_OR_RETURN(auto h, rowsOf(c, "SELECT CAST(least(" + std::to_string(bins - 1) + ", greatest(0, floor((x - " + num(lo) + ") / " + num(width) +
                                                 "))) AS DOUBLE) AS b, CAST(count(*) AS DOUBLE) FROM (SELECT " + x + " AS x FROM " + c.rel + ") WHERE x BETWEEN " + num(lo) + " AND " +
                                                 num(hi) + " GROUP BY 1 ORDER BY 1"));
        std::vector<double> counts(bins, 0.0);
        for (const auto& row : h) counts[std::size_t(row.v[0])] = row.v[1];
        r.chart = "combo";
        r.numberAxis = true;
        r.xLabel = m;
        r.yLabel = "rows";
        r.series = {"rows", "smoothed (density)"};
        r.values = {counts, smooth(counts)};
        for (int i = 0; i < bins; ++i) r.categories.push_back(fmt(lo + (i + 0.5) * width));
        const double outside = n - std::accumulate(counts.begin(), counts.end(), 0.0);
        if (outside > 0) addNote(r, fmt(outside) + " rows lie outside the drawn range (the 1st to 99th percentile, " + fmt(lo) + " to " + fmt(hi) + ").");
    }
    std::string shape;
    if (std::abs(skew) < 0.5 && std::abs(kurt) < 1) shape = "close to symmetric (a normal shape is plausible)";
    else if (skew >= 0.5) shape = "skewed to the right (a long tail of high values)";
    else if (skew <= -0.5) shape = "skewed to the left (a long tail of low values)";
    else shape = "symmetric with heavy tails";
    addNote(r, "Shape: " + shape + " (skewness " + fmt(skew) + ", excess kurtosis " + fmt(kurt) +
                   "); with many rows a formal normality test rejects almost any real data, so the shape is described, not tested.");
    EDA_ASSIGN_OR_RETURN(std::string miss, missingNote(c, {m}));
    addNote(r, miss);
    r.summary = m + ": median " + withUnit(med, unit) + " (middle half " + withUnit(q1, unit) + " to " + withUnit(q3, unit) + "), mean " + withUnit(mean, unit) + ", " + shape + "; " +
                fmt(outliers) + " rows (" + pct(outliers / n) + ") lie beyond 1.5 interquartile ranges.";
    return r;
}

// ---- ranking ----
Result<Insight> ranking(Ctx& c, const Call& call, Insight r) {
    const std::string g = call.group, m = call.measure;
    const bool rate = !m.empty() && binaryOutcome(c.card, m);
    const RoleColumn* mc = c.card.find(m);
    std::string agg = call.agg;
    if (agg.empty()) agg = m.empty() ? "count" : rate || (mc && mc->role == Role::Rate) ? "avg" : "sum";
    const std::string unit = rate ? "%" : agg == "count" ? "" : unitOf(c, m);
    const std::string v = m.empty() || agg == "count" ? "CAST(count(*) AS DOUBLE)"
                          : rate                       ? "CAST(100 * avg(" + eventSql(c.card, m) + ") AS DOUBLE)"
                          : agg == "avg"               ? "CAST(avg(" + fx(m) + ") AS DOUBLE)"
                                                       : "CAST(sum(" + fx(m) + ") AS DOUBLE)";
    const std::string what = m.empty() || agg == "count" ? "rows" : rate ? "rate of " + m : (agg == "avg" ? "average " : "total ") + m;
    r.columns = {g};
    if (!m.empty()) r.columns.push_back(m);
    r.title = "Top " + g + " by " + what;
    const std::string grouped = "SELECT " + str(g) + " AS k, " + v + " AS v, CAST(count(*) AS DOUBLE) AS n FROM " + c.rel + " WHERE " + q(g) + " IS NOT NULL GROUP BY 1";
    const int top = std::clamp(call.n, 3, 25);
    EDA_ASSIGN_OR_RETURN(auto rows, rowsOf(c, "SELECT k, v, n FROM (" + grouped + ") WHERE v IS NOT NULL ORDER BY v DESC, k LIMIT " + std::to_string(top), 1));
    if (rows.empty()) return Status(ErrorCode::InvalidArgument, "no groups in " + g);
    const bool additive = !rate && agg != "avg";
    EDA_ASSIGN_OR_RETURN(auto t, one(c, "WITH a AS (" + grouped + ") SELECT CAST(sum(v) AS DOUBLE), CAST(count(*) AS DOUBLE), CAST(sum(n) AS DOUBLE), "
                                        "CAST((SELECT count(*) FROM (SELECT v, sum(v) OVER (ORDER BY v DESC, k ROWS UNBOUNDED PRECEDING) AS cum FROM a) WHERE cum - v < 0.8 * (SELECT sum(v) FROM a)) AS DOUBLE) FROM a"));
    const double total = t[0], groups = t[1], used = t[2], for80 = t[3];
    r.rowsUsed = std::uint64_t(used);
    r.chart = additive && total > 0 ? "pareto" : "column";
    r.xLabel = g;
    r.yLabel = what;
    r.series = {what};
    r.values.assign(1, {});
    double topSum = 0;
    for (const auto& row : rows) {
        r.categories.push_back(row.k[0]);
        r.values[0].push_back(row.v[0]);
        topSum += row.v[0];
    }
    addNumber(r, "groups", groups);
    addNumber(r, "top1_value", rows[0].v[0], unit);
    if (additive && total > 0) {
        addNumber(r, "total", total, unit);
        addNumber(r, "top1_share", 100 * rows[0].v[0] / total, "%");
        addNumber(r, "topN_share", 100 * topSum / total, "%");
        addNumber(r, "groups_for_80", for80);
    }
    if (rows.size() > 1) addNumber(r, "top2_value", rows[1].v[0], unit);
    std::string list;
    for (std::size_t i = 0; i < rows.size() && i < 3; ++i)
        list += (i ? ", " : "") + rows[i].k[0] + " (" + withUnit(rows[i].v[0], unit) + (additive && total > 0 ? ", " + pct(rows[i].v[0] / total) : "") + ")";
    r.summary = "By " + what + ", the top " + g + " are " + list + ".";
    if (additive && total > 0)
        r.summary += " The top " + std::to_string(rows.size()) + " of " + fmt(groups) + " hold " + pct(topSum / total) + " of the total; " + fmt(for80) + " groups make up 80%.";
    if (rate) addNote(r, "Rates of small groups vary by chance; each group's row count is in the tooltip of its bar.");
    EDA_ASSIGN_OR_RETURN(std::string miss, missingNote(c, m.empty() ? std::vector<std::string>{g} : std::vector<std::string>{g, m}));
    addNote(r, miss);
    return r;
}

// ---- compare ----
struct GroupStat {
    std::string level;
    double n = 0, mean = 0, var = 0, skew = 0, events = 0;
};
Result<Insight> compare(Ctx& c, const Call& call, Insight r) {
    const std::string g = call.group;
    const std::string m = call.measure.empty() ? call.outcome : call.measure;
    const bool binary = binaryOutcome(c.card, m) || typeOf(c.ds, m) == "BOOLEAN";
    if (!binary && !numericCol(c, m)) return Status(ErrorCode::InvalidArgument, "compare needs a numeric measure or a two-value outcome");
    const std::string unit = binary ? "%" : unitOf(c, m);
    r.columns = {m, g};
    std::string levelsSql;
    if (!call.a.empty() && !call.b.empty()) levelsSql = " AND " + str(g) + " IN (" + lit(call.a) + ", " + lit(call.b) + ")";
    const std::string v = typeOf(c.ds, m) == "BOOLEAN" ? "CAST(" + q(m) + " AS DOUBLE)" : binary ? eventSql(c.card, m) : fx(m);
    EDA_ASSIGN_OR_RETURN(auto gr, rowsOf(c, "SELECT " + str(g) + ", CAST(count(v) AS DOUBLE), CAST(avg(v) AS DOUBLE), CAST(coalesce(var_samp(v), 0) AS DOUBLE), CAST(coalesce(skewness(v), 0) AS DOUBLE), "
                                              "CAST(sum(v) AS DOUBLE) FROM (SELECT " + q(g) + ", " + v + " AS v FROM " + c.rel + " WHERE " + q(g) + " IS NOT NULL" + levelsSql +
                                              ") WHERE v IS NOT NULL GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT 8",
                                          1));
    if (gr.size() < 2) return Status(ErrorCode::InvalidArgument, "compare needs at least two groups with values in " + g);
    std::vector<GroupStat> gs;
    for (const auto& row : gr) gs.push_back({row.k[0], row.v[0], row.v[1], row.v[2], std::isfinite(row.v[3]) ? row.v[3] : 0, row.v[4]});
    if (!call.a.empty() && gs.size() == 2 && gs[0].level != call.a) std::swap(gs[0], gs[1]);  // the two named levels in the order asked
    double used = 0;
    for (const auto& s : gs) used += s.n;
    r.rowsUsed = std::uint64_t(used);
    const RoleColumn* gc = c.card.find(g);
    const bool experiment = gc && gc->role == Role::Condition;
    // a short level ("no", "1", "B3") says little alone: "tutoring = no"
    const auto who = [&](const std::string& level) { return level.size() <= 3 || lower(level) == "true" || lower(level) == "false" ? g + " = " + level : level; };
    r.title = (binary ? "Rate of " + m : m) + " by " + g;
    r.chart = "column";
    r.xLabel = g;
    r.yLabel = binary ? "rate of " + m + " (%)" : "mean " + m;
    r.series = {r.yLabel};
    r.values.assign(1, {});
    for (const auto& s : gs) {
        const double scale = binary ? 100 : 1;
        r.categories.push_back(s.level);
        r.values[0].push_back(scale * s.mean);
        if (binary) {  // Wilson interval
            const double z = 1.96, p = s.mean, nn = s.n, d = 1 + z * z / nn;
            const double centre = (p + z * z / (2 * nn)) / d, h = z * std::sqrt(p * (1 - p) / nn + z * z / (4 * nn * nn)) / d;
            r.bandLo.push_back(100 * (centre - h));
            r.bandHi.push_back(100 * (centre + h));
        } else {
            const double half = 1.96 * std::sqrt(s.var / std::max(1.0, s.n));
            r.bandLo.push_back(s.mean - half);
            r.bandHi.push_back(s.mean + half);
        }
        addNumber(r, (binary ? "rate_" : "mean_") + s.level, scale * s.mean, unit);
        addNumber(r, "n_" + s.level, s.n);
    }
    addNote(r, "Bars show the " + std::string(binary ? "rate" : "mean") + " of each group with its 95% interval.");
    std::string verdict;
    if (binary) {
        if (gs.size() == 2) {
            auto t = stats::zProportion2(gs[0].events, gs[0].n, gs[1].events, gs[1].n);
            if (t) {
                const double diff = 100 * (gs[0].mean - gs[1].mean), ratio = gs[1].mean > 0 ? gs[0].mean / gs[1].mean : kNaN;
                addNumber(r, "difference", diff, "points");
                addNumber(r, "ratio", ratio);
                addNumber(r, "p", t->p);
                verdict = who(gs[0].level) + " has a rate of " + pct(gs[0].mean) + " against " + pct(gs[1].mean) + " for " + who(gs[1].level) + " (difference " + fmt(diff) + " points, " +
                          stats::formatP(t->p) + ", two-proportion z-test).";
            }
        } else {
            std::vector<std::vector<double>> table;
            for (const auto& s : gs) table.push_back({s.events, s.n - s.events});
            auto t = stats::chi2Independence(table);
            if (t) {
                const double vcr = std::sqrt(t->statistic / std::max(1.0, used));
                addNumber(r, "chi2", t->statistic);
                addNumber(r, "p", t->p);
                addNumber(r, "cramers_v", vcr);
                verdict = "The rate differs between the groups: " + stats::formatP(t->p) + " (chi-square test), Cramér's V " + fmt(vcr) + " (" + stats::magnitude("Cramér's V", vcr) + ").";
            }
        }
    } else {
        double maxSkew = 0, minN = 1e300;
        for (const auto& s : gs) maxSkew = std::max(maxSkew, std::abs(s.skew)), minN = std::min(minN, s.n);
        const bool rank = maxSkew > 1 || minN < 30;
        // paired: most entities measured under both levels
        bool paired = false;
        std::string pairedRel;
        if (gs.size() == 2 && !call.entity.empty()) {
            pairedRel = "(SELECT avg(" + fx(m) + ") FILTER (WHERE " + str(g) + " = " + lit(gs[0].level) + ") AS a, avg(" + fx(m) + ") FILTER (WHERE " + str(g) + " = " + lit(gs[1].level) +
                        ") AS b FROM " + c.rel + " GROUP BY " + q(call.entity) + ")";
            EDA_ASSIGN_OR_RETURN(auto pe, one(c, "SELECT CAST(count(*) FILTER (WHERE a IS NOT NULL AND b IS NOT NULL) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM " + pairedRel));
            paired = pe[1] > 0 && pe[0] / pe[1] >= 0.8 && pe[0] >= 5;
        }
        if (paired) {
            stats::TestSpec spec;
            spec.test = "paired_t";
            spec.relation = pairedRel;
            spec.value = "a";
            spec.value2 = "b";
            auto t = stats::runTest(c.conn, spec, c.exec);
            if (t) {
                const double md = (t->ciLow + t->ciHigh) / 2;
                addNumber(r, "mean_difference", md, unit);
                addNumber(r, "p", t->p);
                addNumber(r, "effect", t->effect);
                verdict = "Paired by " + call.entity + " (each measured under both): mean difference " + withUnit(md, unit) + " (95% interval " + fmt(t->ciLow) + " to " + fmt(t->ciHigh) + "), " +
                          stats::formatP(t->p) + ", " + t->effectName + " " + fmt(t->effect) + " (" + t->effectSize + "; paired t-test).";
            }
        } else if (gs.size() == 2) {
            auto w = stats::welchT({gs[0].level, gs[0].n, gs[0].mean, gs[0].var, gs[0].skew}, {gs[1].level, gs[1].n, gs[1].mean, gs[1].var, gs[1].skew});
            const double d = (gs[0].mean - gs[1].mean) / std::sqrt(std::max(1e-300, (gs[0].var + gs[1].var) / 2));
            addNumber(r, "difference", gs[0].mean - gs[1].mean, unit);
            addNumber(r, "cohens_d", d);
            if (w) addNumber(r, "p", w->p);
            if (rank) {
                stats::TestSpec spec;
                spec.test = "mann_whitney";
                spec.relation = sampled(c.rel, c.rows, kRankSampleRows);
                spec.value = m;
                spec.group = g;
                spec.levels = {gs[0].level, gs[1].level};
                auto t = stats::runTest(c.conn, spec, c.exec);
                if (c.rows > kRankSampleRows) r.approx = true, addNote(r, sampleNote(kRankSampleRows));
                if (t) {
                    addNumber(r, "p_rank", t->p);
                    addNumber(r, "rank_biserial", t->effect);
                    verdict = who(gs[0].level) + " averages " + withUnit(gs[0].mean, unit) + " against " + withUnit(gs[1].mean, unit) + " for " + who(gs[1].level) +
                              "; the values are skewed or a group is small, so the rank test decides: " + stats::formatP(t->p) + " (Mann-Whitney), rank-biserial r " + fmt(t->effect) + " (" +
                              stats::magnitude("rank-biserial r", t->effect) + ").";
                }
            } else if (w) {
                verdict = who(gs[0].level) + " averages " + withUnit(gs[0].mean, unit) + " against " + withUnit(gs[1].mean, unit) + " for " + who(gs[1].level) + " (difference " +
                          withUnit(gs[0].mean - gs[1].mean, unit) + ", 95% interval " + fmt(w->ciLow) + " to " + fmt(w->ciHigh) + "; " + stats::formatP(w->p) + ", Welch t-test; Cohen's d " + fmt(d) +
                          ", " + stats::magnitude("Cohen's d", d) + ").";
            }
            addNote(r, rank ? "Assumptions: the values are skewed or a group has fewer than 30 rows, so the rank test (no normality needed) is the one to read."
                            : "Assumptions: each group has 30 rows or more and is not strongly skewed, so the t-test on the means holds; Welch's version does not assume equal spreads.");
        } else {
            std::vector<stats::GroupMoments> mom;
            double grand = 0;
            for (const auto& s : gs) mom.push_back({s.level, s.n, s.mean, s.var, s.skew}), grand += s.n * s.mean;
            grand /= used;
            double ssb = 0, ssw = 0;
            for (const auto& s : gs) ssb += s.n * (s.mean - grand) * (s.mean - grand), ssw += (s.n - 1) * s.var;
            const double eta2 = ssb / std::max(1e-300, ssb + ssw);
            addNumber(r, "eta_squared", eta2);
            auto w = stats::welchAnova(mom);
            if (w) addNumber(r, "p", w->p);
            if (rank) {
                stats::TestSpec spec;
                spec.test = "kruskal";
                spec.relation = sampled(c.rel, c.rows, kRankSampleRows);
                spec.value = m;
                spec.group = g;
                for (const auto& s : gs) spec.levels.push_back(s.level);
                auto t = stats::runTest(c.conn, spec, c.exec);
                if (c.rows > kRankSampleRows) r.approx = true, addNote(r, sampleNote(kRankSampleRows));
                if (t) {
                    addNumber(r, "p_rank", t->p);
                    verdict = "The groups differ: " + stats::formatP(t->p) + " (Kruskal-Wallis, values skewed), eta² " + fmt(eta2) + " (" + stats::magnitude("eta²", eta2) + ").";
                }
            } else if (w) {
                verdict = "The group means differ: " + stats::formatP(w->p) + " (Welch's ANOVA), eta² " + fmt(eta2) + " (" + stats::magnitude("eta²", eta2) + ").";
            }
        }
    }
    // Simpson's paradox: the same comparison inside the main other group
    if (gs.size() == 2) {
        const std::string s = mainGroup(c.card, {g, m});
        if (!s.empty()) {
            EDA_ASSIGN_OR_RETURN(auto st, rowsOf(c, "SELECT " + str(s) + ", CAST(avg(v) FILTER (WHERE k = " + lit(gs[0].level) + ") AS DOUBLE), CAST(avg(v) FILTER (WHERE k = " +
                                                      lit(gs[1].level) + ") AS DOUBLE), CAST(count(v) AS DOUBLE) FROM (SELECT " + q(s) + ", " + str(g) + " AS k, " + v + " AS v FROM " + c.rel +
                                                      ") WHERE v IS NOT NULL GROUP BY 1",
                                                  1));
            const double overall = gs[0].mean - gs[1].mean;
            double against = 0, total = 0;
            for (const auto& row : st) {
                if (!std::isfinite(row.v[0]) || !std::isfinite(row.v[1])) continue;
                total += row.v[2];
                const double d = row.v[0] - row.v[1];
                if (d * overall < 0 && std::abs(d) > 1e-12) against += row.v[2];
            }
            if (total > 0 && against / total >= 0.6) {
                addNote(r, "Simpson's paradox: inside most values of " + s + " (" + pct(against / total) + " of the rows) the difference goes the other way; " + s +
                               " is mixed differently in the groups, so compare within " + s + ".");
                addNumber(r, "simpson_share", 100 * against / total, "%");
            }
        }
    }
    if (experiment)
        addNote(r, "Whether " + g + " was assigned at random is not in the data; without random assignment a difference may come from how the groups were formed, not from " + g + " itself.");
    else
        addNote(r, "A difference between groups is not proof that the group causes it; other columns may differ between them too.");
    EDA_ASSIGN_OR_RETURN(std::string miss, missingNote(c, {m, g}));
    addNote(r, miss);
    r.summary = verdict.empty() ? r.title + ": see the chart." : verdict;
    return r;
}

// ---- relationship ----
Result<Insight> association(Ctx& c, const std::string& a, const std::string& b, Insight r) {
    r.columns = {a, b};
    r.title = "Association of " + a + " and " + b;
    EDA_ASSIGN_OR_RETURN(auto t, rowsOf(c, "WITH ta AS (SELECT " + str(a) + " AS k FROM " + c.rel + " WHERE " + q(a) + " IS NOT NULL GROUP BY 1 ORDER BY count(*) DESC, 1 LIMIT 8), "
                                             "tb AS (SELECT " + str(b) + " AS k FROM " + c.rel + " WHERE " + q(b) + " IS NOT NULL GROUP BY 1 ORDER BY count(*) DESC, 1 LIMIT 8) "
                                             "SELECT " + str(a) + ", " + str(b) + ", CAST(count(*) AS DOUBLE) FROM " + c.rel + " WHERE " + str(a) + " IN (SELECT k FROM ta) AND " + str(b) +
                                             " IN (SELECT k FROM tb) GROUP BY 1, 2 ORDER BY 1, 2",
                                         2));
    std::vector<std::string> ra, rb;
    std::map<std::pair<std::string, std::string>, double> cell;
    for (const auto& row : t) {
        if (std::find(ra.begin(), ra.end(), row.k[0]) == ra.end()) ra.push_back(row.k[0]);
        if (std::find(rb.begin(), rb.end(), row.k[1]) == rb.end()) rb.push_back(row.k[1]);
        cell[{row.k[0], row.k[1]}] = row.v[0];
    }
    if (ra.size() < 2 || rb.size() < 2) return Status(ErrorCode::InvalidArgument, "both columns need two values or more");
    std::vector<std::vector<double>> table(ra.size(), std::vector<double>(rb.size(), 0.0));
    double n = 0;
    for (std::size_t i = 0; i < ra.size(); ++i)
        for (std::size_t j = 0; j < rb.size(); ++j) table[i][j] = cell[{ra[i], rb[j]}], n += table[i][j];
    r.rowsUsed = std::uint64_t(n);
    auto chi = stats::chi2Independence(table);
    const double v = chi ? std::sqrt(chi->statistic / (n * double(std::min(ra.size(), rb.size()) - 1))) : kNaN;
    addNumber(r, "cramers_v", v);
    if (chi) addNumber(r, "chi2", chi->statistic), addNumber(r, "p", chi->p);
    r.chart = "column";
    r.categories = ra;
    r.series = rb;
    r.xLabel = a;
    r.yLabel = "share of " + a + " (%)";
    r.values.assign(rb.size(), std::vector<double>(ra.size(), 0.0));
    for (std::size_t i = 0; i < ra.size(); ++i) {
        double row = 0;
        for (double x : table[i]) row += x;
        for (std::size_t j = 0; j < rb.size(); ++j) r.values[j][i] = row > 0 ? 100 * table[i][j] / row : 0;
    }
    addNote(r, "The 8 most frequent values of each column; bars are the share of each value of " + b + " within a value of " + a + ".");
    r.causal = true;
    addNote(r, kCausation);
    r.summary = a + " and " + b + " are associated with Cramér's V " + fmt(v) + " (" + stats::magnitude("Cramér's V", v) + "; " +
                (chi ? stats::formatP(chi->p) : std::string("no test")) + ", chi-square).";
    return r;
}

Result<Insight> relationship(Ctx& c, const Call& call, Insight r) {
    const bool nx = numericCol(c, call.x) || binaryOutcome(c.card, call.x), ny = numericCol(c, call.y) || binaryOutcome(c.card, call.y);
    const RoleColumn* cx = c.card.find(call.x);
    const RoleColumn* cy = c.card.find(call.y);
    const bool gx = cx && (cx->role == Role::Group || cx->role == Role::Condition) && !binaryOutcome(c.card, call.x);
    const bool gy = cy && (cy->role == Role::Group || cy->role == Role::Condition) && !binaryOutcome(c.card, call.y);
    if ((!nx || gx) && (!ny || gy)) return association(c, call.x, call.y, r);
    if (!nx || gx || !ny || gy) {  // a number by a category: a comparison of groups
        const bool xIsGroup = !nx || gx;
        Call k = call;
        k.tool = "compare";
        k.measure = xIsGroup ? call.y : call.x;
        k.group = xIsGroup ? call.x : call.y;
        if (binaryOutcome(c.card, k.measure)) k.outcome = k.measure, k.measure.clear();
        r.tool = "compare";
        auto out = compare(c, k, r);
        if (out) out->causal = true;
        return out;
    }
    const std::string ex = binaryOutcome(c.card, call.x) ? eventSql(c.card, call.x) : fx(call.x);
    const std::string ey = binaryOutcome(c.card, call.y) ? eventSql(c.card, call.y) : fx(call.y);
    const std::string ux = unitOf(c, call.x), uy = unitOf(c, call.y);
    r.columns = {call.x, call.y};
    r.title = call.y + " against " + call.x;
    const std::string pairs = "(SELECT " + ex + " AS x, " + ey + " AS y FROM " + c.rel + ") WHERE x IS NOT NULL AND y IS NOT NULL";
    EDA_ASSIGN_OR_RETURN(auto s, one(c, "SELECT CAST(count(*) AS DOUBLE), CAST(corr(x, y) AS DOUBLE), CAST(regr_slope(y, x) AS DOUBLE), CAST(regr_intercept(y, x) AS DOUBLE), "
                                        "CAST(regr_r2(y, x) AS DOUBLE), CAST(min(x) AS DOUBLE), CAST(max(x) AS DOUBLE) FROM " + pairs));
    const double n = s[0], rp = s[1], slope = s[2], icpt = s[3], r2 = s[4];
    if (!(n >= 3) || !std::isfinite(rp)) return Status(ErrorCode::InvalidArgument, "not enough rows with both " + call.x + " and " + call.y);
    r.rowsUsed = std::uint64_t(n);
    auto pt = stats::correlation(n, rp, false);
    const double z = std::atanh(std::clamp(rp, -0.999999, 0.999999)), se = 1 / std::sqrt(std::max(1.0, n - 3));
    const double lo = std::tanh(z - 1.96 * se), hi = std::tanh(z + 1.96 * se);
    addNumber(r, "n", n);
    addNumber(r, "pearson_r", rp);
    addNumber(r, "r_low", lo);
    addNumber(r, "r_high", hi);
    if (pt) addNumber(r, "p", pt->p);
    addNumber(r, "slope", slope);
    addNumber(r, "r_squared", r2);
    // Spearman and mutual information on a sample (rank statistics need the ranks of every row)
    const std::string smp = sampled("(SELECT * FROM " + pairs + ")", std::uint64_t(n), kRankSampleRows);
    EDA_ASSIGN_OR_RETURN(auto sp, one(c, "SELECT CAST(corr(rx, ry) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM (SELECT rank() OVER (ORDER BY x) AS rx, rank() OVER (ORDER BY y) AS ry FROM " + smp + ")"));
    addNumber(r, "spearman_rho", sp[0]);
    EDA_ASSIGN_OR_RETURN(auto mi, rowsOf(c, "SELECT CAST(bx AS DOUBLE), CAST(by_ AS DOUBLE), CAST(count(*) AS DOUBLE) FROM (SELECT ntile(10) OVER (ORDER BY x) AS bx, ntile(10) OVER (ORDER BY y) AS by_ FROM " +
                                              smp + ") GROUP BY 1, 2"));
    {
        double total = 0;
        std::map<int, double> px, py;
        for (const auto& row : mi) total += row.v[2], px[int(row.v[0])] += row.v[2], py[int(row.v[1])] += row.v[2];
        double info = 0;
        for (const auto& row : mi) {
            const double pxy = row.v[2] / total;
            info += pxy * std::log2(pxy / ((px[int(row.v[0])] / total) * (py[int(row.v[1])] / total)));
        }
        addNumber(r, "mutual_information_bits", info);
    }
    if (n > double(kRankSampleRows))
        r.approx = true, addNote(r, "Spearman's rho and the mutual information are ≈ from a random sample of " + fmt(double(kRankSampleRows)) + " rows (seed 42).");
    // partial correlation controlling for the chosen numeric columns
    std::vector<std::string> controls;
    for (const auto& k : call.controls)
        if (k != call.x && k != call.y && numericCol(c, k)) controls.push_back(k);
    if (!controls.empty()) {
        std::vector<std::string> ex2 = {ex, ey};
        for (const auto& k : controls) ex2.push_back(fx(k));
        std::string sel, where;
        for (std::size_t i = 0; i < ex2.size(); ++i)
            for (std::size_t j = i + 1; j < ex2.size(); ++j) sel += (sel.empty() ? "" : ", ") + std::string("CAST(corr(") + ex2[i] + ", " + ex2[j] + ") AS DOUBLE)";
        for (const auto& e : ex2) where += (where.empty() ? "" : " AND ") + e + " IS NOT NULL";
        EDA_ASSIGN_OR_RETURN(auto cv, one(c, "SELECT " + sel + " FROM " + c.rel + " WHERE " + where));
        const auto k = Eigen::Index(ex2.size());
        Eigen::MatrixXd R = Eigen::MatrixXd::Identity(k, k);
        std::size_t at = 0;
        for (Eigen::Index i = 0; i < k; ++i)
            for (Eigen::Index j = i + 1; j < k; ++j) R(i, j) = R(j, i) = std::isfinite(cv[at]) ? cv[at] : 0, ++at;
        const Eigen::MatrixXd P = R.completeOrthogonalDecomposition().pseudoInverse();
        const double partial = -P(0, 1) / std::sqrt(P(0, 0) * P(1, 1));
        addNumber(r, "partial_r", partial);
        std::string names;
        for (std::size_t i = 0; i < controls.size(); ++i) names += (i ? ", " : "") + controls[i];
        addNote(r, "Controlling for " + names + ", the partial correlation is " + fmt(partial) + " (Pearson's r was " + fmt(rp) + ").");
        r.columns.insert(r.columns.end(), controls.begin(), controls.end());
    }
    // the binned trend: 20 bins of x over its 1st..99th percentile, the mean y per bin and the fitted line
    EDA_ASSIGN_OR_RETURN(auto qx, one(c, "SELECT " + data::approx::quantileSql("x", 0.01, std::uint64_t(n)) + ", " + data::approx::quantileSql("x", 0.99, std::uint64_t(n)) + " FROM " + pairs));
    double xlo = qx[0], xhi = qx[1];
    if (!(xhi > xlo)) xlo = s[5], xhi = s[6];
    if (!(xhi > xlo)) xhi = xlo + 1;
    const int bins = 20;
    const double w = (xhi - xlo) / bins;
    EDA_ASSIGN_OR_RETURN(auto bt, rowsOf(c, "SELECT CAST(least(" + std::to_string(bins - 1) + ", greatest(0, floor((x - " + num(xlo) + ") / " + num(w) + "))) AS DOUBLE) AS b, CAST(avg(y) AS DOUBLE), "
                                              "CAST(count(*) AS DOUBLE) FROM " + pairs + " AND x BETWEEN " + num(xlo) + " AND " + num(xhi) + " GROUP BY 1 ORDER BY 1"));
    r.chart = "line";
    r.numberAxis = true;
    r.xLabel = call.x;
    r.yLabel = call.y;
    r.series = {"mean " + call.y, "fitted line"};
    r.values.assign(2, {});
    for (const auto& row : bt) {
        if (row.v[2] < 5) continue;  // too few rows for a stable mean
        const double xc = xlo + (row.v[0] + 0.5) * w;
        r.categories.push_back(fmt(xc));
        r.values[0].push_back(row.v[1]);
        r.values[1].push_back(icpt + slope * xc);
    }
    addNote(r, "The line is the mean of " + call.y + " in 20 bins of " + call.x + " (1st to 99th percentile), with the straight-line fit; the scatter itself is in Explore.");
    // Simpson's paradox: the correlation inside the main group
    const std::string sg = mainGroup(c.card, {call.x, call.y});
    if (!sg.empty()) {
        EDA_ASSIGN_OR_RETURN(auto st, rowsOf(c, "SELECT " + str(sg) + ", CAST(corr(x, y) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM (SELECT " + q(sg) + ", " + ex + " AS x, " + ey + " AS y FROM " + c.rel +
                                                  ") WHERE x IS NOT NULL AND y IS NOT NULL GROUP BY 1",
                                              1));
        double against = 0, total = 0;
        for (const auto& row : st) {
            if (row.v[1] < 30 || !std::isfinite(row.v[0])) continue;
            total += row.v[1];
            if (row.v[0] * rp < 0 && std::abs(row.v[0]) > 0.05) against += row.v[1];
        }
        if (total > 0 && against / total >= 0.6) {
            addNote(r, "Simpson's paradox: inside most values of " + sg + " (" + pct(against / total) + " of the rows) the relationship goes the other way; look at it per " + sg + ".");
            addNumber(r, "simpson_share", 100 * against / total, "%");
        }
    }
    r.causal = true;
    addNote(r, kCausation);
    EDA_ASSIGN_OR_RETURN(std::string miss, missingNote(c, {call.x, call.y}));
    addNote(r, miss);
    const double ar = std::abs(rp);
    const std::string strength = ar < 0.1 ? "almost no" : ar < 0.3 ? "a weak" : ar < 0.5 ? "a moderate" : "a strong";
    const auto unitWord = [](const std::string& u) { return u.empty() || u == "money" || u == "share" ? std::string() : " " + u; };
    r.summary = call.y + " has " + strength + (rp >= 0 ? " positive" : " negative") + " linear relationship with " + call.x + ": Pearson's r " + fmt(rp) + " (95% interval " + fmt(lo) + " to " + fmt(hi) +
                (pt ? ", " + stats::formatP(pt->p) : std::string()) + "), Spearman's rho " + fmt(sp[0]) + "; each 1" + (unitWord(ux).empty() ? " unit" : unitWord(ux)) + " of " + call.x +
                " goes with " + fmt(slope) + unitWord(uy) + " of " + call.y + " on average.";
    return r;
}

// ---- correlations ----
Result<Insight> correlations(Ctx& c, const Call& call, Insight r) {
    std::vector<std::string> cols = call.controls;
    if (cols.empty())
        for (const auto& rc : c.card.columns)
            if ((rc.role == Role::Measure || rc.role == Role::Count || rc.role == Role::Rate || (rc.role == Role::Outcome && rc.outcome == OutcomeKind::Numeric)) && cols.size() < 12)
                cols.push_back(rc.name);
    cols.erase(std::remove_if(cols.begin(), cols.end(), [&](const std::string& k) { return !numericCol(c, k); }), cols.end());
    if (cols.size() < 2) return Status(ErrorCode::InvalidArgument, "correlations need two numeric columns or more");
    if (cols.size() > 12) cols.resize(12);
    r.columns = cols;
    r.title = "Correlations between " + std::to_string(cols.size()) + " numeric columns";
    std::string sel;
    for (std::size_t i = 0; i < cols.size(); ++i)
        for (std::size_t j = i + 1; j < cols.size(); ++j)
            sel += (sel.empty() ? "" : ", ") + std::string("CAST(corr(") + fx(cols[i]) + ", " + fx(cols[j]) + ") AS DOUBLE), CAST(regr_count(" + fx(cols[i]) + ", " + fx(cols[j]) + ") AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto v, one(c, "SELECT " + sel + ", CAST(count(*) AS DOUBLE) FROM " + c.rel));
    r.rowsUsed = std::uint64_t(v.back());
    struct P {
        std::size_t i, j;
        double r, n, p;
    };
    std::vector<P> ps;
    std::size_t at = 0;
    r.chart = "matrix";
    r.categories = cols;
    r.rowLabels = cols;
    r.values.assign(cols.size(), std::vector<double>(cols.size(), 1.0));
    for (std::size_t i = 0; i < cols.size(); ++i)
        for (std::size_t j = i + 1; j < cols.size(); ++j) {
            const double rr = v[at], nn = v[at + 1];
            at += 2;
            r.values[i][j] = r.values[j][i] = rr;
            auto t = stats::correlation(nn, rr, false);
            ps.push_back({i, j, rr, nn, t ? t->p : 1.0});
        }
    std::vector<double> raw;
    for (const auto& p : ps) raw.push_back(std::isfinite(p.p) ? p.p : 1.0);
    const auto adj = benjaminiHochberg(raw);
    std::vector<std::size_t> order(ps.size());
    std::iota(order.begin(), order.end(), 0);
    const auto absr = [&](std::size_t k) { return std::isfinite(ps[k].r) ? std::abs(ps[k].r) : 0.0; };
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return absr(a) > absr(b); });
    std::string list;
    int significant = 0;
    for (double a : adj) significant += a < 0.05;
    for (std::size_t k = 0; k < order.size() && k < 5; ++k) {
        const auto& p = ps[order[k]];
        const std::string key = cols[p.i] + "~" + cols[p.j];
        addNumber(r, "r_" + key, p.r);
        addNumber(r, "p_adjusted_" + key, adj[order[k]]);
        if (k < 3) list += (k ? "; " : "") + cols[p.i] + " and " + cols[p.j] + " r " + fmt(p.r);
    }
    addNumber(r, "pairs", double(ps.size()));
    addNumber(r, "significant_pairs", significant);
    addNote(r, std::to_string(ps.size()) + " pairs were tested at once; p-values are adjusted for that (Benjamini-Hochberg, false discovery rate 5%). " + std::to_string(significant) +
                   " pairs remain significant.");
    r.causal = true;
    addNote(r, kCausation);
    r.summary = "The strongest correlations: " + list + ". " + std::to_string(significant) + " of " + std::to_string(ps.size()) + " pairs are significant after the correction for many tests.";
    return r;
}

// ---- drivers ----
Result<Insight> drivers(Ctx& c, const Call& call, Insight r) {
    const std::string o = call.outcome;
    const RoleColumn* oc = c.card.find(o);
    const bool boolean = typeOf(c.ds, o) == "BOOLEAN";
    const bool binary = binaryOutcome(c.card, o) || boolean;
    const bool numericOut = !binary && numericCol(c, o);
    r.columns = {o};
    r.title = "What goes with " + o;
    std::vector<std::string> cand = call.controls;
    if (cand.empty())
        for (const auto& rc : c.card.columns)
            if (rc.name != o && (rc.role == Role::Measure || rc.role == Role::Count || rc.role == Role::Rate || rc.role == Role::Group || rc.role == Role::Condition ||
                                 rc.role == Role::Direction || rc.role == Role::Outcome))
                cand.push_back(rc.name);
    if (cand.size() > 20) cand.resize(20);
    if (cand.empty()) return Status(ErrorCode::InvalidArgument, "no candidate columns to relate to " + o);
    const std::string y = boolean ? "CAST(" + q(o) + " AS DOUBLE)" : binary ? eventSql(c.card, o) : numericOut ? fx(o) : str(o);
    double base = kNaN;
    if (binary || numericOut) {
        EDA_ASSIGN_OR_RETURN(auto b, one(c, "SELECT CAST(avg(" + y + ") AS DOUBLE), CAST(count(" + y + ") AS DOUBLE) FROM " + c.rel));
        base = b[0];
        r.rowsUsed = std::uint64_t(b[1]);
        if (binary) addNumber(r, "overall_rate", 100 * base, "%");
    } else {
        EDA_ASSIGN_OR_RETURN(auto b, one(c, "SELECT CAST(count(" + q(o) + ") AS DOUBLE) FROM " + c.rel));
        r.rowsUsed = std::uint64_t(b[0]);
    }
    struct D {
        std::string col, detail;
        double strength = 0, p = 1, oddsRatio = kNaN;
        bool leak = false;
    };
    const auto etaOf = [](const std::vector<Row>& g, double& p) {
        double n = 0, grand = 0, ssb = 0, ssw = 0;
        for (const auto& row : g) n += row.v[0], grand += row.v[0] * row.v[1];
        grand /= n;
        for (const auto& row : g) ssb += row.v[0] * (row.v[1] - grand) * (row.v[1] - grand), ssw += (row.v[0] - 1) * row.v[2];
        std::vector<stats::GroupMoments> mom;
        for (const auto& row : g) mom.push_back({row.k[0], row.v[0], row.v[1], row.v[2]});
        auto t = stats::oneWayAnova(mom);
        p = t ? t->p : 1;
        return std::sqrt(ssb / std::max(1e-300, ssb + ssw));
    };
    std::vector<D> ds;
    for (const auto& x : cand) {
        D d;
        d.col = x;
        const RoleColumn* xc = c.card.find(x);
        const bool nx = numericCol(c, x) && !(xc && (xc->role == Role::Group || xc->role == Role::Condition) && xc->distinct <= 10);
        if (nx && (binary || numericOut)) {
            EDA_ASSIGN_OR_RETURN(auto s, one(c, "SELECT CAST(corr(x, y) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM (SELECT " + fx(x) + " AS x, " + y + " AS y FROM " + c.rel +
                                                ") WHERE x IS NOT NULL AND y IS NOT NULL"));
            if (!std::isfinite(s[0]) || s[1] < 10) continue;
            d.strength = std::abs(s[0]);
            auto t = stats::correlation(s[1], s[0], false);
            d.p = t ? t->p : 1;
            d.detail = std::string(binary ? "point-biserial r " : "r ") + fmt(s[0]);
            if (binary) {  // odds ratio: above against below the median of x (Woolf interval, +0.5 per cell)
                EDA_ASSIGN_OR_RETURN(auto mq, one(c, "SELECT " + data::approx::medianSql(fx(x), c.rows) + " FROM " + c.rel));
                EDA_ASSIGN_OR_RETURN(auto t2, one(c, "SELECT CAST(count(*) FILTER (WHERE x > m AND y = 1) AS DOUBLE), CAST(count(*) FILTER (WHERE x > m AND y = 0) AS DOUBLE), "
                                                     "CAST(count(*) FILTER (WHERE x <= m AND y = 1) AS DOUBLE), CAST(count(*) FILTER (WHERE x <= m AND y = 0) AS DOUBLE) FROM (SELECT " +
                                                     fx(x) + " AS x, " + y + " AS y, " + num(mq[0]) + " AS m FROM " + c.rel + ") WHERE x IS NOT NULL AND y IS NOT NULL"));
                const double a = t2[0] + 0.5, b = t2[1] + 0.5, cc = t2[2] + 0.5, dd = t2[3] + 0.5;
                d.oddsRatio = (a * dd) / (b * cc);
                const double se = std::sqrt(1 / a + 1 / b + 1 / cc + 1 / dd);
                d.detail += ", odds ratio above vs below its median " + fmt(d.oddsRatio) + " (95% interval " + fmt(std::exp(std::log(d.oddsRatio) - 1.96 * se)) + " to " +
                            fmt(std::exp(std::log(d.oddsRatio) + 1.96 * se)) + ")";
            }
        } else if (!nx && (binary || numericOut)) {
            // a category: the rate (or mean) by its 12 largest values; Cramér's V (binary outcome) or the correlation ratio eta (numeric)
            EDA_ASSIGN_OR_RETURN(auto g, rowsOf(c, "SELECT k, CAST(n AS DOUBLE), CAST(m AS DOUBLE), CAST(v AS DOUBLE) FROM (SELECT " + str(x) +
                                                     " AS k, count(*) AS n, avg(y) AS m, coalesce(var_samp(y), 0) AS v FROM (SELECT " + q(x) + ", " + y + " AS y FROM " + c.rel +
                                                     ") WHERE y IS NOT NULL GROUP BY 1) WHERE k IS NOT NULL ORDER BY n DESC, k LIMIT 12",
                                                 1));
            if (g.size() < 2) continue;
            if (binary) {
                std::vector<std::vector<double>> table;
                double n = 0, bestLift = 0;
                std::string bestLevel;
                for (const auto& row : g) {
                    table.push_back({row.v[0] * row.v[1], row.v[0] * (1 - row.v[1])});
                    n += row.v[0];
                    const double lift = base > 0 ? row.v[1] / base : kNaN;
                    if (row.v[0] >= 30 && lift > bestLift) bestLift = lift, bestLevel = row.k[0];
                }
                auto t = stats::chi2Independence(table);
                if (!t) continue;
                d.strength = std::sqrt(t->statistic / n);  // Cramér's V of a k x 2 table
                d.p = t->p;
                d.detail = "Cramér's V " + fmt(d.strength) + (bestLevel.empty() ? "" : "; " + x + " = " + bestLevel + " has the highest rate, lift " + fmt(bestLift));
                if (!bestLevel.empty()) addNumber(r, "lift_" + x, bestLift);
            } else {
                d.strength = etaOf(g, d.p);
                d.detail = "correlation ratio eta " + fmt(d.strength);
            }
        } else if (nx) {  // a categorical outcome and a number: eta
            EDA_ASSIGN_OR_RETURN(auto g, rowsOf(c, "SELECT " + str(o) + ", CAST(count(x) AS DOUBLE), CAST(avg(x) AS DOUBLE), CAST(coalesce(var_samp(x), 0) AS DOUBLE) FROM (SELECT " + q(o) + ", " +
                                                     fx(x) + " AS x FROM " + c.rel + ") WHERE x IS NOT NULL AND " + q(o) + " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT 12",
                                                 1));
            if (g.size() < 2) continue;
            d.strength = etaOf(g, d.p);
            d.detail = "correlation ratio eta " + fmt(d.strength);
        } else {  // a categorical outcome and a category: Cramér's V
            auto a = association(c, x, o, Insight{});
            if (!a) continue;
            const Number* v = a->number("cramers_v");
            const Number* p = a->number("p");
            if (!v) continue;
            d.strength = v->value;
            d.p = p ? p->value : 1;
            d.detail = "Cramér's V " + fmt(d.strength);
        }
        d.leak = d.strength >= 0.9;
        if (!std::isfinite(d.p)) d.p = 1;
        ds.push_back(d);
    }
    if (ds.empty()) return Status(ErrorCode::InvalidArgument, "no column could be related to " + o);
    std::vector<double> ps;
    for (const auto& d : ds) ps.push_back(d.p);
    const auto adj = benjaminiHochberg(ps);
    for (std::size_t i = 0; i < ds.size(); ++i) ds[i].p = adj[i];
    std::string leaks;
    std::vector<D> ranked;
    for (const auto& d : ds) {
        if (d.leak) leaks += (leaks.empty() ? "" : ", ") + d.col;
        else ranked.push_back(d);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const D& a, const D& b) { return a.strength > b.strength; });
    r.chart = "column";
    r.xLabel = "column";
    r.yLabel = "strength of the link (0 to 1)";
    r.series = {"strength"};
    r.values.assign(1, {});
    int significant = 0;
    std::string list;
    for (std::size_t i = 0; i < ranked.size(); ++i) {
        const auto& d = ranked[i];
        significant += d.p < 0.05;
        if (i < 10) {
            r.categories.push_back(d.col);
            r.values[0].push_back(d.strength);
            r.columns.push_back(d.col);
        }
        addNumber(r, "strength_" + d.col, d.strength);
        addNumber(r, "p_adjusted_" + d.col, d.p);
        if (std::isfinite(d.oddsRatio)) addNumber(r, "odds_ratio_" + d.col, d.oddsRatio);
        if (i < 3) list += (i ? "; " : "") + d.col + " (" + d.detail + ")";
    }
    addNumber(r, "tested", double(ds.size()));
    addNumber(r, "significant", significant);
    if (!leaks.empty())
        addNote(r, "Left out of the ranking: " + leaks + " predicts " + o + " almost perfectly, which usually means it is only known after the outcome (leakage) or is a copy of it.");
    addNote(r, std::to_string(ds.size()) + " columns were tested at once; p-values are adjusted (Benjamini-Hochberg, 5%). " + std::to_string(significant) + " remain significant.");
    addNote(r, std::string("Strength: ") +
                   (binary ? "point-biserial |r| for numbers, Cramér's V for categories" : numericOut ? "|r| for numbers, the correlation ratio eta for categories" : "eta for numbers, Cramér's V for categories") +
                   "; 0 means no link, 1 a perfect one.");
    r.causal = true;
    addNote(r, kCausation);
    if (oc && oc->role != Role::Outcome) addNote(r, o + " is not marked as the outcome in the roles; the ranking treats it as one.");
    r.summary = "The columns most linked with " + o + (binary ? " (overall rate " + pct(base) + ")" : "") + ": " + (list.empty() ? "none" : list) + ". " + std::to_string(significant) + " of " +
                std::to_string(ds.size()) + " tested columns are significant after the correction for many tests.";
    return r;
}

// ---- time behaviour ----
std::string grainOf(const Ctx& c, const Call& call) {
    static const std::set<std::string> ok = {"hour", "day", "week", "month", "quarter", "year"};
    if (ok.count(call.grain)) return call.grain;
    return c.card.timeGrain.empty() ? "day" : c.card.timeGrain;
}
Result<Insight> timeTrend(Ctx& c, const Call& call, Insight r) {
    const std::string t = call.time, m = call.measure, grain = grainOf(c, call);
    const bool rate = !m.empty() && binaryOutcome(c.card, m);
    const RoleColumn* mc = c.card.find(m);
    const std::string agg = !call.agg.empty() ? call.agg : m.empty() ? "count" : (mc && mc->role == Role::Count) ? "sum" : "avg";
    const std::string unit = rate ? "%" : agg == "count" ? "" : unitOf(c, m);
    const std::string v = m.empty() || agg == "count" ? "CAST(count(*) AS DOUBLE)"
                          : rate                       ? "CAST(100 * avg(" + eventSql(c.card, m) + ") AS DOUBLE)"
                          : agg == "sum"               ? "CAST(sum(" + fx(m) + ") AS DOUBLE)"
                                                       : "CAST(avg(" + fx(m) + ") AS DOUBLE)";
    const std::string what = m.empty() || agg == "count" ? "rows" : rate ? "rate of " + m : (agg == "sum" ? "total " : "average ") + m;
    r.columns = {t};
    if (!m.empty()) r.columns.push_back(m);
    r.title = what + " per " + grain;
    EDA_ASSIGN_OR_RETURN(auto s, rowsOf(c, "SELECT CAST(date_trunc('" + grain + "', " + q(t) + ") AS VARCHAR), " + v + ", CAST(count(*) AS DOUBLE), CAST(epoch(date_trunc('" + grain + "', " +
                                             q(t) + ")) AS DOUBLE) FROM " + c.rel + " WHERE " + q(t) + " IS NOT NULL GROUP BY 1, 4 ORDER BY 4 LIMIT 2000",
                                         1));
    if (s.size() < 3) return Status(ErrorCode::InvalidArgument, "fewer than 3 periods of " + grain + " in " + t);
    std::vector<double> y;
    double used = 0;
    r.chart = "line";
    r.timeAxis = true;
    r.xLabel = t;
    r.yLabel = what;
    r.series = {what};
    r.values.assign(1, {});
    for (const auto& row : s) {
        r.categories.push_back(row.k[0]);
        r.values[0].push_back(row.v[0]);
        y.push_back(std::isfinite(row.v[0]) ? row.v[0] : 0);
        used += row.v[1];
    }
    r.rowsUsed = std::uint64_t(used);
    const std::size_t n = y.size();
    // trend: least squares over the period index
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (std::size_t i = 0; i < n; ++i) sx += double(i), sy += y[i], sxx += double(i) * double(i), sxy += double(i) * y[i];
    const double slope = (double(n) * sxy - sx * sy) / std::max(1e-300, double(n) * sxx - sx * sx);
    const std::size_t tenth = std::max<std::size_t>(1, n / 10);
    double first = 0, last = 0;
    for (std::size_t i = 0; i < tenth; ++i) first += y[i] / double(tenth), last += y[n - 1 - i] / double(tenth);
    addNumber(r, "periods", double(n));
    addNumber(r, "slope_per_period", slope, unit);
    addNumber(r, "first_level", first, unit);
    addNumber(r, "last_level", last, unit);
    if (first != 0) addNumber(r, "change_pct", 100 * (last - first) / std::abs(first), "%");
    // spikes: robust z of the periods (median and MAD)
    std::vector<double> sorted = y;
    std::sort(sorted.begin(), sorted.end());
    const double med = sorted[n / 2];
    std::vector<double> dev;
    for (double v2 : y) dev.push_back(std::abs(v2 - med));
    std::sort(dev.begin(), dev.end());
    const double mad = 1.4826 * dev[n / 2];
    std::vector<std::pair<double, std::size_t>> spikes;
    for (std::size_t i = 0; i < n; ++i)
        if (mad > 0 && std::abs(y[i] - med) / mad > 3.5) spikes.push_back({std::abs(y[i] - med) / mad, i});
    std::sort(spikes.rbegin(), spikes.rend());
    addNumber(r, "spikes", double(spikes.size()));
    std::string spikeList;
    for (std::size_t k = 0; k < spikes.size() && k < 3; ++k) {
        spikeList += (k ? ", " : "") + s[spikes[k].second].k[0] + " (" + withUnit(y[spikes[k].second], unit) + ")";
        addNumber(r, "spike_" + std::to_string(k + 1), y[spikes[k].second], unit);
    }
    // change point: the single split with the largest t between the two sides (5 periods a side at least), kept when t > 4
    double bestT = 0;
    std::size_t bestAt = 0;
    for (std::size_t k = 5; k + 5 <= n; ++k) {
        double m1 = 0, m2 = 0, v1 = 0, v2 = 0;
        for (std::size_t i = 0; i < k; ++i) m1 += y[i] / double(k);
        for (std::size_t i = k; i < n; ++i) m2 += y[i] / double(n - k);
        for (std::size_t i = 0; i < k; ++i) v1 += (y[i] - m1) * (y[i] - m1);
        for (std::size_t i = k; i < n; ++i) v2 += (y[i] - m2) * (y[i] - m2);
        const double sp = std::sqrt((v1 + v2) / std::max(1.0, double(n) - 2) * (1.0 / double(k) + 1.0 / double(n - k)));
        const double tt = sp > 0 ? std::abs(m2 - m1) / sp : 0;
        if (tt > bestT) bestT = tt, bestAt = k;
    }
    std::string changeText;
    if (bestT > 4 && bestAt > 0) {
        double m1 = 0, m2 = 0;
        for (std::size_t i = 0; i < bestAt; ++i) m1 += y[i] / double(bestAt);
        for (std::size_t i = bestAt; i < n; ++i) m2 += y[i] / double(n - bestAt);
        addNumber(r, "level_before", m1, unit);
        addNumber(r, "level_after", m2, unit);
        changeText = " The level shifts at " + s[bestAt].k[0] + ": from " + withUnit(m1, unit) + " to " + withUnit(m2, unit) + " on average.";
        addNote(r, "Change point: the one split of the series that best separates two levels (t " + fmt(bestT) + "); smaller shifts may exist.");
    }
    // seasonality: the day of the week for hourly or daily series
    std::string season;
    if ((grain == "day" || grain == "hour") && n >= 28) {
        EDA_ASSIGN_OR_RETURN(auto dw, rowsOf(c, "SELECT CAST(dayname(d) AS VARCHAR), CAST(avg(v) AS DOUBLE), CAST(min(isodow(d)) AS DOUBLE) FROM (SELECT date_trunc('day', " + q(t) + ") AS d, " + v +
                                                 " AS v FROM " + c.rel + " WHERE " + q(t) + " IS NOT NULL GROUP BY 1) GROUP BY 1 ORDER BY 3",
                                             1));
        double lo = 1e300, hi = -1e300;
        std::string loDay, hiDay;
        for (const auto& row : dw) {
            if (row.v[0] < lo) lo = row.v[0], loDay = row.k[0];
            if (row.v[0] > hi) hi = row.v[0], hiDay = row.k[0];
        }
        if (dw.size() == 7 && lo > 0 && hi / lo >= 1.15) {
            addNumber(r, "weekday_ratio", hi / lo);
            season = " Weekly pattern: " + hiDay + " is highest and " + loDay + " lowest (" + fmt(hi / lo) + " times).";
        }
    }
    const std::string dir = std::abs(slope) * double(n) < 0.05 * std::max(1e-300, std::abs(med)) ? "is about flat" : slope > 0 ? "rises" : "falls";
    r.summary = what + " " + dir + " over " + std::to_string(n) + " " + grain + "s (from " + withUnit(first, unit) + " to " + withUnit(last, unit) + " comparing the first and last tenth)." +
                (spikes.empty() ? std::string() : " " + std::to_string(spikes.size()) + " unusual periods (robust z above 3.5): " + spikeList + ".") + changeText + season;
    addNote(r, "Unusual periods: more than 3.5 robust standard deviations (median and MAD) from the typical " + grain + ".");
    return r;
}

// ---- lifecycle: time to event (Kaplan-Meier), retention, recurrence ----
Result<Insight> lifecycle(Ctx& c, const Call& call, Insight r) {
    const std::string o = call.outcome;
    const bool boolean = typeOf(c.ds, o) == "BOOLEAN";
    if (!binaryOutcome(c.card, o) && !boolean) return Status(ErrorCode::InvalidArgument, "time to event needs a two-value outcome (the event)");
    const std::string ev = boolean ? "CAST(" + q(o) + " AS DOUBLE)" : eventSql(c.card, o);
    const std::string grp = call.group.empty() ? "'all'" : str(call.group);
    std::string per, unit = "days";
    if (!call.column.empty()) {  // one row per entity with its duration
        unit = unitOf(c, call.column).empty() ? "units" : unitOf(c, call.column);
        per = "SELECT " + grp + " AS g, " + fx(call.column) + " AS d, " + ev + " AS e FROM " + c.rel;
        r.columns = {call.column, o};
    } else {
        per = "SELECT any_value(" + grp + ") AS g, (epoch(coalesce(min(" + q(call.time) + ") FILTER (WHERE " + ev + " = 1), max(" + q(call.time) + "))) - epoch(min(" + q(call.time) +
              "))) / 86400.0 AS d, max(" + ev + ") AS e FROM " + c.rel + " WHERE " + q(call.time) + " IS NOT NULL GROUP BY " + q(call.entity);
        r.columns = {call.entity, call.time, o};
    }
    if (!call.group.empty()) r.columns.push_back(call.group);
    r.title = "Time to " + o + (call.group.empty() ? "" : " by " + call.group);
    EDA_ASSIGN_OR_RETURN(auto t, rowsOf(c, "SELECT g, CAST(round(d) AS DOUBLE), CAST(sum(e) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM (" + per +
                                             ") WHERE d IS NOT NULL AND d >= 0 AND e IS NOT NULL AND g IN (SELECT g FROM (" + per +
                                             ") WHERE g IS NOT NULL GROUP BY g ORDER BY count(*) DESC, g LIMIT 4) GROUP BY 1, 2 ORDER BY 1, 2",
                                         1));
    if (t.empty()) return Status(ErrorCode::InvalidArgument, "no entities with a time and an outcome");
    struct Curve {
        std::vector<double> time, surv;
        double n = 0, events = 0, median = kNaN;
        std::map<double, std::pair<double, double>> at;  // time -> (events, leaving)
    };
    std::map<std::string, Curve> curves;
    for (const auto& row : t) {
        auto& cu = curves[row.k[0]];
        cu.at[row.v[0]] = {row.v[1], row.v[2]};
        cu.n += row.v[2];
        cu.events += row.v[1];
    }
    std::set<double> times;
    for (auto& [g, cu] : curves) {
        double atRisk = cu.n, s = 1;
        cu.time.push_back(0);
        cu.surv.push_back(1);
        for (const auto& [tm, el] : cu.at) {
            times.insert(tm);
            if (atRisk <= 0) break;
            if (el.first > 0) s *= 1 - el.first / atRisk;
            cu.time.push_back(tm);
            cu.surv.push_back(s);
            if (!std::isfinite(cu.median) && s <= 0.5) cu.median = tm;
            atRisk -= el.second;
        }
    }
    double totalN = 0;
    for (const auto& [g, cu] : curves) totalN += cu.n;
    r.rowsUsed = std::uint64_t(totalN);
    // the chart: the share still without the event at up to 60 time points
    std::vector<double> grid(times.begin(), times.end());
    if (grid.size() > 60) {
        std::vector<double> g2;
        for (std::size_t i = 0; i < 60; ++i) g2.push_back(grid[i * (grid.size() - 1) / 59]);
        grid = g2;
    }
    if (grid.empty() || grid.front() != 0) grid.insert(grid.begin(), 0);
    r.chart = "survival";
    r.numberAxis = true;
    r.xLabel = unit + " since the start";
    r.yLabel = "share without " + o + " (%)";
    for (double g : grid) r.categories.push_back(fmt(g));
    std::string medians;
    for (const auto& [g, cu] : curves) {
        r.series.push_back(g);
        std::vector<double> col;
        for (double tm : grid) {
            const std::size_t k = std::size_t(std::upper_bound(cu.time.begin(), cu.time.end(), tm) - cu.time.begin());
            col.push_back(100 * cu.surv[k == 0 ? 0 : k - 1]);
        }
        r.values.push_back(col);
        addNumber(r, "events_" + g, cu.events);
        addNumber(r, "n_" + g, cu.n);
        if (std::isfinite(cu.median)) addNumber(r, "median_time_" + g, cu.median, unit);
        medians += (medians.empty() ? "" : "; ") + (curves.size() > 1 ? g + ": " : std::string()) +
                   (std::isfinite(cu.median) ? "median time to " + o + " " + withUnit(cu.median, unit) : "fewer than half had " + o + " (no median)") + ", " + fmt(cu.events) + " events in " +
                   fmt(cu.n);
    }
    // log-rank test between the groups
    if (curves.size() >= 2) {
        std::vector<std::string> names;
        for (const auto& [g, cu] : curves) names.push_back(g);
        std::vector<double> obs(names.size(), 0), expd(names.size(), 0), risk(names.size(), 0);
        for (std::size_t i = 0; i < names.size(); ++i) risk[i] = curves[names[i]].n;
        double var = 0;
        for (double tm : times) {
            double d = 0, nall = 0;
            std::vector<double> di(names.size(), 0), li(names.size(), 0);
            for (std::size_t i = 0; i < names.size(); ++i) {
                const auto it = curves[names[i]].at.find(tm);
                if (it != curves[names[i]].at.end()) di[i] = it->second.first, li[i] = it->second.second;
                d += di[i];
                nall += risk[i];
            }
            if (nall > 1 && d > 0) {
                for (std::size_t i = 0; i < names.size(); ++i) obs[i] += di[i], expd[i] += d * risk[i] / nall;
                var += d * (risk[0] / nall) * (1 - risk[0] / nall) * (nall - d) / (nall - 1);
            }
            for (std::size_t i = 0; i < names.size(); ++i) risk[i] -= li[i];
        }
        double chi = 0;
        for (std::size_t i = 0; i < names.size(); ++i)
            if (expd[i] > 0) chi += (obs[i] - expd[i]) * (obs[i] - expd[i]) / expd[i];
        if (names.size() == 2 && var > 0) chi = (obs[0] - expd[0]) * (obs[0] - expd[0]) / var;  // the exact two-group log-rank statistic
        const double df = double(names.size() - 1);
        const double p = std::isfinite(chi) && chi >= 0 ? stats::chiSquareSf(chi, df) : kNaN;
        addNumber(r, "logrank_chi2", chi);
        addNumber(r, "p", p);
        addNote(r, "Log-rank test of the " + std::to_string(names.size()) + " curves: chi-square " + fmt(chi) + " on " + fmt(df) + " degrees of freedom" +
                       (std::isfinite(p) ? ", " + stats::formatP(p) : std::string()) + "; groups beyond the 4 largest are left out.");
    }
    // retention and recurrence (entity + time)
    if (call.column.empty()) {
        EDA_ASSIGN_OR_RETURN(auto rec, one(c, "SELECT CAST(avg(k) AS DOUBLE), CAST(avg(CASE WHEN k >= 2 THEN 1.0 ELSE 0.0 END) AS DOUBLE) FROM (SELECT sum(" + ev + ") AS k FROM " + c.rel +
                                                  " GROUP BY " + q(call.entity) + ")"));
        addNumber(r, "events_per_entity", rec[0]);
        addNumber(r, "repeat_share", 100 * rec[1], "%");
        EDA_ASSIGN_OR_RETURN(auto ret, rowsOf(c, "WITH f AS (SELECT " + q(call.entity) + " AS e, date_trunc('month', min(" + q(call.time) + ")) AS c FROM " + c.rel + " GROUP BY 1), "
                                                  "a AS (SELECT DISTINCT " + q(call.entity) + " AS e, date_trunc('month', " + q(call.time) + ") AS m FROM " + c.rel + ") "
                                                  "SELECT CAST(datediff('month', f.c, a.m) AS DOUBLE) AS k, CAST(count(*) AS DOUBLE) / (SELECT count(*) FROM f) FROM a JOIN f USING (e) "
                                                  "WHERE datediff('month', f.c, a.m) IN (1, 3, 6, 12) GROUP BY 1 ORDER BY 1"));
        for (const auto& row : ret) addNumber(r, "active_after_" + fmt(row.v[0]) + "_months", 100 * row.v[1], "%");
        if (!ret.empty()) addNote(r, "Retention: the share of entities with a record 1, 3, 6 and 12 months after their first month (all cohorts together).");
    }
    addNote(r, "Kaplan-Meier estimate: entities without " + o + " by the end of their records count as still at risk until then (censored), not as event-free forever.");
    r.summary = "Time to " + o + ": " + medians + ".";
    return r;
}

// ---- what changed between two periods or conditions ----
Result<Insight> whatChanged(Ctx& c, const Call& call, Insight r) {
    const std::string m = call.measure, by = call.group;
    const bool rate = binaryOutcome(c.card, m);
    const std::string unit = rate ? "" : unitOf(c, m);
    const std::string v = rate ? eventSql(c.card, m) : fx(m);
    std::string side, la = call.a, lb = call.b;
    if (!call.column.empty()) {  // a condition column with two levels
        if (la.empty() || lb.empty()) {
            EDA_ASSIGN_OR_RETURN(auto lv, rowsOf(c, "SELECT " + str(call.column) + ", CAST(count(*) AS DOUBLE) FROM " + c.rel + " WHERE " + q(call.column) + " IS NOT NULL GROUP BY 1 ORDER BY 1 LIMIT 2", 1));
            if (lv.size() < 2) return Status(ErrorCode::InvalidArgument, call.column + " needs two values");
            la = lv[0].k[0], lb = lv[1].k[0];
        }
        side = "CASE WHEN " + str(call.column) + " = " + lit(la) + " THEN 'A' WHEN " + str(call.column) + " = " + lit(lb) + " THEN 'B' END";
        r.columns = {m, call.column};
    } else {  // the last full period against the one before
        const std::string grain = grainOf(c, call) == "hour" ? "day" : grainOf(c, call);
        const std::string period = "CAST(date_trunc('" + grain + "', " + q(call.time) + ") AS VARCHAR)";
        EDA_ASSIGN_OR_RETURN(auto pv, rowsOf(c, "SELECT CAST(p AS VARCHAR) FROM (SELECT DISTINCT date_trunc('" + grain + "', " + q(call.time) + ") AS p FROM " + c.rel + " WHERE " + q(call.time) +
                                                 " IS NOT NULL) ORDER BY p DESC LIMIT 3",
                                             1));
        if (pv.size() < 2) return Status(ErrorCode::InvalidArgument, "fewer than two periods in " + call.time);
        const std::size_t newest = pv.size() >= 3 ? 1 : 0;  // the newest period may be partial: compare the two before it
        if (la.empty() || lb.empty()) lb = pv[newest].k[0], la = pv[newest + 1].k[0];
        side = "CASE WHEN " + period + " = " + lit(la) + " THEN 'A' WHEN " + period + " = " + lit(lb) + " THEN 'B' END";
        r.columns = {m, call.time};
        addNote(r, "Periods: " + la + " (A) against " + lb + " (B), one " + grain + " each" + (newest == 1 ? "; the newest " + grain + " may be incomplete and was left out" : "") + ".");
    }
    r.title = "What changed in " + (rate ? "the number of " + m : m) + (by.empty() ? "" : " by " + by);
    const std::string data = "(SELECT " + side + " AS s, " + (by.empty() ? std::string("'all'") : str(by)) + " AS g, " + v + " AS v FROM " + c.rel + ") WHERE s IS NOT NULL AND v IS NOT NULL";
    EDA_ASSIGN_OR_RETURN(auto tot, one(c, "SELECT CAST(sum(v) FILTER (WHERE s = 'A') AS DOUBLE), CAST(sum(v) FILTER (WHERE s = 'B') AS DOUBLE), CAST(count(*) FILTER (WHERE s = 'A') AS DOUBLE), "
                                          "CAST(count(*) FILTER (WHERE s = 'B') AS DOUBLE) FROM " + data));
    if (!(tot[2] > 0) || !(tot[3] > 0)) return Status(ErrorCode::InvalidArgument, "one of the two sides has no rows");
    const double A = std::isfinite(tot[0]) ? tot[0] : 0, B = std::isfinite(tot[1]) ? tot[1] : 0;
    r.rowsUsed = std::uint64_t(tot[2] + tot[3]);
    addNumber(r, "total_a", A, unit);
    addNumber(r, "total_b", B, unit);
    addNumber(r, "change", B - A, unit);
    if (A != 0) addNumber(r, "change_pct", 100 * (B - A) / std::abs(A), "%");
    addNumber(r, "rows_a", tot[2]);
    addNumber(r, "rows_b", tot[3]);
    addNumber(r, "mean_a", A / tot[2], unit);
    addNumber(r, "mean_b", B / tot[3], unit);
    std::string contrib;
    r.chart = "waterfall";
    r.xLabel = by;
    r.yLabel = (rate ? "number of " : "total ") + m;
    r.series = {r.yLabel};
    r.values.assign(1, {});
    r.categories.push_back(la);
    r.values[0].push_back(A);
    if (!by.empty()) {
        EDA_ASSIGN_OR_RETURN(auto per, rowsOf(c, "SELECT g, CAST(coalesce(sum(v) FILTER (WHERE s = 'B'), 0) - coalesce(sum(v) FILTER (WHERE s = 'A'), 0) AS DOUBLE) AS d FROM " + data +
                                                  " GROUP BY 1 ORDER BY abs(d) DESC, 1",
                                              1));
        double other = 0;
        for (std::size_t i = 0; i < per.size(); ++i) {
            if (i < 8) {
                r.categories.push_back(per[i].k[0]);
                r.values[0].push_back(per[i].v[0]);
                addNumber(r, "contribution_" + per[i].k[0], per[i].v[0], unit);
                if (i < 3) contrib += (i ? ", " : "") + per[i].k[0] + " " + (per[i].v[0] >= 0 ? "+" : "") + withUnit(per[i].v[0], unit);
            } else {
                other += per[i].v[0];
            }
        }
        if (per.size() > 8) r.categories.push_back("other"), r.values[0].push_back(other);
        r.columns.push_back(by);
    } else {
        r.categories.push_back("change");
        r.values[0].push_back(B - A);
    }
    r.categories.push_back(lb);
    r.values[0].push_back(B);
    // distribution shift (numbers only): KS distance and PSI over A's deciles, on up to 20,000 values a side
    if (!rate) {
        EDA_ASSIGN_OR_RETURN(auto va, rowsOf(c, "SELECT v FROM (SELECT v FROM " + data + " AND s = 'A') USING SAMPLE 20000 ROWS (reservoir, 42)"));
        EDA_ASSIGN_OR_RETURN(auto vb, rowsOf(c, "SELECT v FROM (SELECT v FROM " + data + " AND s = 'B') USING SAMPLE 20000 ROWS (reservoir, 42)"));
        std::vector<double> xa, xb;
        for (const auto& row : va) xa.push_back(row.v[0]);
        for (const auto& row : vb) xb.push_back(row.v[0]);
        std::sort(xa.begin(), xa.end());
        std::sort(xb.begin(), xb.end());
        if (xa.size() >= 10 && xb.size() >= 10) {
            double d = 0;
            std::size_t i = 0, j = 0;
            while (i < xa.size() && j < xb.size()) {
                const double x = std::min(xa[i], xb[j]);
                while (i < xa.size() && xa[i] <= x) ++i;
                while (j < xb.size() && xb[j] <= x) ++j;
                d = std::max(d, std::abs(double(i) / double(xa.size()) - double(j) / double(xb.size())));
            }
            auto ks = stats::ksTwoSample(double(xa.size()), double(xb.size()), d);
            addNumber(r, "ks_distance", d);
            if (ks) addNumber(r, "ks_p", ks->p);
            double psi = 0;
            for (std::size_t k = 0; k < 10; ++k) {
                const double lo = k == 0 ? -1e308 : xa[xa.size() * k / 10], hi = k == 9 ? 1e308 : xa[xa.size() * (k + 1) / 10];
                const auto share = [&](const std::vector<double>& x) {
                    return double(std::lower_bound(x.begin(), x.end(), hi) - std::lower_bound(x.begin(), x.end(), lo)) / double(x.size());
                };
                const double pa = std::max(1e-4, share(xa)), pb = std::max(1e-4, share(xb));
                psi += (pb - pa) * std::log(pb / pa);
            }
            addNumber(r, "psi", psi);
            addNote(r, "Shift of the values: Kolmogorov-Smirnov distance " + fmt(d) + (ks ? " (" + stats::formatP(ks->p) + ")" : std::string()) + ", population stability index " + fmt(psi) +
                           " (under 0.1 small, over 0.25 large); from up to 20,000 values a side.");
            r.approx = r.approx || xa.size() == 20000 || xb.size() == 20000;
        }
    }
    r.summary = (rate ? "The number of " + m : m + " in total") + " went from " + withUnit(A, unit) + " (" + la + ") to " + withUnit(B, unit) + " (" + lb + ")" +
                (A != 0 ? ", " + std::string(B >= A ? "+" : "") + fmt(100 * (B - A) / std::abs(A)) + "%" : std::string()) + "." +
                (contrib.empty() ? "" : " The largest contributions: " + contrib + ".");
    addNote(r, "A change between two periods or groups shows what moved, not why.");
    return r;
}

// ---- segments, location, text ----
Result<Insight> segments(Ctx& c, const Call&, Insight r) {
    const bool clusters = std::any_of(c.ds.columns.begin(), c.ds.columns.end(), [](const auto& x) { return x.name == "cluster"; });
    const bool anomalies = std::any_of(c.ds.columns.begin(), c.ds.columns.end(), [](const auto& x) { return x.name == "is_anomaly"; });
    r.title = "Segments and unusual rows";
    if (anomalies) {
        EDA_ASSIGN_OR_RETURN(auto a, one(c, "SELECT CAST(count(*) FILTER (WHERE is_anomaly) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM " + c.rel));
        addNumber(r, "unusual_rows", a[0]);
        addNumber(r, "unusual_share", 100 * a[0] / std::max(1.0, a[1]), "%");
    }
    if (clusters) {
        Call k;
        k.tool = "ranking";
        k.group = "cluster";
        k.n = 25;
        auto out = ranking(c, k, r);
        if (out) {
            out->tool = "segments";
            out->title = "Rows per cluster";
            out->action = "discover.clusters";
            addNote(*out, "The clusters come from Discover > Clusters; their profile (what makes each one different) is there.");
        }
        return out;
    }
    r.action = anomalies ? "discover.anomalies" : "discover.clusters";
    r.summary = std::string(anomalies ? "Unusual rows are marked in this version." : "This version has no clusters yet.") +
                " Discover > Clusters finds groups of similar rows, and Discover > Unusual rows the rows that stand out.";
    addNote(r, "Segments are found by the Discover tools, which you confirm before they run.");
    return r;
}

Result<Insight> location(Ctx& c, const Call& call, Insight r) {
    if (!call.column.empty()) {
        Call k = call;
        k.tool = "ranking";
        k.group = call.column;
        auto out = ranking(c, k, r);
        if (out) out->tool = "location", out->title = "By " + call.column + (call.measure.empty() ? "" : ": " + call.measure);
        return out;
    }
    std::string lat, lon;
    for (const auto& col : c.card.of(Role::Location)) {
        const auto w = wordsOf(col);
        if (has(w, {"lat", "latitude"})) lat = col;
        if (has(w, {"lon", "lng", "longitude"})) lon = col;
    }
    if (lat.empty() || lon.empty()) return Status(ErrorCode::InvalidArgument, "no latitude and longitude columns");
    r.columns = {lat, lon};
    r.title = "Where the rows are (" + lat + ", " + lon + ")";
    EDA_ASSIGN_OR_RETURN(auto ext, one(c, "SELECT CAST(min(" + fx(lat) + ") AS DOUBLE), CAST(max(" + fx(lat) + ") AS DOUBLE), CAST(min(" + fx(lon) + ") AS DOUBLE), CAST(max(" + fx(lon) + ") AS DOUBLE) FROM " + c.rel));
    const int k = 12;
    const double la0 = ext[0], la1 = ext[1] > ext[0] ? ext[1] : ext[0] + 1, lo0 = ext[2], lo1 = ext[3] > ext[2] ? ext[3] : ext[2] + 1;
    const std::string v = call.measure.empty() ? "CAST(count(*) AS DOUBLE)" : "CAST(avg(" + fx(call.measure) + ") AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto cells, rowsOf(c, "SELECT CAST(least(" + std::to_string(k - 1) + ", floor((" + fx(lat) + " - " + num(la0) + ") / " + num((la1 - la0) / k) + ")) AS DOUBLE), CAST(least(" +
                                                std::to_string(k - 1) + ", floor((" + fx(lon) + " - " + num(lo0) + ") / " + num((lo1 - lo0) / k) + ")) AS DOUBLE), " + v + ", CAST(count(*) AS DOUBLE) FROM " +
                                                c.rel + " WHERE " + fx(lat) + " IS NOT NULL AND " + fx(lon) + " IS NOT NULL GROUP BY 1, 2"));
    r.chart = "matrix";
    r.values.assign(k, std::vector<double>(k, 0.0));
    double used = 0, best = -1;
    std::string bestCell;
    for (const auto& row : cells) {
        const int i = k - 1 - int(row.v[0]), j = int(row.v[1]);
        if (i < 0 || j < 0 || i >= k || j >= k) continue;
        r.values[std::size_t(i)][std::size_t(j)] = row.v[2];
        used += row.v[3];
        if (row.v[2] > best) best = row.v[2], bestCell = fmt(la0 + (row.v[0] + 0.5) * (la1 - la0) / k) + ", " + fmt(lo0 + (row.v[1] + 0.5) * (lo1 - lo0) / k);
    }
    for (int i = 0; i < k; ++i) r.rowLabels.push_back(fmt(la0 + (k - 1 - i + 0.5) * (la1 - la0) / k));
    for (int j = 0; j < k; ++j) r.categories.push_back(fmt(lo0 + (j + 0.5) * (lo1 - lo0) / k));
    r.rowsUsed = std::uint64_t(used);
    addNumber(r, "densest_cell_value", best);
    addNote(r, "A 12 x 12 grid over the points' extent (north at the top); no map tiles are loaded (offline).");
    r.summary = "The densest cell is around " + bestCell + " (" + fmt(best) + (call.measure.empty() ? " rows" : " average " + call.measure) + ").";
    return r;
}

Result<Insight> textTerms(Ctx& c, const Call& call, Insight r) {
    static const char* const stop =
        "'the','and','for','with','that','this','from','have','has','was','were','are','not','but','you','your','our','their','they','them','his','her','its','into','out','about','when','what',"
        "'which','who','will','would','can','could','been','there','here','than','then','also','just','very','all','any','some','more','most','only','other','such','after','before','over',"
        "'under','again','once','please','thank','thanks','hello','regards','kind','good','morning','did','does','doing','because','while','where','how','why','had','she','him','one','two'";
    const std::string col = call.column;
    r.columns = {col};
    r.title = "Most frequent words in " + col + (call.group.empty() ? "" : " by " + call.group);
    const std::string src = sampled(c.rel, c.rows, 200000);
    const std::string tokens = "SELECT " + (call.group.empty() ? std::string("'all'") : str(call.group)) + " AS g, w FROM (SELECT " + (call.group.empty() ? std::string() : q(call.group) + ", ") +
                               "unnest(regexp_split_to_array(lower(" + q(col) + "), '[^\\p{L}\\p{N}]+')) AS w FROM " + src + " WHERE " + q(col) +
                               " IS NOT NULL) WHERE length(w) >= 3 AND NOT regexp_matches(w, '^[0-9]+$') AND w NOT IN (" + stop + ")";
    EDA_ASSIGN_OR_RETURN(auto top, rowsOf(c, "SELECT w, CAST(count(*) AS DOUBLE) FROM (" + tokens + ") GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT 15", 1));
    if (top.empty()) return Status(ErrorCode::InvalidArgument, col + " has no words of three letters or more");
    r.chart = "column";
    r.xLabel = "word";
    r.yLabel = "times used";
    r.series = {"times used"};
    r.values.assign(1, {});
    std::string list;
    for (std::size_t i = 0; i < top.size(); ++i) {
        r.categories.push_back(top[i].k[0]);
        r.values[0].push_back(top[i].v[0]);
        addNumber(r, "count_" + top[i].k[0], top[i].v[0]);
        if (i < 5) list += (i ? ", " : "") + top[i].k[0] + " (" + fmt(top[i].v[0]) + ")";
    }
    if (!call.group.empty()) {
        EDA_ASSIGN_OR_RETURN(auto per, rowsOf(c, "SELECT g, w, CAST(n AS DOUBLE) FROM (SELECT g, w, count(*) AS n, row_number() OVER (PARTITION BY g ORDER BY count(*) DESC, w) AS k FROM (" + tokens +
                                                  ") WHERE g IS NOT NULL GROUP BY 1, 2) WHERE k <= 3 AND g IN (SELECT g FROM (" + tokens +
                                                  ") WHERE g IS NOT NULL GROUP BY g ORDER BY count(*) DESC, g LIMIT 4) ORDER BY g, n DESC",
                                              2));
        std::map<std::string, std::string> words;
        for (const auto& row : per) words[row.k[0]] += (words[row.k[0]].empty() ? "" : ", ") + row.k[1];
        for (const auto& [g, w] : words) addNote(r, call.group + " = " + g + ": " + w);
        r.columns.push_back(call.group);
    }
    if (c.rows > 200000) r.approx = true, addNote(r, "Counted in a random sample of 200,000 rows (seed 42).");
    r.action = "text.health";
    addNote(r, "Common words (the, and, please...) are left out. Discover > Text health checks the texts themselves; Text groups finds topics by meaning.");
    r.summary = "The most frequent words in " + col + ": " + list + ".";
    return r;
}

}  // namespace

Result<Insight> run(data::Connection& conn, const data::DatasetInfo& ds, const RoleCard& card, const Call& call, const std::string& id, const data::ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(validate(call, card, ds));
    Ctx c{conn, ds, card, exec, ds.relation, ds.rowCount};
    if (c.rows == 0) {
        EDA_ASSIGN_OR_RETURN(auto n, fetch(conn, "SELECT CAST(count(*) AS DOUBLE) FROM " + ds.relation, 0, exec));
        c.rows = n.empty() ? 0 : std::uint64_t(n[0].v[0]);
    }
    Insight r;
    r.id = id;
    r.tool = call.tool;
    Result<Insight> out = Status(ErrorCode::InvalidArgument, "unknown tool");
    if (call.tool == "distribution") out = distribution(c, call, r);
    else if (call.tool == "ranking") out = ranking(c, call, r);
    else if (call.tool == "compare") out = compare(c, call, r);
    else if (call.tool == "relationship") out = relationship(c, call, r);
    else if (call.tool == "correlations") out = correlations(c, call, r);
    else if (call.tool == "drivers") out = drivers(c, call, r);
    else if (call.tool == "time_trend") out = timeTrend(c, call, r);
    else if (call.tool == "lifecycle") out = lifecycle(c, call, r);
    else if (call.tool == "what_changed") out = whatChanged(c, call, r);
    else if (call.tool == "segments") out = segments(c, call, r);
    else if (call.tool == "location") out = location(c, call, r);
    else if (call.tool == "text_terms") out = textTerms(c, call, r);
    if (out) {
        out->id = id;
        for (auto& n : out->numbers)
            if (n.unit == "money" || n.unit == "share") n.unit.clear();
        addNote(*out, "Based on " + fmt(double(out->rowsUsed)) + " rows" + (out->approx ? "; numbers marked ≈ are approximate as noted." : "."));
    }
    return out;
}

// ---- without a model ----

std::vector<Call> autoInsights(const RoleCard& card, std::size_t max) {
    std::vector<Call> out;
    const auto push = [&](Call c) {
        if (out.size() < max && std::find(out.begin(), out.end(), c) == out.end()) out.push_back(std::move(c));
    };
    std::vector<std::string> measures = card.of(Role::Measure);
    const std::vector<std::string> outcomes = card.of(Role::Outcome), times = card.of(Role::Time), groups = card.of(Role::Group), conditions = card.of(Role::Condition),
                                   entities = card.of(Role::Entity), texts = card.of(Role::Text);
    for (const auto& c : card.of(Role::Rate)) measures.push_back(c);
    const std::string outcome = outcomes.empty() ? "" : outcomes.front();
    const RoleColumn* oc = outcome.empty() ? nullptr : card.find(outcome);
    if (oc) push({.tool = "drivers", .outcome = outcome});
    if (!conditions.empty() && (!measures.empty() || oc)) {
        Call k{.tool = "compare", .group = conditions.front()};
        if (oc && oc->outcome == OutcomeKind::Binary) k.outcome = outcome;
        else k.measure = oc && oc->outcome == OutcomeKind::Numeric ? outcome : measures.front();
        push(k);
    }
    if (oc && oc->outcome == OutcomeKind::Binary) {  // a duration with a binary outcome: time to event
        for (const auto& m : measures) {
            const auto* rc = card.find(m);
            if (rc && (rc->unit == "days" || rc->unit == "months" || rc->unit == "h" || rc->unit == "years") && rc->label != "age") {
                push({.tool = "lifecycle", .outcome = outcome, .column = m});
                break;
            }
        }
        if (!entities.empty() && !times.empty()) push({.tool = "lifecycle", .outcome = outcome, .time = times.front(), .entity = entities.front()});
    }
    for (std::size_t i = 0; i < measures.size() && i < 2; ++i) push({.tool = "distribution", .measure = measures[i]});
    if (!times.empty()) push({.tool = "time_trend", .measure = measures.empty() ? "" : measures.front(), .time = times.front()});
    if (!groups.empty()) push({.tool = "ranking", .measure = measures.empty() ? "" : measures.front(), .group = groups.front()});
    if (measures.size() >= 3) push({.tool = "correlations"});
    if (!texts.empty()) push({.tool = "text_terms", .column = texts.front()});
    return out;
}

namespace {
// Question words that never name a column.
bool stopWord(const std::string& w) {
    static const std::set<std::string> s = {"what", "which", "who", "how", "when", "why", "where", "does", "do", "did", "is", "are", "the", "a", "an", "of", "in", "on", "by",
                                            "for", "to", "and", "or", "with", "most", "more", "top", "best", "affect", "affects", "drive", "drives", "between", "two", "my",
                                            "our", "there", "any", "than", "group", "groups", "per", "each", "happen", "happens", "show", "me", "it", "be", "change", "changed",
                                            "distributed", "distribution", "compare", "improved", "spikes", "spike", "much", "many", "data", "have", "has", "over", "time", "vs"};
    return s.count(w) > 0;
}
// The labels a word stands for (the vocabulary packs: "sales" and "revenue" are both money).
std::set<std::string> labelsOf(const std::string& w) {
    std::set<std::string> out;
    for (const auto& p : vocabularies())
        for (const auto& vw : p.words)
            if (w == vw.word) out.insert(vw.label);
    return out;
}
// A light stem: plural and verb endings ("machines" -> "machine", "failed" -> "fail").
std::string stem(const std::string& w) {
    for (const char* suf : {"ing", "ed", "es", "s"}) {
        const std::string s = suf;
        if (w.size() > s.size() + 3 && w.compare(w.size() - s.size(), s.size(), s) == 0) return w.substr(0, w.size() - s.size());
    }
    return w;
}
// A few everyday words for what columns are usually named (domain-free): "error" -> fail..., "slow" -> latency.
std::string synonym(const std::string& w) {
    static const std::map<std::string, std::string> s{{"error", "fail"}, {"errors", "fail"}, {"failure", "fail"}, {"failures", "fail"},
                                                      {"slow", "latency"}, {"slower", "latency"}, {"slowest", "latency"}, {"fast", "latency"},
                                                      {"faster", "latency"}, {"fastest", "latency"}, {"speed", "latency"}};
    const auto it = s.find(w);
    return it == s.end() ? w : it->second;
}
}  // namespace

std::vector<std::pair<std::string, double>> matchColumns(const std::string& question, const RoleCard& card) {
    std::vector<std::string> qw;
    for (const auto& w : wordsOf(question))
        if (!stopWord(w)) qw.push_back(synonym(w));
    std::vector<std::pair<std::string, double>> out;
    for (const auto& c : card.columns) {
        if (c.role == Role::Ignore) continue;
        const auto cw = wordsOf(c.name);
        double score = 0;
        for (const auto& w : qw) {
            double best = 0;
            for (const auto& x : cw) {
                if (x == w) best = std::max(best, 1.0);
                else if (stem(x) == stem(w) && stem(w).size() >= 3) best = std::max(best, 0.9);
                else if (x.size() >= 4 && w.size() >= 4 && (x.rfind(w, 0) == 0 || w.rfind(x, 0) == 0)) best = std::max(best, 0.7);
            }
            if (best == 0 && !c.label.empty()) {
                const auto l = labelsOf(w);
                if (l.count(c.label) || w == c.label) best = 0.8;
            }
            score += best;
        }
        if (score > 0) out.push_back({c.name, score + 0.1 * score / double(std::max<std::size_t>(1, cw.size()))});  // ties: the shorter name
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    return out;
}

Plan rulePlan(const std::string& question, const RoleCard& card) {
    Plan p;
    const std::string ql = " " + lower(question) + " ";
    const auto words = wordsOf(question);
    const auto any = [&](std::initializer_list<const char*> keys) {
        for (const char* k : keys)
            if (ql.find(k) != std::string::npos) return true;
        return false;
    };
    const auto matches = matchColumns(question, card);
    const auto roleOf = [&](const std::string& col) { return card.find(col) ? card.find(col)->role : Role::Ignore; };
    const auto first = [&](std::initializer_list<Role> roles, const std::string& except = {}) -> std::string {
        for (const auto& [col, s] : matches)
            for (Role r : roles)
                if (roleOf(col) == r && col != except) return col;
        return {};
    };
    const auto firstOfCard = [&](Role r) {
        const auto v = card.of(r);
        return v.empty() ? std::string() : v.front();
    };
    const auto isNum = [&](Role r) { return r == Role::Measure || r == Role::Rate || r == Role::Count; };
    // vague words that fit several numeric columns when no numeric column is named: ask instead of guessing
    for (const char* vague : {"performance", "results", "result", "quality", "success", "value", "level", "size", "activity", "outcome"}) {
        if (std::find(words.begin(), words.end(), vague) == words.end()) continue;
        bool named = false;
        for (const auto& [col, s] : matches) named |= isNum(roleOf(col)) || roleOf(col) == Role::Outcome;
        if (named) break;
        std::vector<std::string> cands;
        for (const auto& c : card.columns)
            if ((isNum(c.role) || c.role == Role::Outcome) && cands.size() < 4) cands.push_back(c.name);
        if (cands.size() >= 2) {
            p.clarify = std::string("By '") + vague + "' do you mean " + cands[0] + " or " + cands[1] + (cands.size() > 2 ? " (or another column)" : "") + "?";
            p.choices = cands;
            p.reason = "the word '" + std::string(vague) + "' fits more than one column";
            return p;
        }
    }
    // words that ask how two named columns relate: both are meant, so a tie is no reason to ask
    const bool relation = any({"affect", "effect", "impact", "relationship", "correlat", "depend", "associated", " link", "go with", "goes with", "related", " relate"});
    // two numeric columns that match the same words equally well: ask
    if (matches.size() >= 2 && std::abs(matches[0].second - matches[1].second) < 1e-9 && isNum(roleOf(matches[0].first)) && isNum(roleOf(matches[1].first)) &&
        !any({" and ", " vs", "versus", "between"}) && !relation) {
        p.clarify = "Do you mean " + matches[0].first + " or " + matches[1].first + "?";
        p.choices = {matches[0].first, matches[1].first};
        p.reason = "two columns match the question equally well";
        return p;
    }
    const std::string measure = first({Role::Measure, Role::Rate, Role::Count});
    const std::string outcome = first({Role::Outcome});
    const std::string group = first({Role::Group, Role::Condition, Role::Entity});
    const std::string condition = first({Role::Condition});
    const std::string time = first({Role::Time}).empty() ? firstOfCard(Role::Time) : first({Role::Time});
    const std::string text = first({Role::Text}).empty() ? firstOfCard(Role::Text) : first({Role::Text});
    const std::string target = !outcome.empty() ? outcome : measure;
    std::size_t usable = 0;  // matched columns a relationship can use
    for (const auto& [col, s] : matches) usable += roleOf(col) != Role::Time && roleOf(col) != Role::Record && roleOf(col) != Role::Text;
    // the categorical column a comparison splits by: a matched group, condition or another 0/1 outcome than the target
    const auto splitBy = [&]() {
        for (const auto& [col, s] : matches) {
            const Role r = roleOf(col);
            if (col != target && (r == Role::Group || r == Role::Condition || (r == Role::Outcome && binaryOutcome(card, col)))) return col;
        }
        return std::string();
    };
    const auto durationColumn = [&]() {
        for (const auto& [col, s] : matches)
            if (roleOf(col) == Role::Measure && card.find(col)->unit == "days") return col;
        for (const auto& m : card.of(Role::Measure))
            if (card.find(m)->unit == "days" || card.find(m)->unit == "months") return m;
        return std::string();
    };

    if (any({"cluster", "segment", "similar rows", "unusual rows", "anomal", "stand out"})) {
        p.calls.push_back({.tool = "segments"});
        p.reason = "a question about groups of similar or unusual rows";
    } else if (any({"how long", "time to ", "until ", "survival", "retention", "lifetime", "retain", "time before"}) && !(outcome.empty() && firstOfCard(Role::Outcome).empty())) {
        const std::string o = outcome.empty() ? firstOfCard(Role::Outcome) : outcome;
        Call k{.tool = "lifecycle", .group = first({Role::Group, Role::Condition}), .outcome = o};
        const std::string dur = durationColumn();
        if (!dur.empty()) k.column = dur;
        else k.time = time, k.entity = firstOfCard(Role::Entity);
        p.calls.push_back(k);
        p.reason = "a question about the time until an event";
    } else if (any({"what changed", "changed between", "change between", "before and after", "shift", "this month", "last month", "vs last", "between the two", "between batch", "batches"}) &&
               !target.empty()) {
        const std::string cond = condition.empty() ? firstOfCard(Role::Condition) : condition;
        Call k{.tool = "what_changed", .measure = target, .group = first({Role::Group}, cond)};
        if (!cond.empty() && !any({"month", "week", "year", "day", "quarter"})) k.column = cond;
        else k.time = time;
        if (k.column.empty() && k.time.empty()) k.column = cond;
        p.calls.push_back(k);
        p.reason = "a question about what changed between two periods or conditions";
    } else if (any({"when ", "over time", "trend", "spike", "peak", "season", "monthly", "daily", "weekly", "per day", "per month", "per week", "growing", " grow", "decline", "by month", "by week",
                    "by day", "each day", "each week", "each month", "per hour", "each hour", "by hour", "hourly", "change over", "over the "}) && !time.empty()) {
        p.calls.push_back({.tool = "time_trend", .measure = target, .time = time, .grain = any({"hour"}) ? "hour" : any({"daily", "per day", "by day", " day "}) ? "day" : any({"weekly", "per week", "by week"}) ? "week" : any({"monthly", "per month", "by month"}) ? "month" : ""});
        p.reason = "a question about behaviour over time";
    } else if (any({"drive", "driver", "why", "cause", "explain", "factor", "influence", "predict", "reason", "related to", "associated with", "linked to"}) && !target.empty() &&
               !(matches.size() >= 2 && any({" and ", " between "}) && !any({"why", "driver", "drive", "factor"})) &&
               !(usable >= 2 && relation && !any({"why", "driver", "drive", "factor", "explain", "predict", "cause"}))) {
        if (any({"most", " top ", "which"}) && !group.empty() && group != target) p.calls.push_back({.tool = "ranking", .measure = target, .group = group});
        p.calls.push_back({.tool = "drivers", .outcome = target});
        p.reason = "a question about what goes with an outcome";
    } else if (relation) {
        std::string x, y;
        for (const auto& [col, s] : matches) {
            const Role r = roleOf(col);
            if (r == Role::Time || r == Role::Record || r == Role::Text) continue;
            if (y.empty() && (r == Role::Outcome || col == target)) y = col;
            else if (x.empty() && col != y) x = col;
        }
        // "Does X affect Y?", "the effect of X on Y": what comes after the verb is the result, so it goes on y
        if (!x.empty() && !y.empty() && roleOf(y) != Role::Outcome && any({" affect", "effect of", "impact", "influence"})) {
            const auto at = [&](const std::string& col) {
                for (std::size_t i = 0; i < words.size(); ++i)
                    for (const auto& w : wordsOf(col))
                        if (stem(w) == stem(words[i])) return i;
                return words.size();
            };
            if (at(x) < words.size() && at(y) < at(x)) std::swap(x, y);
        }
        if (!x.empty() && !y.empty() && x != y) {
            Call k{.tool = "relationship", .x = x, .y = y};
            if (any({"controlling", "control for", "adjust", "holding", "accounting for"}))
                for (const auto& [col, s] : matches)
                    if (col != x && col != y && isNum(roleOf(col))) k.controls.push_back(col);
            p.calls.push_back(k);
            p.reason = "a question about how two columns relate";
        } else if (!target.empty()) {
            p.calls.push_back({.tool = "drivers", .outcome = target});
            p.reason = "a question about what affects an outcome";
        }
    } else if (any({"compare", "differ", "difference", "improve", "better", "worse", "versus", " vs", "higher in", "lower in", "treatment", "control", "work?", "works"}) && !target.empty()) {
        const std::string g = !condition.empty() ? condition : !group.empty() && group != target ? group : firstOfCard(Role::Condition);
        if (!g.empty()) {
            Call k{.tool = "compare", .group = g, .entity = firstOfCard(Role::Entity)};
            if (binaryOutcome(card, target)) k.outcome = target;
            else k.measure = target;
            p.calls.push_back(k);
            p.reason = "a question comparing groups";
        }
    } else if (any({"distribut", "spread", "range", "histogram", "typical", "how are", "how is", "variation", "outlier"}) && !measure.empty()) {
        p.calls.push_back({.tool = "distribution", .measure = measure, .group = first({Role::Group, Role::Condition})});
        p.reason = "a question about how values are spread";
    } else if (any({" top ", "best", "most", "highest", "largest", "biggest", "rank", "leading", "worst", "lowest", "fewest", "least"}) && !group.empty()) {
        p.calls.push_back({.tool = "ranking", .measure = target, .group = group});
        p.reason = "a question about the top groups";
    } else if (any({"where", " map", "location", "place"})) {
        p.calls.push_back({.tool = "location", .measure = measure, .column = card.of(Role::Location).size() >= 2 ? std::string() : first({Role::Group})});
        p.reason = "a question about places";
    } else if (any({"words", "terms", "topics", " say", "comments", "mention", "complain"}) && !text.empty()) {
        p.calls.push_back({.tool = "text_terms", .group = first({Role::Group}), .column = text});
        p.reason = "a question about a text column";
    }
    if (p.calls.empty()) {
        // "do customers who use X churn less?": an outcome and a named group = a comparison
        if (const std::string g = splitBy(); !target.empty() && !g.empty() && any({" less", " more", "fewer", "lower", "higher", " often"})) {
            Call k{.tool = "compare", .group = g};
            if (binaryOutcome(card, target)) k.outcome = target;
            else k.measure = target;
            p.calls.push_back(k);
            p.reason = "a question comparing groups";
            return p;
        }
        if (!target.empty() && binaryOutcome(card, target)) p.calls.push_back({.tool = "drivers", .outcome = target});
        else if (!measure.empty()) p.calls.push_back({.tool = "distribution", .measure = measure, .group = first({Role::Group, Role::Condition})});
        else p.calls = autoInsights(card, 3);
        p.reason = "no clear kind of question: the main facts of the matched columns";
    }
    // the "why" half of "which X fail most and why?"
    if (p.calls.size() == 1 && p.calls[0].tool == "ranking" && any({" why"}) && !outcome.empty()) p.calls.push_back({.tool = "drivers", .outcome = outcome});
    return p;
}

}  // namespace eda::analytics::insight
