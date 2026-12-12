// Phase 1: Excel (.xlsx) sheet -> CSV conversion for the import wizard (src/data/import/Xlsx).
// The fixture workbook is written with miniz's zip writer; real files (owner SAMPLE) are read
// in place and skipped when absent.
#include <gtest/gtest.h>

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/CsvImport.h"
#include "data/import/Xlsx.h"
#include "support/XlsxFixture.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::data;


TEST(Xlsx, SerialDatesAndFormatCodes) {
    EXPECT_EQ(excelSerialToIso(44409, false, true, false), "2021-08-01");
    EXPECT_EQ(excelSerialToIso(44409.006944444445, false, true, true), "2021-08-01 00:10:00");
    EXPECT_EQ(excelSerialToIso(44409.5000115741, false, true, true), "2021-08-01 12:00:01");
    EXPECT_EQ(excelSerialToIso(0.5, false, false, true), "12:00:00");
    EXPECT_EQ(excelSerialToIso(1.5, false, false, true), "36:00:00");  // a duration over a day
    EXPECT_EQ(excelSerialToIso(59, false, true, false), "1900-02-28");
    EXPECT_EQ(excelSerialToIso(61, false, true, false), "1900-03-01");
    EXPECT_EQ(excelSerialToIso(1, false, true, false), "1900-01-01");
    EXPECT_EQ(excelSerialToIso(0, true, true, false), "1904-01-01");
    EXPECT_EQ(excelSerialToIso(44409.25, false, true, false), "2021-08-01 06:00:00");  // time shown even if the format is date-only

    auto kind = [](const std::string& code) {
        bool d = false, t = false;
        excelFormatKind(code, d, t);
        return std::string(d ? "D" : "") + (t ? "T" : "");
    };
    EXPECT_EQ(kind("yyyy/mm/dd hh:mm"), "DT");
    EXPECT_EQ(kind("0.00"), "");
    EXPECT_EQ(kind("#,##0"), "");
    EXPECT_EQ(kind("[h]:mm:ss"), "T");
    EXPECT_EQ(kind("mm:ss"), "T");
    EXPECT_EQ(kind("\"Total days\" 0"), "");
    EXPECT_EQ(kind("[$-409]d-mmm-yy;@"), "D");
    EXPECT_EQ(kind("[Red]0.0"), "");
}

TEST(Xlsx, SheetsAreListedAndConvertedToCsv) {
    test::TempDir dir("xlsx");
    const fs::path book = dir / "book.xlsx";
    test::writeXlsxFixture(book);
    EXPECT_TRUE(isExcelFile(book));
    EXPECT_FALSE(isExcelFile(dir / "a.csv"));

    auto sheets = listXlsxSheets(book);
    ASSERT_TRUE(sheets.isOk()) << sheets.status().toString();
    ASSERT_EQ(sheets->size(), 2u);
    EXPECT_EQ((*sheets)[0].name, "Data");
    EXPECT_EQ((*sheets)[0].dimension, "A1:E4");
    EXPECT_EQ((*sheets)[1].name, "Report & more");

    auto st = xlsxSheetToCsv(book, "Data", dir / "out" / "data.csv");
    ASSERT_TRUE(st.isOk()) << st.status().toString();
    EXPECT_EQ(st->columns, 5);
    EXPECT_EQ(st->rows, 4u);  // row 3 is missing in the sheet -> blank line
    EXPECT_EQ(st->dateCells, 3u);
    EXPECT_EQ(test::readBinary(dir / "out" / "data.csv"),
              "When,\"Power\n(kW)\",Wind & more,Ok?,\"a, \"\"quoted\"\"\"\n"  // CR LF in a cell -> LF
              "2021-08-01 00:10:00,1037.1,36:00:00,true,#N/A\n"
              "\n"
              "2021-08-01 00:20:00,-3.5,,false,\n");
    EXPECT_FALSE(fs::exists(dir / "out" / "data.csv.part"));

    auto rep = xlsxSheetToCsv(book, "Report & more", dir / "out" / "report.csv");
    ASSERT_TRUE(rep.isOk()) << rep.status().toString();
    EXPECT_EQ(test::readBinary(dir / "out" / "report.csv"), ",,Report: XMinutals,\n\nT-062,2021-08-01,,7\n");

    EXPECT_EQ(xlsxSheetToCsv(book, "Nope", dir / "x.csv").status().code(), ErrorCode::NotFound);
    test::writeText(dir / "fake.xlsx", "not a zip");
    EXPECT_FALSE(listXlsxSheets(dir / "fake.xlsx").isOk());
}

TEST(XlsxRealData, OwnerSampleWorkbooksConvertSniffAndImport) {
    const fs::path base = test::setting("EDA_SAMPLE_DIR", EDA_SAMPLE_DIR_DEFAULT);
    const fs::path report = base / "FileName_Full X-Minutal (13).xlsx";
    const fs::path t002 = base / "T-002.xlsx";
    if (!fs::exists(report) || !fs::exists(t002)) GTEST_SKIP() << "owner SAMPLE not present";
    test::TempDir dir("xlsx-real");

    // report layout: 26 sheets, title rows, header on row 9, date-times as text
    auto sheets = listXlsxSheets(report);
    ASSERT_TRUE(sheets.isOk()) << sheets.status().toString();
    EXPECT_EQ(sheets->size(), 26u);
    ASSERT_TRUE(xlsxSheetToCsv(report, "T-062", dir / "t062.csv").isOk());
    auto s1 = sniffCsv(dir / "t062.csv");
    ASSERT_TRUE(s1.isOk()) << s1.status().toString();
    EXPECT_EQ(s1->dialect.skipLines, 8);
    EXPECT_TRUE(s1->dialect.header);
    const ColumnGuess* date = nullptr;
    for (const auto& c : s1->columns) {
        if (c.name == "Date") date = &c;
    }
    ASSERT_NE(date, nullptr);
    EXPECT_EQ(date->kind, ColumnKind::Timestamp);
    EXPECT_EQ(date->format, "%Y/%m/%d %H:%M:%S.%g");

    // a plain table: 94,701 rows, Excel serial dates with a date style
    auto st = xlsxSheetToCsv(t002, "Sheet1", dir / "t002.csv");
    ASSERT_TRUE(st.isOk()) << st.status().toString();
    EXPECT_EQ(st->rows, 94702u);
    EXPECT_GT(st->dateCells, 94000u);
    auto s2 = sniffCsv(dir / "t002.csv");
    ASSERT_TRUE(s2.isOk());
    EXPECT_EQ(s2->columns[0].name, "Date");
    EXPECT_EQ(s2->columns[0].kind, ColumnKind::Timestamp);
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    ImportOptions o;
    o.csv = specFromSniff(*s2);
    auto info = cat.importFile(f.conn, dir / "t002.csv", o);
    ASSERT_TRUE(info.isOk()) << info.status().toString();
    EXPECT_EQ(info->rowCount, 94701u);
    EXPECT_EQ(info->columns[0].type, "TIMESTAMP");
    std::cout << "[sample T-002.xlsx] " << st->cells << " cells, " << st->dateCells << " date cells; issues:";
    for (const auto& i : info->conversionIssues) std::cout << " " << i.column << "=" << i.count;
    std::cout << "\n";
}
