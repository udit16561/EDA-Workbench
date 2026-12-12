#include "data/duckdb/SqlGate.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <variant>

namespace eda::data {

namespace {

// ---- a minimal JSON reader for json_serialize_sql output (objects, arrays, strings, scalars)
struct JValue;
using JObject = std::vector<std::pair<std::string, std::shared_ptr<JValue>>>;
using JArray = std::vector<std::shared_ptr<JValue>>;
struct JValue {
    std::variant<std::monostate, bool, double, std::string, JObject, JArray> v;
    const std::string* str() const { return std::get_if<std::string>(&v); }
    const JObject* obj() const { return std::get_if<JObject>(&v); }
    const JArray* arr() const { return std::get_if<JArray>(&v); }
    const JValue* get(const std::string& key) const {
        if (const JObject* o = obj())
            for (const auto& [k, val] : *o)
                if (k == key) return val.get();
        return nullptr;
    }
};

class JsonReader {
public:
    explicit JsonReader(const std::string& s) : s_(s) {}
    std::shared_ptr<JValue> parse() {
        auto v = value();
        ws();
        if (!v || i_ != s_.size()) return nullptr;
        return v;
    }

private:
    void ws() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
    }
    std::shared_ptr<JValue> value() {
        ws();
        if (i_ >= s_.size() || ++depth_ > 512) return nullptr;
        auto out = std::make_shared<JValue>();
        const char c = s_[i_];
        if (c == '{') {
            ++i_;
            JObject o;
            ws();
            if (i_ < s_.size() && s_[i_] == '}') {
                ++i_;
            } else {
                while (true) {
                    ws();
                    std::string key;
                    if (!string(key)) return nullptr;
                    ws();
                    if (i_ >= s_.size() || s_[i_++] != ':') return nullptr;
                    auto val = value();
                    if (!val) return nullptr;
                    o.emplace_back(std::move(key), std::move(val));
                    ws();
                    if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
                    if (i_ < s_.size() && s_[i_] == '}') { ++i_; break; }
                    return nullptr;
                }
            }
            out->v = std::move(o);
        } else if (c == '[') {
            ++i_;
            JArray a;
            ws();
            if (i_ < s_.size() && s_[i_] == ']') {
                ++i_;
            } else {
                while (true) {
                    auto val = value();
                    if (!val) return nullptr;
                    a.push_back(std::move(val));
                    ws();
                    if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
                    if (i_ < s_.size() && s_[i_] == ']') { ++i_; break; }
                    return nullptr;
                }
            }
            out->v = std::move(a);
        } else if (c == '"') {
            std::string str;
            if (!string(str)) return nullptr;
            out->v = std::move(str);
        } else if (s_.compare(i_, 4, "true") == 0) {
            i_ += 4;
            out->v = true;
        } else if (s_.compare(i_, 5, "false") == 0) {
            i_ += 5;
            out->v = false;
        } else if (s_.compare(i_, 4, "null") == 0) {
            i_ += 4;
        } else {
            const std::size_t start = i_;
            while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || std::strchr("+-.eE", s_[i_]))) ++i_;
            if (i_ == start) return nullptr;
            out->v = std::strtod(s_.c_str() + start, nullptr);
        }
        --depth_;
        return out;
    }
    bool string(std::string& out) {
        if (i_ >= s_.size() || s_[i_] != '"') return false;
        ++i_;
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= s_.size()) return false;
            const char e = s_[i_++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u':
                    if (i_ + 4 > s_.size()) return false;
                    out += '?';  // names we compare are ASCII; a non-ASCII escape can only fail the allow-list
                    i_ += 4;
                    break;
                default: out += e;
            }
        }
        return false;
    }
    const std::string& s_;
    std::size_t i_ = 0;
    int depth_ = 0;
};

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string unquote(std::string s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return lower(s);
}

struct Walk {
    std::set<std::string> ctes;          // CTE names defined anywhere in the query
    std::vector<std::string> tables;     // BASE_TABLE names (lower case)
    std::vector<std::string> problems;   // table functions, other schemas or catalogs
};

