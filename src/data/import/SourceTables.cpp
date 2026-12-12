#include "data/import/SourceTables.h"

#include "core/Paths.h"
#include "data/catalog/ColumnProfile.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#include <sqlite3.h>

#include "data/import/CsvSniffer.h"
#include "data/import/ZipXml.h"

namespace eda::data {
namespace fs = std::filesystem;

namespace {

using zipxml::pathText;

constexpr std::array<std::pair<SourceKind, const char*>, 3> kKinds = {
    {{SourceKind::Json, "json"}, {SourceKind::Database, "database"}, {SourceKind::Documents, "documents"}}};

std::string extensionOf(const fs::path& p) {
    std::string e = pathText(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e;
}

std::string lowered(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

Result<std::string> readBytes(const fs::path& p, std::size_t limit = std::string::npos) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return Status{ErrorCode::NotFound, "cannot open " + pathText(p)};
    if (limit == std::string::npos) return std::string(std::istreambuf_iterator<char>(f), {});
    std::string head(limit, '\0');
    f.read(head.data(), std::streamsize(limit));
    head.resize(std::size_t(f.gcount()));
    return head;
}

// Every column of a query as (name, type).
Result<std::vector<ColumnInfo>> describeQuery(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT column_name, column_type FROM (DESCRIBE " + sql + ")", exec));
    std::vector<ColumnInfo> out;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        auto* names = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
        auto* types = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(1)));
        for (std::uint64_t r = 0; r < c.size(); ++r)
            out.push_back({std::string(duckdb_string_t_data(&names[r]), duckdb_string_t_length(names[r])),
                           std::string(duckdb_string_t_data(&types[r]), duckdb_string_t_length(types[r]))});
    }
    return out;
}

// A temporary table of this connection, dropped at the end of the import.
struct TempTable {
    Connection& conn;
    std::string name;
    TempTable(Connection& c, std::string n) : conn(c), name(std::move(n)) { (void)executeStatement(conn, "DROP TABLE IF EXISTS temp." + name); }
    ~TempTable() { (void)executeStatement(conn, "DROP TABLE IF EXISTS temp." + name); }
    std::string sql() const { return "temp." + name; }
};

class Appender {
public:
    static Result<std::unique_ptr<Appender>> create(Connection& conn, const std::string& tempTable) {
        auto a = std::unique_ptr<Appender>(new Appender());
        if (duckdb_appender_create_ext(conn.handle(), "temp", "main", tempTable.c_str(), &a->app_) == DuckDBError) return a->error();
        return a;
    }
    ~Appender() {
        if (app_) duckdb_appender_destroy(&app_);
    }
    duckdb_appender raw() { return app_; }
    Status endRow() { return duckdb_appender_end_row(app_) == DuckDBError ? error() : Status::ok(); }
    Status close() { return duckdb_appender_close(app_) == DuckDBError ? error() : Status::ok(); }

private:
    Appender() = default;
    Status error() {
        std::string msg = "cannot store the rows";
        if (duckdb_error_data e = app_ ? duckdb_appender_error_data(app_) : nullptr) {
            if (duckdb_error_data_has_error(e)) msg += std::string(": ") + duckdb_error_data_message(e);
            duckdb_destroy_error_data(&e);
        }
        return {ErrorCode::QueryError, msg};
    }
    duckdb_appender app_ = nullptr;
};

Status checkCancelled(const ExecuteOptions& exec) {
    return exec.token && exec.token->isCancelled() ? Status::cancelled("Import cancelled") : Status::ok();
}

// ---------------------------------------------------------------- JSON

constexpr std::size_t kMaxJsonColumns = 1000;
// DuckDB's JSON reader runs out of stack for deeply nested values and ends the whole program (500 levels
// were enough), so the depth is checked before it reads the file.
constexpr int kMaxJsonDepth = 64;

