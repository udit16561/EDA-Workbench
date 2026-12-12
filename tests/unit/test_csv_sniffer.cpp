// Phase 1 import wizard: CSV dialect and column-type detection (src/data/import/CsvSniffer).
// Synthetic fixtures cover each quirk; the last tests read real files in place
// (owner SAMPLE, Kelmarsh, Penmanshiel; docs/DATASETS.md) and skip when they are absent.
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/CsvSniffer.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::data;

namespace {

const ColumnGuess* col(const CsvSniffResult& r, const std::string& name) {
    for (const auto& c : r.columns) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

const ImportWarning* warning(const CsvSniffResult& r, const std::string& code, const std::string& column = {}) {
    for (const auto& w : r.warnings) {
        if (w.code == code && (column.empty() || w.column == column)) return &w;
    }
    return nullptr;
}

std::string names(const CsvSniffResult& r) {
    std::string s;
    for (const auto& c : r.columns) s += c.name + "|";
    return s;
}

std::string codes(const CsvSniffResult& r) {
    std::string s;
    for (const auto& w : r.warnings) s += w.code + "(" + w.column + ") ";
    return s;
}

CsvSniffResult sniffText(const test::TempDir& dir, const std::string& file, const std::string& text, const CsvSniffOptions& o = {}) {
    const fs::path p = dir / file;
    test::writeText(p, text);
    auto r = sniffCsv(p, o);
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    return r.isOk() ? *r : CsvSniffResult{};
}

}  // namespace

TEST(CsvSniffer, PlainCommaFileWithTypedColumns) {
    test::TempDir dir("sniff-plain");
    std::string csv = "id,ts,speed,ok,name\n";
    for (int i = 0; i < 30; ++i) {
        csv += std::to_string(i) + ",2020-01-0" + std::to_string(1 + i % 9) + "T10:2" + std::to_string(i % 10) + ":00," +
               std::to_string(i) + ".5," + (i % 2 ? "true" : "false") + ",turbine " + std::to_string(i) + "\n";
    }
    const auto r = sniffText(dir, "plain.csv", csv);
    EXPECT_EQ(r.dialect.delimiter, ',');
    EXPECT_TRUE(r.dialect.header);
    EXPECT_EQ(r.dialect.skipLines, 0);
    EXPECT_EQ(r.dialect.encoding, "utf-8");
    ASSERT_EQ(r.columns.size(), 5u) << names(r);
    EXPECT_EQ(r.columns[0].kind, ColumnKind::Integer);
    EXPECT_EQ(r.columns[1].kind, ColumnKind::Timestamp);
    EXPECT_EQ(r.columns[1].format, "%Y-%m-%dT%H:%M:%S");
    EXPECT_EQ(r.columns[2].kind, ColumnKind::Double);
    EXPECT_EQ(r.columns[3].kind, ColumnKind::Boolean);
    EXPECT_EQ(r.columns[4].kind, ColumnKind::Text);
    EXPECT_TRUE(r.sampledWholeFile);
    EXPECT_EQ(r.sampledRows, 30u);
    EXPECT_EQ(r.preview.size(), 30u);
    EXPECT_EQ(warning(r, "sampled"), nullptr);
}

TEST(CsvSniffer, GreenbyteStyleCommentPreambleHashHeaderAndNaN) {
    test::TempDir dir("sniff-greenbyte");
    std::string csv =
        "# This file was exported by Greenbyte at 2022-01-27 22:53:20. Please see https://example.org for more.\n"
        "#\n# Turbine: Kelmarsh 1\n# Time zone: UTC\n#\n"
        "# Data that is missing or is erroneous has been marked with the value \"NaN\"\n#\n"
        "# Date and time,Wind speed (m/s),\"Wind speed, Standard deviation (m/s)\",Power (kW)\n";
    for (int i = 0; i < 40; ++i) {
        const std::string mm = (i % 6 == 0 ? "0" : "") + std::to_string((i % 6) * 10);
        csv += "2020-01-01 0" + std::to_string(i / 6) + ":" + mm + ":00," + (i % 7 == 3 ? "NaN,NaN,NaN" : "5.1,0.4,300.5") + "\n";
    }
    const auto r = sniffText(dir, "greenbyte.csv", csv);
    EXPECT_EQ(r.dialect.skipLines, 7);
    EXPECT_EQ(r.preamble.size(), 7u);
    EXPECT_TRUE(r.dialect.header);
    ASSERT_EQ(r.columns.size(), 4u) << names(r);
    EXPECT_EQ(r.columns[0].name, "Date and time");
    EXPECT_EQ(r.columns[0].rawName, "# Date and time");
    EXPECT_EQ(r.columns[0].kind, ColumnKind::Timestamp);
    EXPECT_EQ(r.columns[0].format, "%Y-%m-%d %H:%M:%S");
    EXPECT_EQ(r.columns[2].name, "Wind speed, Standard deviation (m/s)");
    EXPECT_EQ(r.columns[3].kind, ColumnKind::Double);
    EXPECT_GT(r.columns[3].nulls, 0u);
    EXPECT_EQ(r.dialect.nullTokens, std::vector<std::string>{"NaN"});
    EXPECT_NE(warning(r, "preamble_skipped"), nullptr) << codes(r);
    EXPECT_NE(warning(r, "header_comment_prefix"), nullptr) << codes(r);
    EXPECT_NE(warning(r, "null_tokens"), nullptr) << codes(r);
}

TEST(CsvSniffer, SpreadsheetExportQuirks) {
    // Shapes from the owner's SAMPLE 2023.csv: DD-MM-YYYY dates that are all ambiguous, times that lost
    // their hour ("MM:SS.f"), quoted thousands separators, and a "No data available" placeholder row.
    test::TempDir dir("sniff-quirks");
    std::string csv = "Turbine,Date,Time,Average Active Power 10M (kW),Average Wind Speed 10M (m/s)\n";
    for (int i = 0; i < 100; ++i) {
        const int day = 1 + i / 12;
        csv += "T-062," + std::string(day < 10 ? "0" : "") + std::to_string(day) + "-04-2023," + std::to_string(i % 6) + "0:00.0," +
               (i % 10 == 4 ? "\"1,037.10\"" : "765.2") + ",7.6\n";
    }
    csv += "T-004,No data av,ailable,,\n";
    const auto r = sniffText(dir, "quirks.csv", csv);
    ASSERT_EQ(r.columns.size(), 5u) << names(r);
    const auto* date = col(r, "Date");
    ASSERT_NE(date, nullptr);
    EXPECT_EQ(date->kind, ColumnKind::Date);
    EXPECT_EQ(date->format, "%d-%m-%Y");
    EXPECT_EQ(date->nonConforming, 1u);
    EXPECT_EQ(date->example, "No data av");
    EXPECT_NE(warning(r, "ambiguous_date_order", "Date"), nullptr) << codes(r);
    EXPECT_NE(warning(r, "non_conforming", "Date"), nullptr) << codes(r);
    const auto* time = col(r, "Time");
    ASSERT_NE(time, nullptr);
    EXPECT_EQ(time->kind, ColumnKind::Text);
    EXPECT_NE(warning(r, "time_without_hour", "Time"), nullptr) << codes(r);
    const auto* power = col(r, "Average Active Power 10M (kW)");
    ASSERT_NE(power, nullptr);
    EXPECT_EQ(power->kind, ColumnKind::Double);
    EXPECT_TRUE(power->thousands);
    EXPECT_EQ(r.dialect.thousands, ',');
    const auto* tw = warning(r, "thousands_separator", power->name);
    ASSERT_NE(tw, nullptr) << codes(r);
    EXPECT_EQ(tw->count, 10u);
}

TEST(CsvSniffer, SemicolonDecimalCommaAndDotThousands) {
    test::TempDir dir("sniff-semicolon");
    std::string csv = "ts;value;count\n";
    for (int i = 0; i < 20; ++i) {
        csv += "2021-01-" + std::string(i < 9 ? "0" : "") + std::to_string(i + 1) + ";" + (i % 5 ? "12,5" : "\"1.234,5\"") + ";" + std::to_string(i) + "\n";
    }
    const auto r = sniffText(dir, "semi.csv", csv);
    EXPECT_EQ(r.dialect.delimiter, ';');
    EXPECT_EQ(r.dialect.decimal, ',');
    EXPECT_EQ(r.dialect.thousands, '.');
    ASSERT_EQ(r.columns.size(), 3u) << names(r);
    EXPECT_EQ(r.columns[0].kind, ColumnKind::Date);
    EXPECT_EQ(r.columns[0].format, "%Y-%m-%d");
    EXPECT_EQ(r.columns[1].kind, ColumnKind::Double);
    EXPECT_TRUE(r.columns[1].thousands);
    EXPECT_EQ(r.columns[2].kind, ColumnKind::Integer);
    EXPECT_NE(warning(r, "decimal_comma"), nullptr) << codes(r);
}

TEST(CsvSniffer, HeaderCellsWithLineBreaksAreJoined) {
    test::TempDir dir("sniff-multiline");
    const auto r = sniffText(dir, "ml.csv", "turbine,\"average active power 10m\r\n(kw)\",\"wind_direction (\xC2\xB0)\"\nT-002,345.4,78.7\nT-002,333.5,80.6\nT-002,350.6,81.9\n");
    ASSERT_EQ(r.columns.size(), 3u) << names(r);
    EXPECT_EQ(r.columns[1].name, "average active power 10m (kw)");
    EXPECT_EQ(r.columns[2].name, "wind_direction (\xC2\xB0)");
    EXPECT_EQ(r.columns[1].kind, ColumnKind::Double);
    const auto* w = warning(r, "header_line_breaks");
    ASSERT_NE(w, nullptr) << codes(r);
    EXPECT_EQ(w->count, 1u);
}

TEST(CsvSniffer, Latin1AndUtf16Encodings) {
    test::TempDir dir("sniff-enc");
    const auto l = sniffText(dir, "latin1.csv", "temp (\xB0" "F),x\n81.5,1\n82.0,2\n80.1,3\n");
    EXPECT_EQ(l.dialect.encoding, "latin-1");
    ASSERT_EQ(l.columns.size(), 2u);
    EXPECT_EQ(l.columns[0].name, "temp (\xC2\xB0" "F)");
    EXPECT_NE(warning(l, "encoding_latin1"), nullptr);

    std::string u16 = "\xFF\xFE";
    for (char c : std::string("a,b\n1,2\n3,4\n5,6\n")) {
        u16 += c;
        u16 += '\0';
    }
    const auto w = sniffText(dir, "utf16.csv", u16);
    EXPECT_EQ(w.dialect.encoding, "utf-16");
    ASSERT_EQ(w.columns.size(), 2u) << names(w);
    EXPECT_EQ(w.columns[0].name, "a");
    EXPECT_EQ(w.columns[1].kind, ColumnKind::Integer);

    const auto bom = sniffText(dir, "bom.csv", "\xEF\xBB\xBFname,v\nx,1\ny,2\n");
    EXPECT_EQ(bom.dialect.encoding, "utf-8");
    ASSERT_EQ(bom.columns.size(), 2u);
    EXPECT_EQ(bom.columns[0].name, "name");  // the BOM is not part of the first name
}

TEST(CsvSniffer, NoHeaderMonthFirstMixedDatesAndRaggedRows) {
    test::TempDir dir("sniff-misc");
    const auto nh = sniffText(dir, "nh.csv", "1,2.5\n3,4.5\n5,6.5\n7,8.5\n");
    EXPECT_FALSE(nh.dialect.header);
    EXPECT_EQ(names(nh), "column_1|column_2|");
    EXPECT_EQ(nh.preview.size(), 4u);
    EXPECT_NE(warning(nh, "no_header"), nullptr);

    const auto md = sniffText(dir, "md.csv", "d,v\n01/13/2023,1\n02/14/2023,2\n03/01/2023,3\n04/02/2023,4\n");
    ASSERT_EQ(md.columns.size(), 2u);
    EXPECT_EQ(md.columns[0].kind, ColumnKind::Date);
    EXPECT_EQ(md.columns[0].format, "%m/%d/%Y");
    EXPECT_EQ(warning(md, "ambiguous_date_order"), nullptr) << codes(md);

    const auto mixed = sniffText(dir, "mixed.csv", "d,v\n13/01/2023,1\n01/13/2023,2\n05/05/2023,3\n");
    EXPECT_EQ(mixed.columns[0].kind, ColumnKind::Text);
    EXPECT_NE(warning(mixed, "mixed_date_formats", "d"), nullptr) << codes(mixed);

    const auto rag = sniffText(dir, "rag.csv", "a,b,c\n1,2,3\n4,5\n6,7,8\n9,10,11\n");
    const auto* w = warning(rag, "ragged_rows");
    ASSERT_NE(w, nullptr) << codes(rag);
    EXPECT_EQ(w->count, 1u);
    EXPECT_EQ(rag.columns.size(), 3u);
}

TEST(CsvSniffer, StatusLogDashesAreNullsAndDurationsAreTimes) {
    test::TempDir dir("sniff-status");
    std::string csv = "# exported\n#\nTimestamp start,Timestamp end,Duration,Status,Code,Message\n";
    for (int i = 0; i < 30; ++i) {
        csv += "2020-01-01 08:42:" + std::string(i < 10 ? "0" : "") + std::to_string(i) + "," +
               (i % 2 ? "-,-" : "2020-01-01 08:43:25,00:00:48") + ",Informational," + std::to_string(100 + i) + ",Wind < start wind\n";
    }
    csv += "2020-01-02 01:00:00,2020-01-03 04:13:00,27:13:00,Warning,7,Long stop\n";  // longer than a day
    const auto r = sniffText(dir, "status.csv", csv);
    EXPECT_EQ(r.dialect.skipLines, 2);
    ASSERT_EQ(r.columns.size(), 6u) << names(r);
    EXPECT_EQ(r.columns[1].kind, ColumnKind::Timestamp);
    EXPECT_EQ(r.columns[2].kind, ColumnKind::Duration);  // one value exceeds 24 h
    EXPECT_EQ(r.columns[2].nonConforming, 0u);
    EXPECT_EQ(warning(r, "non_conforming", "Duration"), nullptr) << codes(r);
    EXPECT_EQ(r.columns[4].kind, ColumnKind::Integer);
    EXPECT_EQ(r.columns[5].kind, ColumnKind::Text);
    EXPECT_NE(std::find(r.dialect.nullTokens.begin(), r.dialect.nullTokens.end(), "-"), r.dialect.nullTokens.end());
}

TEST(CsvSniffer, LargeFilesAreSampledNotReadWhole) {
    test::TempDir dir("sniff-large");
    std::string csv = "id,val\n";
    for (int i = 0; i < 20000; ++i) csv += std::to_string(i) + "," + std::to_string(i) + ".25\n";
    CsvSniffOptions o;
    o.headBytes = 4096;
    o.chunks = 3;
    o.chunkBytes = 1024;
    const auto r = sniffText(dir, "large.csv", csv, o);
    EXPECT_FALSE(r.sampledWholeFile);
    EXPECT_LT(r.sampledBytes, 4096u + 3 * 1024u);
    EXPECT_GT(r.sampledBytes, 4096u);  // the chunks were read too
    EXPECT_NE(warning(r, "sampled"), nullptr);
    ASSERT_EQ(r.columns.size(), 2u);
    EXPECT_EQ(r.columns[0].kind, ColumnKind::Integer);
    EXPECT_EQ(r.columns[1].kind, ColumnKind::Double);
    EXPECT_EQ(warning(r, "ragged_rows"), nullptr) << codes(r);  // chunks start on whole lines
}

TEST(CsvSniffer, ColumnNamesAreCleanedAndUnique) {
    EXPECT_EQ(cleanColumnNames({"", "a", "A", " x \n y ", "#  first?"}),
              (std::vector<std::string>{"column_1", "a", "A_2", "x y", "# first?"}));
    EXPECT_EQ(cleanColumnNames({"###"}), (std::vector<std::string>{"column_1"}));
    EXPECT_EQ(cleanColumnNames({"## Date", "v"}), (std::vector<std::string>{"Date", "v"}));
    auto missing = sniffCsv(fs::path("Z:/definitely/not/here.csv"));
    EXPECT_FALSE(missing.isOk());
}

// ---------------------------------------------------------------- real files (skip when absent)

namespace {
fs::path findFile(const fs::path& dir, const std::string& prefix) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {};
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.path().filename().string().rfind(prefix, 0) == 0) return e.path();
    }
    return {};
}
}  // namespace

