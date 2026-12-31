#include "data/transform/TextExtract.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "data/duckdb/SqlGate.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "text: " + msg}; }

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

const ColumnInfo* findColumn(const DatasetInfo& ds, const std::string& name) {
    const auto it = std::find_if(ds.columns.begin(), ds.columns.end(), [&](const ColumnInfo& c) { return c.name == name; });
    return it == ds.columns.end() ? nullptr : &*it;
}

constexpr const char* kEmail = R"([A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,})";

const TextPattern* findPattern(const std::string& id) {
    for (const auto& p : textPatterns())
        if (id == p.id) return &p;
    return nullptr;
}

// The regex, its type and how its numbers are written (thousands commas or a decimal comma).
struct Resolved {
    std::string regex, type;
    bool thousands = false;
};
Resolved resolve(const TextExtractSpec& s) {
    if (s.pattern == "own") return {s.regex, s.type, false};
    const TextPattern* p = findPattern(s.pattern);
    return {p ? p->regex : "", p ? p->type : "text", s.pattern == "money"};
}

// A user's pattern with a capturing group gives that group; otherwise the whole match.
int groupOf(const std::string& regex) {
    for (std::size_t i = 0; i < regex.size(); ++i) {
        if (regex[i] == '\\') {
            ++i;
            continue;
        }
        if (regex[i] == '(' && (i + 1 >= regex.size() || regex[i + 1] != '?')) return 1;
    }
    return 0;
}

std::string extractExpr(const TextExtractSpec& s) {
    const Resolved r = resolve(s);
    const std::string text = "CAST(" + quoteIdentifier(s.column) + " AS VARCHAR)";
    const std::string m = "nullif(regexp_extract(" + text + ", " + quoteLiteral(r.regex) + ", " + std::to_string(groupOf(r.regex)) + "), '')";
    if (r.type == "number")
        return r.thousands ? "TRY_CAST(replace(" + m + ", ',', '') AS DOUBLE)" : "TRY_CAST(replace(" + m + ", ',', '.') AS DOUBLE)";
    if (r.type == "date")  // ISO first, then day-first (QUESTIONS #96)
        return "CAST(coalesce(try_strptime(" + m + ", '%Y-%m-%d'), try_strptime(" + m + ", '%d.%m.%Y'), try_strptime(" + m + ", '%d/%m/%Y'), try_strptime(" +
               m + ", '%d-%m-%Y')) AS DATE)";
    return m;
}

std::string featureExpr(const std::string& id, const std::string& column) {
    const std::string s = "CAST(" + quoteIdentifier(column) + " AS VARCHAR)";
    if (id == "length") return "length(" + s + ")";
    if (id == "words") return "CASE WHEN " + s + " IS NULL THEN NULL WHEN trim(" + s + ") = '' THEN 0 ELSE len(string_split_regex(trim(" + s + "), '\\s+')) END";
    if (id == "digit_share")
        return "CASE WHEN length(" + s + ") > 0 THEN length(regexp_replace(" + s + ", '[^0-9]', '', 'g')) / length(" + s + ") END";
    if (id == "upper_share")
        return "CASE WHEN length(regexp_replace(" + s + ", '[^A-Za-z]', '', 'g')) > 0 THEN length(regexp_replace(" + s + ", '[^A-Z]', '', 'g')) / length(regexp_replace(" +
               s + ", '[^A-Za-z]', '', 'g')) END";
    if (id == "has_url") return "regexp_matches(" + s + ", 'https?://|www\\.')";
    if (id == "has_email") return "regexp_matches(" + s + ", " + quoteLiteral(kEmail) + ")";
    if (id == "has_phone")  // at least 9 digits, so a date (8) is no phone number
        return "CASE WHEN " + s + " IS NOT NULL THEN coalesce(length(regexp_replace(regexp_extract(" + s +
               ", '\\+?\\(?[0-9][0-9 ()-]{7,}[0-9]'), '[^0-9]', '', 'g')) >= 9, false) END";
    return "regexp_matches(" + s + ", '[0-9]')";  // has_number
}

}  // namespace

const std::vector<TextFeature>& textFeatures() {
    static const std::vector<TextFeature> f{{"length", "Length (characters)"},      {"words", "Words"},
                                            {"digit_share", "Share of digits"},     {"upper_share", "Share of capitals"},
                                            {"has_url", "Has a web address"},       {"has_email", "Has an email address"},
                                            {"has_phone", "Has a phone number"},    {"has_number", "Has a number"}};
    return f;
}