Status checkJsonDepth(const fs::path& file, const ExecuteOptions& exec) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {ErrorCode::NotFound, "cannot open " + pathText(file)};
    const std::string ext = extensionOf(file);
    const bool lines = ext == ".jsonl" || ext == ".ndjson";  // one record per line: a broken line must not affect the next
    std::string buf(1 << 20, '\0');
    int depth = 0;
    bool text = false, escaped = false;
    while (in) {
        EDA_RETURN_IF_ERROR(checkCancelled(exec));
        in.read(buf.data(), std::streamsize(buf.size()));
        for (std::streamsize i = 0; i < in.gcount(); ++i) {
            const char c = buf[std::size_t(i)];
            if (lines && c == '\n') {
                depth = 0;
                text = escaped = false;
            } else if (text) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') text = false;
            } else if (c == '"') {
                text = true;
            } else if (c == '{' || c == '[') {
                if (++depth > kMaxJsonDepth)
                    return {ErrorCode::InvalidArgument, pathText(file.filename()) + " is nested too deeply (more than " + std::to_string(kMaxJsonDepth) +
                                                            " levels of lists and objects)"};
            } else if (c == '}' || c == ']') {
                depth = std::max(0, depth - 1);
            }
        }
    }
    return Status::ok();
}

Result<std::string> jsonSelect(Connection& conn, const TableSource& s, TempTable& raw, TempTable& records, std::vector<std::string>& warnings,
                               const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(checkJsonDepth(s.files[0], exec));
    // sample_size=-1: types from every record; never MAP (keys become columns), objects up to 128 MB
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TEMP TABLE " + raw.name + " AS SELECT * FROM read_json(" + sqlPath(s.files[0]) +
                                                   ", format = 'auto', records = 'auto', sample_size = -1, map_inference_threshold = -1, "
                                                   "field_appearance_threshold = 0, maximum_object_size = 134217728)",
                                         exec)
                            .withContext("Reading " + pathText(s.files[0].filename()) + " failed"));
    EDA_ASSIGN_OR_RETURN(auto columns, describeQuery(conn, "SELECT * FROM " + raw.sql(), exec));
    std::string from = raw.sql();
    const auto isRecordList = [](const std::string& t) { return t.rfind("STRUCT(", 0) == 0 && t.size() > 2 && t.compare(t.size() - 3, 3, ")[]") == 0; };
    const auto lists = std::count_if(columns.begin(), columns.end(), [&](const ColumnInfo& c) { return isRecordList(c.type); });
    EDA_ASSIGN_OR_RETURN(std::int64_t rows, queryInt64(conn, "SELECT count(*) FROM " + raw.sql(), exec));
    if (rows == 0) return Status{ErrorCode::InvalidArgument, pathText(s.files[0].filename()) + " has no records"};
    if (rows == 1 && lists == 1) {  // {"items": [{...}, {...}], "count": 2}
        const auto list = std::find_if(columns.begin(), columns.end(), [&](const ColumnInfo& c) { return isRecordList(c.type); });
        EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TEMP TABLE " + records.name + " AS SELECT unnest(r) FROM (SELECT unnest(" +
                                                       quoteIdentifier(list->name) + ") AS r FROM " + raw.sql() + ")",
                                             exec));
        if (columns.size() > 1)
            warnings.push_back("The rows are the records in \"" + list->name + "\"; the other " + std::to_string(columns.size() - 1) +
                               " top-level fields were left out.");
        from = records.sql();
        EDA_ASSIGN_OR_RETURN(columns, describeQuery(conn, "SELECT * FROM " + from, exec));
    }

    struct Item {
        std::string expr, name, type;
    };
    std::vector<Item> items;
    for (const auto& c : columns) items.push_back({quoteIdentifier(c.name), c.name, c.type});
    bool tooWide = false;
    for (std::size_t i = 0; s.flatten && i < items.size();) {
        const bool object = items[i].type.rfind("STRUCT(", 0) == 0 && items[i].type.back() == ')';
        if (!object || tooWide) {
            ++i;
            continue;
        }
        const Item parent = items[i];
        EDA_ASSIGN_OR_RETURN(auto fields, describeQuery(conn, "SELECT unnest(" + parent.expr + ") FROM " + from, exec));
        if (items.size() + fields.size() > kMaxJsonColumns) {
            tooWide = true;
            warnings.push_back("There are more than " + std::to_string(kMaxJsonColumns) + " nested fields; the rest stay as JSON text.");
            continue;
        }
        items.erase(items.begin() + std::ptrdiff_t(i));
        std::vector<Item> children;
        for (const auto& f : fields)
            children.push_back({"struct_extract(" + parent.expr + ", " + quoteLiteral(f.name) + ")", parent.name + "." + f.name, f.type});
        items.insert(items.begin() + std::ptrdiff_t(i), children.begin(), children.end());  // a child may be an object again
    }

    std::string select;
    std::set<std::string> used;
    for (const auto& item : items) {
        std::string name = item.name;
        for (int n = 2; !used.insert(lowered(name)).second; ++n) name = item.name + "_" + std::to_string(n);
        const bool nested = item.type.back() == ']' || item.type.rfind("STRUCT(", 0) == 0 || item.type.rfind("MAP(", 0) == 0;
        std::string expr = item.expr;
        if (nested) expr = "CAST(to_json(" + expr + ") AS VARCHAR)";
        else if (item.type == "JSON") expr = "(" + expr + " ->> '$')";  // mixed types: the value as text
        select += (select.empty() ? "SELECT " : ", ") + expr + " AS " + quoteIdentifier(name);
    }
    if (select.empty()) return Status{ErrorCode::InvalidArgument, pathText(s.files[0].filename()) + " has no records"};
    return select + " FROM " + from;
}

