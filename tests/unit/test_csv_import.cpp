// Phase 1 import wizard: sniffed spec → deterministic DuckDB import (src/data/import/CsvImport)
// through DatasetCatalog. Values that do not convert become NULL and are counted; rows are never
// dropped; the source file is never changed.
#include <gtest/gtest.h>

#include <filesystem>
#include <iostream>
#include <string>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/CsvImport.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::data;

namespace {

struct Imported {
    DatasetInfo info;
    CsvSniffResult sniff;
};

Imported sniffAndImport(test::DbFixture& f, DatasetCatalog& cat, const fs::path& p) {
    auto s = sniffCsv(p);
    EXPECT_TRUE(s.isOk()) << s.status().toString();
    ImportOptions o;
    o.csv = specFromSniff(*s);
    auto info = cat.importFile(f.conn, p, o);
    EXPECT_TRUE(info.isOk()) << info.status().toString();
    return {info.isOk() ? *info : DatasetInfo{}, *s};
}

std::string typeOf(const DatasetInfo& info, const std::string& name) {
    for (const auto& c : info.columns) {
        if (c.name == name) return c.type;
    }
    return "<missing " + name + ">";
}

std::uint64_t issues(const DatasetInfo& info, const std::string& name) {
    for (const auto& i : info.conversionIssues) {
        if (i.column == name) return i.count;
    }
    return 0;
}

}  // namespace

TEST(CsvImport, SpreadsheetQuirksImportWithoutLosingRows) {
    test::TempDir dir("csvimp-quirks");
    std::string csv = "Turbine,Date,Time,Average Active Power 10M (kW),Average Wind Speed 10M (m/s)\n";
    for (int i = 0; i < 100; ++i) {
        const int day = 1 + i / 12;
        csv += "T-062," + std::string(day < 10 ? "0" : "") + std::to_string(day) + "-04-2023," + std::to_string(i % 6) + "0:00.0," +
               (i % 10 == 4 ? "\"1,037.10\"" : "765.2") + ",7.6\n";
    }
    csv += "T-004,No data av,ailable,,\n";
    test::writeText(dir / "quirks.csv", csv);
    const std::string before = test::readBinary(dir / "quirks.csv");
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto r = sniffAndImport(f, cat, dir / "quirks.csv");
    EXPECT_EQ(r.info.rowCount, 101u);  // the placeholder row is kept, with empty cells
    EXPECT_EQ(typeOf(r.info, "Date"), "DATE");
    EXPECT_EQ(typeOf(r.info, "Time"), "VARCHAR");
    EXPECT_EQ(typeOf(r.info, "Average Active Power 10M (kW)"), "DOUBLE");
    EXPECT_EQ(issues(r.info, "Date"), 1u);  // "No data av"
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + r.info.relation + " WHERE \"Average Active Power 10M (kW)\" = 1037.1"), 10);
    EXPECT_EQ(*queryString(f.conn, "SELECT CAST(max(\"Date\") AS VARCHAR) FROM " + r.info.relation), "2023-04-09");
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + r.info.relation + " WHERE \"Date\" IS NULL"), 1);
    EXPECT_EQ(test::readBinary(dir / "quirks.csv"), before);  // source untouched
}

TEST(CsvImport, GreenbytePreambleHashHeaderAndNaNTokens) {
    test::TempDir dir("csvimp-gb");
    std::string csv = "# exported by Greenbyte\n#\n# Time zone: UTC\n# Date and time,Wind speed (m/s),Power (kW)\n";
    for (int i = 0; i < 30; ++i) csv += "2020-01-01 0" + std::to_string(i / 6) + ":" + std::to_string(i % 6) + "0:00," + (i == 7 ? "NaN,NaN" : "5.5,300") + "\n";
    test::writeText(dir / "gb.csv", csv);
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto r = sniffAndImport(f, cat, dir / "gb.csv");
    EXPECT_EQ(r.info.rowCount, 30u);
    ASSERT_EQ(r.info.columns.size(), 3u);
    EXPECT_EQ(r.info.columns[0].name, "Date and time");
    EXPECT_EQ(r.info.columns[0].type, "TIMESTAMP");
    EXPECT_EQ(r.info.columns[2].type, "BIGINT");  // "300" and NaN only
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + r.info.relation + " WHERE \"Wind speed (m/s)\" IS NULL"), 1);
    EXPECT_TRUE(r.info.conversionIssues.empty());
    EXPECT_EQ(*queryString(f.conn, "SELECT CAST(min(\"Date and time\") AS VARCHAR) FROM " + r.info.relation), "2020-01-01 00:00:00");
}

