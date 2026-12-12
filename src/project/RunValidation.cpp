#include "project/RunValidation.h"

#include <QJsonValue>

#include "data/catalog/DatasetCatalog.h"
#include "project/JsonIo.h"
#include "project/ProjectFormat.h"

namespace eda::project {

namespace fs = std::filesystem;
using analytics::validation::ColumnRule;
using analytics::validation::RuleSet;

namespace {
QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QJsonValue& v) { return v.toString().toStdString(); }

// A temporary view on a Parquet file the run wrote, with its columns (the run's own catalog names
// its views; a second catalog would reuse them).
Result<data::DatasetInfo> parquetView(data::Connection& conn, const fs::path& file, const data::ExecuteOptions& exec) {
    data::DatasetInfo info;
    info.relation = data::quoteIdentifier("eda_validation_check");
    EDA_RETURN_IF_ERROR(data::executeStatement(
        conn, "CREATE OR REPLACE TEMP VIEW " + info.relation + " AS SELECT * FROM read_parquet(" + data::sqlPath(file) + ")", exec));
    EDA_ASSIGN_OR_RETURN(std::string cols, data::queryString(conn,
                                                             "SELECT coalesce(string_agg(column_name || chr(31) || data_type, chr(30) ORDER BY column_index), '') "
                                                             "FROM duckdb_columns() WHERE table_name = 'eda_validation_check' AND database_name = 'temp'",
                                                             exec));
    for (std::size_t at = 0; at < cols.size();) {
        std::size_t end = cols.find(char(30), at);
        if (end == std::string::npos) end = cols.size();
        const std::string item = cols.substr(at, end - at);
        const std::size_t sep = item.find(char(31));
        info.columns.push_back({item.substr(0, sep), sep == std::string::npos ? std::string() : item.substr(sep + 1)});
        at = end + 1;
    }
    return info;
}
}  // namespace

QJsonObject toJson(const RuleSet& rules) {
    QJsonArray columns;
    for (const auto& r : rules.columns) {
        QJsonObject c{{"column", qs(r.column)}, {"type", qs(r.type)}, {"not_null", r.notNull}, {"unique", r.unique}};
        c.insert("min", r.min ? QJsonValue(*r.min) : QJsonValue());
        c.insert("max", r.max ? QJsonValue(*r.max) : QJsonValue());
        QJsonArray allowed;
        for (const auto& v : r.allowed) allowed.append(qs(v));
        c.insert("allowed", allowed);
        columns.append(c);
    }
    return QJsonObject{{"dataset", qs(rules.dataset)}, {"columns", columns}};
}

Result<RuleSet> ruleSetFromJson(const QJsonObject& o) {
    RuleSet rules;
    rules.dataset = ss(o.value("dataset"));
    for (const auto& v : o.value("columns").toArray()) {
        const QJsonObject c = v.toObject();
        ColumnRule r;
        r.column = ss(c.value("column"));
        r.type = ss(c.value("type"));
        r.notNull = c.value("not_null").toBool();
        r.unique = c.value("unique").toBool();
        if (c.value("min").isDouble()) r.min = c.value("min").toDouble();
        if (c.value("max").isDouble()) r.max = c.value("max").toDouble();
        for (const auto& a : c.value("allowed").toArray()) r.allowed.push_back(ss(a));
        rules.columns.push_back(std::move(r));
    }
    EDA_RETURN_IF_ERROR(analytics::validation::validateRules(rules));
    return rules;
}

QJsonArray readValidationRules(const fs::path& projectDir) {
    auto o = detail::readJsonObject(projectDir / kValidationFile);
    return o ? o->value("rule_sets").toArray() : QJsonArray{};
}

Status writeValidationRules(const fs::path& projectDir, const QJsonArray& ruleSets) {
    return detail::writeJsonAtomic(projectDir / kValidationFile, QJsonObject{{"schema_version", 1}, {"rule_sets", ruleSets}});
}

std::optional<RuleSet> ruleSetFor(const QJsonArray& ruleSets, const std::string& dataset) {
    for (const auto& v : ruleSets) {
        if (ss(v.toObject().value("dataset")) != dataset) continue;
        auto r = ruleSetFromJson(v.toObject());
        if (r) return *r;
    }
    return std::nullopt;
}

Result<RunValidation> validateRun(const std::shared_ptr<data::Database>& db, const fs::path& out, QJsonObject& run, const QJsonArray& ruleSets,
                                  const data::ExecuteOptions& exec) {
    RunValidation result;
    if (ruleSets.isEmpty()) return result;
    EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
    QJsonArray entries;
    for (const auto& v : ruleSets) {
        EDA_ASSIGN_OR_RETURN(RuleSet rules, ruleSetFromJson(v.toObject()));
        bool found = false;
        for (const auto& d : run.value("datasets").toArray()) {
            const QJsonObject ds = d.toObject();
            if (ss(ds.value("name")) != rules.dataset) continue;
            found = true;
            EDA_ASSIGN_OR_RETURN(auto info, parquetView(conn, out / ds.value("file").toString().toStdWString(), exec));
            EDA_ASSIGN_OR_RETURN(auto checked, analytics::validation::check(conn, info.relation, info.columns, rules, exec));
            ++result.checked;
            QJsonArray failures;
            for (const auto& f : checked.failures) {
                failures.append(QJsonObject{{"column", qs(f.column)}, {"check", qs(f.check)}, {"rows", double(f.rows)},
                                            {"message", qs(analytics::validation::summaryLine(f))}});
                result.lines.push_back(rules.dataset + ": " + analytics::validation::summaryLine(f));
            }
            if (!checked.passed()) ++result.failed;
            entries.append(QJsonObject{{"dataset", qs(rules.dataset)}, {"file", ds.value("file")}, {"rules", checked.rules},
                                       {"passed", checked.passed()}, {"failures", failures}});
        }
        if (!found) {
            ++result.failed;
            result.lines.push_back(rules.dataset + ": the recipe makes no dataset with this name");
            entries.append(QJsonObject{{"dataset", qs(rules.dataset)}, {"passed", false}, {"error", "the recipe makes no dataset with this name"}});
        }
    }
    run.insert("validation", entries);
    return result;
}

}  // namespace eda::project