// ---------------------------------------------------------------- database files

bool isSqlite(const std::string& head) { return head.compare(0, 16, std::string("SQLite format 3\0", 16)) == 0; }
bool isDuckDb(const std::string& head) { return head.size() >= 12 && head.compare(8, 4, "DUCK") == 0; }

Result<bool> sqliteFile(const fs::path& file) {  // false = DuckDB
    EDA_ASSIGN_OR_RETURN(std::string head, readBytes(file, 16));
    if (isSqlite(head)) return true;
    if (isDuckDb(head)) return false;
    return Status{ErrorCode::InvalidArgument, pathText(file.filename()) + " is not an SQLite or DuckDB database (or it is encrypted)"};
}

// DuckDB attaches a file once per process, and the alias is visible to every connection.
std::mutex& attachMutex() {
    static std::mutex m;
    return m;
}
constexpr const char* kAttached = "eda_source_file";
struct Attached {
    Connection& conn;
    std::lock_guard<std::mutex> lock{attachMutex()};
    bool ok = false;
    Status open(const fs::path& file, const ExecuteOptions& exec) {
        Status st = executeStatement(conn, "ATTACH " + sqlPath(file) + " AS " + std::string(kAttached) + " (TYPE duckdb, READ_ONLY)", exec);
        ok = st.isOk();
        return st.withContext("Opening " + pathText(file.filename()) + " failed");
    }
    ~Attached() {
        if (ok) (void)executeStatement(conn, "DETACH " + std::string(kAttached));
    }
};

// A view is a query that comes with the file and may never end; tables always do.
constexpr std::chrono::seconds kMaxViewTime{20};

