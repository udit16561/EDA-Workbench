#include "analytics/Validation.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "analytics/StatSql.h"

namespace eda::analytics::validation {
namespace {

using data::quoteIdentifier;
using data::quoteLiteral;
using stats::detail::fetch;

std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return s;
}
bool isFloat(const std::string& type) {
    const std::string t = upper(type);
    return t == "FLOAT" || t == "DOUBLE" || t == "REAL";
}
bool isNumber(Kind k) { return k == Kind::Integer || k == Kind::Decimal; }
// A decimal-number rule also accepts whole numbers (pandas reads whole numbers with gaps as floats).
bool typeMatches(const std::string& actual, const std::string& expected) {
    const Kind a = kindOf(actual), e = kindOf(expected);
    return a == e || (e == Kind::Decimal && a == Kind::Integer);
}
const char* pyKind(Kind k) {
    switch (k) {
    case Kind::Integer: return "integer";
    case Kind::Decimal: return "decimal";
    case Kind::Text: return "text";
    case Kind::Boolean: return "boolean";
    case Kind::Date: return "date";
    case Kind::Timestamp: return "timestamp";
    case Kind::Other: break;
    }
    return "other";
}

std::string q(const std::string& c) { return quoteIdentifier(c); }
// Missing as pandas sees it: NULL, or NaN in a floating-point column.
std::string missing(const std::string& c, const std::string& type) {
    return isFloat(type) ? "(" + q(c) + " IS NULL OR isnan(" + q(c) + "))" : "(" + q(c) + " IS NULL)";
}
std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string shortNum(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}
std::string rowsText(std::uint64_t n) {
    std::string s = std::to_string(n);
    for (int at = int(s.size()) - 3; at > 0; at -= 3) s.insert(std::size_t(at), ",");
    return s + (n == 1 ? " row" : " rows");
}
std::string rangeText(const ColumnRule& r) {
    if (r.min && r.max) return "from " + shortNum(*r.min) + " to " + shortNum(*r.max);
    return r.min ? "at least " + shortNum(*r.min) : "at most " + shortNum(*r.max);
}
std::string inList(const std::vector<std::string>& values) {
    std::string s;
    for (const auto& v : values) s += (s.empty() ? "" : ", ") + quoteLiteral(v);
    return s;
}

// The SQL condition of the failing rows of one check.
std::string failingSql(const ColumnRule& r, const std::string& type, const std::string& check, const std::string& relation) {
    const std::string c = q(r.column), notMissing = "NOT " + missing(r.column, type);
    if (check == "not_null") return missing(r.column, type);
    if (check == "range") {
        std::string out;
        if (r.min) out = "CAST(" + c + " AS DOUBLE) < " + num(*r.min);
        if (r.max) out += (out.empty() ? "" : " OR ") + std::string("CAST(") + c + " AS DOUBLE) > " + num(*r.max);
        return notMissing + " AND (" + out + ")";
    }
    if (check == "allowed") return c + " IS NOT NULL AND " + c + " NOT IN (" + inList(r.allowed) + ")";
    // unique: rows whose value occurs more than once
    return notMissing + " AND " + c + " IN (SELECT " + c + " FROM " + relation + " WHERE " + notMissing + " GROUP BY " + c +
           " HAVING count(*) > 1)";
}

std::string message(const ColumnRule& r, const std::string& check, std::uint64_t rows, const std::string& actualType) {
    if (check == "column") return "the column is missing";
    if (check == "type") return std::string("expected ") + toString(kindOf(r.type)) + " (" + r.type + "), found " + actualType;
    const bool one = rows == 1;
    if (check == "not_null") return rowsText(rows) + (one ? " has" : " have") + " no value";
    if (check == "range") return rowsText(rows) + (one ? " is" : " are") + " not " + rangeText(r);
    if (check == "unique") return rowsText(rows) + (one ? " shares its" : " share their") + " value with another row";
    return rowsText(rows) + (one ? " has" : " have") + " a value that is not allowed";
}

// Python string literal (UTF-8 kept as is).
std::string py(const std::string& s) {
    std::string out = "\"";
    for (unsigned char ch : s) {
        if (ch == '\\' || ch == '"') {
            out += '\\';
            out += char(ch);
        } else if (ch == '\n') {
            out += "\\n";
        } else if (ch == '\r') {
            out += "\\r";
        } else if (ch == '\t') {
            out += "\\t";
        } else if (ch < 0x20 || ch == 0x7f) {
            char b[8];
            std::snprintf(b, sizeof b, "\\x%02x", ch);
            out += b;
        } else {
            out += char(ch);
        }
    }
    return out + "\"";
}
// One-line comment text (no line breaks).
std::string comment(std::string s) {
    for (char& ch : s)
        if (ch == '\n' || ch == '\r') ch = ' ';
    return s;
}

const char* panderaDtype(Kind k) {
    switch (k) {
    case Kind::Integer: return "\"Int64\"";
    case Kind::Decimal: return "\"float64\"";
    case Kind::Text: return "\"string\"";
    case Kind::Boolean: return "\"boolean\"";
    case Kind::Date:
    case Kind::Timestamp: return "\"datetime64[ns]\"";
    case Kind::Other: break;
    }
    return "None";
}

}  // namespace

