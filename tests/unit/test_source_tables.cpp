// G3: JSON, database files and text documents as datasets (src/data/import/SourceTables).
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <map>

#include <sqlite3.h>

#include "data/import/SourceTables.h"
#include "data/rules/Rules.h"
#include "miniz.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
namespace fs = std::filesystem;

namespace {

std::string bytesOf(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

// Every file of a folder with its content: proves that an import changes nothing there.
std::map<std::string, std::string> snapshot(const fs::path& dir) {
    std::map<std::string, std::string> out;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.is_regular_file()) out[e.path().filename().string()] = e.path().extension() == ".db-shm" ? std::string() : bytesOf(e.path());
    return out;
}

void sql(sqlite3* db, const char* text) {
    char* err = nullptr;
    ASSERT_EQ(sqlite3_exec(db, text, nullptr, nullptr, &err), SQLITE_OK) << (err ? err : "") << " in " << text;
}

struct Import {
    test::DbFixture f = test::openMemoryDb();
    test::TempDir temp{"source-temp"};
    DatasetCatalog catalog;
    std::vector<std::string> warnings;
    Result<DatasetInfo> run(const TableSource& s, const PdfReader& pdf = {}) {
        warnings.clear();
        return importTableSource(f.conn, catalog, s, temp.path(), pdf, warnings);
    }
    std::string columns(const DatasetInfo& d) {
        std::string out;
        for (const auto& c : d.columns) out += (out.empty() ? "" : ", ") + c.name + " " + c.type;
        return out;
    }
    std::string text(const std::string& expr, const DatasetInfo& d, const std::string& rest = "") {
        auto v = queryString(f.conn, "SELECT CAST(" + expr + " AS VARCHAR) FROM " + d.relation + " " + rest);
        return v ? *v : v.status().toString();
    }
    void expectNoLeftovers() {
        EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM duckdb_tables() WHERE table_name LIKE 'eda_import%'"), 0);
        EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM duckdb_databases() WHERE database_name = 'eda_source_file'"), 0);
        EXPECT_TRUE(fs::is_empty(temp.path()));
    }
};

TableSource json(const fs::path& p, bool flatten = true) {
    TableSource s;
    s.kind = SourceKind::Json;
    s.files = {p};
    s.flatten = flatten;
    return s;
}

}  // namespace

TEST(SourceTables, KindsComeFromTheExtension) {
    EXPECT_EQ(sourceKindOf("a/B.JSONL"), SourceKind::Json);
    EXPECT_EQ(sourceKindOf("x.sqlite3"), SourceKind::Database);
    EXPECT_EQ(sourceKindOf("x.duckdb"), SourceKind::Database);
    EXPECT_EQ(sourceKindOf("x.PDF"), SourceKind::Documents);
    EXPECT_FALSE(sourceKindOf("x.txt").has_value()) << "a table unless the user imports documents";
    EXPECT_FALSE(sourceKindOf("x.csv").has_value());
    EXPECT_EQ(sourceKindOf("server.LOG"), SourceKind::Log);
    for (auto k : {SourceKind::Json, SourceKind::Database, SourceKind::Documents, SourceKind::Log}) EXPECT_EQ(sourceKindFromString(toString(k)), k);
}

