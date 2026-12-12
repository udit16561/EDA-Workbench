#pragma once

// Text from data files, projects and archives, made safe for where it goes next (docs/TEST_PLAN.md, Security).

#include <string>
#include <string_view>

namespace eda {

// A text cell of an exported CSV file. Excel and other spreadsheets run a cell that starts with
// = + - @ TAB, CR or LF as a formula, so such text gets a leading '. Quoted when needed (or always).
// Only for text: write numbers directly.
std::string csvText(std::string_view text, bool alwaysQuote = false);

// The same rule, without the quotes, for a DuckDB COPY: `expr` is an SQL expression that gives VARCHAR.
std::string csvTextSql(const std::string& expr);

// True for one part of a path (no slashes) that is an ordinary Windows file name: no control characters or
// any of < > : " | ? * (so no hidden NTFS stream), no final dot or space, not a device such as NUL or COM1.
bool isSafeFileName(std::string_view name);

// What an error message may say in a log: its kind, for example "QueryError: Conversion Error". The rest
// often repeats values from the data. Show the full message to the user instead.
std::string logSafeError(std::string_view message);

}  // namespace eda