class Sqlite {
public:
    ~Sqlite() {
        if (db_) sqlite3_close(db_);
        std::error_code ec;
        if (!copyDir_.empty()) fs::remove_all(copyDir_, ec);  // our own folder, created in open()
    }
    Status open(const fs::path& file, const fs::path& tempDir) {
        std::error_code ec;
        fs::path path = file;
        std::vector<fs::path> logs;
        for (const char* suffix : {"-wal", "-journal"}) {
            fs::path log = file;
            log += suffix;
            if (fs::is_regular_file(log, ec) && fs::file_size(log, ec) > 0) logs.push_back(log);
        }
        if (!logs.empty()) {  // unfinished changes: SQLite would write next to the source to read them
            static std::mutex m;
            static int counter = 0;
            {
                std::lock_guard lock(m);
                copyDir_ = tempDir / ("sqlite-copy-" + std::to_string(++counter));
            }
            fs::create_directories(copyDir_, ec);
            path = copyDir_ / file.filename();
            fs::copy_file(file, path, fs::copy_options::overwrite_existing, ec);
            for (const auto& log : logs)
                if (!ec) fs::copy_file(log, copyDir_ / log.filename(), fs::copy_options::overwrite_existing, ec);
            if (ec) return {ErrorCode::IoError, "cannot make a temporary copy of " + pathText(file.filename()) + ": " + ec.message()};
        }
        std::string uri = "file:///";
        for (char c : pathText(path)) {
            if (c == '\\') uri += '/';
            else if (c == '%') uri += "%25";
            else if (c == '?') uri += "%3f";
            else if (c == '#') uri += "%23";
            else uri += c;
        }
        // immutable: no locks and no files next to the source
        uri += logs.empty() ? "?mode=ro&immutable=1" : "?mode=rw";
        const int rc = sqlite3_open_v2(uri.c_str(), &db_, SQLITE_OPEN_URI | (logs.empty() ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE), nullptr);
        return rc == SQLITE_OK ? Status::ok() : error("cannot open " + pathText(file.filename()));
    }
    // From now on a running query stops when the job is cancelled and, for a view, after `kMaxViewTime`.
    void watch(const ExecuteOptions& exec, bool view) {
        token_ = exec.token;
        deadline_ = view ? std::chrono::steady_clock::now() + kMaxViewTime : std::chrono::steady_clock::time_point::max();
        sqlite3_progress_handler(db_, 10000, [](void* p) {
            auto* self = static_cast<Sqlite*>(p);
            self->late_ = std::chrono::steady_clock::now() > self->deadline_;
            return int(self->late_ || (self->token_ && self->token_->isCancelled()));
        }, this);
    }
    bool late() const { return late_; }
    Status error(const std::string& what) {
        if (token_ && token_->isCancelled()) return Status::cancelled("Import cancelled");
        return {ErrorCode::IoError, what + ": " + (db_ ? sqlite3_errmsg(db_) : "out of memory")};
    }

    struct Statement {
        sqlite3_stmt* s = nullptr;
        ~Statement() { sqlite3_finalize(s); }
    };
    Status prepare(const std::string& sql, Statement& out) {
        return sqlite3_prepare_v2(db_, sql.c_str(), -1, &out.s, nullptr) == SQLITE_OK ? Status::ok() : error("cannot read the table");
    }

private:
    const CancellationToken* token_ = nullptr;
    std::chrono::steady_clock::time_point deadline_;
    bool late_ = false;
    sqlite3* db_ = nullptr;
    fs::path copyDir_;
};

std::string sqliteText(sqlite3_stmt* s, int col) {
    const auto* p = reinterpret_cast<const char*>(sqlite3_column_text(s, col));
    return p ? decodeTextBytes(std::string(p, std::size_t(sqlite3_column_bytes(s, col)))) : std::string();
}