TEST(CsvImport, DecimalCommaThousandsDotDurationsAndFractionalSeconds) {
    test::TempDir dir("csvimp-eu");
    std::string csv = "ts;value;stop;at\n";
    for (int i = 0; i < 20; ++i) {
        csv += "2021/08/01 00:" + std::string(i < 10 ? "0" : "") + std::to_string(i) + ":00.250;" + (i % 5 ? "12,5" : "\"1.234,5\"") + ";" +
               (i == 3 ? "27:13:00" : "00:00:48") + ";05:30\n";
    }
    test::writeText(dir / "eu.csv", csv);
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto r = sniffAndImport(f, cat, dir / "eu.csv");
    ASSERT_EQ(r.info.columns.size(), 4u);
    EXPECT_EQ(r.info.columns[0].type, "TIMESTAMP");
    EXPECT_EQ(r.info.columns[1].type, "DOUBLE");
    EXPECT_EQ(r.info.columns[2].type, "INTERVAL");
    EXPECT_EQ(r.info.columns[3].type, "TIME");
    EXPECT_TRUE(r.info.conversionIssues.empty()) << r.info.conversionIssues.front().column;
    EXPECT_DOUBLE_EQ(*queryDouble(f.conn, "SELECT max(value) FROM " + r.info.relation), 1234.5);
    EXPECT_DOUBLE_EQ(*queryDouble(f.conn, "SELECT min(value) FROM " + r.info.relation), 12.5);
    EXPECT_EQ(*queryInt64(f.conn, "SELECT max(epoch(stop))::BIGINT FROM " + r.info.relation), 27 * 3600 + 13 * 60);
    EXPECT_EQ(*queryString(f.conn, "SELECT CAST(min(ts) AS VARCHAR) FROM " + r.info.relation), "2021-08-01 00:00:00.25");
    EXPECT_EQ(*queryString(f.conn, "SELECT CAST(min(\"at\") AS VARCHAR) FROM " + r.info.relation), "05:30:00");
}

TEST(CsvImport, ASpecThatDoesNotMatchTheFileIsRefusedAndNothingIsRegistered) {
    test::TempDir dir("csvimp-bad");
    test::writeText(dir / "a.csv", "a,b,c\n1,2,3\n4,5,6\n");
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    ImportOptions o;
    o.csv = CsvImportSpec{};
    o.csv->columns = {{"a", ColumnKind::Integer, ""}, {"b", ColumnKind::Integer, ""}};  // the file has 3
    auto info = cat.importFile(f.conn, dir / "a.csv", o);
    EXPECT_FALSE(info.isOk());
    EXPECT_TRUE(cat.list().empty());
    o.csv->columns.clear();
    EXPECT_EQ(cat.importFile(f.conn, dir / "a.csv", o).status().code(), ErrorCode::InvalidArgument);
}

// v0.1.1 (owner's item 12): Excel report layouts write "Wind Farm" / "Device" only on the first row
// of a block. Fill-down is detected from the preview and applied at import in row order.
TEST(CsvImport, FillDownReportColumnsIsDetectedPreviewedAndImportedInRowOrder) {
    test::TempDir dir("csvimp-fill");
    std::string csv = "Wind Farm,Device,Time,Power\n";
    for (int i = 0; i < 24; ++i) {
        const std::string farm = i == 0 ? "Kelmarsh" : "";
        const std::string dev = i == 0 ? "T01" : i == 12 ? "T02" : "";
        csv += farm + "," + dev + ",2021-01-01 " + (i < 10 ? "0" : "") + std::to_string(i) + ":00:00," + std::to_string(100 + i) + "\n";
    }
    test::writeText(dir / "report.csv", csv);
    auto f = test::openMemoryDb();
    auto sniff = sniffCsv(dir / "report.csv");
    ASSERT_TRUE(sniff.isOk()) << sniff.status().toString();
    CsvImportSpec spec = specFromSniff(*sniff);
    ASSERT_EQ(spec.columns.size(), 4u);
    auto raw = csvPreview(f.conn, dir / "report.csv", spec, 100);
    ASSERT_TRUE(raw.isOk()) << raw.status().toString();
    EXPECT_EQ(detectFillDown(*raw), (std::vector<int>{0, 1}));
    CsvPreview few = *raw;
    few.rows.resize(5);
    EXPECT_TRUE(detectFillDown(few).empty()) << "too few rows to tell";

    spec.columns[0].fillDown = spec.columns[1].fillDown = true;
    EXPECT_TRUE(hasFillDown(spec));
    CsvPreview shown = *raw;
    applyFillDown(shown, spec);
    EXPECT_EQ(shown.rows[5][0].value_or(""), "Kelmarsh");
    EXPECT_EQ(shown.rows[11][1].value_or(""), "T01");
    EXPECT_EQ(shown.rows[12][1].value_or(""), "T02");
    EXPECT_EQ(shown.rows[23][1].value_or(""), "T02");

    DatasetCatalog cat;
    ImportOptions o;
    o.csv = spec;
    auto info = cat.importFile(f.conn, dir / "report.csv", o);
    ASSERT_TRUE(info.isOk()) << info.status().toString();
    EXPECT_EQ(info->rowCount, 24u);
    const auto count = [&](const std::string& where) {
        auto n = queryInt64(f.conn, "SELECT count(*) FROM " + info->relation + " WHERE " + where);
        return n.isOk() ? *n : -1;
    };
    EXPECT_EQ(count("\"Wind Farm\" = 'Kelmarsh'"), 24);
    EXPECT_EQ(count("\"Device\" = 'T01'"), 12);
    EXPECT_EQ(count("\"Device\" = 'T02'"), 12);
    EXPECT_EQ(count("\"Device\" = 'T02' AND \"Power\" < 112"), 0) << "filled in file order";
    // the grid pages by rowid: the rewritten table keeps the file order
    auto first = queryInt64(f.conn, "SELECT CAST(\"Power\" AS BIGINT) FROM " + info->relation + " ORDER BY rowid LIMIT 1");
    ASSERT_TRUE(first.isOk());
    EXPECT_EQ(*first, 100);

    // reading the original file in place has no row order to follow: refused, nothing registered
    o.mode = StorageMode::Linked;
    const auto before = cat.list().size();
    auto linked = cat.importFile(f.conn, dir / "report.csv", o);
    EXPECT_EQ(linked.status().code(), ErrorCode::InvalidArgument);
    EXPECT_EQ(cat.list().size(), before);
}

