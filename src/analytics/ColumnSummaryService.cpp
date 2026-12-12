#include "analytics/ColumnSummaryService.h"

#include <algorithm>
#include <cmath>

#include <arrow/util/byte_size.h>

#include "core/Stopwatch.h"
#include "data/arrow/ArrowBridge.h"

namespace eda::analytics {

double ColumnSummaryReport::maxRelativeDifference() const {
    auto rel = [](double a, double b) {
        const double scale = std::max({std::abs(a), std::abs(b), 1e-12});
        return std::abs(a - b) / scale;
    };
    return std::max({rel(native.mean, reference.mean), rel(native.varianceSample, reference.varianceSample),
                     rel(native.min, reference.min), rel(native.max, reference.max)});
}

Result<ColumnSummaryReport> summarizeColumn(data::Connection& conn, const std::string& relation,
                                            const std::string& column, const data::ExecuteOptions& exec) {
    ColumnSummaryReport report;
    const std::string c = data::quoteIdentifier(column);

    Stopwatch sw;
    EDA_ASSIGN_OR_RETURN(std::shared_ptr<arrow::Table> table,
                         data::queryToArrowTable(conn, "SELECT " + c + " FROM " + relation, exec));
    report.fetchArrowMs = sw.elapsedMs();
    report.arrowBytes = static_cast<std::int64_t>(arrow::util::TotalBufferSize(*table));

    sw.restart();
    EDA_ASSIGN_OR_RETURN(report.native, summarize(*table->column(0)));
    report.eigenMs = sw.elapsedMs();

    // Independent reference computed by DuckDB over the same finite values.
    sw.restart();
    const std::string d = c + "::DOUBLE";
    const std::string finite = " FILTER (WHERE NOT isnan(" + d + ") AND NOT isinf(" + d + "))";
    const std::string sql = "SELECT (count(" + d + ")" + finite + ")::DOUBLE, avg(" + d + ")" + finite +
                            ", coalesce(var_samp(" + d + ")" + finite + ", 0), min(" + d + ")" + finite + ", max(" +
                            d + ")" + finite + " FROM " + relation;
    EDA_ASSIGN_OR_RETURN(std::shared_ptr<arrow::Table> ref, data::queryToArrowTable(conn, sql, exec));
    report.sqlMs = sw.elapsedMs();
    auto value = [&](int i) {
        const auto& arr = static_cast<const arrow::DoubleArray&>(*ref->column(i)->chunk(0));
        return arr.IsNull(0) ? 0.0 : arr.Value(0);
    };
    report.reference = {value(0), value(1), value(2), value(3), value(4)};
    return report;
}

}  // namespace eda::analytics