Kind kindOf(const std::string& duckdbType) {
    const std::string t = upper(duckdbType);
    for (const char* p : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT", "UHUGEINT"})
        if (t == p) return Kind::Integer;
    if (isFloat(t) || t.rfind("DECIMAL", 0) == 0) return Kind::Decimal;
    if (t == "VARCHAR") return Kind::Text;
    if (t == "BOOLEAN") return Kind::Boolean;
    if (t == "DATE") return Kind::Date;
    if (t == "TIMESTAMP" || t == "TIMESTAMP_S" || t == "TIMESTAMP_MS" || t == "TIMESTAMP_NS") return Kind::Timestamp;
    return Kind::Other;
}

const char* toString(Kind kind) {
    switch (kind) {
    case Kind::Integer: return "whole number";
    case Kind::Decimal: return "decimal number";
    case Kind::Text: return "text";
    case Kind::Boolean: return "true/false";
    case Kind::Date: return "date";
    case Kind::Timestamp: return "timestamp";
    case Kind::Other: break;
    }
    return "other";
}

Status validateRules(const RuleSet& rules) {
    const auto bad = [](std::string m) { return Status{ErrorCode::InvalidArgument, std::move(m)}; };
    if (rules.dataset.empty()) return bad("validation rules need a dataset name");
    std::set<std::string> seen;
    for (const auto& r : rules.columns) {
        if (r.column.empty()) return bad("a validation rule has no column");
        if (!seen.insert(r.column).second) return bad("the column " + r.column + " has two validation rules");
        const Kind k = kindOf(r.type);
        if ((r.min && !std::isfinite(*r.min)) || (r.max && !std::isfinite(*r.max)))
            return bad(r.column + ": the limits must be finite numbers");
        if ((r.min || r.max) && !isNumber(k)) return bad(r.column + ": limits need a number column");
        if (r.min && r.max && *r.min > *r.max) return bad(r.column + ": the minimum is larger than the maximum");
        if (!r.allowed.empty() && k != Kind::Text) return bad(r.column + ": allowed values need a text column");
        if (r.allowed.size() > std::size_t(kMaxAllowed)) return bad(r.column + ": more than " + std::to_string(kMaxAllowed) + " allowed values");
    }
    return Status::ok();
}

Result<CheckResult> check(data::Connection& conn, const std::string& relation, const std::vector<data::ColumnInfo>& columns,
                          const RuleSet& rules, const data::ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(validateRules(rules));
    std::map<std::string, std::string> types;
    for (const auto& c : columns) types[c.name] = c.type;

    struct Pending {
        const ColumnRule* rule;
        std::string check, type;
    };
    std::vector<Pending> pending;
    std::string select = "SELECT CAST(count(*) AS DOUBLE)";
    CheckResult result;
    std::vector<Failure> early;  // column and type failures (rows filled in below)
    for (const auto& r : rules.columns) {
        ++result.rules;  // the column and its type
        const auto t = types.find(r.column);
        if (t == types.end()) {
            early.push_back({r.column, "column", 0, message(r, "column", 0, ""), {}});
            continue;
        }
        if (!typeMatches(t->second, r.type)) {
            early.push_back({r.column, "type", 0, message(r, "type", 0, t->second), {}});
            continue;
        }
        const auto add = [&](const char* check) {
            ++result.rules;
            pending.push_back({&r, check, t->second});
            select += ", CAST(count_if(" + failingSql(r, t->second, check, relation) + ") AS DOUBLE)";
        };
        if (r.notNull) add("not_null");
        if (r.min || r.max) add("range");
        if (r.unique) add("unique");
        if (!r.allowed.empty()) add("allowed");
    }
    EDA_ASSIGN_OR_RETURN(auto counts, fetch(conn, select + " FROM " + relation, 0, exec));
    if (counts.empty() || counts[0].v.size() != pending.size() + 1) return Status{ErrorCode::Internal, "the validation query returned no row"};
    result.rows = std::uint64_t(counts[0].v[0]);
    for (auto& f : early) f.rows = result.rows;

    std::vector<Failure> found;
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const double n = counts[0].v[i + 1];
        if (!(n > 0)) continue;
        const Pending& p = pending[i];
        Failure f{p.rule->column, p.check, std::uint64_t(n), message(*p.rule, p.check, std::uint64_t(n), p.type), {}};
        if (p.check != "not_null") {
            EDA_ASSIGN_OR_RETURN(auto ex, fetch(conn,
                                                "SELECT DISTINCT CAST(" + q(p.rule->column) + " AS VARCHAR) FROM " + relation + " WHERE " +
                                                    failingSql(*p.rule, p.type, p.check, relation) + " ORDER BY 1 LIMIT " +
                                                    std::to_string(kExamples),
                                                1, exec));
            for (const auto& e : ex) f.examples.push_back(e.k[0]);
        }
        found.push_back(std::move(f));
    }
    // rule order: column by column, as in the rule set
    for (const auto& r : rules.columns) {
        for (auto& f : early)
            if (f.column == r.column) result.failures.push_back(f);
        for (auto& f : found)
            if (f.column == r.column) result.failures.push_back(f);
    }
    return result;
}