TEST(SourceTables, JsonNestedFieldsBecomeColumnsOrStayText) {
    Import t;
    test::TempDir dir("json");
    test::writeText(dir / "people.json",
                    R"([{"id": 1, "name": "Ana", "address": {"city": "Oslo", "geo": {"lat": 59.9}}, "tags": ["a", "b"], "joined": "2024-01-05"},
                        {"id": 2, "name": "Bo", "address": {"city": "Bergen", "geo": {"lat": 60.4}}, "tags": [], "joined": "2024-02-06"},
                        {"id": 3, "name": null, "address": {"city": "Rome"}, "address.city": "taken", "score": 1.5, "joined": "2024-02-07"}])");
    const auto before = snapshot(dir.path());
    auto flat = t.run(json(dir / "people.json"));
    ASSERT_TRUE(flat.isOk()) << flat.status().toString();
    EXPECT_EQ(flat->name, "people");
    EXPECT_EQ(flat->format, SourceFormat::Json);
    EXPECT_EQ(flat->rowCount, 3u);
    const std::string cols = t.columns(*flat);
    for (const char* c : {"id BIGINT", "address.city VARCHAR", "address.geo.lat DOUBLE", "tags VARCHAR", "joined DATE", "score DOUBLE", "address.city_2 VARCHAR"})
        EXPECT_NE(cols.find(c), std::string::npos) << c << " in " << cols;
    EXPECT_EQ(t.text("tags", *flat, "WHERE id = 1"), R"(["a","b"])");
    EXPECT_EQ(t.text("\"address.geo.lat\"", *flat, "WHERE id = 2"), "60.4");
    EXPECT_EQ(t.text("\"address.city_2\"", *flat, "WHERE id = 3"), "taken");

    auto nested = t.run(json(dir / "people.json", false));
    ASSERT_TRUE(nested.isOk()) << nested.status().toString();
    EXPECT_NE(t.columns(*nested).find("address VARCHAR"), std::string::npos) << t.columns(*nested);
    EXPECT_NE(t.text("address", *nested, "WHERE id = 1").find(R"("city":"Oslo")"), std::string::npos);

    test::writeText(dir / "log.jsonl", "{\"a\": 1, \"v\": 1}\n{\"a\": 2, \"v\": \"x\"}\n{\"a\": 3, \"b\": true}\n");
    auto lines = t.run(json(dir / "log.jsonl"));
    ASSERT_TRUE(lines.isOk()) << lines.status().toString();
    EXPECT_EQ(lines->rowCount, 3u);
    EXPECT_EQ(t.text("v", *lines, "WHERE a = 2"), "x") << "mixed types are text, without JSON quotes";
    EXPECT_EQ(t.text("b", *lines, "WHERE a = 3"), "true");

    test::writeText(dir / "wrapped.json", R"({"total": 2, "items": [{"k": 1, "o": {"p": 5}}, {"k": 2, "o": {"p": 6}}]})");
    auto wrapped = t.run(json(dir / "wrapped.json"));
    ASSERT_TRUE(wrapped.isOk()) << wrapped.status().toString();
    EXPECT_EQ(wrapped->rowCount, 2u);
    EXPECT_EQ(t.text("sum(\"o.p\")", *wrapped), "11");
    ASSERT_EQ(t.warnings.size(), 1u);
    EXPECT_NE(t.warnings[0].find("\"items\""), std::string::npos);

    test::writeText(dir / "broken.json", "{\"a\": 1, ");
    EXPECT_FALSE(t.run(json(dir / "broken.json")).isOk());
    fs::remove(dir / "broken.json");
    fs::remove(dir / "log.jsonl");
    fs::remove(dir / "wrapped.json");
    EXPECT_EQ(snapshot(dir.path()), before);
    t.expectNoLeftovers();
}

