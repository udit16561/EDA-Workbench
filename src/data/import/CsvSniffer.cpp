#include "data/import/CsvSniffer.h"

#include "data/catalog/ColumnProfile.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace eda::data {
namespace fs = std::filesystem;

const char* toString(ColumnKind k) noexcept {
    switch (k) {
        case ColumnKind::Integer: return "integer";
        case ColumnKind::Double: return "double";
        case ColumnKind::Boolean: return "boolean";
        case ColumnKind::Date: return "date";
        case ColumnKind::Timestamp: return "timestamp";
        case ColumnKind::Time: return "time";
        case ColumnKind::Duration: return "duration";
        case ColumnKind::Text: return "text";
    }
    return "text";
}

const char* duckdbType(ColumnKind k) noexcept {
    switch (k) {
        case ColumnKind::Integer: return "BIGINT";
        case ColumnKind::Double: return "DOUBLE";
        case ColumnKind::Boolean: return "BOOLEAN";
        case ColumnKind::Date: return "DATE";
        case ColumnKind::Timestamp: return "TIMESTAMP";
        case ColumnKind::Time: return "TIME";
        case ColumnKind::Duration: return "INTERVAL";
        case ColumnKind::Text: return "VARCHAR";
    }
    return "VARCHAR";
}

namespace {
// "1 line" / "3 lines": messages are shown to the user as they are.
template <typename N>
std::string countOf(N n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

// A value kind must cover at least this share of a column's non-null sampled values;
// the rest are reported as non-conforming (they become empty on import).
constexpr double kDominance = 0.98;

std::string pathText(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

struct Segment {
    std::string text;  // UTF-8
    bool head = false;
};

std::string fmtMB(std::uint64_t bytes) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    return buf;
}

// ---------------------------------------------------------------- encoding

bool validUtf8(const std::string& s) {
    std::size_t i = 0;
    const std::size_t n = s.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int extra = 0;
        if (c < 0x80) { ++i; continue; }
        if ((c & 0xE0) == 0xC0 && c >= 0xC2) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0 && c <= 0xF4) extra = 3;
        else return false;
        if (i + extra >= n) return false;
        for (int k = 1; k <= extra; ++k) {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        }
        i += extra + 1;
    }
    return true;
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
    else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
}

std::string latin1ToUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size() + s.size() / 8);
    for (unsigned char c : s) appendUtf8(out, c);
    return out;
}

std::string utf16ToUtf8(const std::string& s, bool bigEndian) {
    std::string out;
    out.reserve(s.size() / 2);
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) {
        const auto b0 = static_cast<unsigned char>(s[i]), b1 = static_cast<unsigned char>(s[i + 1]);
        std::uint32_t u = bigEndian ? (b0 << 8 | b1) : (b1 << 8 | b0);
        if (u >= 0xD800 && u < 0xDC00 && i + 3 < s.size()) {
            const auto c0 = static_cast<unsigned char>(s[i + 2]), c1 = static_cast<unsigned char>(s[i + 3]);
            const std::uint32_t lo = bigEndian ? (c0 << 8 | c1) : (c1 << 8 | c0);
            if (lo >= 0xDC00 && lo < 0xE000) {
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            }
        }
        appendUtf8(out, u);
    }
    return out;
}

// Trims a raw chunk to whole lines: drops the (partial) first line unless `keepFirst`,
// and everything after the last line break.
std::string wholeLines(std::string raw, bool keepFirst) {
    if (!keepFirst) {
        const auto nl = raw.find('\n');
        if (nl == std::string::npos) return {};
        raw.erase(0, nl + 1);
    }
    const auto last = raw.rfind('\n');
    if (last == std::string::npos) return {};
    raw.resize(last + 1);
    return raw;
}

// ---------------------------------------------------------------- records

struct Record {
    std::vector<std::string> fields;
    int line = 0;  // 1-based physical line where the record starts (within its segment)
    bool blank = false;
};

// Quote-aware split. A quote opens only at the start of a field; "" inside quotes is a quote.
// A record still open at the end of the text is dropped (it was cut by the sample).
std::vector<Record> parseRecords(const std::string& text, char delim, char quote, std::size_t maxRecords) {
    std::vector<Record> out;
    Record rec;
    std::string field;
    bool inQuotes = false, fieldStarted = false;
    int line = 1;
    rec.line = 1;
    auto endField = [&] {
        rec.fields.push_back(std::move(field));
        field.clear();
        fieldStarted = false;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (inQuotes) {
            if (c == quote) {
                if (i + 1 < text.size() && text[i + 1] == quote) { field += quote; ++i; }
                else inQuotes = false;
            } else {
                if (c == '\n') ++line;
                if (c != '\r' || i + 1 >= text.size() || text[i + 1] != '\n') field += c;
            }
            continue;
        }
        if (c == quote && !fieldStarted && field.empty()) { inQuotes = true; fieldStarted = true; continue; }
        if (c == delim) { endField(); continue; }
        if (c == '\r') continue;
        if (c == '\n') {
            endField();
            rec.blank = rec.fields.size() == 1 && rec.fields[0].empty();
            out.push_back(std::move(rec));
            if (out.size() >= maxRecords) return out;
            rec = Record{};
            rec.line = ++line;
            continue;
        }
        field += c;
        fieldStarted = true;
    }
    // A last record without a line break counts only if it is complete (not cut inside quotes).
    if (!inQuotes && (!field.empty() || !rec.fields.empty())) {
        endField();
        rec.blank = rec.fields.size() == 1 && rec.fields[0].empty();
        out.push_back(std::move(rec));
    }
    return out;
}

