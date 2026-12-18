#pragma once
// v1.2 U8: the report's Discover section, from the summarised dataset (all rows, in the report job):
// the cluster profile (rows, share, averages, what sets each cluster apart), the unusual rows (the
// highest scores with the columns that make each one unusual), the text groups (topics) and what was
// extracted from texts (each extracted column and how many rows have a value). Only the tables the
// dataset has columns for; none = no section.

#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "project/Recipe.h"

namespace eda::project {

struct ReportTable {
    std::string title, note;
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;  // plain text (escaped when rendered)
};

// `clusterColumns` / `anomalyColumns`: the columns the Discover tabs profile (empty: that table is left out).
Result<std::vector<ReportTable>> discoverReportTables(data::Connection& conn, const data::DatasetInfo& ds, const Recipe& recipe,
                                                      const std::vector<std::string>& clusterColumns,
                                                      const std::vector<std::string>& anomalyColumns, const data::ExecuteOptions& exec = {});

}  // namespace eda::project