TEST(SourceTables, SqliteTablesKeepTheirValuesAndTheFileIsNotTouched) {
    Import t;
    test::TempDir dir("sqlite");
    const fs::path file = dir / "shop #1 100%.db";  // characters that mean something in a URI
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(file.string().c_str(), &db), SQLITE_OK);
    sql(db, "CREATE TABLE orders (id INTEGER PRIMARY KEY, placed DATETIME, day DATE, total REAL, mixed, note TEXT, pic BLOB)");
    sql(db, "INSERT INTO orders VALUES (9007199254740993, '2024-01-05 10:30:00', '2024-01-05', 10, 1, 'first', x'00ff'),"
            "(2, '2024-01-06 11:00:00', '2024-01-06', 2.5, 'two', '', NULL), (3, NULL, NULL, NULL, 3.5, NULL, NULL)");
    sql(db, "CREATE VIEW big AS SELECT * FROM orders WHERE total > 5");
    sql(db, "CREATE TABLE \"odd \"\"name\" (x)");
    ASSERT_EQ(sqlite3_close(db), SQLITE_OK);
    const auto before = snapshot(dir.path());

    auto tables = listDatabaseTables(t.f.conn, file);
    ASSERT_TRUE(tables.isOk()) << tables.status().toString();
    ASSERT_EQ(tables->size(), 3u);
    EXPECT_EQ((*tables)[0].name, "big");
    EXPECT_EQ((*tables)[1].name, "odd \"name");
    TableSource s;
    s.kind = SourceKind::Database;
    s.files = {file};
    s.table.name = "orders";
    s.name = "Orders";
    auto d = t.run(s);
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    EXPECT_EQ(d->name, "Orders");
    EXPECT_EQ(d->rowCount, 3u);
    EXPECT_EQ(t.columns(*d), "id BIGINT, placed TIMESTAMP, day DATE, total DOUBLE, mixed VARCHAR, note VARCHAR, pic VARCHAR");
    EXPECT_EQ(t.text("max(id)", *d), "9007199254740993") << "whole numbers stay exact";
    EXPECT_EQ(t.text("placed", *d, "WHERE id = 2"), "2024-01-06 11:00:00");
    EXPECT_EQ(t.text("mixed", *d, "WHERE id = 3"), "3.5");
    EXPECT_EQ(t.text("count(note)", *d), "2") << "an empty text is not NULL";
    EXPECT_EQ(t.warnings, (std::vector<std::string>{"Binary values in \"pic\" were left empty."}));
    for (const char* name : {"big", "odd \"name"}) {
        s.table.name = name;
        auto other = t.run(s);
        ASSERT_TRUE(other.isOk()) << name << ": " << other.status().toString();
        EXPECT_EQ(other->rowCount, std::string(name) == "big" ? 1u : 0u);
    }
    s.table.name = "missing";
    EXPECT_FALSE(t.run(s).isOk());
    EXPECT_EQ(snapshot(dir.path()), before);
    t.expectNoLeftovers();
}

// Another program has the database open and its last rows are still in the write-ahead log.
TEST(SourceTables, SqliteRowsInAPendingLogAreReadFromACopy) {
    Import t;
    test::TempDir dir("sqlite-wal");
    const fs::path file = dir / "live.db";
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(file.string().c_str(), &db), SQLITE_OK);
    sql(db, "PRAGMA journal_mode = WAL");
    sql(db, "CREATE TABLE m (v INTEGER)");
    sql(db, "PRAGMA wal_checkpoint(TRUNCATE)");
    sql(db, "INSERT INTO m VALUES (1), (2), (3)");
    ASSERT_GT(fs::file_size(dir / "live.db-wal"), 0u);
    const auto before = snapshot(dir.path());
    ASSERT_TRUE(listDatabaseTables(t.f.conn, file).isOk());
    TableSource s;
    s.kind = SourceKind::Database;
    s.files = {file};
    s.table.name = "m";
    auto d = t.run(s);
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    EXPECT_EQ(d->rowCount, 3u);
    EXPECT_EQ(snapshot(dir.path()), before);
    t.expectNoLeftovers();
    EXPECT_EQ(sqlite3_close(db), SQLITE_OK);
}

TEST(SourceTables, DuckDbTablesOfAnySchema) {
    Import t;
    test::TempDir dir("duckdb-file");
    const fs::path file = dir / "store.db";  // same extension as SQLite: the content decides
    {
        DatabaseConfig cfg;
        cfg.path = file.string();
        auto db = Database::open(cfg);
        ASSERT_TRUE(db.isOk());
        auto conn = Connection::connect(*db);
        ASSERT_TRUE(conn.isOk());
        for (const char* q : {"CREATE TABLE a AS SELECT range AS i, {'x': range} AS s FROM range(5)", "CREATE SCHEMA extra", "CREATE TABLE extra.b AS SELECT 'y' AS v"})
            ASSERT_TRUE(executeStatement(*conn, q).isOk()) << q;
    }
    const auto before = snapshot(dir.path());
    auto tables = listDatabaseTables(t.f.conn, file);
    ASSERT_TRUE(tables.isOk()) << tables.status().toString();
    ASSERT_EQ(tables->size(), 2u);
    TableSource s;
    s.kind = SourceKind::Database;
    s.files = {file};
    for (const auto& table : *tables) {
        s.table = table;
        auto d = t.run(s);
        ASSERT_TRUE(d.isOk()) << d.status().toString();
        EXPECT_EQ(d->rowCount, table.name == "a" ? 5u : 1u);
        EXPECT_EQ(table.schema, table.name == "a" ? "" : "extra");
    }
    EXPECT_EQ(snapshot(dir.path()), before);
    test::writeText(dir / "fake.sqlite", "this is not a database");
    auto bad = listDatabaseTables(t.f.conn, dir / "fake.sqlite");
    ASSERT_FALSE(bad.isOk());
    EXPECT_NE(bad.status().message().find("not an SQLite or DuckDB"), std::string::npos);
    t.expectNoLeftovers();
}