TEST(CsvSnifferRealData, OwnerSample2023) {
    const fs::path p = fs::path(test::setting("EDA_SAMPLE_DIR", EDA_SAMPLE_DIR_DEFAULT)) / "2023.csv";
    if (!fs::exists(p)) GTEST_SKIP() << "owner SAMPLE not present: " << p.string();
    auto r = sniffCsv(p);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->dialect.delimiter, ',');
    EXPECT_TRUE(r->dialect.header);
    EXPECT_EQ(r->dialect.skipLines, 0);
    ASSERT_EQ(r->columns.size(), 10u) << names(*r);
    EXPECT_EQ(col(*r, "Date")->kind, ColumnKind::Date);
    EXPECT_EQ(col(*r, "Date")->format, "%d-%m-%Y");
    EXPECT_EQ(col(*r, "Time")->kind, ColumnKind::Text);
    EXPECT_NE(warning(*r, "time_without_hour", "Time"), nullptr) << codes(*r);
    const auto* power = col(*r, "Average Active Power 10M (kW)");
    ASSERT_NE(power, nullptr) << names(*r);
    EXPECT_EQ(power->kind, ColumnKind::Double);
    EXPECT_TRUE(power->thousands);
    EXPECT_FALSE(r->sampledWholeFile);
    std::cout << "[sample 2023.csv] " << codes(*r) << "\n";
}