Result<RuleSet> suggest(data::Connection& conn, const data::DatasetInfo& info, const SuggestHints& hints, const data::ExecuteOptions& exec) {
    RuleSet rules;
    rules.dataset = info.name;
    if (info.columns.empty()) return rules;
    std::string select = "SELECT CAST(count(*) AS DOUBLE)";
    for (const auto& c : info.columns) select += ", CAST(count_if(" + missing(c.name, c.type) + ") AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto counts, fetch(conn, select + " FROM " + info.relation, 0, exec));
    if (counts.empty()) return Status{ErrorCode::Internal, "the profile query returned no row"};
    const double rows = counts[0].v[0];
    for (std::size_t i = 0; i < info.columns.size(); ++i) {
        const auto& c = info.columns[i];
        ColumnRule r;
        r.column = c.name;
        r.type = c.type;
        const double missingRows = counts[0].v[i + 1];
        r.notNull = rows > 0 && missingRows == 0;
        const Kind k = kindOf(c.type);
        if (const auto l = hints.limits.find(c.name); l != hints.limits.end() && isNumber(k)) {
            if (std::isfinite(l->second.first)) r.min = l->second.first;
            if (std::isfinite(l->second.second)) r.max = l->second.second;
            if (r.min && r.max && *r.min > *r.max) r.min.reset(), r.max.reset();
        }
        if (hints.ids.count(c.name) && rows - missingRows > 0) {
            EDA_ASSIGN_OR_RETURN(auto d, fetch(conn,
                                               "SELECT CAST(count(DISTINCT " + q(c.name) + ") AS DOUBLE) FROM " + info.relation + " WHERE NOT " +
                                                   missing(c.name, c.type),
                                               0, exec));
            r.unique = !d.empty() && d[0].v[0] == rows - missingRows;
        }
        if (hints.categories.count(c.name) && k == Kind::Text) {
            EDA_ASSIGN_OR_RETURN(auto v, fetch(conn,
                                               "SELECT DISTINCT " + q(c.name) + " FROM " + info.relation + " WHERE " + q(c.name) +
                                                   " IS NOT NULL ORDER BY 1 LIMIT " + std::to_string(kSuggestAllowedMax + 1),
                                               1, exec));
            if (!v.empty() && v.size() <= std::size_t(kSuggestAllowedMax))
                for (const auto& e : v) r.allowed.push_back(e.k[0]);
        }
        rules.columns.push_back(std::move(r));
    }
    return rules;
}