void collectCtes(const JValue& v, Walk& w) {
    if (const JObject* o = v.obj()) {
        for (const auto& [k, val] : *o) {
            if (k == "cte_map") {
                if (const JValue* map = val->get("map"); map && map->arr())
                    for (const auto& e : *map->arr())
                        if (const JValue* key = e->get("key"); key && key->str()) w.ctes.insert(lower(*key->str()));
            }
            collectCtes(*val, w);
        }
    } else if (const JArray* a = v.arr()) {
        for (const auto& e : *a) collectCtes(*e, w);
    }
}

void walk(const JValue& v, Walk& w) {
    if (const JObject* o = v.obj()) {
        const JValue* type = v.get("type");
        if (type && type->str()) {
            const std::string& t = *type->str();
            if (t == "BASE_TABLE") {
                const JValue* name = v.get("table_name");
                const JValue* schema = v.get("schema_name");
                const JValue* catalog = v.get("catalog_name");
                const std::string n = name && name->str() ? lower(*name->str()) : std::string();
                const std::string sc = schema && schema->str() ? lower(*schema->str()) : std::string();
                const std::string ca = catalog && catalog->str() ? lower(*catalog->str()) : std::string();
                if (!ca.empty()) w.problems.push_back("reads another database (" + ca + ")");
                if (!sc.empty() && sc != "main") w.problems.push_back("reads another schema (" + sc + ")");
                w.tables.push_back(n);
            } else if (t == "TABLE_FUNCTION") {
                std::string fn = "a table function";
                if (const JValue* f = v.get("function"))
                    if (const JValue* fname = f->get("function_name"); fname && fname->str()) fn = *fname->str() + "()";
                w.problems.push_back("calls " + fn + ", which can read files or system data");
            }
        }
        for (const auto& [k, val] : *o) walk(*val, w);
    } else if (const JArray* a = v.arr()) {
        for (const auto& e : *a) walk(*e, w);
    }
}

// Scalar functions that reach outside the datasets.
bool deniedFunction(const std::string& name) {
    static const std::set<std::string> denied = {"getenv", "current_setting", "read_text", "read_blob", "glob", "sniff_csv",
                                                 "duckdb_settings", "duckdb_extensions", "duckdb_secrets", "load", "install"};
    return denied.count(lower(name)) > 0;
}

void functions(const JValue& v, std::vector<std::string>& out) {
    if (const JObject* o = v.obj()) {
        if (const JValue* cls = v.get("class"); cls && cls->str() && *cls->str() == "FUNCTION") {
            if (const JValue* fn = v.get("function_name"); fn && fn->str() && deniedFunction(*fn->str())) out.push_back(*fn->str());
        }
        for (const auto& [k, val] : *o) functions(*val, out);
    } else if (const JArray* a = v.arr()) {
        for (const auto& e : *a) functions(*e, out);
    }
}

// The first reason why "(text)" might not stay one closed pair of parentheses, or "".
std::string unclosedReason(const std::string& text) {
    int depth = 0;
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i], next = i + 1 < text.size() ? text[i + 1] : '\0';
        if (c == '\0') return "it contains a NUL character";
        if (c == '\'' || c == '"') {
            if (c == '\'' && i > 0 && (text[i - 1] == 'e' || text[i - 1] == 'E') && (i == 1 || !word(text[i - 2])))
                return "texts written as E'...' are not allowed";
            // a doubled quote closes and opens again, which is the same here
            const std::size_t end = text.find(c, i + 1);
            if (end == std::string::npos) return "a quote is not closed";
            i = end;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            if (--depth < 0) return "a parenthesis is closed that was not opened";
        } else if (c == ';') {
            return "only one condition is allowed (no ;)";
        } else if ((c == '-' && next == '-') || (c == '/' && next == '*')) {
            return "comments are not allowed";
        } else if (c == '$' || c == '?') {
            return std::string("\"") + c + "\" is not allowed outside quotes";
        }
    }
    return depth ? "a parenthesis is not closed" : "";
}

