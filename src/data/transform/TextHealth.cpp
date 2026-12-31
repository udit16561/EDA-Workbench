#include "data/transform/TextHealth.h"
#include "data/catalog/Approx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace eda::data::transform {
namespace {

constexpr char kSep = '\x1f';
const std::string kSepLit = std::string("'") + kSep + "'";

constexpr const char* kEmail = R"([A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,})";
constexpr const char* kIban = R"(\b[A-Z]{2}[0-9]{2}(?: ?[A-Z0-9]{4}){3,7}(?: ?[A-Z0-9]{1,3})?\b)";
constexpr const char* kCard = R"(\b\d(?:[ -]?\d){12,18}\b)";
// +country or a leading 0 with 9 to 15 digits, or (555) 123-4567 / 555-123-4567; a date (8 digits) is no phone
constexpr const char* kPhone = R"((?:\+\d|\b0\d)(?:[ ()./-]{0,2}\d){7,13}\b|\(?\b\d{3}\)?[ .-]\d{3}[ .-]\d{4}\b)";
constexpr const char* kEncoding = R"(Ã[\x{80}-\x{BF}]|â€|Â[\x{A0}-\x{BF}]|\x{FFFD}|[\x{00}-\x{08}\x{0B}\x{0C}\x{0E}-\x{1F}])";
constexpr const char* kWhitespace = R"(^\s|\s$|  |\t|\x{00A0}|\x{200B}|\x{200C}|\x{200D}|\x{FEFF})";

struct Check {
    const char* id;
    const char* title;
    const char* why;
    double weight;
};
const std::vector<Check>& checks() {
    static const std::vector<Check> c{
        {"empty", "Empty or very short texts", "Empty texts carry no signal and skew counts, averages and models.", 0.5},
        {"duplicates", "Exact duplicate texts", "Duplicates count twice, inflate a model's scores and leak between training and test rows.", 0.4},
        {"near_dup", "Near-duplicate texts", "Texts that differ only in case, numbers or punctuation are the same message; they also leak between splits.", 0.25},
        {"encoding", "Encoding problems", "Broken characters (Ã©, â€™, �) change words, so search, counts and models miss them.", 0.6},
        {"scripts", "Mixed scripts or languages", "One model or rule rarely fits several languages; mixed texts need to be split or handled apart.", 0.2},
        {"personal", "Personal data found", "Names, emails and numbers of real people must be masked before sharing or training.", 0.5},
        {"boilerplate", "Repeated boilerplate lines", "Signatures, disclaimers and headers repeat in many texts and drown the part that differs.", 0.25},
        {"lengths", "Extreme lengths and outlier texts", "Very long or very short texts are often pasted logs, files or errors, and dominate embeddings and averages.", 0.2},
        {"whitespace", "Inconsistent whitespace", "Extra, non-breaking or invisible spaces make equal texts look different.", 0.1},
        {"casing", "Inconsistent casing", "THE SAME TEXT in other capitals counts as another value; all-capital texts often are headers or shouting.", 0.1},
        {"units", "Units written in several ways", "kg, kgs and kilograms (or kg and lb) in one column cannot be compared or summed as they are.", 0.15},
        {"labels_imbalance", "Imbalanced labels", "A model learns to predict the common label and misses the rare one.", 0.3},
        {"labels_doubtful", "Doubtful labels", "The same text with different labels teaches a model two answers for one question.", 0.5},
        {"log_unparsed", "Unparsed log lines", "Lines without a time or a level cannot be put in order or filtered by severity.", 0.4},
        {"log_rare", "Rare log templates", "Messages seen once are often the errors that matter, and too few to learn from.", 0.1},
        {"doc_chunks", "Chunks too short or too long", "Short chunks carry no context; long ones blur a search or an answer to one topic.", 0.3},
        {"doc_pages", "Pages with no text", "A page without text is often a scan or a picture: its content is missing.", 0.4},
    };
    return c;
}
const Check& checkOf(const std::string& id) {
    for (const Check& c : checks())
        if (id == c.id) return c;
    return checks().front();
}

std::string lit(const std::string& s) { return quoteLiteral(s); }
std::string thousands(std::uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
    return s;
}
std::string pct(double share) {
    char b[32];
    std::snprintf(b, sizeof b, share > 0 && share < 0.001 ? "%.2f %%" : "%.1f %%", 100 * share);
    return b;
}
std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    if (s.empty()) return out;
    std::size_t from = 0;
    for (;;) {
        const auto p = s.find(kSep, from);
        out.push_back(s.substr(from, p == std::string::npos ? std::string::npos : p - from));
        if (p == std::string::npos) break;
        from = p + 1;
    }
    return out;
}
bool hasColumn(const DatasetInfo& ds, const std::string& name) {
    for (const auto& c : ds.columns)
        if (c.name == name) return true;
    return false;
}

}  // namespace

