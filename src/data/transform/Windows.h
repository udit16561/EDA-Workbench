#pragma once
// Phase U (docs/LABEL_AND_IMPROVE.md §1): the `window.fixed` recipe step. Cuts each entity's
// time series into fixed windows of `length` consecutive rows, starting every `stride` rows, and
// returns one row per window as the SELECT of a new dataset version (the base is unchanged).
//
// Safety rules (plan v2 §5): windows are entity-bounded (rows are numbered per entity, so a
// window never mixes two turbines) and chronological (ordered by the time column). Only full
// windows are kept; rows with a NULL time (or NULL entity) are left out. A window may span a
// gap in the timestamps: `span_seconds` shows it, so the user can filter such windows.
//
// Output columns: [entity], window_index (0, 1, ... per entity; window k starts at row k*stride),
// window_start, window_end, n_rows, span_seconds, and per signal <s>_mean, <s>_min, <s>_max,
// <s>_std (sample), <s>_nulls. Qt-free; run inside a job.

#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

struct WindowSpec {
    std::string entity;                // "" = the whole dataset is one series
    std::string time;                  // required: TIMESTAMP / DATE column
    std::vector<std::string> signalColumns;  // numeric columns, at least one
    int length = 0;                    // rows per window, >= 2
    int stride = 0;                    // rows between window starts, >= 1
};

// Bounds that keep the step cheap on a 4-core / 8 GB PC: every row is copied into
// ceil(length / stride) windows before aggregation.
inline constexpr int kMaxWindowLength = 100000;
inline constexpr int kMaxWindowOverlap = 64;  // length / stride
inline constexpr int kMaxWindowSignals = 32;

// Checks the spec against the dataset's columns; the error names the problem.
Status validateWindowSpec(const WindowSpec& spec, const DatasetInfo& base);

// The SELECT of the window dataset (validates first).
Result<std::string> windowSelectSql(const WindowSpec& spec, const DatasetInfo& base);

}  // namespace eda::data::transform
