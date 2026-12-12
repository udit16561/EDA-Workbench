#include "data/transform/Splits.h"

#include "core/SafeText.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {
namespace {

const ColumnInfo* findColumn(const DatasetInfo& base, const std::string& name) {
    for (const auto& c : base.columns) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

bool isTimeType(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "splits: " + msg}; }

std::string q(const std::string& s) { return quoteIdentifier(s); }

// The order key of a row (prefix "b." for the labelled rows).
std::string keySql(const SplitSpec& spec, const DatasetInfo& base, const std::string& prefix) {
    const std::string seed = "CAST(" + std::to_string(spec.seed) + " AS BIGINT)";
    if (spec.method == SplitMethod::Chronological) return prefix + q(spec.time);
    std::string h = "hash(" + seed;
    for (const auto& c : base.columns) h += ", " + prefix + q(c.name);
    return h + ")";
}

// Cut points: the largest key of the rows that still belong to train (ta) and to train or validation (tb).
std::string cutColumns(const SplitSpec& spec) {
    const std::string a = std::to_string(spec.trainPercent), b = std::to_string(spec.trainPercent + spec.validationPercent);
    return "max(k) FILTER (WHERE (rn - 1) * 100 < n * " + a + ") AS ta, max(k) FILTER (WHERE (rn - 1) * 100 < n * " + b + ") AS tb";
}

}  // namespace

std::string toString(SplitMethod m) {
    switch (m) {
        case SplitMethod::Random: return "random";
        case SplitMethod::Stratified: return "stratified";
        case SplitMethod::Chronological: return "chronological";
        case SplitMethod::Group: return "group";
    }
    return "random";
}

Result<SplitMethod> splitMethodFrom(const std::string& name) {
    for (SplitMethod m : {SplitMethod::Random, SplitMethod::Stratified, SplitMethod::Chronological, SplitMethod::Group})
        if (toString(m) == name) return m;
    return bad("unknown method '" + name + "'");
}

Status validateSplitSpec(const SplitSpec& spec, const DatasetInfo& base) {
    for (int p : {spec.trainPercent, spec.validationPercent, spec.testPercent})
        if (p < 0 || p > 100) return bad("a share must be between 0 and 100 %");
    if (spec.trainPercent + spec.validationPercent + spec.testPercent != 100) return bad("the three shares must add up to 100 %");
    if (spec.trainPercent == 0) return bad("train needs a share");
    if (spec.validationPercent + spec.testPercent == 0) return bad("validation or test needs a share");
    if (spec.seed < 0 || spec.seed > kMaxSplitSeed) return bad("the seed must be between 0 and " + std::to_string(kMaxSplitSeed));
    if (spec.column.empty()) return bad("name the new column");
    if (findColumn(base, spec.column)) return bad("the dataset already has a column '" + spec.column + "'; choose another name");
    for (const std::string* c : {&spec.target, &spec.time, &spec.group})
        if (!c->empty() && !findColumn(base, *c)) return bad("the dataset has no column '" + *c + "'");
    if (!spec.time.empty() && !isTimeType(findColumn(base, spec.time)->type))
        return bad("'" + spec.time + "' is " + findColumn(base, spec.time)->type + ", not a timestamp or date");
    switch (spec.method) {
        case SplitMethod::Stratified:
            if (spec.target.empty()) return bad("a stratified split needs the target column");
            break;
        case SplitMethod::Chronological:
            if (spec.time.empty()) return bad("a chronological split needs a time column");
            break;
        case SplitMethod::Group:
            if (spec.group.empty()) return bad("a group split needs a group column");
            break;
        case SplitMethod::Random: break;
    }
    if (base.columns.empty()) return bad("the dataset has no columns");
    return Status::ok();
}

Result<std::string> splitSelectSql(const SplitSpec& spec, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateSplitSpec(spec, base));
    const std::string a = std::to_string(spec.trainPercent), b = std::to_string(spec.trainPercent + spec.validationPercent);
    const std::string label = [&] {
        if (spec.method == SplitMethod::Group)
            return "CASE WHEN (2 * c.p + c.r) * 100 < c.n * " + std::to_string(2 * spec.trainPercent) + " THEN 'train' WHEN (2 * c.p + c.r) * 100 < c.n * " +
                   std::to_string(2 * (spec.trainPercent + spec.validationPercent)) + " THEN 'validation' ELSE 'test' END";
        const std::string k = keySql(spec, base, "b.");
        return "CASE WHEN " + k + " IS NULL THEN NULL WHEN " + k + " <= c.ta THEN 'train' WHEN " + k + " <= c.tb THEN 'validation' ELSE 'test' END";
    }();
    const std::string select = "SELECT b.*, " + label + " AS " + q(spec.column) + " FROM " + base.relation + " b";

    switch (spec.method) {
        case SplitMethod::Random:
        case SplitMethod::Chronological:
            return "WITH c AS (SELECT " + cutColumns(spec) + " FROM (SELECT k, row_number() OVER (ORDER BY k) AS rn, count(*) OVER () AS n FROM (SELECT " +
                   keySql(spec, base, "") + " AS k FROM " + base.relation + ") WHERE k IS NOT NULL)) " + select + ", c";
        case SplitMethod::Stratified:
            return "WITH c AS (SELECT s, " + cutColumns(spec) +
                   " FROM (SELECT s, k, row_number() OVER (PARTITION BY s ORDER BY k) AS rn, count(*) OVER (PARTITION BY s) AS n FROM (SELECT " +
                   q(spec.target) + " AS s, " + keySql(spec, base, "") + " AS k FROM " + base.relation + ")) GROUP BY s) " + select +
                   " LEFT JOIN c ON b." + q(spec.target) + " IS NOT DISTINCT FROM c.s";
        case SplitMethod::Group: {
            // groups in seeded hash order; p = rows of the groups before this one, r = its rows
            const std::string g = q(spec.group);
            return "WITH c AS (SELECT g, r, sum(r) OVER (ORDER BY gk, g ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW) - r AS p, sum(r) OVER () AS n "
                   "FROM (SELECT " + g + " AS g, hash(CAST(" + std::to_string(spec.seed) + " AS BIGINT), " + g + ") AS gk, count(*) AS r FROM " +
                   base.relation + " GROUP BY " + g + ")) " + select + " LEFT JOIN c ON b." + g + " IS NOT DISTINCT FROM c.g";
        }
    }
    return bad("unknown method");
}

std::string splitCopySql(const std::string& column, const DatasetInfo& made, const std::string& split, const std::filesystem::path& file) {
    const bool csv = file.extension() == ".csv";
    std::string cols;
    for (const auto& c : made.columns) {
        if (c.name == column) continue;
        cols += (cols.empty() ? "" : ", ") + (csv && c.type == "VARCHAR" ? csvTextSql(q(c.name)) + " AS " + q(c.name) : q(c.name));
    }
    return "COPY (SELECT " + cols + " FROM " + made.relation + " WHERE " + q(column) + " = " + quoteLiteral(split) + ") TO " + sqlPath(file) +
           (csv ? " (FORMAT CSV, HEADER)" : " (FORMAT PARQUET)");
}

}  // namespace eda::data::transform