struct ConditionParts {
    std::set<std::string> functions;  // lower case
    std::set<std::string> columns;    // unqualified column names, lower case
    std::string problem;
};

void conditionParts(const JValue& v, ConditionParts& out) {
    if (const JObject* o = v.obj()) {
        if (const JValue* cls = v.get("class"); cls && cls->str()) {
            const std::string& c = *cls->str();
            if (c == "SUBQUERY") out.problem = "a query inside the condition is not allowed";
            if (c == "STAR") out.problem = "* and COLUMNS() are not allowed";
            if (c == "FUNCTION")
                if (const JValue* fn = v.get("function_name"); fn && fn->str()) out.functions.insert(lower(*fn->str()));
            if (c == "COLUMN_REF")
                if (const JValue* names = v.get("column_names"); names && names->arr() && names->arr()->size() == 1)
                    if (const std::string* n = names->arr()->front()->str()) out.columns.insert(lower(*n));
        }
        for (const auto& [k, val] : *o) conditionParts(*val, out);
    } else if (const JArray* a = v.arr()) {
        for (const auto& e : *a) conditionParts(*e, out);
    }
}

}  // namespace

Status checkRowCondition(Connection& conn, const std::string& condition, const std::string& relation, const ExecuteOptions& exec) {
    const auto bad = [](const std::string& why) { return Status(ErrorCode::InvalidArgument, why); };
    if (condition.find_first_not_of(" \t\r\n") == std::string::npos) return bad("the condition is empty");
    if (const std::string why = unclosedReason(condition); !why.empty()) return bad(why);

    // WHERE: the binder refuses unknown columns, aggregates and window functions.
    const std::string query = "SELECT 1 FROM " + relation + " WHERE (" + condition + ")";
    const GateVerdict v = checkReadOnlyQuery(conn, query, {relation});
    if (!v.allowed) return bad(v.reason);

    EDA_ASSIGN_OR_RETURN(std::string json, queryString(conn, "SELECT json_serialize_sql(" + quoteLiteral(query) + ")", exec));
    JsonReader reader(json);
    const auto root = reader.parse();
    if (!root) return bad("the condition cannot be analysed (unexpected parser output)");
    ConditionParts parts;
    conditionParts(*root, parts);
    if (!parts.problem.empty()) return bad(parts.problem);

    EDA_ASSIGN_OR_RETURN(std::string type,
                         queryString(conn, "SELECT string_agg(column_type, ', ') FROM (DESCRIBE SELECT (" + condition + ") AS v FROM " + relation + ")", exec));
    if (type != "BOOLEAN") return bad("the condition must be true or false, but its type is " + type);

    // current_date and its like can be written like a column; a real column of that name wins.
    EDA_ASSIGN_OR_RETURN(std::string own,
                         queryString(conn, "SELECT chr(31) || string_agg(lower(column_name), chr(31)) || chr(31) FROM (DESCRIBE SELECT * FROM " + relation + ")", exec));
    for (const char* name : {"current_date", "current_time", "current_timestamp", "localtime", "localtimestamp", "current_user", "current_role",
                             "current_catalog", "current_schema", "session_user", "user"}) {
        if (parts.functions.count(name) || (parts.columns.count(name) && own.find("\x1f" + std::string(name) + "\x1f") == std::string::npos))
            return bad(std::string(name) + " is not allowed: the result must depend only on the row");
    }
    std::string names;
    for (const auto& f : parts.functions) names += (names.empty() ? "" : ", ") + quoteLiteral(f);
    if (!names.empty()) {
        EDA_ASSIGN_OR_RETURN(std::string varying,
                             queryString(conn,
                                         "SELECT coalesce(min(function_name), '') FROM duckdb_functions() WHERE lower(function_name) IN (" + names +
                                             ") AND stability <> 'CONSISTENT'",
                                         exec));
        if (!varying.empty()) return bad(varying + "() is not allowed: the result must depend only on the row");
    }
    return Status::ok();
}