TEST(CsvSnifferRealData, OwnerSampleMergedWithMultilineHeaders) {
    const fs::path p = fs::path(test::setting("EDA_SAMPLE_DIR", EDA_SAMPLE_DIR_DEFAULT)) / "T-002_merged.csv";
    if (!fs::exists(p)) GTEST_SKIP() << "owner SAMPLE not present: " << p.string();
    auto r = sniffCsv(p);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    ASSERT_EQ(r->columns.size(), 18u) << names(*r);
    EXPECT_NE(warning(*r, "header_line_breaks"), nullptr) << codes(*r);
    ASSERT_NE(col(*r, "average active power 10m (kw)"), nullptr) << names(*r);
    EXPECT_EQ(col(*r, "average active power 10m (kw)")->kind, ColumnKind::Double);
    EXPECT_EQ(col(*r, "datetime")->kind, ColumnKind::Timestamp);
    EXPECT_EQ(col(*r, "datetime")->format, "%Y-%m-%d %H:%M:%S");
    EXPECT_EQ(col(*r, "time")->kind, ColumnKind::Time);
    EXPECT_EQ(col(*r, "bearing_de_temp")->kind, ColumnKind::Double);
    std::cout << "[sample T-002_merged.csv] " << codes(*r) << "\n";
}

TEST(CsvSnifferRealData, KelmarshTurbineAndStatusFiles) {
    const fs::path dir = fs::path(test::setting("EDA_DATA_DIR", EDA_DATA_DIR_DEFAULT)) / "kelmarsh" / "extracted-2020";
    const fs::path data = findFile(dir, "Turbine_Data_Kelmarsh_1_");
    const fs::path status = findFile(dir, "Status_Kelmarsh_1_");
    if (data.empty() || status.empty()) GTEST_SKIP() << "Kelmarsh 2020 turbine 1 not extracted in " << dir.string();
    auto r = sniffCsv(data);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->dialect.skipLines, 9);
    EXPECT_TRUE(r->dialect.header);
    ASSERT_GT(r->columns.size(), 100u);
    EXPECT_EQ(r->columns[0].name, "Date and time");
    EXPECT_EQ(r->columns[0].kind, ColumnKind::Timestamp);
    EXPECT_EQ(r->columns[0].format, "%Y-%m-%d %H:%M:%S");
    EXPECT_NE(std::find(r->dialect.nullTokens.begin(), r->dialect.nullTokens.end(), "NaN"), r->dialect.nullTokens.end());
    std::cout << "[kelmarsh data] " << r->columns.size() << " columns; " << codes(*r) << "\n";

    auto s = sniffCsv(status);
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    EXPECT_EQ(s->dialect.skipLines, 9);
    ASSERT_NE(col(*s, "Timestamp start"), nullptr) << names(*s);
    EXPECT_EQ(col(*s, "Timestamp start")->kind, ColumnKind::Timestamp);
    EXPECT_EQ(col(*s, "Timestamp end")->kind, ColumnKind::Timestamp);
    EXPECT_EQ(col(*s, "Message")->kind, ColumnKind::Text);
    EXPECT_EQ(col(*s, "Duration")->kind, ColumnKind::Duration);
    EXPECT_EQ(warning(*s, "non_conforming", "Duration"), nullptr) << codes(*s);
    std::cout << "[kelmarsh status] " << codes(*s) << "\n";
}

