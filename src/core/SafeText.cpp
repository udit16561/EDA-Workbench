#include "core/SafeText.h"

#include <cctype>

namespace eda {

std::string csvText(std::string_view text, bool alwaysQuote) {
    std::string out;
    if (!text.empty() && std::string_view("=+-@\t\r\n").find(text.front()) != std::string_view::npos) out += '\'';
    out += text;
    if (!alwaysQuote && out.find_first_of(",\"\r\n") == std::string::npos) return out;
    std::string quoted = "\"";
    for (char c : out) {
        if (c == '"') quoted += '"';
        quoted += c;
    }
    return quoted + '"';
}

std::string csvTextSql(const std::string& expr) {
    return "(CASE WHEN regexp_matches(" + expr + ", '^[=+@\\t\\r\\n-]') THEN '''' || " + expr + " ELSE " + expr + " END)";
}

bool isSafeFileName(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.back() == '.' || name.back() == ' ') return false;
    for (unsigned char c : name)
        if (c < 0x20 || std::string_view("<>:\"/\\|?*").find(char(c)) != std::string_view::npos) return false;
    // A device name counts with any extension and with spaces before it: "nul.txt", "COM1 .log".
    std::string stem(name.substr(0, name.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    for (char& c : stem) c = char(std::toupper(static_cast<unsigned char>(c)));
    for (const char* device : {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"})
        if (stem == device) return false;
    if (stem.rfind("COM", 0) == 0 || stem.rfind("LPT", 0) == 0) {
        const std::string rest = stem.substr(3);
        // Windows also accepts the superscripts 1, 2 and 3.
        if ((rest.size() == 1 && std::isdigit(static_cast<unsigned char>(rest[0]))) || rest == "\xC2\xB9" || rest == "\xC2\xB2" || rest == "\xC2\xB3")
            return false;
    }
    return true;
}

std::string logSafeError(std::string_view message) {
    std::string out;
    for (int part = 0; part < 2; ++part) {
        const auto colon = message.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon > 40) break;
        const std::string_view kind = message.substr(0, colon);
        bool plain = true;
        for (unsigned char c : kind) plain = plain && (std::isalpha(c) || c == ' ');
        if (!plain || kind.find_first_not_of(' ') == std::string_view::npos) break;
        out += (out.empty() ? "" : ": ") + std::string(kind.substr(kind.find_first_not_of(' ')));
        // The second part is kept only when it is DuckDB's kind of error, never other text before a colon.
        if (part == 1 && (out.size() < 6 || out.compare(out.size() - 5, 5, "Error") != 0)) {
            out.erase(out.rfind(": "));
            break;
        }
        message.remove_prefix(colon + 1);
    }
    return out.empty() ? "error (details are not logged)" : out;
}

}  // namespace eda
