// A full disk during an import (docs/TEST_PLAN.md T1); tests/support/DiskFull.h simulates it.
#include <gtest/gtest.h>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/Xlsx.h"
#include "miniz.h"
#include "support/DiskFull.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
namespace fs = std::filesystem;

TEST(DiskFull, ImportFailsCleanlyAndEarlierDataStays) {
    test::TempDir dir("disk-full-import");
    std::string big = "id,v\n";
    for (int i = 0; i < 1500000; ++i) big += std::to_string(i) + "," + std::to_string((i * 2654435761u) % 1000003) + "\n";
    test::writeText(dir / "small.csv", "id,v\n1,2\n3,4\n");
    test::writeText(dir / "big.csv", big);
    DatabaseConfig cfg;
    cfg.threads = 2;
    cfg.memoryLimit = "400MB";
    cfg.path = (dir / "workspace.duckdb").string();
    cfg.tempDirectory = dir / "spill";
    auto db = Database::open(cfg);
    ASSERT_TRUE(db.isOk()) << db.status().toString();
    auto conn = Connection::connect(*db);
    ASSERT_TRUE(conn.isOk());
    DatasetCatalog catalog;
    auto small = catalog.importFile(*conn, dir / "small.csv", {}, {});
    ASSERT_TRUE(small.isOk()) << small.status().toString();
    ASSERT_TRUE(executeStatement(*conn, "CHECKPOINT").isOk());
    {
        test::DiskFull full(L"disk-full-import", 100000);
        auto r = catalog.importFile(*conn, dir / "big.csv", {}, {});
        EXPECT_FALSE(r.isOk());
        EXPECT_GT(test::DiskFull::refused(), 0) << "the simulated disk was never full";
        if (!r) {
            std::printf("  message: %s\n", r.status().message().c_str());
            EXPECT_FALSE(r.status().message().empty());
        }
    }
    EXPECT_EQ(catalog.list().size(), 1u) << "no half dataset";
    EXPECT_EQ(test::readBinary(dir / "big.csv"), big) << "the source is unchanged";
    // with space again: the earlier dataset is still there and the import works
    auto again = Connection::connect(*db);
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    auto sum = queryInt64(*again, "SELECT sum(v)::BIGINT FROM " + small->relation);
    ASSERT_TRUE(sum.isOk()) << sum.status().toString();
    EXPECT_EQ(*sum, 6);
    auto retry = catalog.importFile(*again, dir / "big.csv", {}, {});
    ASSERT_TRUE(retry.isOk()) << retry.status().toString();
    EXPECT_EQ(retry->rowCount, 1500000u);
}

TEST(DiskFull, SheetConversionLeavesNoCutOffFile) {
    test::TempDir dir("disk-full-sheet");
    const std::string ns = "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"";
    std::string rows;
    for (int i = 1; i <= 2000; ++i) rows += "<row r=\"" + std::to_string(i) + "\"><c r=\"A" + std::to_string(i) + "\"><v>" + std::to_string(i) + "</v></c></row>";
    const auto xlsx = dir / "book.xlsx";
    for (const auto& [name, text] : std::vector<std::pair<std::string, std::string>>{
             {"xl/workbook.xml", "<workbook " + ns + " xmlns:r=\"r\"><sheets><sheet name=\"S\" r:id=\"r1\"/></sheets></workbook>"},
             {"xl/_rels/workbook.xml.rels", "<Relationships><Relationship Id=\"r1\" Target=\"worksheets/s.xml\"/></Relationships>"},
             {"xl/worksheets/s.xml", "<worksheet " + ns + "><sheetData>" + rows + "</sheetData></worksheet>"}})
        ASSERT_TRUE(mz_zip_add_mem_to_archive_file_in_place(xlsx.string().c_str(), name.c_str(), text.data(), text.size(), nullptr, 0, 6));
    const auto csv = dir / "out" / "sheet.csv";
    for (std::int64_t space : {0, 3000, 8000}) {  // 8000: only the last buffered part does not fit
        test::DiskFull full(L"disk-full-sheet", space);
        EXPECT_FALSE(xlsxSheetToCsv(xlsx, "S", csv).isOk()) << space;
        EXPECT_GT(test::DiskFull::refused(), 0) << space;
        EXPECT_FALSE(fs::exists(csv)) << space;
        EXPECT_FALSE(fs::exists(csv.string() + ".part")) << space;
    }
    ASSERT_TRUE(xlsxSheetToCsv(xlsx, "S", csv).isOk());
    EXPECT_GT(fs::file_size(csv), 8000u);
}
