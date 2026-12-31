#pragma once
// Ask (beta, v1.1 R2; docs/AI_EVAL.md, QUESTIONS #71): a question about one dataset becomes one DuckDB
// query, in the configuration frozen by the Ask evaluation (scripts/spikes/ask_eval.py, stage "repair"
// with the light grammar):
//   * the system prompt is the Ask playbook (assets/assistant/ask_playbook.md) and the table card;
//   * the answer is constrained by a grammar to one SELECT/WITH statement;
//   * the query passes the SQL gate (data/duckdb/SqlGate); a refused or failing query is sent back once
//     with the error, then the answer is "could not answer".
// The model sees the dataset under its own name (a temporary view on the job's connection); the gate
// allows that name only. The result is shown with the query and the columns it reads, never alone.

#include <cstdint>
#include <string>
#include <vector>

#include <QJsonArray>

#include "assistant/ChatBackend.h"
#include "data/duckdb/DuckDb.h"

namespace eda::assistant {

struct AskColumn {
    std::string name;
    std::string type;                   // DuckDB type, e.g. VARCHAR
    std::string unit;                   // from the name (_eur -> EUR), "" if none
    bool missing = false;               // has missing values
    std::vector<std::string> examples;  // the 3 most frequent values
};
struct AskTable {
    std::string name;  // the name the model uses
    std::int64_t rows = 0;
    std::vector<AskColumn> columns;
    int columnsLeftOut = 0;  // columns past kAskMaxColumns (not in the card)
    std::uint64_t examplesFromRows = 0;  // v1.5 Z5: example values come from a random sample of this many rows (0 = all rows)
};
inline constexpr int kAskMaxColumns = 60;      // the card must fit the 4,096-token context with the playbook
inline constexpr std::uint64_t kAskMaxRows = 200;  // rows of the result kept for display

int askPlaybookVersion();  // 0 when the playbook is missing from the build
// The dataset name as a SQL name: lower case, a-z 0-9 _, starting with a letter ("data" if nothing is left).
std::string askTableName(const std::string& datasetName);
std::string unitOf(const std::string& column);
inline constexpr std::uint64_t kAskExampleSampleRows = 100000;  // v1.5 Z5: example values of bigger tables come from a sample

// Reads the card of `table` (a relation on `conn`): row count, types, missing values, 3 most frequent values.
// v1.5 Z5: the card's size does not grow with the rows. A table with more than kAskMaxColumns columns keeps the
// columns most relevant to `question` (rankColumns), in table order; the rest are counted in columnsLeftOut.
// Example values of a table over kAskExampleSampleRows rows come from a random sample of that many rows (one scan).
Result<AskTable> readAskTable(data::Connection& conn, const std::string& table, const data::ExecuteOptions& exec = {},
                              const std::string& question = {});
// The indexes of the `keep` names most relevant to `question` (shared words and word starts of the names,
// split at _ - . spaces and lower/upper case changes; ties keep table order), returned in table order.
std::vector<std::size_t> rankColumns(const std::vector<std::string>& names, const std::string& question, std::size_t keep);
std::string tableCard(const AskTable& t);
std::string askGrammar();
std::string askSystemPrompt(const AskTable& t);
// v1.3: the card as the backend may receive it: example values only at data-sharing level 2 or above.
// Returns the level the request then needs.
int fitAskTable(AskTable& t, const IChatBackend& backend);
// The query in a reply: the inside of a ``` block if there is one, trimmed, without a trailing ;.
std::string extractSql(const std::string& reply);
// The columns of the table that the query names, in table order (case-insensitive, whole words).
std::vector<std::string> columnsRead(const std::string& sql, const AskTable& t);

struct AskAnswer {
    std::string table;                 // the name the model used
    std::string sql;                   // the last query written
    bool answered = false;             // false: refused by the gate or failed, also after the repair
    std::string problem;               // why not answered (gate reason or error)
    std::vector<std::string> columns;  // columns of the table the query reads
    std::vector<std::string> header;   // result columns
    std::vector<std::vector<std::string>> cells;  // result rows as text (at most kAskMaxRows)
    QJsonArray rows;                   // the same rows with their JSON types (evaluation)
    bool truncated = false;            // the result has more rows than kept
    bool repaired = false;             // the second query was used
    int columnsLeftOut = 0;            // columns the model did not see (past kAskMaxColumns): told to the user
    double ms = 0;
};

// The SQL gate (read-only, only `table`), then the query with at most kAskMaxRows rows into `a`. "" = ran;
// otherwise why not. Also the tools Assistant's run_sql (v1.3 K4b).
std::string runGatedQuery(data::Connection& conn, const std::string& sql, const std::string& table, AskAnswer& a,
                          const data::ExecuteOptions& exec = {});

// `relation`: the dataset's relation (DatasetInfo::relation); `datasetName`: its display name.
// Creates the temporary view on `conn`, reads the card, asks, gates, runs.
Result<AskAnswer> ask(IChatBackend& backend, data::Connection& conn, const std::string& relation, const std::string& datasetName,
                      const std::string& question, const CancellationToken* token);

}  // namespace eda::assistant
