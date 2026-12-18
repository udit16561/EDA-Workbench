#pragma once
// v1.2 U4f: field extraction with the Assistant (opt-in, offline). The user defines fields (name, type,
// description, allowed values); for each row the local model fills them from the row's text through a
// llama.cpp GBNF grammar built from the field list, so the answer is always a JSON object with exactly
// those keys, in that order, each value of its type or null. The answer is parsed and checked again
// (a value that does not fit counts as invalid and becomes null). This is the only Assistant task that
// reads the text of each row; it runs on this PC.

#include <optional>
#include <string>
#include <vector>

#include "assistant/ChatBackend.h"
#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::assistant {

inline constexpr std::size_t kMaxFields = 12;
inline constexpr std::size_t kMaxAllowedValues = 30;
inline constexpr std::size_t kFieldTextChars = 2000;  // the start of a long text is read

struct FieldDef {
    std::string name;         // the new column: lower-case letters, digits and _, starting with a letter
    std::string type = "text";  // text | number | date (YYYY-MM-DD) | yesno | category
    std::string description;  // what to take, in the user's words
    std::vector<std::string> allowed;  // category: the only values it may take
};
const std::vector<std::string>& fieldTypes();
// Names unique and well-formed, not one of `taken` (the dataset's columns), types known, a category has
// 2..kMaxAllowedValues values; at most kMaxFields fields. Empty = fine, else why not.
std::string fieldsProblem(const std::vector<FieldDef>& fields, const std::vector<std::string>& taken);
std::string fieldsGrammar(const std::vector<FieldDef>& fields);
// The same object as a JSON schema (a cloud model's structured output).
std::string fieldsSchema(const std::vector<FieldDef>& fields);

struct FieldRow {
    std::vector<std::optional<std::string>> values;  // per field; number as written, date YYYY-MM-DD, yesno "true"/"false"
    bool invalid = false;  // the answer was not a JSON object of the fields, or a value did not fit its type
    std::string problem;
    double ms = 0;
};
// Checks a model answer against the fields (exposed for tests).
FieldRow parseFieldAnswer(const std::string& answer, const std::vector<FieldDef>& fields);
// Row text (data-sharing level 3 in Cloud mode); `column` is the text's column, refused when it is marked sensitive.
Result<FieldRow> extractFields(IChatBackend& backend, const std::vector<FieldDef>& fields, const std::string& text, const CancellationToken* token,
                               const std::string& column = {});

}  // namespace eda::assistant