std::string trim(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
    return s.substr(b, e - b);
}

// ---------------------------------------------------------------- value classification

bool allDigits(const std::string& s, std::size_t b, std::size_t e) {
    if (b >= e) return false;
    for (std::size_t i = b; i < e; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    return true;
}

struct NumberInfo {
    bool ok = false;
    bool fraction = false;   // has a decimal part or exponent
    bool thousands = false;  // used the thousands separator
    bool leadingZero = false;
    std::size_t intDigits = 0;
};

NumberInfo parseNumber(const std::string& v, char decimal, char thousands) {
    NumberInfo r;
    std::size_t i = 0;
    if (i < v.size() && (v[i] == '+' || v[i] == '-')) ++i;
    std::size_t expPos = v.find_first_of("eE", i);
    const std::size_t mantEnd = expPos == std::string::npos ? v.size() : expPos;
    if (expPos != std::string::npos) {
        std::size_t j = expPos + 1;
        if (j < v.size() && (v[j] == '+' || v[j] == '-')) ++j;
        if (!allDigits(v, j, v.size())) return r;
        r.fraction = true;
    }
    const std::size_t dec = v.find(decimal, i);
    const std::size_t intEnd = (dec == std::string::npos || dec > mantEnd) ? mantEnd : dec;
    if (intEnd < mantEnd) {  // fraction digits
        if (!allDigits(v, intEnd + 1, mantEnd)) return r;
        r.fraction = true;
    }
    if (intEnd == i) {  // ".5"
        if (!r.fraction || intEnd + 1 >= mantEnd) return r;
        r.ok = true;
        return r;
    }
    if (allDigits(v, i, intEnd)) {
        r.intDigits = intEnd - i;
        r.leadingZero = r.intDigits > 1 && v[i] == '0';
        r.ok = true;
        return r;
    }
    // thousands groups: d{1,3}(T ddd)+
    if (thousands == 0) return r;
    std::size_t first = v.find(thousands, i);
    if (first == std::string::npos || first > intEnd || first - i < 1 || first - i > 3 || !allDigits(v, i, first)) return r;
    std::size_t p = first;
    while (p < intEnd) {
        if (v[p] != thousands || p + 4 > intEnd || !allDigits(v, p + 1, p + 4)) return r;
        p += 4;
    }
    r.ok = true;
    r.thousands = true;
    r.intDigits = intEnd - i;
    return r;
}

bool isBool(const std::string& v) {
    std::string l = v;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return l == "true" || l == "false";
}

// Dates and times are read as digit groups and separators, e.g. "2021/08/01 00:10:00.000"
// → groups 2021,08,01,00,10,00,000 and separators / / ' ' : : .
struct DateInfo {
    enum Kind { None, Date, Timestamp, Time, Duration, MinSec } kind = None;
    std::string tmpl;        // format with "%A" / "%B" for the two non-year date parts when ambiguous
    bool canDayFirst = false, canMonthFirst = false;  // only for year-last dates
};

bool inRange(int v, int lo, int hi) { return v >= lo && v <= hi; }

// Time part starting at `p` ("HH:MM", "HH:MM:SS", "HH:MM:SS.fff", optional trailing Z).
bool parseTimePart(const std::string& v, std::size_t p, std::string& fmt, int maxHour = 23, std::size_t maxHourDigits = 2) {
    auto group = [&](std::size_t& q, int& value, std::size_t minD, std::size_t maxD) {
        const std::size_t b = q;
        while (q < v.size() && std::isdigit(static_cast<unsigned char>(v[q]))) ++q;
        if (q - b < minD || q - b > maxD) return false;
        value = std::stoi(v.substr(b, q - b));
        return true;
    };
    int h = 0, m = 0, s = 0;
    if (!group(p, h, 1, maxHourDigits) || !inRange(h, 0, maxHour)) return false;
    if (p >= v.size() || v[p] != ':') return false;
    ++p;
    if (!group(p, m, 2, 2) || !inRange(m, 0, 59)) return false;
    fmt = "%H:%M";
    if (p < v.size() && v[p] == ':') {
        ++p;
        if (!group(p, s, 2, 2) || !inRange(s, 0, 60)) return false;
        fmt += ":%S";
        if (p < v.size() && v[p] == '.') {
            ++p;
            int frac = 0;
            const std::size_t b = p;
            if (!group(p, frac, 1, 9)) return false;
            fmt += (p - b) <= 3 ? ".%g" : ".%f";
        }
    }
    if (p < v.size() && v[p] == 'Z') { fmt += "Z"; ++p; }
    return p == v.size();
}

DateInfo classifyDate(const std::string& v) {
    DateInfo r;
    if (v.size() < 4 || v.size() > 40) return r;
    // "MM:SS.f" (minutes:seconds, the hour lost by a spreadsheet export), e.g. "40:00.0"
    if (v.size() >= 7 && std::isdigit(static_cast<unsigned char>(v[0])) && v[2] == ':' && v[5] == '.' &&
        allDigits(v, 0, 2) && allDigits(v, 3, 5) && allDigits(v, 6, v.size())) {
        r.kind = DateInfo::MinSec;
        return r;
    }
    std::string tfmt;
    if (parseTimePart(v, 0, tfmt)) {
        r.kind = DateInfo::Time;
        r.tmpl = tfmt;
        return r;
    }
    if (parseTimePart(v, 0, tfmt, 999999, 6)) {  // "27:13:00": a duration, not a time of day
        r.kind = DateInfo::Duration;
        return r;
    }
    // date: three digit groups separated by the same char in - / .
    std::size_t p = 0;
    std::array<std::string, 3> g;
    char sep = 0;
    for (int k = 0; k < 3; ++k) {
        const std::size_t b = p;
        while (p < v.size() && std::isdigit(static_cast<unsigned char>(v[p]))) ++p;
        if (p == b || p - b > 4) return r;
        g[k] = v.substr(b, p - b);
        if (k < 2) {
            if (p >= v.size()) return r;
            const char c = v[p];
            if (c != '-' && c != '/' && c != '.') return r;
            if (sep == 0) sep = c;
            else if (c != sep) return r;
            ++p;
        }
    }
    const std::string s(1, sep);
    std::string dfmt;
    if (g[0].size() == 4) {
        if (g[1].size() > 2 || g[2].size() > 2 || !inRange(std::stoi(g[1]), 1, 12) || !inRange(std::stoi(g[2]), 1, 31)) return r;
        dfmt = "%Y" + s + "%m" + s + "%d";
    } else if (g[2].size() == 4) {
        if (g[0].size() > 2 || g[1].size() > 2) return r;
        const int a = std::stoi(g[0]), b = std::stoi(g[1]);
        r.canDayFirst = inRange(a, 1, 31) && inRange(b, 1, 12);
        r.canMonthFirst = inRange(a, 1, 12) && inRange(b, 1, 31);
        if (!r.canDayFirst && !r.canMonthFirst) return r;
        dfmt = "%A" + s + "%B" + s + "%Y";
    } else {
        return r;  // two-digit years are not guessed
    }
    if (p == v.size()) {
        r.kind = DateInfo::Date;
        r.tmpl = dfmt;
        return r;
    }
    if (v[p] != ' ' && v[p] != 'T') return r;
    const char tsep = v[p];
    if (!parseTimePart(v, p + 1, tfmt)) return r;
    r.kind = DateInfo::Timestamp;
    r.tmpl = dfmt + std::string(1, tsep) + tfmt;
    return r;
}

}  // namespace

