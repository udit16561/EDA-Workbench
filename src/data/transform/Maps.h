#pragma once
// v1.2 U3: the `map.pack` recipe step. A 2-D map of the rows (map_x, map_y) made by the AI pack with UMAP
// or t-SNE (python_label_worker/map_job.py): the scaled complete rows go to the worker as Parquet (id =
// rowid, a fit flag, x0..), and the worker's Parquet is joined back by rowid, also on replay (the map is
// never made again: exported code reads the Parquet copy, rule #59). A PCA map is the `pca.scores` step
// with two components. A row with a missing value, or one t-SNE did not fit, gets no place (NULL).
// Qt-free.

#include <filesystem>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr std::size_t kMaxMapColumns = 50;

enum class PackMapMethod { Umap, Tsne };
const char* packMapMethodId(PackMapMethod m);  // "umap", "tsne"
Result<PackMapMethod> packMapMethodFrom(const std::string& id);

struct PackMapSpec {
    PackMapMethod method = PackMapMethod::Umap;
    std::vector<std::string> columns;
    std::vector<double> center, scale;  // one per column: the map is drawn from (value - center) / scale
    int neighbors = 15;                 // UMAP
    double perplexity = 30;             // t-SNE
    int seed = 42;
    bool trainOnly = false;  // fit on the rows of the split column's 'train' value
};
// 2 to kMaxMapColumns different number columns of the dataset.
Status validateMapColumns(const std::vector<std::string>& columns, const DatasetInfo& base);
Status validatePackMapSpec(const PackMapSpec& spec, const DatasetInfo& base);
// COPY of the complete rows: id (rowid), fit, x0.. (scaled), ordered by rowid.
Result<std::string> packMapInputCopySql(const PackMapSpec& spec, const DatasetInfo& base, const std::filesystem::path& parquet);
// Every base row and column, then map_x, map_y from the worker's Parquet.
Result<std::string> packMapSelectSql(const PackMapSpec& spec, const DatasetInfo& base, const std::filesystem::path& output);

}  // namespace eda::data::transform
