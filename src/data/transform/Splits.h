#pragma once
// v1.1 C3: the `split.assign` recipe step. Adds one text column ("split" by default) with
// 'train', 'validation' or 'test' to every row; the base is unchanged (a new dataset version).
//
// Methods (plan v2 §5: chronological and group splits for time series):
//  * random: rows ordered by a seeded hash of all their values. The order does not depend on the
//    file order, so a replay gives the same split, and identical rows always share a split.
//  * stratified: the same within each value of the target, so every class keeps its share.
//  * chronological: by the time column; train is the earliest part, test the latest, one time cut
//    for all entities. Rows with the same time share a split; rows without a time get no split (NULL).
//  * group: whole groups (e.g. turbines, customers) in a seeded hash order; a group never spans
//    two splits.
// Shares are whole percentages. A row goes to train while fewer than train% of the rows (or of
// its class) come before it in that order, then to validation, then to test; so the shares are
// exact up to rows that must stay together (equal hash, time or group). A group goes to the split
// in which its middle row lies, so a large group at a cut does not take more than its half.
//
// The cut points are computed in a CTE and every row is then labelled by a per-row comparison, so
// the output keeps the base's columns in order and adds the split column last. Qt-free.

#include <cstdint>
#include <filesystem>
#include <string>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

enum class SplitMethod { Random, Stratified, Chronological, Group };
std::string toString(SplitMethod m);  // "random" | "stratified" | "chronological" | "group"
Result<SplitMethod> splitMethodFrom(const std::string& name);

inline constexpr const char* kSplitNames[3] = {"train", "validation", "test"};
inline constexpr std::int64_t kMaxSplitSeed = 2147483647;

struct SplitSpec {
    SplitMethod method = SplitMethod::Random;
    int trainPercent = 70, validationPercent = 15, testPercent = 15;  // whole numbers, sum 100
    std::int64_t seed = 42;  // random, stratified, group
    std::string target;      // stratified: required; otherwise optional (class balance check)
    std::string time;        // chronological: required; otherwise optional (time overlap check)
    std::string group;       // group: required; otherwise optional (shared groups check)
    std::string column = "split";  // the new column
};

// Checks the spec against the dataset's columns; the error names the problem.
Status validateSplitSpec(const SplitSpec& spec, const DatasetInfo& base);

// The SELECT of the split dataset: every base column, then the split column (validates first).
Result<std::string> splitSelectSql(const SplitSpec& spec, const DatasetInfo& base);

// COPY of the rows of one split (without the split column) of the split dataset `made` to a
// Parquet or CSV file (by the extension); CSV text is formula-safe (core/SafeText.h).
std::string splitCopySql(const std::string& column, const DatasetInfo& made, const std::string& split,
                         const std::filesystem::path& file);

}  // namespace eda::data::transform
