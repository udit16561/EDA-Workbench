#include "data/import/MultiFile.h"

#include <algorithm>
#include <map>
#include <set>

namespace eda::data {
namespace fs = std::filesystem;

namespace {

std::string fileName(const fs::path& p) { return p.filename().string(); }

std::string fileList(const std::vector<std::string>& names) {
    std::string s;
    const std::size_t shown = std::min<std::size_t>(names.size(), 3);
    for (std::size_t i = 0; i < shown; ++i) s += (i ? ", " : "") + names[i];
    if (names.size() > shown) s += " and " + std::to_string(names.size() - shown) + " more";
    return s;
}

std::string scanList(const std::vector<fs::path>& files, SourceFormat format) {
    std::string list = "[";
    for (std::size_t i = 0; i < files.size(); ++i) list += (i ? ", " : "") + sqlPath(fs::absolute(files[i]));
    list += "]";
    // filename = a column of our own name, so a data column called "filename" does not clash
    return format == SourceFormat::Csv ? "read_csv(" + list + ", union_by_name = true, filename = '__eda_file')"
                                       : "read_parquet(" + list + ", union_by_name = true, filename = '__eda_file')";
}

}  // namespace

Result<std::vector<fs::path>> listDataFiles(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return Status{ErrorCode::NotFound, "Not a folder: " + dir.generic_string()};
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::string name = fileName(e.path());
        if (name.empty() || name[0] == '.' || name.rfind("~$", 0) == 0) continue;
        if (detectFormat(e.path()).isOk()) out.push_back(e.path());
    }
    if (ec) return Status{ErrorCode::IoError, "Could not list " + dir.generic_string() + ": " + ec.message()};
    std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) { return a.filename().string() < b.filename().string(); });
    return out;
}

Result<SourceFormat> commonFormat(const std::vector<fs::path>& files) {
    if (files.empty()) return Status{ErrorCode::InvalidArgument, "No CSV or Parquet files to import"};
    EDA_ASSIGN_OR_RETURN(SourceFormat first, detectFormat(files.front()));
    for (const auto& f : files) {
        EDA_ASSIGN_OR_RETURN(SourceFormat fmt, detectFormat(f));
        if (fmt != first)
            return Status{ErrorCode::InvalidArgument, "The files mix CSV and Parquet (" + fileName(files.front()) + ", " + fileName(f) +
                                                          "); import them as separate datasets"};
    }
    return first;
}

std::vector<std::string> SchemaDiff::warnings() const {
    std::vector<std::string> w;
    for (const auto& m : missing)
        w.push_back("Column \"" + m.column + "\" is missing in " + std::to_string(m.files.size()) + " of " + std::to_string(files.size()) +
                    " files (" + fileList(m.files) + "); those rows are empty there.");
    for (const auto& t : typeConflicts) {
        std::string types;
        for (std::size_t i = 0; i < t.types.size(); ++i) types += (i ? " / " : "") + t.types[i];
        w.push_back("Column \"" + t.column + "\" has different types across the files (" + types + "); it is read with a common type.");
    }
    return w;
}

Result<SchemaDiff> diffSchemas(Connection& conn, const std::vector<fs::path>& files, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(SourceFormat format, commonFormat(files));
    SchemaDiff d;
    d.files = files;
    std::map<std::string, std::vector<std::string>> typesOf;  // column -> distinct types
    std::map<std::string, std::set<std::size_t>> presentIn;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (exec.token && exec.token->isCancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT column_name, column_type FROM (DESCRIBE SELECT * FROM " +
                                                               sourceScanSql(fs::absolute(files[i]), format) + ")",
                                                     exec));
        std::vector<ColumnInfo> cols;
        for (;;) {
            EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
            if (!chunk.valid()) break;
            auto* names = static_cast<duckdb_string_t*>(duckdb_vector_get_data(chunk.vector(0)));
            auto* types = static_cast<duckdb_string_t*>(duckdb_vector_get_data(chunk.vector(1)));
            for (std::uint64_t r = 0; r < chunk.size(); ++r)
                cols.push_back({std::string(duckdb_string_t_data(&names[r]), duckdb_string_t_length(names[r])),
                                std::string(duckdb_string_t_data(&types[r]), duckdb_string_t_length(types[r]))});
        }
        for (const auto& c : cols) {
            if (!typesOf.count(c.name)) d.unionColumns.push_back(c);
            auto& ts = typesOf[c.name];
            if (std::find(ts.begin(), ts.end(), c.type) == ts.end()) ts.push_back(c.type);
            presentIn[c.name].insert(i);
        }
        d.fileColumns.push_back(std::move(cols));
    }
    for (const auto& c : d.unionColumns) {
        if (presentIn[c.name].size() < files.size()) {
            SchemaDiff::Missing m{c.name, {}};
            for (std::size_t i = 0; i < files.size(); ++i)
                if (!presentIn[c.name].count(i)) m.files.push_back(fileName(files[i]));
            d.missing.push_back(std::move(m));
        }
        if (typesOf[c.name].size() > 1) d.typeConflicts.push_back({c.name, typesOf[c.name]});
    }
    return d;
}

std::string sourceColumnName(const SchemaDiff& diff, const std::string& wanted) {
    auto taken = [&](const std::string& n) {
        return std::any_of(diff.unionColumns.begin(), diff.unionColumns.end(), [&](const ColumnInfo& c) { return c.name == n; });
    };
    if (!taken(wanted)) return wanted;
    for (int k = 2;; ++k)
        if (!taken(wanted + "_" + std::to_string(k))) return wanted + "_" + std::to_string(k);
}

Result<std::string> unionSelectSql(const std::vector<fs::path>& files, const std::string& sourceColumn) {
    EDA_ASSIGN_OR_RETURN(SourceFormat format, commonFormat(files));
    if (sourceColumn.empty()) return Status{ErrorCode::InvalidArgument, "the source column needs a name"};
    // Files in the given order, rows in file order: the scan follows the list and DuckDB keeps
    // insertion order (preserve_insertion_order, the default) when the table is created.
    return "SELECT parse_filename(__eda_file, true) AS " + quoteIdentifier(sourceColumn) + ", * EXCLUDE (__eda_file) FROM " +
           scanList(files, format);
}

}  // namespace eda::data
