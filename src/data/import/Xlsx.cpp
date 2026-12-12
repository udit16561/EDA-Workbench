#include "data/import/Xlsx.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <system_error>

#include "data/import/ZipXml.h"

namespace eda::data {
namespace fs = std::filesystem;

using namespace zipxml;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

// ---------------------------------------------------------------- workbook parts

struct Workbook {
    bool date1904 = false;
    std::vector<std::pair<std::string, std::string>> sheets;  // name, part path
    std::vector<std::string> shared;
    std::vector<int> xfDateKind;  // per cellXfs index: 0 none, bit 1 date, bit 2 time
};

std::string resolveTarget(const std::string& target) {
    if (!target.empty() && target[0] == '/') return target.substr(1);
    if (target.rfind("xl/", 0) == 0) return target;
    return "xl/" + target;
}

Status readWorkbook(Zip& zip, Workbook& wb, bool withStrings) {
    EDA_ASSIGN_OR_RETURN(std::string rels, zip.read("xl/_rels/workbook.xml.rels"));
    std::map<std::string, std::string> relTarget;
    {
        XmlScanner x(rels);
        Tag t;
        while (x.next(t)) {
            if (t.name == "Relationship" && !t.end) relTarget[t.attrs["Id"]] = t.attrs["Target"];
        }
    }
    EDA_ASSIGN_OR_RETURN(std::string book, zip.read("xl/workbook.xml"));
    {
        XmlScanner x(book);
        Tag t;
        while (x.next(t)) {
            if (t.end) continue;
            if (t.name == "workbookPr") {
                const std::string v = lower(t.attrs["date1904"]);
                wb.date1904 = v == "1" || v == "true";
            } else if (t.name == "sheet") {
                const auto it = relTarget.find(t.attrs["id"]);
                if (it != relTarget.end()) wb.sheets.emplace_back(t.attrs["name"], resolveTarget(it->second));
            }
        }
    }
    if (!withStrings) return Status::ok();
    if (zip.has("xl/sharedStrings.xml")) {
        EDA_ASSIGN_OR_RETURN(std::string ss, zip.read("xl/sharedStrings.xml"));
        XmlScanner x(ss);
        Tag t;
        std::string text, cur;
        bool inSi = false, inT = false;
        int rph = 0;
        while (x.next(t, &text)) {
            if (inT && rph == 0) cur += text;
            if (t.name == "si") {
                if (t.end) { wb.shared.push_back(decodeEntities(cur)); inSi = false; }
                else if (t.selfClosing) wb.shared.emplace_back();
                else { inSi = true; cur.clear(); }
            } else if (t.name == "t" && inSi) {
                inT = !t.end && !t.selfClosing;
            } else if (t.name == "rPh") {
                rph += t.end ? -1 : (t.selfClosing ? 0 : 1);  // phonetic runs are not part of the text
            }
        }
    }
    if (zip.has("xl/styles.xml")) {
        EDA_ASSIGN_OR_RETURN(std::string st, zip.read("xl/styles.xml"));
        XmlScanner x(st);
        Tag t;
        std::map<int, int> custom;  // numFmtId -> kind
        bool inXfs = false;
        while (x.next(t)) {
            if (t.name == "numFmt" && !t.end) {
                bool d = false, h = false;
                excelFormatKind(t.attrs["formatCode"], d, h);
                custom[std::atoi(t.attrs["numFmtId"].c_str())] = (d ? 1 : 0) | (h ? 2 : 0);
            } else if (t.name == "cellXfs") {
                inXfs = !t.end && !t.selfClosing;
            } else if (t.name == "xf" && inXfs && !t.end) {
                const int id = std::atoi(t.attrs["numFmtId"].c_str());
                int kind = 0;
                if ((id >= 14 && id <= 17) || (id >= 27 && id <= 36) || (id >= 50 && id <= 58)) kind = 1;  // dates (incl. CJK built-ins)
                else if (id >= 18 && id <= 21) kind = 2;
                else if (id == 22) kind = 3;
                else if (id >= 45 && id <= 47) kind = 2;
                const auto it = custom.find(id);
                if (it != custom.end()) kind = it->second;
                wb.xfDateKind.push_back(kind);
            }
        }
    }
    return Status::ok();
}

// The size of an Excel sheet. A damaged file can name any row or column; the gaps before it are written out.
constexpr long long kMaxRows = 1048576;
constexpr int kMaxColumns = 16384;
// Cells of the table with its empty ones: one value far to the right makes every row that wide.
constexpr long long kMaxCells = 1000000000;

int columnIndex(const std::string& ref) {  // "AB12" -> 27 (0-based); kMaxColumns when it is beyond the last column
    int c = 0;
    for (char ch : ref) {
        if (c > kMaxColumns) return kMaxColumns;
        if (ch >= 'A' && ch <= 'Z') c = c * 26 + (ch - 'A' + 1);
        else if (ch >= 'a' && ch <= 'z') c = c * 26 + (ch - 'a' + 1);
        else break;
    }
    return c - 1;
}

// Line breaks inside a value are written as "\n" only: a "\r\n" inside quotes makes DuckDB take
// "\r\n" as the file's line terminator while our rows end with "\n" (the whole file then reads
// as one line).
void csvField(std::string& out, const std::string& v) {
    if (v.find_first_of(",\"\r\n") == std::string::npos) { out += v; return; }
    out += '"';
    for (std::size_t i = 0; i < v.size(); ++i) {
        const char c = v[i];
        if (c == '\r') {
            if (i + 1 < v.size() && v[i + 1] == '\n') continue;
            out += '\n';
            continue;
        }
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
}

}  // namespace

bool isExcelFile(const fs::path& path) {
    const std::string ext = lower(path.extension().string());
    return ext == ".xlsx" || ext == ".xlsm";
}

void excelFormatKind(const std::string& code, bool& hasDate, bool& hasTime) {
    hasDate = hasTime = false;
    std::string s;
    for (std::size_t i = 0; i < code.size(); ++i) {  // drop quoted text, escapes and [colour]/[$-409] blocks
        const char c = code[i];
        if (c == '"') { const auto e = code.find('"', i + 1); i = e == std::string::npos ? code.size() : e; continue; }
        if (c == '\\' || c == '_' || c == '*') { ++i; continue; }
        if (c == '[') {
            const auto e = code.find(']', i);
            const std::string inner = lower(code.substr(i + 1, e == std::string::npos ? 0 : e - i - 1));
            if (inner == "h" || inner == "hh" || inner == "m" || inner == "mm" || inner == "s" || inner == "ss") hasTime = true;  // elapsed [h]
            i = e == std::string::npos ? code.size() : e;
            continue;
        }
        if (c == ';') break;  // first section only
        s += char(std::tolower(static_cast<unsigned char>(c)));
    }
    if (s.find_first_of("yd") != std::string::npos) hasDate = true;
    if (s.find_first_of("hs") != std::string::npos) hasTime = true;
    // a lone "m"/"mm" is a month next to y/d, minutes next to h/s
    if (!hasDate && !hasTime && s.find('m') != std::string::npos && s.find_first_of("0#") == std::string::npos) hasDate = true;
}

std::string excelSerialToIso(double serial, bool date1904, bool hasDate, bool hasTime) {
    using namespace std::chrono;
    // Outside Excel's dates (up to 9999-12-31): keep the number. This also covers NaN and infinite values.
    if (!(serial >= 0.0 && serial < 2958466.0)) {
        char number[40];
        std::snprintf(number, sizeof number, "%.15g", serial);
        return number;
    }
    const long long totalMs = std::llround(serial * 86400000.0);
    long long days = totalMs / 86400000LL;
    long long ms = totalMs % 86400000LL;
    if (ms < 0) { ms += 86400000LL; --days; }
    char buf[64];
    auto timePart = [&](long long hoursExtra) {
        const long long h = ms / 3600000LL + hoursExtra, m = (ms / 60000LL) % 60, s = (ms / 1000LL) % 60, f = ms % 1000;
        if (f) std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld.%03lld", h, m, s, f);
        else std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld", h, m, s);
        return std::string(buf);
    };
    if (!hasDate) return timePart(days * 24);  // time of day, or a duration over 24 h
    // 1900 system: serial 1 = 1900-01-01 and Excel's fictitious 1900-02-29 is serial 60.
    sys_days base = date1904 ? sys_days{year{1904} / January / 1} : sys_days{year{1899} / December / 30};
    if (!date1904 && days < 61) base += sys_days::duration{1};
    const year_month_day ymd{base + sys_days::duration{days}};
    std::snprintf(buf, sizeof buf, "%04d-%02u-%02u", int(ymd.year()), unsigned(ymd.month()), unsigned(ymd.day()));
    std::string out = buf;
    if (hasTime || ms != 0) out += " " + timePart(0);
    return out;
}

Result<std::vector<XlsxSheetInfo>> listXlsxSheets(const fs::path& path) {
    Zip zip;
    EDA_RETURN_IF_ERROR(zip.open(path));
    Workbook wb;
    EDA_RETURN_IF_ERROR(readWorkbook(zip, wb, false));
    std::vector<XlsxSheetInfo> out;
    for (const auto& [name, part] : wb.sheets) {
        XlsxSheetInfo info{name, {}};
        if (zip.has(part)) {
            // the <dimension> element sits near the top of the part
            auto xml = zip.read(part);
            if (xml.isOk()) {
                XmlScanner x(*xml);
                Tag t;
                for (int k = 0; k < 20 && x.next(t); ++k) {
                    if (t.name == "dimension") { info.dimension = t.attrs["ref"]; break; }
                    if (t.name == "sheetData") break;
                }
            }
        }
        out.push_back(std::move(info));
    }
    if (out.empty()) return Status{ErrorCode::InvalidArgument, "the workbook has no sheets: " + pathText(path)};
    return out;
}

Result<XlsxConvertStats> xlsxSheetToCsv(const fs::path& path, const std::string& sheet, const fs::path& outCsv,
                                        const CancellationToken* token) {
    Zip zip;
    EDA_RETURN_IF_ERROR(zip.open(path));
    Workbook wb;
    EDA_RETURN_IF_ERROR(readWorkbook(zip, wb, true));
    const auto it = std::find_if(wb.sheets.begin(), wb.sheets.end(), [&](const auto& s) { return s.first == sheet; });
    if (it == wb.sheets.end()) return Status{ErrorCode::NotFound, "no sheet named \"" + sheet + "\" in " + pathText(path)};
    EDA_ASSIGN_OR_RETURN(std::string xml, zip.read(it->second));

    // Pass 1: cells per row (sheets are row-ordered, but rows/cells may skip indices).
    XlsxConvertStats st;
    std::vector<std::pair<long long, std::vector<std::pair<int, std::string>>>> rows;
    {
        XmlScanner x(xml);
        Tag t;
        std::string text;
        long long rowNo = 0;
        int col = -1, style = 0, nextCol = 0;
        std::string type, value, inl;
        bool inV = false, inIs = false, inT = false, inCell = false;
        std::uint64_t n = 0;
        auto finishCell = [&] {
            std::string v;
            if (type == "s") {
                const auto idx = std::size_t(std::atol(value.c_str()));
                v = idx < wb.shared.size() ? wb.shared[idx] : std::string();
            } else if (type == "inlineStr") {
                v = decodeEntities(inl);
            } else if (type == "b") {
                v = value == "1" ? "true" : "false";
            } else if (type == "str" || type == "e") {
                v = decodeEntities(value);
            } else if (!value.empty()) {
                const int kind = style >= 0 && std::size_t(style) < wb.xfDateKind.size() ? wb.xfDateKind[std::size_t(style)] : 0;
                if (kind) {
                    v = excelSerialToIso(std::strtod(value.c_str(), nullptr), wb.date1904, kind & 1, kind & 2);
                    ++st.dateCells;
                } else {
                    v = value;
                }
            }
            if (!v.empty()) {
                rows.back().second.emplace_back(col, std::move(v));
                ++st.cells;
                st.columns = std::max(st.columns, col + 1);
            }
        };
        while (x.next(t, &text)) {
            if (inV) value += text;
            if (inT) inl += text;
            if (t.name == "row") {
                if (t.end) continue;
                const auto r = t.attrs.find("r");
                rowNo = r != t.attrs.end() ? std::atoll(r->second.c_str()) : rowNo + 1;
                if (rowNo > kMaxRows)
                    return Status{ErrorCode::InvalidArgument, "the sheet names row " + std::to_string(rowNo) + ", but Excel has only " +
                                                                  std::to_string(kMaxRows) + " rows: the file is damaged"};
                rows.emplace_back(rowNo, std::vector<std::pair<int, std::string>>{});
                nextCol = 0;
                if ((++n & 1023) == 0 && token && token->isCancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
            } else if (t.name == "c") {
                if (t.end) {
                    if (inCell) finishCell();
                    inCell = false;
                    continue;
                }
                if (rows.empty()) rows.emplace_back(++rowNo, std::vector<std::pair<int, std::string>>{});
                const auto r = t.attrs.find("r");
                col = r != t.attrs.end() ? columnIndex(r->second) : nextCol;
                if (col >= kMaxColumns)
                    return Status{ErrorCode::InvalidArgument, "the sheet names a column after the last one of Excel (XFD): the file is damaged"};
                nextCol = col + 1;
                type = t.attrs.count("t") ? t.attrs["t"] : std::string();
                style = t.attrs.count("s") ? std::atoi(t.attrs["s"].c_str()) : 0;
                value.clear();
                inl.clear();
                inCell = !t.selfClosing;
            } else if (t.name == "v") {
                inV = !t.end && !t.selfClosing;
                if (inV) value.clear();
            } else if (t.name == "is") {
                inIs = !t.end && !t.selfClosing;
            } else if (t.name == "t" && inIs) {
                inT = !t.end && !t.selfClosing;
            }
        }
    }

    if (static_cast<long long>(rows.size()) * st.columns > kMaxCells)
        return Status{ErrorCode::InvalidArgument, "the sheet is too large: " + std::to_string(rows.size()) + " rows of " + std::to_string(st.columns) +
                                                      " columns. Delete cells far to the right of the table, or save the sheet as CSV."};

    // Pass 2: write rows at full width; missing rows become blank lines.
    const fs::path tmp = outCsv.string() + ".part";
    std::error_code ec;
    fs::create_directories(outCsv.parent_path(), ec);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return Status{ErrorCode::IoError, "cannot write " + pathText(tmp)};
        long long expect = 1;
        std::string line;
        for (auto& [rowNo, cells] : rows) {
            for (; expect < rowNo; ++expect) { out << '\n'; ++st.rows; }
            expect = rowNo + 1;
            line.clear();
            if (!cells.empty()) {
                std::sort(cells.begin(), cells.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                int c = 0;
                for (const auto& [ci, v] : cells) {
                    for (; c < ci; ++c) line += ',';
                    csvField(line, v);
                }
                for (; c < st.columns - 1; ++c) line += ',';
            }
            out << line << '\n';
            ++st.rows;
        }
        out.close();  // writes the last part
        if (!out) {
            fs::remove(tmp, ec);
            return Status{ErrorCode::IoError, "cannot write " + pathText(tmp) + " (is the disk full?)"};
        }
    }
    fs::rename(tmp, outCsv, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return Status{ErrorCode::IoError, "cannot move the converted sheet to " + pathText(outCsv)};
    }
    return st;
}

}  // namespace eda::data