std::string timestampDatePart(const std::string& fmt) {
    const auto h = fmt.find("%H");
    return h == std::string::npos || h == 0 ? fmt : fmt.substr(0, h - 1);
}

namespace {

std::string resolveOrder(std::string tmpl, bool dayFirst) {
    auto rep = [&](const std::string& from, const std::string& to) {
        const auto pos = tmpl.find(from);
        if (pos != std::string::npos) tmpl.replace(pos, from.size(), to);
    };
    rep("%A", dayFirst ? "%d" : "%m");
    rep("%B", dayFirst ? "%m" : "%d");
    return tmpl;
}

const std::set<std::string>& nullTokenSet() {
    static const std::set<std::string> s{"NaN", "nan", "NA", "N/A", "n/a", "null", "NULL", "None", "-", "--", "#N/A"};
    return s;
}

struct ColumnAcc {
    std::uint64_t empty = 0, total = 0;  // total = non-empty, non-null-token values
    std::map<std::string, std::uint64_t> nullTokens;
    std::uint64_t ints = 0, doubles = 0, thousands = 0, bools = 0, minSec = 0, leadingZero = 0, durations = 0;
    std::uint64_t commaDecimalLike = 0, dotDecimalLike = 0;
    // date templates → counts; day/month evidence per template
    struct T { std::uint64_t n = 0, dayOnly = 0, monthOnly = 0, both = 0; DateInfo::Kind kind = DateInfo::None; };
    std::map<std::string, T> dates;
    std::vector<std::string> values;  // kept for the second pass (bounded by the sample)
};

}  // namespace

std::vector<std::string> cleanColumnNames(const std::vector<std::string>& raw) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        std::string s;
        for (char c : raw[i]) s += (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
        if (i == 0) {
            const auto b = s.find_first_not_of(' ');
            if (b != std::string::npos && s[b] == '#') {
                const auto e = s.find_first_not_of('#', b);
                s = e == std::string::npos ? std::string() : s.substr(e);
            }
        }
        std::string collapsed;
        for (char c : s) {
            if (c == ' ' && (collapsed.empty() || collapsed.back() == ' ')) continue;
            collapsed += c;
        }
        while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
        if (collapsed.empty()) collapsed = "column_" + std::to_string(i + 1);
        std::string key = collapsed;
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        std::string name = collapsed;
        for (int n = 2; seen.count(key); ++n) {
            name = collapsed + "_" + std::to_string(n);
            key = name;
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        }
        seen.insert(key);
        out.push_back(name);
    }
    return out;
}