TEST(SourceTables, DocumentsBecomeOneRowPerDocumentOrParagraph) {
    Import t;
    test::TempDir dir("docs");
    test::writeText(dir / "a.txt", "First paragraph,\r\ntwo lines.\r\n\r\n  \r\nSecond one.\r\n");
    test::writeText(dir / "latin.txt", "caf\xE9");
    test::writeText(dir / "empty.txt", " \n\n ");
    const fs::path docx = dir / "letter.docx";
    const std::string xml =
        "<?xml version=\"1.0\"?><w:document><w:body><w:p><w:r><w:t>Dear </w:t></w:r><w:r><w:t xml:space=\"preserve\">A &amp; B,</w:t></w:r></w:p><w:p/>"
        "<w:p><w:r><w:t>Line</w:t><w:br/><w:t>break</w:t><w:delText>deleted</w:delText></w:r></w:p>"
        "<mc:AlternateContent><mc:Choice><w:p><w:r><w:t>Box</w:t></w:r></w:p></mc:Choice><mc:Fallback><w:p><w:r><w:t>Box</w:t></w:r></w:p></mc:Fallback></mc:AlternateContent>"
        "</w:body></w:document>";
    mz_zip_archive zip{};
    ASSERT_TRUE(mz_zip_writer_init_file(&zip, docx.string().c_str(), 0));
    ASSERT_TRUE(mz_zip_writer_add_mem(&zip, "word/document.xml", xml.data(), xml.size(), MZ_DEFAULT_LEVEL));
    ASSERT_TRUE(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
    test::writeText(dir / "report.pdf", "only the stand-in below reads it");
    const PdfReader pdf = [&](const std::vector<fs::path>& files, const fs::path& out, const CancellationToken*) {
        EXPECT_EQ(files.size(), 1u);
        return executeStatement(t.f.conn, "COPY (SELECT * FROM (VALUES (0, 1, 'Page one'), (0, 2, E'Page two\\n\\nlast')) v(file, page, text)) TO " +
                                              sqlPath(out) + " (FORMAT PARQUET)");
    };
    const auto before = snapshot(dir.path());

    TableSource s;
    s.kind = SourceKind::Documents;
    s.files = {dir / "report.pdf", dir / "a.txt", dir / "latin.txt", dir / "empty.txt", docx};
    s.name = "Docs";
    auto docs = t.run(s, pdf);
    ASSERT_TRUE(docs.isOk()) << docs.status().toString();
    EXPECT_EQ(t.columns(*docs), "document VARCHAR, text VARCHAR");
    EXPECT_EQ(docs->rowCount, 5u);
    EXPECT_EQ(t.text("text", *docs, "WHERE document = 'report.pdf'"), "Page one\n\nPage two\n\nlast");
    EXPECT_EQ(t.text("text", *docs, "WHERE document = 'latin.txt'"), "caf\xC3\xA9");
    EXPECT_EQ(t.text("text", *docs, "WHERE document = 'letter.docx'"), "Dear A & B,\n\nLine\nbreak\n\nBox");
    ASSERT_EQ(t.warnings.size(), 1u);
    EXPECT_EQ(t.warnings[0].rfind("empty.txt has no text", 0), 0u) << t.warnings[0];

    s.paragraphs = true;
    auto parts = t.run(s, pdf);
    ASSERT_TRUE(parts.isOk()) << parts.status().toString();
    EXPECT_EQ(t.columns(*parts), "document VARCHAR, paragraph BIGINT, text VARCHAR");
    EXPECT_EQ(t.text("string_agg(document || paragraph, ' ')", *parts), "report.pdf1 report.pdf2 report.pdf3 a.txt1 a.txt2 latin.txt1 letter.docx1 letter.docx2 letter.docx3");
    EXPECT_EQ(t.text("text", *parts, "WHERE document = 'a.txt' AND paragraph = 1"), "First paragraph,\ntwo lines.");
    EXPECT_EQ(rules::detectRoles(*parts).of("text"), rules::ColumnRole::Text) << "ready for text grouping";

    EXPECT_FALSE(t.run(s).isOk()) << "a PDF without the worker is an error, not an empty row";
    EXPECT_EQ(snapshot(dir.path()), before);
    t.expectNoLeftovers();
}

// v1.2 U5: one row per item of a top-level list (the other fields repeated); empty lists are left out with a warning.
TEST(SourceTables, JsonListItemsBecomeRowsOnRequest) {
    Import t;
    test::TempDir dir("json-explode");
    test::writeText(dir / "orders.json", R"([{"order": 1, "lines": [{"sku": "a", "qty": 2}, {"sku": "b", "qty": 1}]},
                                             {"order": 2, "lines": [{"sku": "c", "qty": 5}]},
                                             {"order": 3, "lines": []}])");
    TableSource s = json(dir / "orders.json");
    s.explode = "lines";
    auto rows = t.run(s);
    ASSERT_TRUE(rows.isOk()) << rows.status().toString();
    EXPECT_EQ(rows->rowCount, 3u);
    EXPECT_NE(t.columns(*rows).find("lines.sku VARCHAR"), std::string::npos) << t.columns(*rows);
    EXPECT_EQ(t.text("string_agg(\"order\" || \"lines.sku\", ',' ORDER BY \"lines.sku\")", *rows), "1a,1b,2c");
    EXPECT_EQ(t.text("sum(\"lines.qty\")", *rows), "8");
    ASSERT_EQ(t.warnings.size(), 1u);
    EXPECT_NE(t.warnings[0].find("1 records have no items"), std::string::npos) << t.warnings[0];
    s.explode = "order";
    EXPECT_FALSE(t.run(s).isOk()) << "not a list";
    t.expectNoLeftovers();
}

