// Performance budget file (tests/performance/budgets_quick.json, written by scripts/make_budgets.py).
// Header-only so the unit tests exercise exactly the parser eda_bench uses.
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <string>

namespace eda::bench {

// The one place that builds a budget key; eda_bench's lookup and the tests both use it.
inline std::string budgetKey(const std::string& scenarioId, std::uint64_t rows) {
    return scenarioId + "@" + std::to_string(rows);
}

// Extracts every `"<key>": <number>` pair. make_budgets.py stores its `_source` metadata as
// strings, so only budgets match.
inline std::map<std::string, double> parseBudgets(const std::string& text) {
    std::map<std::string, double> b;
    // Keys are "<scenario id>@<rows>" (see budgetKey), so '@' must be allowed;
    // the previous character class silently matched nothing and disabled the gate.
    const std::regex re("\"([A-Za-z0-9_@.\\-]+)\"\\s*:\\s*([0-9.]+)");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), re); it != std::sregex_iterator(); ++it)
        b[(*it)[1]] = std::stod((*it)[2]);
    return b;
}

inline std::map<std::string, double> readBudgets(const std::filesystem::path& p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    auto b = parseBudgets(ss.str());
    if (b.empty()) std::cerr << "warning: no budgets parsed from " << p.string() << "; the gate is inactive\n";
    return b;
}

}  // namespace eda::bench