Status checkCsvColumnCount(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return Status::ok();  // the import reports a file it cannot open
    std::array<std::size_t, 4> fields{};  // , ; tab |
    constexpr std::size_t kMaxBytes = 64u << 20;
    std::string chunk(1u << 20, '\0');
    bool lineEnded = false;
    for (std::size_t read = 0; read < kMaxBytes && f && !lineEnded;) {
        f.read(chunk.data(), std::streamsize(chunk.size()));
        const auto n = static_cast<std::size_t>(f.gcount());
        read += n;
        for (std::size_t i = 0; i < n && !lineEnded; ++i) {
            const char c = chunk[i];
            lineEnded = c == '\n';
            fields[0] += c == ',';
            fields[1] += c == ';';
            fields[2] += c == '\t';
            fields[3] += c == '|';
        }
        if (n == 0) break;
    }
    const std::size_t columns = *std::max_element(fields.begin(), fields.end()) + 1;
    if (columns <= kMaxCsvColumns) return Status::ok();
    return Status{ErrorCode::InvalidArgument, "The first line of " + pathText(path) + " has about " + countOf(columns, "column", "columns") +
                                                  "; at most " + countOf(kMaxCsvColumns, "column", "columns") +
                                                  " can be imported. Keep only the columns you need, or split the file."};
}

