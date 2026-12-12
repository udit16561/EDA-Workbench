#pragma once
// A tiny two-sheet .xlsx written with miniz (unit and UI tests of the Excel import).
#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "miniz.h"
#include "support/TestUtil.h"

namespace eda::test {

inline void writeZip(const std::filesystem::path& p, const std::vector<std::pair<std::string, std::string>>& parts) {
    mz_zip_archive z;
    mz_zip_zero_struct(&z);
    ASSERT_TRUE(mz_zip_writer_init_heap(&z, 0, 0));
    for (const auto& [name, data] : parts) ASSERT_TRUE(mz_zip_writer_add_mem(&z, name.c_str(), data.data(), data.size(), mz_uint(MZ_DEFAULT_LEVEL)));
    void* buf = nullptr;
    size_t n = 0;
    ASSERT_TRUE(mz_zip_writer_finalize_heap_archive(&z, &buf, &n));
    writeText(p, std::string(static_cast<const char*>(buf), n));
    mz_free(buf);
    mz_zip_writer_end(&z);
}

// Two sheets: "Data" (header + typed rows with date styles) and "Report" (title rows, header on row 3).
inline void writeXlsxFixture(const std::filesystem::path& p) {
    const std::string ns = R"( xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships")";
    writeZip(p, {
        {"xl/workbook.xml", "<?xml version=\"1.0\"?><workbook" + ns + "><workbookPr/><sheets>"
                            "<sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/><sheet name=\"Report &amp; more\" sheetId=\"2\" r:id=\"rId2\"/>"
                            "</sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels", R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)"
                                       R"(<Relationship Id="rId1" Type="ws" Target="worksheets/sheet1.xml"/>)"
                                       R"(<Relationship Id="rId2" Type="ws" Target="/xl/worksheets/sheet2.xml"/>)"
                                       R"(<Relationship Id="rId3" Type="ss" Target="sharedStrings.xml"/></Relationships>)"},
        {"xl/sharedStrings.xml", "<sst" + ns + R"(><si><t>When</t></si><si><t>Power&#13;&#10;(kW)</t></si><si><r><t>Wind </t></r><r><t>&amp; more</t></r><rPh><t>x</t></rPh></si>)"
                                 R"(<si><t>T-062</t></si><si><t xml:space="preserve">a, "quoted"</t></si></sst>)"},
        {"xl/styles.xml", "<styleSheet" + ns + R"(><numFmts count="1"><numFmt numFmtId="164" formatCode="yyyy/mm/dd\ hh:mm"/></numFmts>)"
                          R"(<cellStyleXfs count="1"><xf numFmtId="14"/></cellStyleXfs>)"
                          R"(<cellXfs count="4"><xf numFmtId="0"/><xf numFmtId="164"/><xf numFmtId="14"/><xf numFmtId="46"/></cellXfs></styleSheet>)"},
        {"xl/worksheets/sheet1.xml", "<worksheet" + ns + R"(><dimension ref="A1:E4"/><sheetData>)"
                                     R"(<row r="1"><c r="A1" t="s"><v>0</v></c><c r="B1" t="s"><v>1</v></c><c r="C1" t="s"><v>2</v></c><c r="D1" t="inlineStr"><is><t>Ok?</t></is></c><c r="E1" t="s"><v>4</v></c></row>)"
                                     R"(<row r="2"><c r="A2" s="1"><v>44409.006944444445</v></c><c r="B2"><v>1037.1</v></c><c r="C2" s="3"><v>1.5</v></c><c r="D2" t="b"><v>1</v></c><c r="E2" t="e"><v>#N/A</v></c></row>)"
                                     R"(<row r="4"><c r="A4" s="1"><v>44409.013888888891</v></c><c r="B4"><v>-3.5</v></c><c r="D4" t="b"><v>0</v></c></row>)"
                                     R"(</sheetData></worksheet>)"},
        {"xl/worksheets/sheet2.xml", "<worksheet" + ns + R"(><sheetData>)"
                                     R"(<row r="1"><c r="C1" t="inlineStr"><is><t>Report: XMinutals</t></is></c></row>)"
                                     R"(<row r="3"><c r="A3" t="s"><v>3</v></c><c r="B3" s="2"><v>44409</v></c><c r="D3"><v>7</v></c></row>)"
                                     R"(</sheetData></worksheet>)"},
    });
}

}  // namespace eda::test
