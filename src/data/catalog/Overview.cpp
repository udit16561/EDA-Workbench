#include "data/catalog/Overview.h"

namespace eda::data {

Result<DatasetOverview> datasetOverview(Connection& conn, const DatasetInfo& info, const ExecuteOptions& exec) {
    DatasetOverview ov;
    std::string sel = "SELECT count(*)";
    for (const auto& c : info.columns) {
        ov.columns.push_back(c.name);
        sel += ", count(" + quoteIdentifier(c.name) + ")";
        if (ov.timeColumn.empty() && (c.type.rfind("TIMESTAMP", 0) == 0 || c.type == "DATE")) ov.timeColumn = c.name;
    }
    if (!ov.timeColumn.empty()) {
        const auto q = quoteIdentifier(ov.timeColumn);
        sel += ", CAST(min(" + q + ") AS VARCHAR), CAST(max(" + q + ") AS VARCHAR)";
    }
    sel += " FROM " + info.relation;
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel, exec));
    EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
    if (!chunk.valid() || chunk.size() != 1) return Status{ErrorCode::QueryError, "overview query returned no row"};
    auto i64 = [&](std::uint64_t col) { return static_cast<const std::int64_t*>(duckdb_vector_get_data(chunk.vector(col)))[0]; };
    ov.rows = static_cast<std::uint64_t>(i64(0));
    double sum = 0;
    for (std::size_t c = 0; c < info.columns.size(); ++c) {
        const double share = ov.rows ? double(i64(c + 1)) / double(ov.rows) : 0.0;
        ov.completeness.push_back(share);
        sum += share;
    }
    ov.overallCompleteness = ov.completeness.empty() ? 0.0 : sum / double(ov.completeness.size());
    if (!ov.timeColumn.empty()) {
        auto str = [&](std::uint64_t col) -> std::string {
            duckdb_vector v = chunk.vector(col);
            std::uint64_t* validity = duckdb_vector_get_validity(v);
            if (validity && !duckdb_validity_row_is_valid(validity, 0)) return {};
            auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
            return std::string(duckdb_string_t_data(&d[0]), duckdb_string_t_length(d[0]));
        };
        ov.timeMin = str(info.columns.size() + 1);
        ov.timeMax = str(info.columns.size() + 2);
    }
    return ov;
}

}  // namespace eda::data