// ---------------------------------------------------------------- real files (skip when absent)

TEST(CsvImportRealData, OwnerSample2023FullImport) {
    const fs::path p = fs::path(test::setting("EDA_SAMPLE_DIR", EDA_SAMPLE_DIR_DEFAULT)) / "2023.csv";
    if (!fs::exists(p)) GTEST_SKIP() << "owner SAMPLE not present";
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto r = sniffAndImport(f, cat, p);
    EXPECT_EQ(r.info.rowCount, 857742u);  // every data row (profiled with a CSV reader, docs/DATASETS.md)
    EXPECT_EQ(typeOf(r.info, "Date"), "DATE");
    EXPECT_EQ(typeOf(r.info, "Average Active Power 10M (kW)"), "DOUBLE");
    EXPECT_EQ(issues(r.info, "Date"), 26u);  // the 26 "No data available" rows
    EXPECT_EQ(issues(r.info, "Average Active Power 10M (kW)"), 0u);
    std::cout << "[sample 2023.csv import] " << r.info.importMs << " ms; issues:";
    for (const auto& i : r.info.conversionIssues) std::cout << " " << i.column << "=" << i.count;
    std::cout << "\n";
}

TEST(CsvImportRealData, KelmarshTurbine1And2020Status) {
    const fs::path dir = fs::path(test::setting("EDA_DATA_DIR", EDA_DATA_DIR_DEFAULT)) / "kelmarsh" / "extracted-2020";
    fs::path data, status;
    std::error_code ec;
    if (fs::is_directory(dir, ec)) {
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            const auto n = e.path().filename().string();
            if (n.rfind("Turbine_Data_Kelmarsh_1_", 0) == 0) data = e.path();
            if (n.rfind("Status_Kelmarsh_1_", 0) == 0) status = e.path();
        }
    }
    if (data.empty() || status.empty()) GTEST_SKIP() << "Kelmarsh 2020 turbine 1 not extracted";
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto d = sniffAndImport(f, cat, data);
    // 2020 is a leap year: 366 days x 144 ten-minute rows.
    EXPECT_EQ(d.info.rowCount, 366u * 144u);
    EXPECT_EQ(typeOf(d.info, "Date and time"), "TIMESTAMP");
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + d.info.relation + " WHERE \"Date and time\" IS NULL"), 0);
    std::cout << "[kelmarsh data import] " << d.info.columns.size() << " columns, " << d.info.importMs << " ms; issues:";
    for (const auto& i : d.info.conversionIssues) std::cout << " " << i.column << "=" << i.count;
    std::cout << "\n";
    const auto s = sniffAndImport(f, cat, status);
    EXPECT_GT(s.info.rowCount, 1000u);
    EXPECT_EQ(typeOf(s.info, "Timestamp start"), "TIMESTAMP");
    EXPECT_EQ(typeOf(s.info, "Duration"), "INTERVAL");
    EXPECT_EQ(issues(s.info, "Timestamp start"), 0u);
    std::cout << "[kelmarsh status import] rows " << s.info.rowCount << "; issues:";
    for (const auto& i : s.info.conversionIssues) std::cout << " " << i.column << "=" << i.count;
    std::cout << "\n";
}