std::string textNormalizeSql(const std::string& x) {
    return "trim(regexp_replace(regexp_replace(regexp_replace(nfc_normalize(" + x + "), " + lit(R"([\x{200B}\x{200C}\x{200D}\x{FEFF}])") +
           ", '', 'g'), " + lit(R"([ \t\x{00A0}]+)") + ", ' ', 'g'), " + lit(R"( ?\n ?)") + ", chr(10), 'g'))";
}

std::string textEncodingFixSql(const std::string& x) {
    // UTF-8 read as Windows-1252, the common cases (a full repair is ftfy in the AI pack)
    static const std::vector<std::pair<const char*, const char*>> pairs{
        {"â€™", "’"}, {"â€˜", "‘"}, {"â€œ", "“"}, {"â€\xC2\x9D", "”"}, {"â€“", "–"}, {"â€”", "—"}, {"â€¦", "…"}, {"â€¢", "•"},
        {"Ã©", "é"}, {"Ã¨", "è"}, {"Ãª", "ê"}, {"Ã«", "ë"}, {"Ã¡", "á"}, {"Ã\xC2\xA0", "à"}, {"Ã¢", "â"}, {"Ã¤", "ä"},
        {"Ã¶", "ö"}, {"Ã¼", "ü"}, {"Ã³", "ó"}, {"Ã²", "ò"}, {"Ã´", "ô"}, {"Ãº", "ú"}, {"Ã¹", "ù"}, {"Ã»", "û"},
        {"Ã­", "í"}, {"Ã®", "î"}, {"Ã¯", "ï"}, {"Ã±", "ñ"}, {"Ã§", "ç"}, {"Ã„", "Ä"}, {"Ã–", "Ö"}, {"Ãœ", "Ü"},
        {"ÃŸ", "ß"}, {"Ã‰", "É"}, {"Ã¥", "å"}, {"Ã¸", "ø"}, {"Ã¦", "æ"}, {"Â°", "°"}, {"Â©", "©"}, {"Â®", "®"},
        {"Â£", "£"}, {"Â§", "§"}, {"Â±", "±"}, {"Â½", "½"}, {"Â\xC2\xA0", " "},
    };
    std::string e = x;
    for (const auto& [from, to] : pairs) e = "replace(" + e + ", " + lit(from) + ", " + lit(to) + ")";
    return "regexp_replace(" + e + ", " + lit(R"([\x{FFFD}\x{00}-\x{08}\x{0B}\x{0C}\x{0E}-\x{1F}])") + ", '', 'g')";
}

std::string textMaskPersonalSql(const std::string& x) {
    std::string e = "regexp_replace(" + x + ", " + lit(kEmail) + ", '[email]', 'g')";
    e = "regexp_replace(" + e + ", " + lit(kIban) + ", '[iban]', 'g')";
    e = "regexp_replace(" + e + ", " + lit(kCard) + ", '[card]', 'g')";
    return "regexp_replace(" + e + ", " + lit(kPhone) + ", '[phone]', 'g')";
}

std::string textExactKeySql(const std::string& x) { return "trim(regexp_replace(" + x + ", '\\s+', ' ', 'g'))"; }
std::string textNearKeySql(const std::string& x) { return "regexp_replace(lower(" + x + "), " + lit(R"([^\p{L}]+)") + ", '', 'g')"; }
std::string textEncodingProblemSql(const std::string& x) { return "regexp_matches(" + x + ", " + lit(kEncoding) + ")"; }
std::string textPersonalSql(const std::string& x) {
    return "(regexp_matches(" + x + ", " + lit(kEmail) + ") OR regexp_matches(" + x + ", " + lit(kIban) + ") OR regexp_matches(" + x + ", " + lit(kCard) +
           ") OR regexp_matches(" + x + ", " + lit(kPhone) + "))";
}