TEST(CsvSnifferRealData, PenmanshielStaticBomAndTrailingComma) {
    const fs::path p = fs::path(test::setting("EDA_DATA_DIR", EDA_DATA_DIR_DEFAULT)) / "penmanshiel" / "zenodo-16807304" / "Penmanshiel_WT_static.csv";
    if (!fs::exists(p)) GTEST_SKIP() << "Penmanshiel not present: " << p.string();
    auto r = sniffCsv(p);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_TRUE(r->dialect.header);
    ASSERT_EQ(r->columns.size(), 15u) << names(*r);
    EXPECT_EQ(r->columns[0].name, "Wind Farm");
    EXPECT_EQ(r->columns[14].name, "column_15");  // the trailing comma's empty header
    EXPECT_EQ(col(*r, "Rated power (kW)")->kind, ColumnKind::Integer);
    EXPECT_EQ(col(*r, "Latitude")->kind, ColumnKind::Double);
    EXPECT_EQ(col(*r, "Commercial Operations Date")->kind, ColumnKind::Date);
    EXPECT_NE(warning(*r, "header_renamed"), nullptr) << codes(*r);
    EXPECT_NE(warning(*r, "empty_column", "column_15"), nullptr) << codes(*r);
}

TEST(CsvSniffer, WizardOverridesWinOverDetection) {
    test::TempDir dir("sniff-override");
    const fs::path p = dir / "o.csv";
    test::writeText(p, "Report title\nGenerated today\nx;y\n1;2\n3;4\n5;6\n");
    auto detected = sniffCsv(p);
    ASSERT_TRUE(detected.isOk());
    EXPECT_EQ(detected->dialect.skipLines, 2);
    EXPECT_EQ(detected->dialect.delimiter, ';');

    CsvSniffOptions o;
    o.forceSkipLines = 3;  // skip the header too and read without one
    o.forceHeader = 0;
    auto r = sniffCsv(p, o);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->dialect.skipLines, 3);
    EXPECT_FALSE(r->dialect.header);
    EXPECT_EQ(names(*r), "column_1|column_2|");
    EXPECT_EQ(r->preview.size(), 3u);

    CsvSniffOptions d;
    d.forceDelimiter = ',';
    d.forceSkipLines = 2;
    auto one = sniffCsv(p, d);
    ASSERT_TRUE(one.isOk());
    EXPECT_EQ(one->dialect.delimiter, ',');
    ASSERT_EQ(one->columns.size(), 1u);
    EXPECT_EQ(one->columns[0].name, "x;y");

    CsvSniffOptions e;
    e.forceEncoding = "latin-1";
    auto lat = sniffCsv(p, e);
    ASSERT_TRUE(lat.isOk());
    EXPECT_EQ(lat->dialect.encoding, "latin-1");

    CsvSniffOptions far;
    far.forceSkipLines = 100;
    EXPECT_FALSE(sniffCsv(p, far).isOk());
}