Result<CsvSniffResult> sniffCsv(const fs::path& path, const CsvSniffOptions& opt) {
    auto cancelled = [&] { return opt.token && opt.token->isCancelled(); };
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return Status{ErrorCode::NotFound, "not a file: " + pathText(path)};
    EDA_RETURN_IF_ERROR(checkCsvColumnCount(path));
    CsvSniffResult res;
    res.fileBytes = fs::file_size(path, ec);
    if (ec) return Status{ErrorCode::IoError, "cannot read the size of " + pathText(path) + ": " + ec.message()};
    std::ifstream f(path, std::ios::binary);
    if (!f) return Status{ErrorCode::IoError, "cannot open " + pathText(path)};
    auto readAt = [&](std::uint64_t off, std::size_t n) {
        std::string buf(n, '\0');
        f.clear();
        f.seekg(static_cast<std::streamoff>(off));
        f.read(buf.data(), static_cast<std::streamsize>(n));
        buf.resize(static_cast<std::size_t>(f.gcount()));
        return buf;
    };

    // ---- sample + encoding
    std::vector<Segment> segs;
    const std::uint64_t budget = opt.headBytes + std::uint64_t(opt.chunks) * opt.chunkBytes;
    std::string head = readAt(0, static_cast<std::size_t>(std::min<std::uint64_t>(res.fileBytes, res.fileBytes <= budget ? res.fileBytes : opt.headBytes)));
    res.sampledWholeFile = res.fileBytes <= budget;
    bool utf16 = false, utf16be = false;
    std::size_t bom = 0;
    if (head.size() >= 3 && head.compare(0, 3, "\xEF\xBB\xBF") == 0) bom = 3;
    else if (head.size() >= 2 && head.compare(0, 2, "\xFF\xFE") == 0) { utf16 = true; bom = 2; }
    else if (head.size() >= 2 && head.compare(0, 2, "\xFE\xFF") == 0) { utf16 = utf16be = true; bom = 2; }
    if (utf16) {
        res.dialect.encoding = "utf-16";
        if (!res.sampledWholeFile) {
            // Only the head is sampled: chunk boundaries in UTF-16 are not line-safe here.
            if (head.size() % 2) head.pop_back();
        }
        std::string text = utf16ToUtf8(head.substr(bom), utf16be);
        if (!res.sampledWholeFile) text = wholeLines(text, true);
        segs.push_back({std::move(text), true});
        res.sampledWholeFile = res.fileBytes <= opt.headBytes;
        res.warnings.push_back({"encoding_utf16", "info", "", 0,
                                "The file is UTF-16; it is read as UTF-16 and only its first " + fmtMB(head.size()) + " were sampled."});
    } else {
        std::string text = head.substr(bom);
        if (!res.sampledWholeFile) text = wholeLines(text, true);
        segs.push_back({std::move(text), true});
        if (!res.sampledWholeFile && opt.chunks > 0) {
            const std::uint64_t rest = res.fileBytes - opt.headBytes;
            for (int k = 1; k <= opt.chunks; ++k) {
                const std::uint64_t off = opt.headBytes + rest * std::uint64_t(k) / std::uint64_t(opt.chunks + 1);
                std::string chunk = wholeLines(readAt(off, opt.chunkBytes), false);
                if (!chunk.empty()) segs.push_back({std::move(chunk), false});
                if (cancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
            }
        }
        bool utf8 = true;
        for (const auto& s : segs) utf8 = utf8 && validUtf8(s.text);
        if (opt.forceEncoding == "utf-8" && !utf8) {
            res.warnings.push_back({"encoding_forced", "warning", "", 0,
                                    "UTF-8 was chosen but the file has bytes that are not UTF-8; they will not read correctly."});
        }
        if (opt.forceEncoding == "latin-1") utf8 = false;
        else if (opt.forceEncoding == "utf-8") utf8 = true;
        if (!utf8) {
            res.dialect.encoding = "latin-1";
            for (auto& s : segs) s.text = latin1ToUtf8(s.text);
            res.warnings.push_back({"encoding_latin1", "warning", "", 0,
                                    "The file is not valid UTF-8; it is read as Latin-1 (ISO-8859-1). Check accented letters and symbols such as ° in the preview."});
        }
    }
    for (const auto& s : segs) res.sampledBytes += s.text.size();
    if (segs.front().text.empty()) return Status{ErrorCode::InvalidArgument, "the file is empty: " + pathText(path)};

    // ---- delimiter: the candidate giving the most records with the same (>1) field count
    const std::string& headText = segs.front().text;
    char bestDelim = ',';
    std::size_t bestScore = 0;
    for (char d : {',', ';', '\t', '|'}) {
        const auto recs = parseRecords(headText, d, res.dialect.quote, 400);
        std::map<std::size_t, std::size_t> freq;
        for (const auto& r : recs) {
            if (!r.blank && r.fields.size() > 1) ++freq[r.fields.size()];
        }
        std::size_t score = 0;
        for (const auto& [n, c] : freq) score = std::max(score, c);
        if (score > bestScore) { bestScore = score; bestDelim = d; }
    }
    if (opt.forceDelimiter) bestDelim = opt.forceDelimiter;
    res.dialect.delimiter = bestDelim;
    const char D = bestDelim, Q = res.dialect.quote;

    auto headRecs = parseRecords(headText, D, Q, SIZE_MAX);
    if (cancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
    std::map<std::size_t, std::size_t> freq;
    for (const auto& r : headRecs) {
        if (!r.blank) ++freq[r.fields.size()];
    }
    std::size_t M = 1, Mc = 0;
    for (const auto& [n, c] : freq) {
        if (c > Mc || (c == Mc && n > M)) { M = n; Mc = c; }
    }

    // ---- preamble: records before the first non-empty record with M fields that is followed by M-field records
    std::size_t h = 0;
    if (opt.forceSkipLines >= 0) {
        // the user's header (or first data row) is the first non-blank record after the skipped lines
        while (h < headRecs.size() && (headRecs[h].blank || headRecs[h].line - 1 < opt.forceSkipLines)) ++h;
        if (h >= headRecs.size()) return Status{ErrorCode::InvalidArgument, "nothing left after skipping " + std::to_string(opt.forceSkipLines) + " lines"};
        M = headRecs[h].fields.size();
    }
    for (; opt.forceSkipLines < 0 && h < headRecs.size(); ++h) {
        const auto& r = headRecs[h];
        if (r.blank || r.fields.size() != M) continue;
        const auto filled = std::size_t(std::count_if(r.fields.begin(), r.fields.end(), [](const std::string& x) { return !trim(x).empty(); }));
        if (filled == 0) continue;
        if (M >= 4 && filled <= 2 && filled * 2 < M) continue;  // a title line padded to full width (converted Excel reports)
        std::size_t good = 0, seen = 0;
        for (std::size_t j = h + 1; j < headRecs.size() && seen < 5; ++j) {
            if (headRecs[j].blank) continue;
            ++seen;
            if (headRecs[j].fields.size() == M) ++good;
        }
        if (seen == 0 || good * 2 >= seen) break;  // at least half of the next records match
    }
    if (h >= headRecs.size()) h = 0;
    res.dialect.skipLines = headRecs.empty() ? 0 : headRecs[h].line - 1;
    for (std::size_t i = 0; i < h && res.preamble.size() < 20; ++i) {
        std::string line;
        for (std::size_t k = 0; k < headRecs[i].fields.size(); ++k) line += (k ? std::string(1, D) : "") + headRecs[i].fields[k];
        res.preamble.push_back(line);
    }

    // ---- collect data cells (head after the candidate header + chunks)
    std::vector<ColumnAcc> acc(M);
    std::uint64_t ragged = 0, raggedFirstCount = 0;
    std::vector<std::vector<std::string>> firstRows;  // for the preview (raw)
    for (const auto& r : headRecs) {
        for (const auto& fld : r.fields) res.dialect.quotedNewlines = res.dialect.quotedNewlines || fld.find('\n') != std::string::npos;
    }
    auto addRecord = [&](const Record& r) {
        if (r.blank) return;
        if (r.fields.size() != M) {
            if (ragged++ == 0) raggedFirstCount = r.fields.size();
            return;
        }
        ++res.sampledRows;
        for (std::size_t c = 0; c < M; ++c) acc[c].values.push_back(trim(r.fields[c]));
    };
    const Record headerCandidate = headRecs.empty() ? Record{} : headRecs[h];
    for (std::size_t i = h + 1; i < headRecs.size(); ++i) {
        addRecord(headRecs[i]);
        if (!headRecs[i].blank && headRecs[i].fields.size() == M && firstRows.size() < std::size_t(opt.previewRows)) firstRows.push_back(headRecs[i].fields);
    }
    for (std::size_t s = 1; s < segs.size(); ++s) {
        for (const auto& r : parseRecords(segs[s].text, D, Q, SIZE_MAX)) addRecord(r);
        if (cancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
    }

    // ---- decimal separator: comma decimals only when the delimiter is not a comma
    std::uint64_t commaDec = 0, dotDec = 0;
    auto decimalLike = [](const std::string& v, char sepc) {
        std::size_t i = (!v.empty() && (v[0] == '-' || v[0] == '+')) ? 1 : 0;
        const auto p = v.find(sepc, i);
        return p != std::string::npos && p > i && allDigits(v, i, p) && allDigits(v, p + 1, v.size()) && v.find(sepc, p + 1) == std::string::npos;
    };
    for (const auto& a : acc) {
        for (const auto& v : a.values) {
            if (D != ',' && decimalLike(v, ',')) ++commaDec;
            if (decimalLike(v, '.')) ++dotDec;
        }
    }
    res.dialect.decimal = (D != ',' && commaDec > dotDec) ? ',' : '.';
    const char T = res.dialect.decimal == ',' ? '.' : ',';

    // ---- classify every value
    auto classify = [&](ColumnAcc& a) {
        for (const auto& v : a.values) {
            if (v.empty()) { ++a.empty; continue; }
            if (nullTokenSet().count(v)) { ++a.nullTokens[v]; continue; }
            ++a.total;
            if (isBool(v)) { ++a.bools; continue; }
            const NumberInfo n = parseNumber(v, res.dialect.decimal, T);
            if (n.ok) {
                if (n.leadingZero && !n.fraction) { ++a.leadingZero; continue; }  // codes such as "007" stay text
                if (n.fraction || n.intDigits > 18) ++a.doubles; else ++a.ints;
                if (n.thousands) ++a.thousands;
                continue;
            }
            const DateInfo d = classifyDate(v);
            if (d.kind == DateInfo::MinSec) { ++a.minSec; continue; }
            if (d.kind == DateInfo::Duration) { ++a.durations; continue; }
            if (d.kind != DateInfo::None) {
                auto& t = a.dates[d.tmpl];
                t.kind = d.kind;
                ++t.n;
                if (d.canDayFirst && d.canMonthFirst) ++t.both;
                else if (d.canDayFirst) ++t.dayOnly;
                else if (d.canMonthFirst) ++t.monthOnly;
            }
        }
    };
    std::vector<std::string> headerCells = headerCandidate.fields;
    headerCells.resize(M);
    for (auto& a : acc) {
        classify(a);
        if (cancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
    }

    // ---- decide kinds
    std::vector<ColumnGuess> cols(M);
    std::vector<bool> ambiguousOrder(M, false), minSecCol(M, false);
    std::map<std::string, std::uint64_t> usedNullTokens;
    for (std::size_t c = 0; c < M; ++c) {
        ColumnAcc& a = acc[c];
        ColumnGuess& g = cols[c];
        g.values = a.total;
        g.nulls = a.empty;
        for (const auto& [tok, n] : a.nullTokens) g.nulls += n;
        if (a.total == 0) { g.kind = ColumnKind::Text; continue; }
        // best date template
        std::string bestT;
        std::uint64_t bestTn = 0;
        for (const auto& [t, info] : a.dates) {
            if (info.n > bestTn) { bestTn = info.n; bestT = t; }
        }
        const std::uint64_t numeric = a.ints + a.doubles;
        struct Cand { ColumnKind kind; std::uint64_t n; };
        std::vector<Cand> cands{{numeric && a.doubles ? ColumnKind::Double : ColumnKind::Integer, numeric},
                                {ColumnKind::Boolean, a.bools}};
        if (a.durations) {  // times of day and longer durations together: a duration column
            std::uint64_t times = 0;
            for (const auto& [t, info] : a.dates) times += info.kind == DateInfo::Time ? info.n : 0;
            cands.push_back({ColumnKind::Duration, a.durations + times});
        }
        if (bestTn) {
            const auto k = a.dates[bestT].kind;
            std::uint64_t n = bestTn;
            if (k == DateInfo::Timestamp) {  // date-only values in a timestamp column are midnight
                const auto it = a.dates.find(timestampDatePart(bestT));
                if (it != a.dates.end() && it->second.kind == DateInfo::Date) n += it->second.n;
            }
            cands.push_back({k == DateInfo::Date ? ColumnKind::Date : k == DateInfo::Time ? ColumnKind::Time : ColumnKind::Timestamp, n});
        }
        const auto best = *std::max_element(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.n < y.n; });
        if (a.minSec >= kDominance * double(a.total)) {
            g.kind = ColumnKind::Text;
            minSecCol[c] = true;
        } else if (best.n > 0 && double(best.n) >= kDominance * double(a.total)) {
            g.kind = best.kind;
            g.nonConforming = a.total - best.n;
            if (g.kind == ColumnKind::Integer || g.kind == ColumnKind::Double) g.thousands = a.thousands > 0;
            if (g.kind == ColumnKind::Date || g.kind == ColumnKind::Timestamp || g.kind == ColumnKind::Time) {
                const auto& t = a.dates[bestT];
                bool dayFirst = true;
                if (bestT.find("%A") != std::string::npos) {
                    if (t.dayOnly && t.monthOnly) {  // both orders occur: not one format
                        g.kind = ColumnKind::Text;
                        g.nonConforming = 0;
                        res.warnings.push_back({"mixed_date_formats", "warning", "", 0, ""});
                        res.warnings.back().column = "#" + std::to_string(c);
                    } else if (t.monthOnly) {
                        dayFirst = false;
                    } else if (!t.dayOnly) {
                        ambiguousOrder[c] = true;  // every value fits both: day-first chosen
                    }
                }
                if (g.kind != ColumnKind::Text) g.format = resolveOrder(bestT, dayFirst);
            }
        } else {
            g.kind = ColumnKind::Text;
        }
        if (g.kind != ColumnKind::Text) {
            for (const auto& [tok, n] : a.nullTokens) usedNullTokens[tok] += n;
        }
        if (g.nonConforming) {  // the first value that does not fit
            for (const auto& v : a.values) {
                if (v.empty() || nullTokenSet().count(v)) continue;
                bool fits = false;
                switch (g.kind) {
                    case ColumnKind::Integer:
                    case ColumnKind::Double: {
                        const auto n = parseNumber(v, res.dialect.decimal, T);
                        fits = n.ok && !(n.leadingZero && !n.fraction);
                        break;
                    }
                    case ColumnKind::Boolean: fits = isBool(v); break;
                    case ColumnKind::Duration: {
                        const auto d = classifyDate(v);
                        fits = d.kind == DateInfo::Duration || d.kind == DateInfo::Time;
                        break;
                    }
                    default: {
                        const auto d = classifyDate(v);
                        const std::string want = d.kind == DateInfo::Date && g.kind == ColumnKind::Timestamp ? timestampDatePart(g.format) : g.format;
                        fits = d.kind != DateInfo::None && d.kind != DateInfo::MinSec &&
                               (resolveOrder(d.tmpl, true) == want || resolveOrder(d.tmpl, false) == want);
                    }
                }
                if (!fits) { g.example = v; break; }
            }
        }
    }

    // ---- header decision: the candidate row is a header when, for some typed column, its cell
    //      does not fit the type; or when every column is text and its cells are distinct and non-empty.
    bool header = false, anyTyped = false;
    for (std::size_t c = 0; c < M; ++c) {
        if (cols[c].kind == ColumnKind::Text) continue;
        anyTyped = true;
        ColumnAcc probe;
        probe.values = {trim(headerCells[c])};
        classify(probe);
        const bool fits = probe.total == 0 ||
                          (cols[c].kind == ColumnKind::Integer && probe.ints) || (cols[c].kind == ColumnKind::Double && probe.ints + probe.doubles) ||
                          (cols[c].kind == ColumnKind::Boolean && probe.bools) || !probe.dates.empty() || probe.durations;
        if (!fits) { header = true; break; }
    }
    if (!anyTyped) {
        std::set<std::string> distinct;
        bool nonEmpty = true;
        for (const auto& cell : headerCells) {
            nonEmpty = nonEmpty && !trim(cell).empty();
            distinct.insert(trim(cell));
        }
        header = nonEmpty && distinct.size() == headerCells.size();
    }
    if (opt.forceHeader >= 0) header = opt.forceHeader == 1;
    res.dialect.header = header;
    std::vector<std::string> raw = headerCells;
    if (!header) {
        // The candidate row is data: it stays in the preview and was not classified (one row; the
        // kinds come from the rest of the sample).
        for (std::size_t c = 0; c < M; ++c) raw[c] = "column_" + std::to_string(c + 1);
        firstRows.insert(firstRows.begin(), headerCandidate.fields);
        if (firstRows.size() > std::size_t(opt.previewRows)) firstRows.pop_back();
    }
    const auto names = cleanColumnNames(raw);
    for (std::size_t c = 0; c < M; ++c) {
        cols[c].rawName = header ? headerCells[c] : raw[c];
        cols[c].name = names[c];
    }
    for (auto& w : res.warnings) {  // resolve "#<index>" placeholders now that names exist
        if (!w.column.empty() && w.column[0] == '#') {
            const auto idx = std::stoul(w.column.substr(1));
            w.column = cols[idx].name;
            w.message = "Column \"" + w.column + "\" mixes day-first and month-first dates; it is kept as text.";
        }
    }
    res.columns = cols;
    res.preview = std::move(firstRows);
    for (const auto& [tok, n] : usedNullTokens) res.dialect.nullTokens.push_back(tok);
    if (std::any_of(cols.begin(), cols.end(), [](const ColumnGuess& g) { return g.thousands; })) res.dialect.thousands = T;

    // ---- warnings
    auto warn = [&](std::string code, std::string sev, std::string col, std::uint64_t n, std::string msg) {
        res.warnings.push_back({std::move(code), std::move(sev), std::move(col), n, std::move(msg)});
    };
    if (std::string many = manyColumnsWarning(res.columns.size()); !many.empty()) warn("many_columns", "warning", "", res.columns.size(), std::move(many));
    const std::string inSample = res.sampledWholeFile ? "" : " in the sample";
    if (!res.sampledWholeFile) {
        warn("sampled", "info", "", res.sampledBytes,
             "Detected on " + fmtMB(res.sampledBytes) + " sampled from " + fmtMB(res.fileBytes) +
                 " (start of the file plus " + std::to_string(segs.size() - 1) + " spread chunks); counts below are for the sample.");
    }
    if (res.dialect.skipLines > 0) {
        warn("preamble_skipped", "info", "", std::uint64_t(res.dialect.skipLines),
             countOf(res.dialect.skipLines, "line", "lines") + " before the " + (header ? "header" : "data") +
                 " are skipped" + (res.preamble.empty() ? "" : " (first: \"" + res.preamble.front().substr(0, 80) + "\")") + ".");
    }
    if (header && !headerCells.empty() && trim(headerCells[0]).rfind('#', 0) == 0) {
        warn("header_comment_prefix", "info", cols[0].name, 0, "The header line starts with \"#\"; the first column is named \"" + cols[0].name + "\".");
    }
    if (!header) warn("no_header", "info", "", 0, "No header row found; columns are named column_1 … column_" + std::to_string(M) + ".");
    std::uint64_t lineBreakNames = 0, renamed = 0;
    for (std::size_t c = 0; header && c < M; ++c) {
        if (cols[c].rawName.find('\n') != std::string::npos) ++lineBreakNames;
        const auto stripped = cleanColumnNames({cols[c].rawName});
        if (trim(cols[c].rawName).empty() || (c > 0 && stripped[0] != cols[c].name)) ++renamed;
    }
    if (lineBreakNames) warn("header_line_breaks", "info", "", lineBreakNames, countOf(lineBreakNames, "column name contains", "column names contain") + " line breaks; they are joined with spaces.");
    if (renamed) warn("header_renamed", "warning", "", renamed, countOf(renamed, "column name was", "column names were") + " empty or repeated and renamed (suffix _2, _3 …).");
    if (res.dialect.decimal == ',') warn("decimal_comma", "info", "", commaDec, "Numbers use a decimal comma (e.g. 12,5).");
    if (ragged) {
        warn("ragged_rows", "warning", "", ragged,
             countOf(ragged, "row", "rows") + inSample + (ragged == 1 ? " has" : " have") + " a different number of fields than the header (" +
                 std::to_string(M) + "; first one has " + std::to_string(raggedFirstCount) + "). They are filled with empty cells.");
    }
    if (!usedNullTokens.empty()) {
        std::string list;
        std::uint64_t total = 0;
        for (const auto& [tok, n] : usedNullTokens) {
            list += (list.empty() ? "" : ", ") + ("\"" + tok + "\" ×" + std::to_string(n));
            total += n;
        }
        warn("null_tokens", "info", "", total, "Read as empty (missing) values: " + list + inSample + ".");
    }
    for (std::size_t c = 0; c < M; ++c) {
        const auto& g = cols[c];
        if (g.thousands) {
            warn("thousands_separator", "warning", g.name, acc[c].thousands,
                 countOf(acc[c].thousands, "value", "values") + inSample + " in \"" + g.name + (acc[c].thousands == 1 ? "\" uses" : "\" use") + " a thousands separator (e.g. 1" +
                     std::string(1, T) + "037); it is removed so they are read as numbers.");
        }
        if (ambiguousOrder[c]) {
            warn("ambiguous_date_order", "warning", g.name, 0,
                 "Every date" + inSample + " in \"" + g.name + "\" fits both day-first and month-first; day-first (" + g.format +
                     ") is used. Check the preview.");
        }
        if (minSecCol[c]) {
            warn("time_without_hour", "warning", g.name, acc[c].minSec,
                 "\"" + g.name + "\" holds values like \"40:00.0\" (minutes:seconds): the hour is missing, probably lost in a spreadsheet export. Kept as text.");
        }
        if (g.nonConforming) {
            warn("non_conforming", "warning", g.name, g.nonConforming,
                 countOf(g.nonConforming, "value", "values") + inSample + " in \"" + g.name + (g.nonConforming == 1 ? "\" is not " : "\" are not ") + toString(g.kind) +
                     (g.example.empty() ? "" : " (e.g. \"" + g.example.substr(0, 40) + "\")") + "; they become empty.");
        }
        if (g.values == 0 && res.sampledRows > 0) warn("empty_column", "info", g.name, 0, "\"" + g.name + "\" is empty" + inSample + ".");
    }
    return res;
}

std::string decodeTextBytes(const std::string& b) {
    if (b.rfind("\xEF\xBB\xBF", 0) == 0) return b.substr(3);
    if (b.rfind("\xFF\xFE", 0) == 0 || b.rfind("\xFE\xFF", 0) == 0) return utf16ToUtf8(b.substr(2), b[0] == '\xFE');
    return validUtf8(b) ? b : latin1ToUtf8(b);
}

}  // namespace eda::data