// v1.2 U5: log lines become entries with line, time, level and message; a stack trace stays with its entry.
TEST(SourceTables, LogLinesBecomeTimeLevelAndMessage) {
    Import t;
    test::TempDir dir("logs");
    test::writeText(dir / "app.log",
                    "starting up\n"
                    "2024-03-01 08:00:01,250 INFO  [main] Server started on port 8080\n"
                    "2024-03-01T08:00:02.5 [WARNING] Disk 91% full\n"
                    "2024-03-01 08:00:03 ERROR: Request failed\n"
                    "java.lang.IllegalStateException: boom\n"
                    "    at com.example.Main.run(Main.java:10)\n"
                    "\n"
                    "2024-03-01 08:00:04 user u7 logged in\n");
    TableSource s;
    s.kind = SourceKind::Log;
    s.files = {dir / "app.log"};
    auto log = t.run(s);
    ASSERT_TRUE(log.isOk()) << log.status().toString();
    EXPECT_EQ(log->format, SourceFormat::Log);
    EXPECT_EQ(t.columns(*log), "line BIGINT, time TIMESTAMP, level VARCHAR, message VARCHAR");
    EXPECT_EQ(log->rowCount, 5u);
    EXPECT_EQ(t.text("string_agg(line, ',' ORDER BY line)", *log), "1,2,3,4,8");
    EXPECT_EQ(t.text("message", *log, "WHERE line = 1"), "starting up");
    EXPECT_EQ(t.text("time", *log, "WHERE line = 2"), "2024-03-01 08:00:01.25");
    EXPECT_EQ(t.text("level || '|' || message", *log, "WHERE line = 2"), "INFO|[main] Server started on port 8080");
    EXPECT_EQ(t.text("level || '|' || message", *log, "WHERE line = 3"), "WARN|Disk 91% full");
    EXPECT_EQ(t.text("level || '|' || message", *log, "WHERE line = 4"),
              "ERROR|Request failed\njava.lang.IllegalStateException: boom\n    at com.example.Main.run(Main.java:10)");
    EXPECT_EQ(t.text("coalesce(level, '-') || '|' || message", *log, "WHERE line = 8"), "-|user u7 logged in");

    test::writeText(dir / "access.log", "10.0.0.1 - - [10/Oct/2024:13:55:36 +0000] \"GET / HTTP/1.1\" 200 512\n"
                                        "10.0.0.2 - - [10/Oct/2024:13:55:40 +0000] \"GET /x HTTP/1.1\" 404 0\n");
    s.files = {dir / "access.log"};
    auto web = t.run(s);
    ASSERT_TRUE(web.isOk()) << web.status().toString();
    EXPECT_EQ(web->rowCount, 2u);
    EXPECT_EQ(t.text("time", *web, "WHERE line = 2"), "2024-10-10 13:55:40");
    EXPECT_EQ(t.text("message", *web, "WHERE line = 1"), "10.0.0.1 - - [10/Oct/2024:13:55:36 +0000] \"GET / HTTP/1.1\" 200 512");

    test::writeText(dir / "plain.log", "alpha\n\nbeta\n");
    s.files = {dir / "plain.log"};
    auto plain = t.run(s);
    ASSERT_TRUE(plain.isOk()) << plain.status().toString();
    EXPECT_EQ(plain->rowCount, 2u) << "each line a row, empty lines left out";
    ASSERT_EQ(t.warnings.size(), 1u);
    EXPECT_NE(t.warnings[0].find("No time was found"), std::string::npos);
    t.expectNoLeftovers();
}