const std::vector<TextPattern>& textPatterns() {
    static const std::vector<TextPattern> p{
        {"date", "Date (2024-03-01, 1.3.2024, 01/03/2024)", R"(\b(\d{4}-\d{2}-\d{2}|\d{1,2}[./-]\d{1,2}[./-]\d{4})\b)", "date"},
        {"number", "Number", R"(-?\d+(?:[.,]\d+)?)", "number"},
        {"unit", "Number with a unit (12 kg, 3.5 kWh)",
         R"((-?\d+(?:[.,]\d+)?)\s?(?:kWh|MWh|Wh|kW|MW|W|kg|mg|g|km|cm|mm|m|ml|l|V|A|°C|°F|bar|rpm|h|min|s)\b)", "number"},
        {"percent", "Percentage (12 %)", R"((-?\d+(?:[.,]\d+)?)\s?%)", "number"},
        {"money", "Money (€ 1,200.50, USD 30)", R"((?:[$€£¥₹]|USD|EUR|GBP|INR)\s?(\d[\d,]*(?:\.\d+)?))", "number"},
        {"email", "Email address", kEmail, "text"},
        {"url", "Web address", R"(https?://[^\s<>"']+)", "text"},
        {"code", "Code or id (AB-1234)", R"(\b[A-Z]{2,5}-?\d{3,}\b)", "text"}};
    return p;
}

std::vector<std::string> textExtractColumns(const TextExtractSpec& s) {
    if (s.kind == "pattern") return {s.output};
    std::vector<std::string> out;
    for (const auto& f : s.features) out.push_back(s.column + "_" + f);
    return out;
}

Status validateTextExtractSpec(const TextExtractSpec& s, const DatasetInfo& base) {
    const ColumnInfo* c = findColumn(base, s.column);
    if (!c) return bad("no column '" + s.column + "'");
    if (c->type != "VARCHAR") return bad("'" + s.column + "' is not a text column");
    if (s.kind == "features") {
        if (s.features.empty()) return bad("choose at least one feature");
        std::set<std::string> seen;
        for (const auto& f : s.features) {
            if (!seen.insert(f).second) return bad("'" + f + "' is chosen twice");
            if (std::none_of(textFeatures().begin(), textFeatures().end(), [&](const TextFeature& t) { return f == t.id; }))
                return bad("unknown feature '" + f + "'");
        }
    } else if (s.kind == "pattern") {
        if (s.pattern == "own") {
            if (s.regex.empty()) return bad("write a pattern");
            if (s.regex.size() > kMaxPatternLength) return bad("the pattern is longer than " + std::to_string(kMaxPatternLength) + " characters");
            if (s.type != "text" && s.type != "number" && s.type != "date") return bad("the type must be text, number or date");
        } else if (!findPattern(s.pattern)) {
            return bad("unknown pattern '" + s.pattern + "'");
        }
        if (s.output.empty()) return bad("give the new column a name");
        if (s.output.size() > 64) return bad("the new column's name is longer than 64 characters");
    } else {
        return bad("unknown kind '" + s.kind + "' (features or pattern)");
    }
    for (const auto& name : textExtractColumns(s))
        for (const auto& col : base.columns)  // DuckDB's names ignore case
            if (lower(col.name) == lower(name)) return bad("the dataset already has a column '" + col.name + "'");
    return Status::ok();
}

Result<std::string> textExtractSelectSql(const TextExtractSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateTextExtractSpec(s, base));
    std::string cols;
    if (s.kind == "pattern") {
        cols = ", " + extractExpr(s) + " AS " + quoteIdentifier(s.output);
    } else {
        for (const auto& f : s.features) cols += ", " + featureExpr(f, s.column) + " AS " + quoteIdentifier(s.column + "_" + f);
    }
    return "SELECT *" + cols + " FROM " + base.relation;
}

Status checkTextExtract(Connection& conn, const TextExtractSpec& s, const DatasetInfo& base, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(std::string sql, textExtractSelectSql(s, base));
    if (s.kind == "pattern") {  // a pattern RE2 cannot read is a clear error now, not a failed step later
        if (Status st = executeStatement(conn, "SELECT regexp_matches('', " + quoteLiteral(resolve(s).regex) + ")", exec); !st.isOk())
            return bad("the pattern cannot be read: " + st.message());
    }
    const GateVerdict v = checkReadOnlyQuery(conn, sql, {base.relation});
    if (!v.allowed) return bad("the step was refused: " + v.reason);
    return Status::ok();
}

Result<TextExtractPreview> previewTextExtract(Connection& conn, const TextExtractSpec& s, const DatasetInfo& base, const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(checkTextExtract(conn, s, base, exec));
    const std::string text = "CAST(" + quoteIdentifier(s.column) + " AS VARCHAR)";
    std::string result;
    if (s.kind == "pattern") {
        result = "CAST(" + extractExpr(s) + " AS VARCHAR)";
        if (resolve(s).type == "number") result = "regexp_replace(" + result + ", '\\.0$', '')";  // 700, not 700.0
    } else {
        result = "concat_ws(' · '";
        for (const auto& f : s.features) result += ", '" + f + " ' || coalesce(CAST(round(" + featureExpr(f, s.column) + "::DOUBLE, 2) AS VARCHAR), '-')";
        result += ")";
    }
    TextExtractPreview out;
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT " + text + ", " + result + " FROM " + base.relation + " WHERE " + text +
                                                           " IS NOT NULL LIMIT " + std::to_string(kTextPreviewRows),
                                                     exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            const auto read = [&](std::uint64_t col) -> std::string {
                duckdb_vector v = c.vector(col);
                std::uint64_t* validity = duckdb_vector_get_validity(v);
                if (validity && !duckdb_validity_row_is_valid(validity, r)) return {};
                auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
                return std::string(duckdb_string_t_data(&d[r]), duckdb_string_t_length(d[r]));
            };
            out.rows.emplace_back(read(0), read(1));
        }
    }
    const std::string matched = s.kind == "pattern" ? "count(" + extractExpr(s) + ")" : "count(" + text + ")";
    EDA_ASSIGN_OR_RETURN(std::string counts, queryString(conn, "SELECT count(" + text + ") || ',' || " + matched + " FROM " + base.relation, exec));
    const auto comma = counts.find(',');
    out.texts = std::stoull(counts.substr(0, comma));
    out.matched = std::stoull(counts.substr(comma + 1));
    return out;
}

}  // namespace eda::data::transform
