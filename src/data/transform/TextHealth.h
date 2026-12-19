#pragma once
// v1.4 S2: Text health. What is wrong with a text column, one card per kind of problem, each with the
// rows it touches, a few examples, why it matters and the clean.column action that fixes it (Cleaning.h).
// Everything is one DuckDB aggregate or group-by per check over all rows (no sample); Qt-free; run in a job.
//
// Checks (id: what counts as a hit):
//   empty          missing, or fewer than `shortChars` characters after trimming
//   duplicates     the same text (spaces collapsed) as an earlier row
//   near_dup       the same letters as another text but not the same text (differs only in case, digits,
//                  punctuation or spacing); texts with fewer than 10 letters are left out
//   encoding       U+FFFD, control characters, or UTF-8 read as Windows-1252 ("Ã©", "â€™", "Â°")
//   scripts        a text mixing Latin with another script, or written in a script other than the most
//                  common one (scripts stand in for languages: no language model in the core app)
//   personal       an email address, a phone number (9 to 15 digits), a card-like number (13 to 19 digits) or an IBAN
//   boilerplate    a line of 20+ characters repeated in at least 3 texts and 5 % of the texts of 2+ lines
//   lengths        log length outside the quartiles ± 3 IQR, or longer than 20,000 characters
//   whitespace     leading/trailing spaces, double spaces, tabs, non-breaking or zero-width spaces
//   casing         ALL CAPITALS (10+ letters), or the same text written with other capitals elsewhere
//   units          a unit written in more than one way (kg / kgs / kilograms, km / kms, …) or from two systems
//   labels         (with a label column) the smallest label under 5 % or 10× rarer than the largest, and
//                  the same text with different labels (doubtful)
//   log_unparsed   (logs) a row without a time or a level
//   log_rare       (logs) a message pattern (digits and hex masked) seen once
//   doc_chunks     (documents) a chunk under `chunkMin` or over `chunkMax` characters
//   doc_pages      (documents) a page with no text
// Score: 100 × Π (1 − weight × √share), rounded; the weights are in TextHealth.cpp (kChecks).

#include <cstdint>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {

struct TextHealthOptions {
    std::string column;       // the text column
    std::string labelColumn;  // optional: a label per row
    enum class Kind { Text, Log, Document } kind = Kind::Text;
    int shortChars = 3;
    int chunkMin = 50, chunkMax = 4000;
};

struct TextHealthCard {
    std::string id, title, why;
    std::uint64_t affected = 0;  // rows
    double share = 0;            // of the rows
    std::string severity;        // high | medium | low | ok
    std::string detail;          // one line with the numbers
    std::vector<std::string> examples;  // up to 3, at most 160 characters each
    std::string fix;             // clean.column action that fixes it ("" = none in the core app)
    std::string fixMethod;       // its method (dedupe: exact | near)
    std::vector<std::string> fixValues;  // boilerplate: the lines to strip
    std::string fixLabel;        // the button text
};

struct TextHealth {
    std::string column;
    std::uint64_t rows = 0;
    int score = 100;
    std::vector<TextHealthCard> cards;  // every check that ran, worst first (ok cards last)
};

// The kind from the dataset: logs and documents from their import format.
TextHealthOptions::Kind textHealthKind(const DatasetInfo& ds);
// The text column to check first: "message" of a log, "text" of documents, else the longest text column ("" = none).
std::string defaultTextColumn(Connection& conn, const DatasetInfo& ds, const ExecuteOptions& exec = {});

Result<TextHealth> textHealth(Connection& conn, const DatasetInfo& ds, const TextHealthOptions& options, const ExecuteOptions& exec = {});

// SQL pieces shared with the clean.column text actions (x is an SQL expression of a VARCHAR).
std::string textNormalizeSql(const std::string& x);   // NFC, zero-width removed, runs of spaces/tabs/NBSP to one space, lines trimmed
std::string textEncodingFixSql(const std::string& x);  // common mojibake repaired, U+FFFD and control characters removed
std::string textMaskPersonalSql(const std::string& x); // [email] [iban] [card] [phone]
std::string textExactKeySql(const std::string& x);
std::string textNearKeySql(const std::string& x);
std::string textEncodingProblemSql(const std::string& x);  // a BOOLEAN predicate
std::string textPersonalSql(const std::string& x);          // a BOOLEAN predicate

}  // namespace eda::data::transform