// Copies an SQLite table or view into `stage`; returns the SELECT with the final types.
Result<std::string> sqliteSelect(Connection& conn, const TableSource& s, TempTable& stage, const fs::path& tempDir,
                                 std::vector<std::string>& warnings, const ExecuteOptions& exec) {
    Sqlite db;
    EDA_RETURN_IF_ERROR(db.open(s.files[0], tempDir));
    bool view = false;
    {
        Sqlite::Statement st;
        EDA_RETURN_IF_ERROR(db.prepare("SELECT 1 FROM sqlite_master WHERE type = 'view' AND name = ?", st));
        sqlite3_bind_text(st.s, 1, s.table.name.data(), int(s.table.name.size()), SQLITE_TRANSIENT);
        view = sqlite3_step(st.s) == SQLITE_ROW;
    }
    db.watch(exec, view);
    const auto readError = [&]() -> Status {
        if (!db.late()) return db.error("cannot read " + s.table.name);
        return {ErrorCode::InvalidArgument, "the view \"" + s.table.name + "\" takes too long (more than " + std::to_string(kMaxViewTime.count()) +
                                                " s). Save its result as a table in the database and import that."};
    };
    std::string table = "\"";
    for (char c : s.table.name) table += c == '"' ? "\"\"" : std::string(1, c);
    table += "\"";

    struct Column {
        std::string name, declared;
        bool text = false, real = false, blob = false, whole = false;
    };
    std::vector<Column> columns;
    {
        Sqlite::Statement st;
        EDA_RETURN_IF_ERROR(db.prepare("SELECT * FROM " + table, st));
        for (int i = 0; i < sqlite3_column_count(st.s); ++i) {
            Column c;
            c.name = sqlite3_column_name(st.s, i);
            const char* declared = sqlite3_column_decltype(st.s, i);
            c.declared = declared ? lowered(declared) : std::string();
            columns.push_back(c);
        }
        // SQLite types belong to values, not to columns: look at every value first
        for (std::uint64_t n = 0;; ++n) {
            const int rc = sqlite3_step(st.s);
            if (rc == SQLITE_DONE) break;
            if (rc != SQLITE_ROW) return readError();
            if (n % 4096 == 0) EDA_RETURN_IF_ERROR(checkCancelled(exec));
            for (std::size_t i = 0; i < columns.size(); ++i) {
                switch (sqlite3_column_type(st.s, int(i))) {
                    case SQLITE_INTEGER: columns[i].whole = true; break;
                    case SQLITE_FLOAT: columns[i].real = true; break;
                    case SQLITE_TEXT: columns[i].text = true; break;
                    case SQLITE_BLOB: columns[i].blob = true; break;
                    default: break;
                }
            }
        }
    }
    if (columns.empty()) return Status{ErrorCode::InvalidArgument, s.table.name + " has no columns"};

    std::string ddl;
    std::set<std::string> used;
    for (auto& c : columns) {
        std::string name = c.name;
        for (int n = 2; !used.insert(lowered(name)).second; ++n) name = c.name + "_" + std::to_string(n);
        c.name = name;
        ddl += (ddl.empty() ? "" : ", ") + quoteIdentifier(name) + (c.text || !(c.whole || c.real) ? " VARCHAR" : c.real ? " DOUBLE" : " BIGINT");
        if (c.blob) warnings.push_back("Binary values in \"" + name + "\" were left empty.");
    }
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TEMP TABLE " + stage.name + " (" + ddl + ")", exec));
    {
        EDA_ASSIGN_OR_RETURN(auto app, Appender::create(conn, stage.name));
        Sqlite::Statement st;
        EDA_RETURN_IF_ERROR(db.prepare("SELECT * FROM " + table, st));
        for (std::uint64_t n = 0;; ++n) {
            const int rc = sqlite3_step(st.s);
            if (rc == SQLITE_DONE) break;
            if (rc != SQLITE_ROW) return readError();
            if (n % 4096 == 0) EDA_RETURN_IF_ERROR(checkCancelled(exec));
            for (std::size_t i = 0; i < columns.size(); ++i) {
                const int type = sqlite3_column_type(st.s, int(i));
                if (type == SQLITE_NULL || type == SQLITE_BLOB) {
                    duckdb_append_null(app->raw());
                } else if (columns[i].text) {
                    const std::string v = sqliteText(st.s, int(i));
                    duckdb_append_varchar_length(app->raw(), v.data(), v.size());
                } else if (columns[i].real) {
                    duckdb_append_double(app->raw(), sqlite3_column_double(st.s, int(i)));
                } else {
                    duckdb_append_int64(app->raw(), sqlite3_column_int64(st.s, int(i)));
                }
            }
            EDA_RETURN_IF_ERROR(app->endRow());
        }
        EDA_RETURN_IF_ERROR(app->close());
    }

    // SQLite keeps dates as text: columns declared as a date or time become one if every value converts
    std::string select;
    for (const auto& c : columns) {
        const std::string q = quoteIdentifier(c.name);
        std::string expr = q;
        const bool date = c.declared.find("date") != std::string::npos, time = c.declared.find("time") != std::string::npos;
        if (c.text && (date || time)) {
            EDA_ASSIGN_OR_RETURN(std::int64_t left, queryInt64(conn, "SELECT count(*) FROM " + stage.sql() + " WHERE " + q +
                                                                         " IS NOT NULL AND TRY_CAST(" + q + " AS TIMESTAMP) IS NULL",
                                                               exec));
            EDA_ASSIGN_OR_RETURN(std::int64_t withTime, queryInt64(conn, "SELECT count(*) FROM " + stage.sql() + " WHERE length(" + q + ") > 10", exec));
            if (left == 0) expr = "CAST(" + q + (withTime > 0 || !date ? " AS TIMESTAMP) AS " : " AS DATE) AS ") + q;
        }
        select += (select.empty() ? "SELECT " : ", ") + expr;
    }
    return select + " FROM " + stage.sql();
}

