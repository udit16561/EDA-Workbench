#pragma once
// Grounding check for assistant answers (docs/AI_FEATURES.md §6.3 A3, Spike C grader).
// A source (a suggestion card, a dataset profile) is JSON. An answer is grounded when
//  * every number in it appears in the source, as a JSON number or inside a JSON string, exactly or
//    rounded to 0 or 1 decimals, and
//  * every [citation] names a key of the source or quotes one of its string values.
// Numbers inside [brackets] are not checked (they are part of a citation).
// Qt Core JSON only.

#include <QJsonValue>

#include <map>
#include <set>
#include <string>
#include <vector>

namespace eda::assistant {

struct GroundingSource {
    std::vector<double> numbers;
    std::set<std::string> keys;     // every object key, at any depth
    std::set<std::string> strings;  // every string value, at any depth
    std::map<std::string, std::vector<double>> fields;  // the values of every key that holds numbers
};
GroundingSource groundingSource(const QJsonValue& source);

// The numbers written in `text` ("43,200" = 43200; "2024-01-17" gives 2024, 1, 17).
std::vector<std::string> numberTokens(const std::string& text);
// The contents of every [citation], trimmed.
std::vector<std::string> citations(const std::string& text);
// The field names in one citation: "a, b", "a and b", "a to b" name several; "a: 20" names a with its value
// (`value` set). Anything else is one name.
std::vector<std::string> citedNames(const std::string& citation, std::string* value = nullptr);
// Numbers and citations of `text` that do not come from the source; empty = grounded.
std::vector<std::string> ungrounded(const std::string& text, const GroundingSource& source);

// Removes <think>...</think> blocks (Qwen3) and trims.
std::string stripThinking(const std::string& text);

}  // namespace eda::assistant
