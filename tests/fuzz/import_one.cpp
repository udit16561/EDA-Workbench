// Imports one file exactly as the app does and prints what happened (tests/fuzz/run_corpus.py).
//
//   eda_import_one <file> <scratch folder> [route]     route: wizard or plain (CSV); default: every route
//
// Output: one JSON line per route: {"route", "outcome": "ok" | "partial" | "error", "rows", "warnings", "message"}.
// Exit code 0 = every route ended with such a line. Anything else is a crash. The process limits its own
// memory, so a file that asks for too much fails here instead of slowing down the PC.
#include <windows.h>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/Stopwatch.h"
#include "data/catalog/ColumnProfile.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "data/import/CsvImport.h"
#include "data/import/CsvSniffer.h"
#include "data/import/SourceTables.h"
#include "data/import/Xlsx.h"
#include "data/rules/Rules.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::data;

namespace {

std::string escaped(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += std::string("\\") + char(c);
        else if (c < 0x20 || c >= 0x7F) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            out += b;
        } else out += char(c);
    }
    return out;
}

// The time of each step on stderr: shows where a slow file spends it.
struct Step {
    const char* name;
    Stopwatch sw;
    explicit Step(const char* n) : name(n) {}
    ~Step() {
        std::fprintf(stderr, "%s %.0f ms\n", name, sw.elapsedMs());
        std::fflush(stderr);
    }
};

struct Outcome {
    std::vector<std::string> warnings;
    DatasetInfo info;
};

void print(const char* route, const Status& st, const Outcome& o) {
    std::string warnings;
    for (std::size_t i = 0; i < o.warnings.size() && i < 5; ++i) warnings += (i ? ", " : "") + ("\"" + escaped(o.warnings[i].substr(0, 200)) + "\"");
    std::printf("{\"route\": \"%s\", \"outcome\": \"%s\", \"rows\": %llu, \"warnings\": [%s], \"message\": \"%s\"}\n", route,
                !st.isOk() ? "error" : o.warnings.empty() ? "ok" : "partial", static_cast<unsigned long long>(o.info.rowCount),
                warnings.c_str(), escaped(st.isOk() ? std::string() : st.message().substr(0, 400)).c_str());
    std::fflush(stdout);
}

// What the app runs on its own after every import: the column profile and the data checks.
Status afterImport(Connection& conn, const DatasetInfo& info) {
    {
        const Step step("profile");
        auto profile = profileColumns(conn, info);
        if (!profile) return profile.status().withContext("column profile");
    }
    const Step step("checks");
    auto run = rules::runRules(conn, info);
    if (!run) return run.status().withContext("data checks");
    for (const auto& [name, ms] : run->stepMs)
        if (ms > 500) std::fprintf(stderr, "  %s %.0f ms\n", name.c_str(), ms);
    return Status::ok();
}

Status importPlain(Connection& conn, DatasetCatalog& catalog, const fs::path& file, Outcome& o) {
    {
        const Step step("plain import");
        EDA_ASSIGN_OR_RETURN(o.info, catalog.importFile(conn, file, {}, {}));
    }
    return afterImport(conn, o.info);
}

// The import wizard: detect, preview, import with the detected plan.
Status importWizard(Connection& conn, DatasetCatalog& catalog, const fs::path& csv, Outcome& o) {
    CsvSniffResult sniff;
    {
        const Step step("detect");
        EDA_ASSIGN_OR_RETURN(sniff, sniffCsv(csv));
    }
    for (const auto& w : sniff.warnings)
        if (w.severity == "warning") o.warnings.push_back(w.message);
    ImportOptions opts;
    opts.csv = specFromSniff(sniff);
    {
        const Step step("preview");
        EDA_ASSIGN_OR_RETURN(CsvPreview preview, csvPreview(conn, csv, *opts.csv, 100));
        (void)detectFillDown(preview);
    }
    {
        const Step step("wizard import");
        EDA_ASSIGN_OR_RETURN(o.info, catalog.importFile(conn, csv, opts, {}));
    }
    for (const auto& c : o.info.conversionIssues) o.warnings.push_back(c.column + ": values that could not be read");
    return afterImport(conn, o.info);
}