// ---------------------------------------------------------------- documents

// Paragraphs of a Word document, separated by blank lines.
Result<std::string> docxText(const fs::path& file) {
    zipxml::Zip zip;
    EDA_RETURN_IF_ERROR(zip.open(file));
    EDA_ASSIGN_OR_RETURN(std::string xml, zip.read("word/document.xml"));
    zipxml::XmlScanner scanner(xml);
    zipxml::Tag tag;
    std::string before, out, paragraph;
    bool inText = false;
    int fallback = 0;  // mc:Fallback repeats the text of the preferred version
    while (scanner.next(tag, &before)) {
        if (inText && fallback == 0) paragraph += zipxml::decodeEntities(before);
        inText = tag.name == "t" && !tag.end && !tag.selfClosing;
        if (tag.name == "Fallback" && !tag.selfClosing) fallback += tag.end ? -1 : 1;
        if (fallback > 0) continue;
        if ((tag.name == "tab" && !tag.end) || (tag.name == "tc" && tag.end)) paragraph += '\t';
        else if ((tag.name == "br" || tag.name == "cr") && !tag.end) paragraph += '\n';
        else if (tag.name == "p" && (tag.end || tag.selfClosing)) {
            if (paragraph.find_first_not_of(" \t\n") != std::string::npos) out += (out.empty() ? "" : "\n\n") + paragraph;
            paragraph.clear();
        }
    }
    return out;
}

