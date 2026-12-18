#pragma once
// v1.2 U4 a+b: the `text.extract` recipe step: structure taken out of a text column, in the core app.
//   features  numbers and flags per row: <column>_length, _words, _digit_share, _upper_share (of the
//             letters A-Z), _has_url, _has_email, _has_phone, _has_number (the ones chosen)
//   pattern   the first match of a built-in pattern (date, number, number with a unit, percentage,
//             money, email, URL, code) or of the user's own regular expression (RE2; its first group
//             when it has one) as a new column, typed: text, number or date
// A missing text gives missing values; nothing is removed. The SQL is checked by the SQL gate (one
// SELECT over the dataset only), and the user's pattern is compiled by DuckDB before it is used.
// Qt-free; run inside a job.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {

inline constexpr std::size_t kMaxPatternLength = 500;
inline constexpr int kTextPreviewRows = 50;

struct TextFeature {
    const char* id;      // the suffix of the new column: length, words, ...
    const char* label;   // for the dialog
};
const std::vector<TextFeature>& textFeatures();

struct TextPattern {
    const char* id;      // date, number, unit, percent, money, email, url, code
    const char* label;
    const char* regex;   // RE2
    const char* type;    // text | number | date
};
const std::vector<TextPattern>& textPatterns();

struct TextExtractSpec {
    std::string column;
    std::string kind = "features";      // features | pattern
    std::vector<std::string> features;  // features: ids of textFeatures()
    std::string pattern;                // pattern: an id of textPatterns(), or "own"
    std::string regex;                  // own: the user's regular expression
    std::string type = "text";          // own: text | number | date
    std::string output;                 // pattern: the new column's name
};

// The new columns' names (features: <column>_<id>; pattern: output).
std::vector<std::string> textExtractColumns(const TextExtractSpec& spec);
Status validateTextExtractSpec(const TextExtractSpec& spec, const DatasetInfo& base);
// The step's SELECT: every base row and column, then the new columns (validates first).
Result<std::string> textExtractSelectSql(const TextExtractSpec& spec, const DatasetInfo& base);
// Compiles the pattern in DuckDB and passes the step's SELECT through the SQL gate.
Status checkTextExtract(Connection& conn, const TextExtractSpec& spec, const DatasetInfo& base, const ExecuteOptions& exec = {});

struct TextExtractPreview {
    std::vector<std::pair<std::string, std::string>> rows;  // the text and what the step makes of it (as text)
    std::uint64_t texts = 0, matched = 0;                    // rows with a text; with a match (patterns) over all rows
};
// The first kTextPreviewRows texts and their result; checks like checkTextExtract.
Result<TextExtractPreview> previewTextExtract(Connection& conn, const TextExtractSpec& spec, const DatasetInfo& base, const ExecuteOptions& exec = {});

}  // namespace eda::data::transform