TextHealthOptions::Kind textHealthKind(const DatasetInfo& ds) {
    if (ds.format == SourceFormat::Log) return TextHealthOptions::Kind::Log;
    if (ds.format == SourceFormat::Documents) return TextHealthOptions::Kind::Document;
    return TextHealthOptions::Kind::Text;
}

std::string defaultTextColumn(Connection& conn, const DatasetInfo& ds, const ExecuteOptions& exec) {
    const auto kind = textHealthKind(ds);
    if (kind == TextHealthOptions::Kind::Log && hasColumn(ds, "message")) return "message";
    if (kind == TextHealthOptions::Kind::Document && hasColumn(ds, "text")) return "text";
    std::string best;
    double bestLen = 0;
    for (const auto& c : ds.columns) {
        if (c.type != "VARCHAR") continue;
        auto len = queryDouble(conn, "SELECT coalesce(avg(length(" + quoteIdentifier(c.name) + ")), 0) FROM (SELECT " + quoteIdentifier(c.name) + " FROM " +
                                         ds.relation + " LIMIT 5000)",
                               exec);
        if (len.isOk() && *len > bestLen) bestLen = *len, best = c.name;
    }
    return bestLen >= 20 ? best : std::string();  // short texts are categories, not texts
}

Result<TextHealth> textHealth(Connection& conn, const DatasetInfo& ds, const TextHealthOptions& o, const ExecuteOptions& exec) {
    bool found = false;
    for (const auto& c : ds.columns)
        if (c.name == o.column) found = c.type == "VARCHAR";
    if (!found) return Status(ErrorCode::InvalidArgument, "text health: '" + o.column + "' is not a text column");
    if (!o.labelColumn.empty() && !hasColumn(ds, o.labelColumn)) return Status(ErrorCode::InvalidArgument, "text health: no column '" + o.labelColumn + "'");
    const std::string x = quoteIdentifier(o.column), rel = ds.relation;
    TextHealth h;
    h.column = o.column;
    EDA_ASSIGN_OR_RETURN(std::int64_t rows, queryInt64(conn, "SELECT count(*) FROM " + rel, exec));
    h.rows = std::uint64_t(rows);
    const auto examples = [&](const std::string& where) -> std::vector<std::string> {
        auto s = queryString(conn, "SELECT coalesce(string_agg(left(replace(v, chr(10), ' ⏎ '), 160), " + kSepLit + "), '') FROM (SELECT " + x + " AS v FROM " + rel +
                                       " WHERE " + where + " LIMIT 3)",
                             exec);
        return s.isOk() ? split(*s) : std::vector<std::string>{};
    };
    const auto add = [&](const char* id, std::uint64_t affected, std::string detail, std::vector<std::string> ex, std::string fix = {},
                         std::string fixLabel = {}, std::string method = {}, std::vector<std::string> values = {}) {
        TextHealthCard c;
        const Check& k = checkOf(id);
        c.id = id, c.title = k.title, c.why = k.why;
        c.affected = affected;
        c.share = h.rows ? double(affected) / double(h.rows) : 0;
        const double penalty = k.weight * std::sqrt(std::min(1.0, c.share));
        c.severity = affected == 0 ? "ok" : penalty >= 0.15 ? "high" : penalty >= 0.05 ? "medium" : "low";
        c.detail = std::move(detail);
        c.examples = std::move(ex);
        if (affected > 0) c.fix = std::move(fix), c.fixLabel = std::move(fixLabel), c.fixMethod = std::move(method), c.fixValues = std::move(values);
        h.cards.push_back(std::move(c));
    };

    // one scan for the row-level checks
    const std::string shortP = "(" + x + " IS NULL OR length(trim(" + x + ")) < " + std::to_string(std::max(1, o.shortChars)) + ")";
    const std::string encP = "coalesce(" + textEncodingProblemSql(x) + ", false)";
    const std::string emailP = "coalesce(regexp_matches(" + x + ", " + lit(kEmail) + "), false)";
    const std::string ibanP = "coalesce(regexp_matches(" + x + ", " + lit(kIban) + "), false)";
    const std::string cardP = "coalesce(regexp_matches(" + x + ", " + lit(kCard) + "), false)";
    const std::string phoneP = "coalesce(regexp_matches(" + x + ", " + lit(kPhone) + "), false)";
    const std::string personalP = "(" + emailP + " OR " + ibanP + " OR " + cardP + " OR " + phoneP + ")";
    const std::string wsP = "coalesce(regexp_matches(" + x + ", " + lit(kWhitespace) + "), false)";
    const std::string letters = "length(regexp_replace(" + x + ", " + lit(R"([^\p{L}])") + ", '', 'g'))";
    const std::string capsP = "coalesce(" + letters + " >= 10 AND " + x + " = upper(" + x + ") AND " + x + " <> lower(" + x + "), false)";
    const std::string latin = "regexp_matches(" + x + ", " + lit(R"(\p{Latin})") + ")";
    const std::string other = "regexp_matches(" + x + ", " + lit(R"([\p{Cyrillic}\p{Greek}\p{Arabic}\p{Hebrew}\p{Han}\p{Hiragana}\p{Katakana}\p{Hangul}\p{Devanagari}\p{Thai}])") + ")";
    const std::string mixedP = "coalesce(" + latin + " AND " + other + ", false)";
    EDA_ASSIGN_OR_RETURN(std::string agg,
                         queryString(conn,
                                     "SELECT concat_ws(" + kSepLit + ", count_if(" + shortP + "), count_if(" + encP + "), count_if(" + emailP + "), count_if(" + ibanP +
                                         "), count_if(" + cardP + "), count_if(" + phoneP + "), count_if(" + personalP + "), count_if(" + wsP + "), count_if(" + capsP +
                                         "), count_if(" + mixedP + ")) FROM " + rel,
                                     exec));
    const auto n = split(agg);
    const auto at = [&](std::size_t i) { return i < n.size() ? std::uint64_t(std::strtoull(n[i].c_str(), nullptr, 10)) : std::uint64_t(0); };
    const std::uint64_t empty = at(0), enc = at(1), emails = at(2), ibans = at(3), cards = at(4), phones = at(5), personal = at(6), ws = at(7), caps = at(8),
                        mixed = at(9);

    add("empty", empty, thousands(empty) + " of " + thousands(h.rows) + " rows are missing or under " + std::to_string(o.shortChars) + " characters",
        examples(shortP + " AND " + x + " IS NOT NULL"), "text_drop_empty", "Drop empty texts");

    // duplicates: rows beyond the first of each text
    EDA_ASSIGN_OR_RETURN(std::int64_t dupRows, queryInt64(conn, "SELECT coalesce(sum(n - 1), 0) FROM (SELECT count(*) AS n FROM " + rel + " WHERE NOT " + shortP +
                                                                    " GROUP BY " + textExactKeySql(x) + " HAVING count(*) > 1)",
                                                          exec));
    EDA_ASSIGN_OR_RETURN(std::int64_t dupGroups, queryInt64(conn, "SELECT count(*) FROM (SELECT 1 FROM " + rel + " WHERE NOT " + shortP + " GROUP BY " +
                                                                      textExactKeySql(x) + " HAVING count(*) > 1)",
                                                            exec));
    add("duplicates", std::uint64_t(dupRows), thousands(std::uint64_t(dupRows)) + " rows repeat one of " + thousands(std::uint64_t(dupGroups)) + " texts",
        examples("NOT " + shortP + " AND " + textExactKeySql(x) + " IN (SELECT " + textExactKeySql(x) + " FROM " + rel + " GROUP BY 1 HAVING count(*) > 1)"),
        "text_dedupe", "Keep the first of each", "exact");

    // near duplicates: the same letters, more than one way of writing it
    const std::string nk = textNearKeySql(x);
    const std::string nearKeys = "SELECT " + nk + " AS k FROM " + rel + " WHERE " + letters + " >= 10 GROUP BY 1 HAVING count(DISTINCT " + textExactKeySql(x) + ") > 1";
    EDA_ASSIGN_OR_RETURN(std::int64_t nearRows, queryInt64(conn, "SELECT count(*) - count(DISTINCT " + nk + ") FROM " + rel + " WHERE " + letters + " >= 10 AND " + nk +
                                                                     " IN (" + nearKeys + ")",
                                                           exec));
    add("near_dup", std::uint64_t(std::max<std::int64_t>(0, nearRows)),
        thousands(std::uint64_t(std::max<std::int64_t>(0, nearRows))) + " rows differ from another only in case, numbers, punctuation or spacing",
        examples(letters + " >= 10 AND " + nk + " IN (" + nearKeys + ")"), "text_dedupe", "Keep the first of each", "near");

    add("encoding", enc, thousands(enc) + " texts have broken characters", examples(encP), "text_encoding", "Repair the characters");

    // scripts across the texts
    {
        const std::string script =
            "CASE WHEN regexp_matches(v, " + lit(R"(\p{Han})") + ") THEN 'Han' WHEN regexp_matches(v, " + lit(R"([\p{Hiragana}\p{Katakana}])") +
            ") THEN 'Japanese kana' WHEN regexp_matches(v, " + lit(R"(\p{Hangul})") + ") THEN 'Hangul' WHEN regexp_matches(v, " + lit(R"(\p{Cyrillic})") +
            ") THEN 'Cyrillic' WHEN regexp_matches(v, " + lit(R"(\p{Greek})") + ") THEN 'Greek' WHEN regexp_matches(v, " + lit(R"(\p{Arabic})") +
            ") THEN 'Arabic' WHEN regexp_matches(v, " + lit(R"(\p{Hebrew})") + ") THEN 'Hebrew' WHEN regexp_matches(v, " + lit(R"(\p{Devanagari})") +
            ") THEN 'Devanagari' WHEN regexp_matches(v, " + lit(R"(\p{Thai})") + ") THEN 'Thai' WHEN regexp_matches(v, " + lit(R"(\p{Latin})") +
            ") THEN 'Latin' END";
        EDA_ASSIGN_OR_RETURN(std::string dist, queryString(conn, "SELECT coalesce(string_agg(s || '=' || n, " + kSepLit + " ORDER BY n DESC), '') FROM (SELECT " +
                                                                     script + " AS s, count(*) AS n FROM (SELECT " + x + " AS v FROM " + rel +
                                                                     ") WHERE v IS NOT NULL GROUP BY 1) WHERE s IS NOT NULL",
                                                           exec));
        std::vector<std::pair<std::string, std::uint64_t>> parts;
        std::uint64_t total = 0;
        for (const std::string& p : split(dist)) {
            const auto eq = p.rfind('=');
            if (eq == std::string::npos) continue;
            parts.push_back({p.substr(0, eq), std::strtoull(p.c_str() + eq + 1, nullptr, 10)});
            total += parts.back().second;
        }
        const std::uint64_t minority = total && !parts.empty() ? total - parts.front().second : 0;
        std::string detail;
        for (std::size_t i = 0; i < parts.size() && i < 4; ++i)
            detail += (detail.empty() ? "" : ", ") + pct(total ? double(parts[i].second) / double(total) : 0) + " " + parts[i].first;
        detail = (detail.empty() ? std::string("no letters") : detail) + "; " + thousands(mixed) + " texts mix Latin with another script";
        add("scripts", std::max(minority, mixed), detail, examples(mixedP));
    }

    {
        std::string detail;
        const auto part = [&](std::uint64_t k, const char* what) {
            if (k) detail += (detail.empty() ? "" : ", ") + thousands(k) + " with " + what;
        };
        part(emails, "an email address"), part(phones, "a phone number"), part(cards, "a card-like number"), part(ibans, "an IBAN");
        add("personal", personal, detail.empty() ? std::string("none found (emails, phone numbers, card numbers, IBANs)") : detail, examples(personalP),
            "text_mask_personal", "Mask personal data");
    }

    // boilerplate lines (texts of two or more lines)
    {
        const std::string t = "SELECT row_number() OVER () AS rid, " + x + " AS v FROM " + rel + " WHERE " + x + " LIKE '%' || chr(10) || '%'";
        const std::string lines = "SELECT DISTINCT rid, trim(unnest(string_split(v, chr(10)))) AS line FROM (" + t + ")";
        const std::string common = "SELECT line, count(*) AS n FROM (" + lines + ") WHERE length(line) >= 20 GROUP BY line HAVING count(*) >= greatest(3, 0.05 * (SELECT count(*) FROM (" +
                                   t + ")))";
        EDA_ASSIGN_OR_RETURN(std::string repeated, queryString(conn, "SELECT coalesce(string_agg(line, " + kSepLit + " ORDER BY n DESC, line), '') FROM (SELECT * FROM (" + common +
                                                                      ") ORDER BY n DESC, line LIMIT 10)",
                                                            exec));
        const std::vector<std::string> blines = split(repeated);
        std::uint64_t affected = 0;
        if (!blines.empty()) {
            std::string inList;
            for (const auto& l : blines) inList += (inList.empty() ? "" : ", ") + lit(l);
            EDA_ASSIGN_OR_RETURN(std::int64_t k, queryInt64(conn, "SELECT count(DISTINCT rid) FROM (" + lines + ") WHERE line IN (" + inList + ")", exec));
            affected = std::uint64_t(k);
        }
        std::vector<std::string> ex;
        for (std::size_t i = 0; i < blines.size() && i < 3; ++i) ex.push_back(blines[i].substr(0, 160));
        add("boilerplate", affected, std::to_string(blines.size()) + " lines repeat in " + thousands(affected) + " texts", ex, "text_boilerplate", "Strip these lines", {},
            blines);
    }

    // lengths: log length outside the quartiles ± 3 IQR
    {
        const std::string len = "ln(greatest(length(" + x + "), 1))";  // DuckDB evaluates both sides of AND
        // v1.5 L1: exact quartiles of 100M lengths took GBs DuckDB does not count; the t-digest above the limit
        const std::string stats = "(SELECT " + approx::quantileSql(len, 0.25, h.rows) + " AS q1, " + approx::quantileSql(len, 0.75, h.rows) + " AS q3, " +
                                  approx::medianSql("length(" + x + ")", h.rows) + " AS med FROM " + rel + " WHERE length(" + x + ") > 0) st";
        const std::string outP = "length(" + x + ") > 0 AND (" + len + " > st.q3 + 3 * (st.q3 - st.q1) OR " + len + " < st.q1 - 3 * (st.q3 - st.q1) OR length(" + x + ") > 20000)";
        EDA_ASSIGN_OR_RETURN(std::string r, queryString(conn, "SELECT concat_ws(" + kSepLit + ", count_if(" + outP + "), CAST(round(any_value(st.med)) AS BIGINT), max(length(" +
                                                                  x + "))) FROM " + rel + " CROSS JOIN " + stats,
                                                        exec));
        const auto v = split(r);
        const std::uint64_t k = v.size() > 0 ? std::strtoull(v[0].c_str(), nullptr, 10) : 0;
        const std::string med = v.size() > 1 && !v[1].empty() ? v[1] : "0", mx = v.size() > 2 && !v[2].empty() ? v[2] : "0";
        add("lengths", k, thousands(k) + " outlier texts; the median is " + med + " characters, the longest " + mx,
            examples(x + " IS NOT NULL AND length(" + x + ") > 0 AND (" + len + " > (SELECT q3 + 3 * (q3 - q1) FROM " + stats + ") OR " + len + " < (SELECT q1 - 3 * (q3 - q1) FROM " + stats + ") OR length(" + x + ") > 20000)"));
    }

    add("whitespace", ws, thousands(ws) + " texts have extra, non-breaking or invisible spaces", examples(wsP), "text_normalize", "Normalise the text");

    // casing: ALL CAPS, or a short text written with other capitals elsewhere
    {
        EDA_ASSIGN_OR_RETURN(std::int64_t variants, queryInt64(conn, "SELECT coalesce(sum(n), 0) FROM (SELECT count(*) AS n FROM " + rel + " WHERE length(" + x +
                                                                         ") BETWEEN 1 AND 200 GROUP BY lower(trim(" + x + ")) HAVING count(DISTINCT trim(" + x +
                                                                         ")) > 1)",
                                                               exec));
        add("casing", caps + std::uint64_t(variants),
            thousands(caps) + " texts in capitals; " + thousands(std::uint64_t(variants)) + " rows of texts also written with other capitals",
            examples(capsP + " OR (length(" + x + ") BETWEEN 1 AND 200 AND lower(trim(" + x + ")) IN (SELECT lower(trim(" + x + ")) FROM " + rel +
                     " GROUP BY 1 HAVING count(DISTINCT trim(" + x + ")) > 1))"),
            "text_normalize", "Normalise the text");
    }

    // units written in several ways
    {
        const std::string unitRe = R"((?i)\d\s?(kgs?|kilograms?|kilos?|lbs?|pounds?|kms?|kilometers?|kilometres?|miles?|mi|°c|degc|celsius|°f|degf|fahrenheit|hrs?|hours?|mins?|minutes?)\b)";
        const std::string unit = "lower(regexp_extract(" + x + ", " + lit(unitRe) + ", 1))";
        const std::string kind =
            "CASE WHEN u IN ('kg','kgs','kilogram','kilograms','kilo','kilos','lb','lbs','pound','pounds') THEN 'mass' WHEN u IN ('km','kms','kilometer','kilometers','kilometre','kilometres','mile','miles','mi') THEN 'distance' WHEN u IN ('°c','degc','celsius','°f','degf','fahrenheit') THEN 'temperature' ELSE 'time' END";
        EDA_ASSIGN_OR_RETURN(std::string r, queryString(conn, "WITH u AS (SELECT " + unit + " AS u FROM " + rel + " WHERE regexp_matches(" + x + ", " + lit(unitRe) +
                                                                  ")), k AS (SELECT " + kind + " AS kind, u, count(*) AS n FROM u GROUP BY 1, 2), "
                                                                  "m AS (SELECT kind, sum(n) - max(n) AS minority, string_agg(u, ' / ' ORDER BY n DESC) AS ways FROM k GROUP BY 1 HAVING count(*) > 1) "
                                                                  "SELECT concat_ws(" + kSepLit + ", coalesce(sum(minority), 0), coalesce(string_agg(kind || ': ' || ways, '; '), '')) FROM m",
                                                        exec));
        const auto v = split(r);
        const std::uint64_t k = v.empty() ? 0 : std::strtoull(v[0].c_str(), nullptr, 10);
        add("units", k, k ? thousands(k) + " texts use a less common way: " + (v.size() > 1 ? v[1] : std::string()) : std::string("each unit is written one way"),
            k ? examples("regexp_matches(" + x + ", " + lit(unitRe) + ")") : std::vector<std::string>{});
    }

    // labels
    if (!o.labelColumn.empty()) {
        const std::string lab = quoteIdentifier(o.labelColumn);
        EDA_ASSIGN_OR_RETURN(std::string r, queryString(conn, "SELECT concat_ws(" + kSepLit + ", min(n), max(n), sum(n), arg_min(l, n), count(*)) FROM (SELECT CAST(" + lab +
                                                                  " AS VARCHAR) AS l, count(*) AS n FROM " + rel + " WHERE " + lab + " IS NOT NULL GROUP BY 1)",
                                                        exec));
        const auto v = split(r);
        const std::uint64_t mn = v.size() > 0 ? std::strtoull(v[0].c_str(), nullptr, 10) : 0, mxl = v.size() > 1 ? std::strtoull(v[1].c_str(), nullptr, 10) : 0,
                            tot = v.size() > 2 ? std::strtoull(v[2].c_str(), nullptr, 10) : 0;
        const std::uint64_t labels = v.size() > 4 ? std::strtoull(v[4].c_str(), nullptr, 10) : 0;
        const bool imbalanced = labels >= 2 && tot && (double(mn) / double(tot) < 0.05 || double(mxl) >= 10.0 * double(mn));
        add("labels_imbalance", imbalanced ? mn : 0,
            labels >= 2 ? "\"" + (v.size() > 3 ? v[3] : std::string()) + "\" has " + thousands(mn) + " rows (" + pct(tot ? double(mn) / double(tot) : 0) + "); the largest " +
                              thousands(mxl)
                        : std::string("fewer than two labels"),
            {});
        const std::string conflict = "SELECT " + textExactKeySql(x) + " AS k FROM " + rel + " WHERE " + lab + " IS NOT NULL AND NOT " + shortP +
                                     " GROUP BY 1 HAVING count(DISTINCT " + lab + ") > 1";
        EDA_ASSIGN_OR_RETURN(std::int64_t doubtful, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE " + lab + " IS NOT NULL AND " + textExactKeySql(x) + " IN (" +
                                                                         conflict + ")",
                                                               exec));
        add("labels_doubtful", std::uint64_t(doubtful), thousands(std::uint64_t(doubtful)) + " rows share their text with a row of another label",
            examples(textExactKeySql(x) + " IN (" + conflict + ")"));
    }

    // logs
    if (o.kind == TextHealthOptions::Kind::Log) {
        const bool hasTime = hasColumn(ds, "time"), hasLevel = hasColumn(ds, "level");
        if (hasTime || hasLevel) {
            const std::string p = std::string(hasTime ? "time IS NULL" : "false") + " OR " + (hasLevel ? "level IS NULL" : "false");
            EDA_ASSIGN_OR_RETURN(std::int64_t k, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE " + p, exec));
            add("log_unparsed", std::uint64_t(k), thousands(std::uint64_t(k)) + " rows have no time or no level", examples(p));
        }
        const std::string tmpl = "regexp_replace(regexp_replace(" + x + ", " + lit(R"(\b0x[0-9a-fA-F]+\b|\b[0-9a-fA-F]{8,}\b)") + ", '<hex>', 'g'), " + lit(R"(\d+)") +
                                 ", '<n>', 'g')";
        EDA_ASSIGN_OR_RETURN(std::string r, queryString(conn, "SELECT concat_ws(" + kSepLit + ", count_if(n = 1), count(*)) FROM (SELECT count(*) AS n FROM " + rel + " WHERE " +
                                                                  x + " IS NOT NULL GROUP BY " + tmpl + ")",
                                                        exec));
        const auto v = split(r);
        const std::uint64_t once = v.empty() ? 0 : std::strtoull(v[0].c_str(), nullptr, 10), all = v.size() > 1 ? std::strtoull(v[1].c_str(), nullptr, 10) : 0;
        add("log_rare", once, thousands(once) + " of " + thousands(all) + " message patterns are seen once (digits and hex masked)",
            examples(tmpl + " IN (SELECT " + tmpl + " FROM " + rel + " GROUP BY 1 HAVING count(*) = 1)"));
    }

    // documents
    if (o.kind == TextHealthOptions::Kind::Document) {
        const std::string p = "length(trim(" + x + ")) > 0 AND (length(" + x + ") < " + std::to_string(o.chunkMin) + " OR length(" + x + ") > " + std::to_string(o.chunkMax) + ")";
        EDA_ASSIGN_OR_RETURN(std::int64_t k, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE " + p, exec));
        add("doc_chunks", std::uint64_t(k),
            thousands(std::uint64_t(k)) + " chunks under " + std::to_string(o.chunkMin) + " or over " + std::to_string(o.chunkMax) + " characters", examples(p));
        if (hasColumn(ds, "page")) {
            const std::string doc = hasColumn(ds, "document") ? "document" : "NULL";
            EDA_ASSIGN_OR_RETURN(std::int64_t pages, queryInt64(conn, "SELECT count(*) FROM (SELECT 1 FROM " + rel + " WHERE page IS NOT NULL GROUP BY " + doc +
                                                                          ", page HAVING coalesce(sum(length(trim(" + x + "))), 0) = 0)",
                                                                exec));
            add("doc_pages", std::uint64_t(pages), thousands(std::uint64_t(pages)) + " pages have no text (scans or pictures: no OCR in the app)", {});
        }
    }

    double score = 1;
    for (const auto& c : h.cards) score *= 1 - checkOf(c.id).weight * std::sqrt(std::min(1.0, c.share));
    h.score = int(std::lround(100 * std::max(0.0, score)));
    const auto rank = [](const std::string& s) { return s == "high" ? 0 : s == "medium" ? 1 : s == "low" ? 2 : 3; };
    std::stable_sort(h.cards.begin(), h.cards.end(), [&](const TextHealthCard& a, const TextHealthCard& b) {
        if (rank(a.severity) != rank(b.severity)) return rank(a.severity) < rank(b.severity);
        return a.share > b.share;
    });
    return h;
}

}  // namespace eda::data::transform