Result<std::string> documentsSelect(Connection& conn, const TableSource& s, TempTable& stage, TempTable& names, const fs::path& tempDir,
                                    const PdfReader& pdfReader, std::vector<std::string>& warnings, const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TEMP TABLE " + names.name + " (file INTEGER, document VARCHAR)", exec));
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TEMP TABLE " + stage.name + " (file INTEGER, part INTEGER, text VARCHAR)", exec));
    std::map<std::string, int> count;
    for (const auto& f : s.files) ++count[lowered(pathText(f.filename()))];
    std::vector<fs::path> pdfs;
    std::vector<int> pdfIndex;
    {
        EDA_ASSIGN_OR_RETURN(auto nameRows, Appender::create(conn, names.name));
        EDA_ASSIGN_OR_RETURN(auto textRows, Appender::create(conn, stage.name));
        for (std::size_t i = 0; i < s.files.size(); ++i) {
            EDA_RETURN_IF_ERROR(checkCancelled(exec));
            const fs::path& f = s.files[i];
            std::string name = pathText(f.filename());
            if (count[lowered(name)] > 1) name = pathText(f.parent_path().filename()) + "/" + name;
            duckdb_append_int32(nameRows->raw(), int(i));
            duckdb_append_varchar_length(nameRows->raw(), name.data(), name.size());
            EDA_RETURN_IF_ERROR(nameRows->endRow());
            const std::string ext = extensionOf(f);
            if (ext == ".pdf") {
                pdfs.push_back(f);
                pdfIndex.push_back(int(i));
                continue;
            }
            std::string text;
            if (ext == ".docx") {
                EDA_ASSIGN_OR_RETURN(text, docxText(f));
            } else {
                EDA_ASSIGN_OR_RETURN(std::string bytes, readBytes(f));
                text = decodeTextBytes(bytes);
                text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
                text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());
            }
            duckdb_append_int32(textRows->raw(), int(i));
            duckdb_append_int32(textRows->raw(), 1);
            duckdb_append_varchar_length(textRows->raw(), text.data(), text.size());
            EDA_RETURN_IF_ERROR(textRows->endRow());
        }
        EDA_RETURN_IF_ERROR(nameRows->close());
        EDA_RETURN_IF_ERROR(textRows->close());
    }
    if (!pdfs.empty()) {
        if (!pdfReader) return Status{ErrorCode::InvalidArgument, "PDF files cannot be read here"};
        std::error_code ec;
        fs::create_directories(tempDir, ec);
        const fs::path parquet = tempDir / "pdf-pages.parquet";
        EDA_RETURN_IF_ERROR(pdfReader(pdfs, parquet, exec.token));
        std::string index = "[";
        for (std::size_t i = 0; i < pdfIndex.size(); ++i) index += (i ? ", " : "") + std::to_string(pdfIndex[i]);
        const Status st = executeStatement(conn, "INSERT INTO " + stage.sql() + " SELECT (" + index + "])[file + 1], page, text FROM read_parquet(" +
                                                     sqlPath(parquet) + ")",
                                           exec);
        fs::remove(parquet, ec);
        EDA_RETURN_IF_ERROR(st);
    }

    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT document FROM " + names.sql() + " n WHERE NOT EXISTS (SELECT 1 FROM " + stage.sql() +
                                                           " t WHERE t.file = n.file AND trim(t.text, E' \\t\\n') <> '') ORDER BY file",
                                                 exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        auto* v = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
        for (std::uint64_t r = 0; r < c.size(); ++r)
            warnings.push_back(std::string(duckdb_string_t_data(&v[r]), duckdb_string_t_length(v[r])) +
                               " has no text (a scanned PDF holds pictures of text, which are not read).");
    }
    const std::string trimmed = "nullif(trim(x, E' \\t\\n'), '')";
    if (!s.paragraphs)
        return "SELECT document, " + trimmed + " AS text FROM (SELECT n.file, document, string_agg(t.text, E'\\n\\n' ORDER BY part) AS x FROM " +
               names.sql() + " n LEFT JOIN " + stage.sql() + " t USING (file) GROUP BY ALL) ORDER BY file";
    return "SELECT document, row_number() OVER (PARTITION BY file ORDER BY part, pos) AS paragraph, text FROM (SELECT file, part, pos, " + trimmed +
           " AS text FROM (SELECT file, part, unnest(p) AS x, generate_subscripts(p, 1) AS pos FROM (SELECT file, part, "
           "regexp_split_to_array(text, '\\n[ \\t]*\\n') AS p FROM " + stage.sql() + "))) JOIN " + names.sql() +
           " USING (file) WHERE text IS NOT NULL ORDER BY file, paragraph";
}

}  // namespace

const char* toString(SourceKind kind) {
    for (const auto& [k, name] : kKinds)
        if (k == kind) return name;
    return "";
}

std::optional<SourceKind> sourceKindFromString(const std::string& s) {
    for (const auto& [k, name] : kKinds)
        if (s == name) return k;
    return std::nullopt;
}

std::optional<SourceKind> sourceKindOf(const fs::path& path) {
    const std::string e = extensionOf(path);
    const auto in = [&](std::initializer_list<const char*> list) { return std::find(list.begin(), list.end(), e) != list.end(); };
    if (in({".json", ".jsonl", ".ndjson"})) return SourceKind::Json;
    if (in({".db", ".sqlite", ".sqlite3", ".db3", ".duckdb"})) return SourceKind::Database;
    if (in({".docx", ".pdf", ".md"})) return SourceKind::Documents;
    return std::nullopt;
}