TEST(CsvImport, DateOnlyValuesInATimestampColumnAreMidnight) {
    test::TempDir dir("csvimp-midnight");
    std::string csv = "ts,v\n";
    for (int i = 0; i < 60; ++i) csv += (i % 30 == 0 ? std::string("2021-08-0") + std::to_string(1 + i / 30) : "2021-08-0" + std::to_string(1 + i / 30) + " 0" + std::to_string((i % 30) / 6) + ":" + std::to_string(i % 6) + "0:00") + "," + std::to_string(i) + "\n";
    test::writeText(dir / "m.csv", csv);
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto r = sniffAndImport(f, cat, dir / "m.csv");
    ASSERT_EQ(r.sniff.columns[0].kind, ColumnKind::Timestamp);
    EXPECT_EQ(r.sniff.columns[0].nonConforming, 0u);
    EXPECT_TRUE(r.info.conversionIssues.empty());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + r.info.relation + " WHERE ts IS NULL"), 0);
    EXPECT_EQ(*queryString(f.conn, "SELECT CAST(min(ts) AS VARCHAR) FROM " + r.info.relation), "2021-08-01 00:00:00");
}

TEST(CsvImport, HeaderCellsWithLineBreaksDoNotSwallowRows) {
    test::TempDir dir("csvimp-mlheader");
    std::string csv = "Date,\"Average Active Power 10M\n(kW)\",Device\n";
    // large enough for DuckDB to scan in parallel (a quoted line break needs a serial scan)
    for (int i = 0; i < 200000; ++i) csv += "2020-01-01 00:" + std::to_string(10 + i % 50) + ":00," + std::to_string(i) + ".5,T-002\n";
    test::writeText(dir / "ml.csv", csv);
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    const auto r = sniffAndImport(f, cat, dir / "ml.csv");
    EXPECT_TRUE(r.sniff.dialect.quotedNewlines);
    EXPECT_EQ(r.info.rowCount, 200000u);
    EXPECT_EQ(typeOf(r.info, "Average Active Power 10M (kW)"), "DOUBLE");
}

// The check counts "not empty" minus "converted", so an empty cell must never convert, whatever the type.
TEST(CsvConversionCheck, CountsExactlyTheValuesThatAreLostForEveryType) {
    auto f = test::openMemoryDb();
    const std::vector<std::pair<CsvColumnSpec, std::string>> kinds = {
        {{"v", ColumnKind::Integer, "", false}, "12"},
        {{"v", ColumnKind::Double, "", false}, "1.5"},
        {{"v", ColumnKind::Boolean, "", false}, "true"},
        {{"v", ColumnKind::Date, "%Y-%m-%d", false}, "2021-03-04"},
        {{"v", ColumnKind::Timestamp, "%Y-%m-%d %H:%M:%S", false}, "2021-03-04 05:06:07"},
        {{"v", ColumnKind::Time, "%H:%M:%S", false}, "05:06:07"},
        {{"v", ColumnKind::Duration, "", false}, "3 days"}};
    for (const auto& [spec, good] : kinds) {
        SCOPED_TRACE(toString(spec.kind));
        test::TempDir dir("conversion-check");
        const auto file = dir / "a.csv";
        // 2 good values (one with spaces), 3 empty ones (nothing, spaces, quoted spaces), 2 that are lost
        test::writeText(file, "id;v\n1;" + good + "\n2;  " + good + " \n3;\n4;   \n5;\"  \"\n6;what is this\n7;???\n");
        CsvImportSpec s;
        s.dialect.delimiter = ';';
        s.columns = {{"id", ColumnKind::Integer, "", false}, spec};
        EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM (" + csvSelectSql(file, s) + ") WHERE v IS NOT NULL"), 2);
        auto qr = execute(f.conn, csvConversionCheckSql(file, s));
        ASSERT_TRUE(qr.isOk()) << qr.status().toString();
        auto chunk = qr->fetchChunk();
        ASSERT_TRUE(chunk.isOk() && chunk->valid() && chunk->size() == 1);
        EXPECT_EQ(static_cast<const std::int64_t*>(duckdb_vector_get_data(chunk->vector(0)))[0], 0);
        EXPECT_EQ(static_cast<const std::int64_t*>(duckdb_vector_get_data(chunk->vector(1)))[0], 2);
    }
}