std::string panderaSchema(const RuleSet& rules, const std::string& appVersion) {
    std::string s;
    s += "# Validation rules of the dataset \"" + comment(rules.dataset) + "\", made by EDA Workbench " + comment(appVersion) + ".\n";
    s += "# A pandera (MIT) schema: SCHEMA.validate(df, lazy=True) raises SchemaErrors listing every failure,\n";
    s += "# or run check.py next to this file. Missing values: NaN, None and NA. Limits include the end points.\n";
    s += "import pandera.pandas as pa\n\n";
    s += "SCHEMA = pa.DataFrameSchema(\n    {\n";
    for (const auto& r : rules.columns) {
        const Kind k = kindOf(r.type);
        s += "        # " + comment(r.column) + ": " + toString(k) + " (" + comment(r.type) + ")\n";
        s += "        " + py(r.column) + ": pa.Column(\n";
        s += std::string("            ") + panderaDtype(k) + ",\n";
        s += std::string("            nullable=") + (r.notNull ? "False" : "True") + ",\n";
        s += "            coerce=True,\n";
        s += "            checks=[\n";
        if (r.min || r.max) {
            std::string cond;
            if (r.min) cond = "(s >= " + num(*r.min) + ")";
            if (r.max) cond += (cond.empty() ? "" : " & ") + std::string("(s <= ") + num(*r.max) + ")";
            s += "                pa.Check(lambda s: " + cond + ", name=\"range\"),  # " + rangeText(r) + "\n";
        }
        // no error= text: pandera would report it in place of the check's name
        if (r.unique) s += "                pa.Check(lambda s: ~s.duplicated(keep=False), name=\"unique\"),  # no repeated values\n";
        if (!r.allowed.empty()) {
            std::string list;
            for (const auto& v : r.allowed) list += (list.empty() ? "" : ", ") + py(v);
            s += "                pa.Check(lambda s: s.isin([" + list + "]), name=\"allowed\"),\n";
        }
        s += "            ],\n        ),\n";
    }
    s += "    },\n    name=" + py(rules.dataset) + ",\n)\n\n";
    s += "# The type family of each column, checked by check.py before pandera converts the column\n";
    s += "# (integer also accepts floats without a fraction, decimal also integers).\nKINDS = {\n";
    for (const auto& r : rules.columns) s += "    " + py(r.column) + ": \"" + pyKind(kindOf(r.type)) + "\",\n";
    s += "}\n";
    return s;
}