Result<std::vector<DatabaseTable>> listDatabaseTables(Connection& conn, const fs::path& file, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(bool sqlite, sqliteFile(file));
    std::vector<DatabaseTable> out;
    if (sqlite) {
        std::error_code ec;
        Sqlite db;
        EDA_RETURN_IF_ERROR(db.open(file, fs::temp_directory_path(ec) / "eda-workbench"));
        Sqlite::Statement st;
        EDA_RETURN_IF_ERROR(db.prepare("SELECT name FROM sqlite_master WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' ORDER BY name", st));
        int rc = 0;
        while ((rc = sqlite3_step(st.s)) == SQLITE_ROW) out.push_back({"", sqliteText(st.s, 0)});
        if (rc != SQLITE_DONE) return db.error("cannot read " + pathText(file.filename()));
    } else {
        Attached db{conn};
        EDA_RETURN_IF_ERROR(db.open(file, exec));
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT schema_name, table_name FROM duckdb_tables() WHERE database_name = " +
                                                               quoteLiteral(kAttached) + " AND NOT internal ORDER BY ALL",
                                                     exec));
        for (;;) {
            EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
            if (!c.valid()) break;
            auto* schemas = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
            auto* tables = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(1)));
            for (std::uint64_t r = 0; r < c.size(); ++r) {
                std::string schema(duckdb_string_t_data(&schemas[r]), duckdb_string_t_length(schemas[r]));
                out.push_back({schema == "main" ? "" : schema, std::string(duckdb_string_t_data(&tables[r]), duckdb_string_t_length(tables[r]))});
            }
        }
    }
    if (out.empty()) return Status{ErrorCode::NotFound, pathText(file.filename()) + " has no tables"};
    return out;
}

Result<DatasetInfo> importTableSource(Connection& conn, DatasetCatalog& catalog, const TableSource& source, const fs::path& tempDir,
                                      const PdfReader& pdfReader, std::vector<std::string>& warnings, const ExecuteOptions& exec) {
    TableSource s = source;
    if (s.files.empty() || (s.kind != SourceKind::Documents && s.files.size() != 1))
        return Status{ErrorCode::InvalidArgument, "choose exactly one file"};
    DatasetInfo base;
    std::error_code ec;
    for (auto& f : s.files) {
        f = fs::absolute(f, ec);
        EDA_RETURN_IF_ERROR(checkPathLength(f));
        if (!fs::is_regular_file(f, ec)) return Status{ErrorCode::NotFound, "Source file not found: " + pathText(f)};
        base.sourceBytes += fs::file_size(f, ec);
    }
    base.source = s.files.size() == 1 ? s.files[0] : s.files[0].parent_path();
    base.format = s.kind == SourceKind::Json ? SourceFormat::Json : s.kind == SourceKind::Database ? SourceFormat::Database : SourceFormat::Documents;
    const std::string name = s.name.empty() ? pathText(s.files[0].stem()) : s.name;

    TempTable a(conn, "eda_import_a"), b(conn, "eda_import_b");
    std::string select;
    if (s.kind == SourceKind::Json) {
        EDA_ASSIGN_OR_RETURN(select, jsonSelect(conn, s, a, b, warnings, exec));
    } else if (s.kind == SourceKind::Documents) {
        EDA_ASSIGN_OR_RETURN(select, documentsSelect(conn, s, a, b, tempDir, pdfReader, warnings, exec));
    } else {
        EDA_ASSIGN_OR_RETURN(bool sqlite, sqliteFile(s.files[0]));
        if (!sqlite) {
            Attached db{conn};
            EDA_RETURN_IF_ERROR(db.open(s.files[0], exec));
            return catalog.createDerived(conn, base, name,
                                         "SELECT * FROM " + std::string(kAttached) + "." + quoteIdentifier(s.table.schema.empty() ? "main" : s.table.schema) +
                                             "." + quoteIdentifier(s.table.name),
                                         exec);
        }
        EDA_ASSIGN_OR_RETURN(select, sqliteSelect(conn, s, a, tempDir, warnings, exec));
    }
    auto made = catalog.createDerived(conn, base, name, select, exec);
    if (made)
        if (std::string w = manyColumnsWarning(made->columns.size()); !w.empty()) warnings.push_back(std::move(w));
    return made;
}

}  // namespace eda::data