Status importExcel(Connection& conn, DatasetCatalog& catalog, const fs::path& file, const fs::path& work, Outcome& o) {
    EDA_ASSIGN_OR_RETURN(auto sheets, listXlsxSheets(file));
    const fs::path csv = work / "sheet.csv";
    EDA_ASSIGN_OR_RETURN(auto stats, xlsxSheetToCsv(file, sheets.front().name, csv));
    (void)stats;
    return importWizard(conn, catalog, csv, o);
}

Status importSource(Connection& conn, DatasetCatalog& catalog, const fs::path& file, SourceKind kind, const fs::path& work, Outcome& o) {
    TableSource s;
    s.kind = kind;
    s.files = {file};
    if (kind == SourceKind::Database) {
        EDA_ASSIGN_OR_RETURN(auto tables, listDatabaseTables(conn, file));
        s.table = tables.front();
    }
    {
        const Step step("source import");
        EDA_ASSIGN_OR_RETURN(o.info, importTableSource(conn, catalog, s, work, {}, o.warnings));
    }
    return afterImport(conn, o.info);
}

int run(const fs::path& file, const fs::path& work, const std::string& only) {
    std::error_code ec;
    fs::create_directories(work, ec);
    DatabaseConfig cfg;
    cfg.threads = 2;
    cfg.memoryLimit = "1GB";
    cfg.tempDirectory = work / "spill";
    auto db = Database::open(cfg);
    if (!db) {
        std::fprintf(stderr, "%s\n", db.status().toString().c_str());
        return 3;
    }
    auto conn = Connection::connect(*db);
    if (!conn) return 3;
    DatasetCatalog catalog;
    const auto route = [&](const char* name, auto&& fn) {
        if (!only.empty() && only != name) return;
        Outcome o;
        Status st;
        try {
            st = fn(o);
        } catch (const std::bad_alloc&) {  // as in a job: JobManager turns exceptions into a failed job
            st = Status(ErrorCode::OutOfMemory, "EXCEPTION: out of memory");
        } catch (const std::exception& e) {
            st = Status(ErrorCode::Internal, std::string("EXCEPTION: ") + e.what());
        }
        print(name, st, o);
    };
    if (isExcelFile(file)) {
        route("excel", [&](Outcome& o) { return importExcel(*conn, catalog, file, work, o); });
    } else if (const auto kind = sourceKindOf(file)) {
        route("source", [&](Outcome& o) { return importSource(*conn, catalog, file, *kind, work, o); });
    } else {
        const auto format = detectFormat(file);
        if (format && *format == SourceFormat::Csv) route("wizard", [&](Outcome& o) { return importWizard(*conn, catalog, file, o); });
        route("plain", [&](Outcome& o) { return importPlain(*conn, catalog, file, o); });
    }
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) {
        std::fprintf(stderr, "eda_import_one <file> <scratch folder> [route]\neda_import_one --make-duckdb <file>\n");
        return 2;
    }
    if (std::wstring(argv[1]) == L"--make-duckdb") {  // a valid database for the corpus to damage
        DatabaseConfig cfg;
        const auto name = fs::path(argv[2]).u8string();
        cfg.path.assign(name.begin(), name.end());
        auto db = Database::open(cfg);
        auto conn = db ? Connection::connect(*db) : Result<Connection>(db.status());
        return conn && executeStatement(*conn, "CREATE TABLE orders AS SELECT range AS id, 'name ' || range AS name, range / 3.0 AS amount "
                                               "FROM range(5000)").isOk() ? 0 : 1;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // a crash must end the process, not open a window
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#ifndef __SANITIZE_ADDRESS__  // AddressSanitizer reserves terabytes of address space
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limits.ProcessMemoryLimit = SIZE_T(3) << 30;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) ||
        !AssignProcessToJobObject(job, GetCurrentProcess())) {
        std::fprintf(stderr, "cannot limit the memory (error %lu)\n", GetLastError());
        return 3;
    }
#endif
    std::string only;
    if (argc == 4)
        for (const wchar_t* c = argv[3]; *c; ++c) only += char(*c);
    return run(argv[1], argv[2], only);
}