std::string checkScript(const RuleSet& rules) {
    std::string s = "\"\"\"Checks a data file with the validation rules of the dataset " + py(rules.dataset) + " (schema.py).\n";
    s += R"PY(
    python check.py <file.parquet or file.csv> [--json result.json]

Exit code 0: every rule passes; 1: a rule failed; 2: the file could not be read.
Needs pandas, pyarrow (for Parquet) and pandera:  pip install pandas pyarrow pandera
Made by EDA Workbench; the app's own check (Data > Validation rules) gives the same failures.
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import pandas as pd  # noqa: E402
from pandera.errors import SchemaErrors  # noqa: E402

from pandas.api import types as pt  # noqa: E402

from schema import KINDS, SCHEMA  # noqa: E402

ORDER = ["column", "type", "not_null", "range", "unique", "allowed"]


def check_name(check):
    check = str(check)
    if check.startswith(("coerce_dtype", "dtype")):
        return "type"
    return {"column_in_dataframe": "column", "not_nullable": "not_null"}.get(check, check)


def kind_matches(s, kind):
    if kind == "integer":
        return pt.is_integer_dtype(s) and not pt.is_bool_dtype(s) or pt.is_float_dtype(s) and bool((s.dropna() % 1 == 0).all())
    if kind == "decimal":
        return pt.is_numeric_dtype(s) and not pt.is_bool_dtype(s)
    if kind == "text":
        return pt.is_string_dtype(s) or pt.is_object_dtype(s)
    if kind == "boolean":
        return pt.is_bool_dtype(s)
    if kind in ("date", "timestamp"):
        return pt.is_datetime64_any_dtype(s) or pt.is_object_dtype(s) or pt.is_string_dtype(s)
    return True


def read(path):
    if path.lower().endswith(".parquet"):
        return pd.read_parquet(path)
    if path.lower().endswith(".csv"):
        return pd.read_csv(path)
    raise ValueError("expected a .parquet or .csv file")


def failures(df):
    found = {(c, "type"): set() for c, kind in KINDS.items() if c in df.columns and not kind_matches(df[c], kind)}
    try:
        SCHEMA.validate(df, lazy=True)
    except SchemaErrors as e:
        for case in e.failure_cases.to_dict("records"):
            check = check_name(case["check"])
            column = str(case["failure_case"]) if check == "column" else str(case["column"])
            rows = found.setdefault((column, check), set())
            if pd.notna(case["index"]):
                rows.add(case["index"])
    # a column that is missing or has another type is reported once, like in the app
    whole = {column for column, check in found if check in ("column", "type")}
    out = []
    for column in SCHEMA.columns:
        for check in ORDER:
            if (column, check) not in found or (column in whole and check not in ("column", "type")):
                continue
            rows = len(df) if check in ("column", "type") else len(found[(column, check)])
            out.append({"column": column, "check": check, "rows": rows})
    return out


def main():
    parser = argparse.ArgumentParser(description="Checks a data file with the validation rules in schema.py.")
    parser.add_argument("file")
    parser.add_argument("--json", help="also write the result to this JSON file")
    args = parser.parse_args()
    try:
        df = read(args.file)
    except Exception as e:  # noqa: BLE001
        print(f"{args.file}: {e}", file=sys.stderr)
        return 2
    result = failures(df)
    for f in result:
        print(f"{f['column']}: {f['check']}: {f['rows']} rows")
    print("All rules pass." if not result else f"{len(result)} rule(s) failed.")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as out:
            json.dump({"passed": not result, "rows": len(df), "failures": result}, out, indent=1)
    return 1 if result else 0


if __name__ == "__main__":
    sys.exit(main())
)PY";
    return s;
}

std::string summaryLine(const Failure& f) {
    std::string s = f.column + ": " + f.message;
    if (!f.examples.empty()) {
        s += " (e.g. ";
        for (std::size_t i = 0; i < f.examples.size(); ++i) s += (i ? ", " : "") + f.examples[i];
        s += ")";
    }
    return s;
}

}  // namespace eda::analytics::validation