GateVerdict checkReadOnlyQuery(Connection& conn, const std::string& sql, const std::set<std::string>& allowedRelations) {
    GateVerdict out;
    const auto refuse = [&](std::string why) {
        out.allowed = false;
        out.reason = std::move(why);
        return out;
    };
    if (sql.find('\0') != std::string::npos) return refuse("the query contains a NUL character");

    // 1. exactly one statement
    duckdb_extracted_statements stmts = nullptr;
    const idx_t count = duckdb_extract_statements(conn.handle(), sql.c_str(), &stmts);
    struct Guard {
        duckdb_extracted_statements* s;
        ~Guard() { duckdb_destroy_extracted(s); }
    } guard{&stmts};
    if (count == 0) {
        const char* err = stmts ? duckdb_extract_statements_error(stmts) : nullptr;
        return refuse(std::string("the query does not parse") + (err ? ": " + std::string(err) : std::string()));
    }
    if (count != 1) return refuse("only one statement is allowed, found " + std::to_string(count));

    // 2. a SELECT
    duckdb_prepared_statement prepared = nullptr;
    if (duckdb_prepare_extracted_statement(conn.handle(), stmts, 0, &prepared) != DuckDBSuccess) {
        std::string err = prepared ? duckdb_prepare_error(prepared) : "";
        duckdb_destroy_prepare(&prepared);
        return refuse("the query cannot be prepared" + (err.empty() ? std::string() : ": " + err));
    }
    const duckdb_statement_type type = duckdb_prepared_statement_type(prepared);
    duckdb_destroy_prepare(&prepared);
    if (type != DUCKDB_STATEMENT_TYPE_SELECT) return refuse("only SELECT queries are allowed");

    // 3. relations: walk the parsed form
    auto json = queryString(conn, "SELECT json_serialize_sql(" + quoteLiteral(sql) + ")");
    if (!json) return refuse("the query cannot be analysed: " + json.status().message());
    JsonReader reader(*json);
    const auto root = reader.parse();
    if (!root) return refuse("the query cannot be analysed (unexpected parser output)");
    if (const JValue* err = root->get("error"); err && std::holds_alternative<bool>(err->v) && std::get<bool>(err->v)) {
        const JValue* msg = root->get("error_message");
        return refuse("the query cannot be analysed: " + (msg && msg->str() ? *msg->str() : std::string("parser error")));
    }
    Walk w;
    collectCtes(*root, w);
    walk(*root, w);
    if (!w.problems.empty()) return refuse("the query " + w.problems.front());
    std::vector<std::string> fns;
    functions(*root, fns);
    if (!fns.empty()) return refuse("the query calls " + fns.front() + "(), which reaches outside the datasets");
    std::set<std::string> allowed;
    for (const auto& r : allowedRelations) allowed.insert(unquote(r));
    for (const auto& t : w.tables) {
        if (w.ctes.count(t)) continue;
        if (!allowed.count(t)) return refuse("the query reads \"" + t + "\", which is not one of your datasets");
        if (std::find(out.relations.begin(), out.relations.end(), t) == out.relations.end()) out.relations.push_back(t);
    }
    out.allowed = true;
    return out;
}

Result<QueryResult> runGatedQuery(Connection& conn, const std::string& sql, const std::set<std::string>& allowedRelations,
                                  std::uint64_t rowLimit, const ExecuteOptions& exec) {
    const GateVerdict v = checkReadOnlyQuery(conn, sql, allowedRelations);
    if (!v.allowed) return Status(ErrorCode::InvalidArgument, "Query refused: " + v.reason);
    std::string body = sql;
    while (!body.empty() && (std::isspace(static_cast<unsigned char>(body.back())) || body.back() == ';')) body.pop_back();
    return execute(conn, "SELECT * FROM (" + body + ") LIMIT " + std::to_string(rowLimit), exec);
}

}  // namespace eda::data