// v1.0-rc8: the fuzz corpus's file with 300,000 columns ran DuckDB out of memory and once crashed the importer
// (stack overflow under full load). Files wider than kMaxCsvColumns are refused before DuckDB reads them, by
// the wizard and by the direct import; a wide file within the limit still goes through.
TEST(CsvSniffer, AFileWithTooManyColumnsIsRefusedBeforeItIsRead) {
    test::TempDir dir("csv-wide");
    std::string wide;
    for (int i = 0; i < 20000; ++i) wide += (i ? ";" : "") + std::to_string(i);
    test::writeText(dir / "wide.csv", wide + "\n" + wide + "\n");
    auto sniff = sniffCsv(dir / "wide.csv");
    ASSERT_FALSE(sniff.isOk());
    EXPECT_NE(sniff.status().message().find("has about 20000 columns; at most 16384 columns can be imported"), std::string::npos)
        << sniff.status().message();
    auto f = test::openMemoryDb();
    DatasetCatalog catalog;
    auto direct = catalog.importFile(f.conn, dir / "wide.csv", {});
    ASSERT_FALSE(direct.isOk());
    EXPECT_EQ(direct.status().code(), ErrorCode::InvalidArgument);

    std::string ok;
    for (int i = 0; i < 5000; ++i) ok += (i ? "," : "") + std::string("c") + std::to_string(i);
    test::writeText(dir / "ok.csv", ok + "\n");
    EXPECT_TRUE(checkCsvColumnCount(dir / "ok.csv").isOk());
    EXPECT_TRUE(checkCsvColumnCount(dir / "missing.csv").isOk()) << "the import reports a file it cannot open";
}
