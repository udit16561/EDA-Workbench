#include "assistant/Grounding.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

namespace eda::assistant {
namespace {

bool isWordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }

// "5 million" = 5 at the scale 1e6 (test week T3: the model writes large counts in words).
constexpr std::pair<const char*, double> kScales[] = {{"thousand", 1e3}, {"million", 1e6}, {"billion", 1e9}};

std::pair<double, double> tokenParts(const std::string& t) {  // {mantissa, scale}
    std::string clean;
    for (char c : t)
        if (c != ',') clean += c;
    char* end = nullptr;
    const double m = std::strtod(clean.c_str(), &end);
    const std::string word = end ? std::string(end) : std::string();
    for (const auto& [name, scale] : kScales)
        if (word.find(name) != std::string::npos) return {m, scale};
    return {m, 1.0};
}

double tokenValue(const std::string& t) {
    const auto [m, scale] = tokenParts(t);
    return m * scale;
}

void collect(const QJsonValue& v, GroundingSource& out) {
    switch (v.type()) {
        case QJsonValue::Double: out.numbers.push_back(v.toDouble()); break;
        case QJsonValue::String: {
            const std::string s = v.toString().toStdString();
            out.strings.insert(s);
            for (const auto& t : numberTokens(s)) out.numbers.push_back(tokenValue(t));
            break;
        }
        case QJsonValue::Array:
            for (const auto& x : v.toArray()) collect(x, out);
            break;
        case QJsonValue::Object: {
            const QJsonObject o = v.toObject();
            for (auto it = o.begin(); it != o.end(); ++it) {
                out.keys.insert(it.key().toStdString());
                if (it.value().isDouble()) out.fields[it.key().toStdString()].push_back(it.value().toDouble());
                collect(it.value(), out);
            }
            break;
        }
        default: break;  // bool and null carry no numbers
    }
}

bool close(double a, double b);

// `shown` is `fact`, also when rounded to a whole number or one decimal.
bool sameNumber(double shown, double fact) {
    return close(shown, fact) || close(shown, std::round(fact)) || (fact != 0 && close(shown, std::round(fact * 10) / 10));
}

bool close(double a, double b) { return std::fabs(a - b) <= std::max(1e-9, 1e-6 * std::max(std::fabs(a), std::fabs(b))); }

// A token is `fact`; with a number word it is compared at that scale ("4.4 thousand" for 4,412).
bool tokenIs(const std::string& token, double fact) {
    const auto [m, scale] = tokenParts(token);
    return sameNumber(m, fact / scale);
}

std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

}  // namespace

GroundingSource groundingSource(const QJsonValue& source) {
    GroundingSource g;
    collect(source, g);
    return g;
}

