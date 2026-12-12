#pragma once
// v1.1 C3: the leakage check of a split dataset (data/transform/Splits.h). DuckDB counts on the
// whole split dataset:
//  * the size of each split, rows in no split, and an empty split that should have rows;
//  * repeated rows: validation or test rows with the same values as a train row (every column
//    but the split and the target, compared by a 64-bit hash of the values);
//  * shared groups (with a group column): groups with rows in train and in validation or test;
//  * time overlap (with a time column): validation or test rows at or before the newest train row;
//  * classes (a target with at most kMaxSplitClasses values): rows per class and split, and classes
//    of validation or test that train does not have;
//  * copies of the target (a numeric target): numeric columns with |r| >= kTargetCopyR on train.
// Whether a finding is a warning or a note follows from the method (a shared group is expected in
// a chronological split of several entities, not in a random one). Qt-free; run inside a job.

#include <string>
#include <utility>
#include <vector>

#include "analytics/ModelAdvisor.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "data/transform/Splits.h"

namespace eda::analytics {

inline constexpr int kMaxSplitClasses = 20;
inline constexpr double kTargetCopyR = 0.99;
inline constexpr int kMaxTargetCopyColumns = 200;

struct SplitPart {
    std::string name;  // train, validation, test
    double rows = 0;
    std::string from, to;  // with a time column: the oldest and newest time, as DuckDB writes them
};

struct SplitClass {
    std::string level;  // "" = empty
    double rows[3] = {0, 0, 0};  // train, validation, test
};

struct SplitCheck {
    double rows = 0, unassigned = 0;
    SplitPart parts[3];
    double heldOut = 0;            // validation + test rows
    double repeatedRows = -1;      // -1: not checked
    double groups = -1, sharedGroups = -1, rowsInSharedGroups = -1;
    double rowsBeforeTrainEnd = -1;
    std::vector<SplitClass> classes;  // most rows first; empty when not checked
    std::vector<std::pair<std::string, double>> targetCopies;  // column, r
    std::vector<AuditItem> items;  // warnings first
};

// `made`: the split dataset (it has spec.column).
Result<SplitCheck> checkSplit(data::Connection& conn, const data::transform::SplitSpec& spec, const data::DatasetInfo& made,
                              const data::ExecuteOptions& exec = {});

}  // namespace eda::analytics