namespace {
void writeDocx(const fs::path& file, const std::string& body) {
    const std::string xml = "<?xml version=\"1.0\"?><w:document><w:body>" + body + "</w:body></w:document>";
    mz_zip_archive zip{};
    ASSERT_TRUE(mz_zip_writer_init_file(&zip, file.string().c_str(), 0));
    ASSERT_TRUE(mz_zip_writer_add_mem(&zip, "word/document.xml", xml.data(), xml.size(), MZ_DEFAULT_LEVEL));
    ASSERT_TRUE(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
}
std::string para(const std::string& text, const std::string& style = {}) {
    return "<w:p>" + (style.empty() ? std::string() : "<w:pPr><w:pStyle w:val=\"" + style + "\"/></w:pPr>") + "<w:r><w:t>" + text + "</w:t></w:r></w:p>";
}
std::string row(std::initializer_list<std::string> cells, int spanFirst = 1) {
    std::string out = "<w:tr>";
    bool first = true;
    for (const auto& c : cells) {
        out += "<w:tc>" + (first && spanFirst > 1 ? "<w:tcPr><w:gridSpan w:val=\"" + std::to_string(spanFirst) + "\"/></w:tcPr>" : std::string()) + para(c) + "</w:tc>";
        first = false;
    }
    return out + "</w:tr>";
}
}  // namespace

// v1.2 U6: documents as chunks: document, page (PDF), section (the heading above), paragraph, text, length.
TEST(SourceTables, DocumentsBecomeChunksWithPageAndSection) {
    Import t;
    test::TempDir dir("chunks");
    test::writeText(dir / "notes.md", "intro line\n\n# Setup\nInstall it.\nThen run it.\n\n## Use\n\n" + std::string(1000, 'a') + ". " + std::string(1000, 'b') + ".\n");
    writeDocx(dir / "memo.docx", para("Memo", "Title") + para("Hello.") + para("Costs", "Heading1") + para("Too high."));
    test::writeText(dir / "report.pdf", "read by the stand-in");
    const PdfReader pdf = [&](const std::vector<fs::path>&, const fs::path& out, const CancellationToken*) {
        return executeStatement(t.f.conn, "COPY (SELECT * FROM (VALUES (0, 1, E'# Summary\\nGood.'), (0, 2, 'Still good.')) v(file, page, text)) TO " + sqlPath(out) +
                                              " (FORMAT PARQUET)");
    };
    TableSource s;
    s.kind = SourceKind::Documents;
    s.files = {dir / "notes.md", dir / "memo.docx", dir / "report.pdf"};
    s.chunks = true;
    s.paragraphs = true;  // chunks win
    auto chunks = t.run(s, pdf);
    ASSERT_TRUE(chunks.isOk()) << chunks.status().toString();
    EXPECT_EQ(t.columns(*chunks), "document VARCHAR, page INTEGER, section VARCHAR, paragraph INTEGER, text VARCHAR, length INTEGER");
    EXPECT_EQ(t.text("string_agg(document || ':' || coalesce(CAST(page AS VARCHAR), '-') || ':' || coalesce(section, '-') || ':' || paragraph, ' ')", *chunks),
              "notes.md:-:-:1 notes.md:-:Setup:2 notes.md:-:Use:3 notes.md:-:Use:4 memo.docx:-:Memo:1 memo.docx:-:Costs:2 report.pdf:1:Summary:1 report.pdf:2:Summary:2");
    EXPECT_EQ(t.text("text", *chunks, "WHERE document = 'notes.md' AND paragraph = 2"), "Install it.\nThen run it.");
    EXPECT_EQ(t.text("length", *chunks, "WHERE document = 'notes.md' AND paragraph = 3"), "1001") << "cut after the sentence";
    EXPECT_EQ(t.text("left(text, 3)", *chunks, "WHERE document = 'notes.md' AND paragraph = 4"), "bbb");
    EXPECT_EQ(t.text("text", *chunks, "WHERE document = 'memo.docx' AND paragraph = 2"), "Too high.");
    EXPECT_LE(std::stoll(t.text("max(length)", *chunks)), std::int64_t(kChunkChars));
    t.expectNoLeftovers();
}

// v1.2 U6: the tables of a Word file are listed and each becomes a dataset (first row = header, types found).
TEST(SourceTables, WordTablesBecomeDatasets) {
    Import t;
    test::TempDir dir("word-tables");
    const std::string nested = "<w:tbl>" + row({"inner"}) + "</w:tbl>";
    writeDocx(dir / "report.docx", para("Before") + "<w:tbl>" + row({"Item", "Price", ""}) + row({"Lamp", "12.5", "x"}) + row({"Desk, oak", "80", ""}) +
                                       "</w:tbl>" + para("Between") + "<w:tbl>" + row({"Total"}, 2) + row({"a", "b"}) +
                                       "<w:tr><w:tc>" + para("c") + nested + "</w:tc><w:tc>" + para("d") + "</w:tc></w:tr></w:tbl>");
    auto tables = listWordTables(dir / "report.docx");
    ASSERT_TRUE(tables.isOk()) << tables.status().toString();
    ASSERT_EQ(tables->size(), 2u) << "a nested table belongs to its cell";
    EXPECT_EQ((*tables)[0].name, "1");
    EXPECT_EQ((*tables)[0].note, "3 columns, 2 rows");
    EXPECT_EQ((*tables)[1].note, "2 columns, 2 rows");
    TableSource s;
    s.kind = SourceKind::WordTable;
    s.files = {dir / "report.docx"};
    s.table.name = "1";
    s.name = "report table 1";
    auto first = t.run(s);
    ASSERT_TRUE(first.isOk()) << first.status().toString();
    EXPECT_EQ(t.columns(*first), "Item VARCHAR, Price DOUBLE, column_3 VARCHAR");
    EXPECT_EQ(t.text("sum(Price)", *first), "92.5");
    EXPECT_EQ(t.text("Item", *first, "WHERE Price = 80"), "Desk, oak");
    s.table.name = "2";
    auto second = t.run(s);
    ASSERT_TRUE(second.isOk()) << second.status().toString();
    EXPECT_EQ(second->rowCount, 2u);
    EXPECT_EQ(t.text("string_agg(\"Total\", '|')", *second), "a|c\ninner");
    s.table.name = "3";
    EXPECT_FALSE(t.run(s).isOk());
    t.expectNoLeftovers();
}