// Same as the Spike C regex (?<![\w.])-?\d+(?:,\d{3})*(?:\.\d+)? without look-behind support.
std::vector<std::string> numberTokens(const std::string& text) {
    std::vector<std::string> out;
    const std::size_t n = text.size();
    std::size_t i = 0;
    while (i < n) {
        const bool minus = text[i] == '-' && i + 1 < n && isDigit(text[i + 1]);
        if ((minus || isDigit(text[i])) && (i == 0 || (!isWordChar(text[i - 1]) && text[i - 1] != '.'))) {
            std::size_t j = i + (minus ? 1 : 0);
            while (j < n && isDigit(text[j])) ++j;
            while (j + 3 < n && text[j] == ',' && isDigit(text[j + 1]) && isDigit(text[j + 2]) && isDigit(text[j + 3]) &&
                   (j + 4 >= n || !isDigit(text[j + 4])))
                j += 4;
            if (j + 1 < n && text[j] == '.' && isDigit(text[j + 1])) {
                ++j;
                while (j < n && isDigit(text[j])) ++j;
            }
            if (j < n && text[j] == ' ') {  // "5 million": the number word belongs to the number
                for (const auto& [name, scale] : kScales) {
                    const std::size_t len = std::char_traits<char>::length(name);
                    if (text.compare(j + 1, len, name) == 0 && (j + 1 + len >= n || !isWordChar(text[j + 1 + len]))) {
                        j += 1 + len;
                        break;
                    }
                }
            }
            out.push_back(text.substr(i, j - i));
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

std::vector<std::string> citations(const std::string& text) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while ((pos = text.find('[', pos)) != std::string::npos) {
        const auto end = text.find(']', pos + 1);
        if (end == std::string::npos) break;
        const std::string c = trim(text.substr(pos + 1, end - pos - 1));
        if (!c.empty()) out.push_back(c);
        pos = end + 1;
    }
    return out;
}

std::vector<std::string> citedNames(const std::string& citation, std::string* value) {
    if (const auto colon = citation.find(':'); colon != std::string::npos) {
        if (value) *value = trim(citation.substr(colon + 1));
        return {trim(citation.substr(0, colon))};
    }
    std::vector<std::string> out;
    std::string rest = citation;
    for (;;) {
        std::size_t cut = std::string::npos, len = 0;
        for (const char* sep : {",", " and ", " to "}) {
            const auto p = rest.find(sep);
            if (p != std::string::npos && p < cut) {
                cut = p;
                len = std::char_traits<char>::length(sep);
            }
        }
        out.push_back(trim(rest.substr(0, cut)));
        if (cut == std::string::npos) break;
        rest = rest.substr(cut + len);
    }
    return out;
}

std::vector<std::string> ungrounded(const std::string& text, const GroundingSource& source) {
    std::string outside;  // text with every [citation] blanked
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '[') {
            const auto end = text.find(']', i + 1);
            if (end != std::string::npos) {
                outside += ' ';
                i = end;
                continue;
            }
        }
        outside += text[i];
    }
    std::vector<std::string> bad;
    for (const auto& t : numberTokens(outside)) {
        bool ok = false;
        for (double a : source.numbers) {
            if (tokenIs(t, a)) {
                ok = true;
                break;
            }
        }
        if (!ok) bad.push_back(t);
    }
    for (const auto& c : citations(text)) {
        if (source.keys.count(c) || source.strings.count(c)) continue;
        // several known fields, or a field with its own value (test week T3)
        std::string value;
        const auto names = citedNames(c, &value);
        bool ok = std::all_of(names.begin(), names.end(), [&](const std::string& n) { return source.keys.count(n) > 0; });
        if (ok && !value.empty()) {
            const auto f = source.fields.find(names[0]);
            const auto tokens = numberTokens(value);
            ok = f != source.fields.end() && tokens.size() == 1 &&
                 std::any_of(f->second.begin(), f->second.end(), [&](double a) { return tokenIs(tokens[0], a); });
        }
        if (!ok) bad.push_back("[" + c + "]");
    }
    // Numbers before "[field]" (since the previous citation): one of them must be the value of that field.
    // Otherwise a number from a title, that is, from the data, could pass as a checked fact.
    for (std::size_t from = 0, open; (open = text.find('[', from)) != std::string::npos;) {
        const auto end = text.find(']', open + 1);
        if (end == std::string::npos) break;
        const std::string field = trim(text.substr(open + 1, end - open - 1));
        const auto known = source.fields.find(field);
        const auto numbers = numberTokens(text.substr(from, open - from));
        from = end + 1;
        if (known == source.fields.end() || numbers.empty()) continue;
        const bool match = std::any_of(numbers.begin(), numbers.end(), [&](const std::string& t) {
            return std::any_of(known->second.begin(), known->second.end(), [&](double a) { return tokenIs(t, a); });
        });
        if (!match) bad.push_back(numbers.back() + " [" + field + "]");
    }
    return bad;
}

std::string stripThinking(const std::string& text) {
    std::string out = text;
    for (;;) {
        const auto b = out.find("<think>");
        if (b == std::string::npos) break;
        const auto e = out.find("</think>", b);
        out.erase(b, e == std::string::npos ? std::string::npos : e + 8 - b);
    }
    return trim(out);
}

}  // namespace eda::assistant
