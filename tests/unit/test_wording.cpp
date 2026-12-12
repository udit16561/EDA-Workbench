// The product is general (docs/GENERALIZATION.md): domain words must not reach the user. Scans the
// string literals of src/ (comments and #include lines skipped), .ui and .ts files, the README, the
// release notes and the package texts. Exempt: internal identifiers (one lower-case word that is not
// inside tr(), and SQL), the fixture generator, and the Energy pack (ADR-015: off by default, shown
// only in Settings > Domain packs).
#include <gtest/gtest.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// "rated" and "wind" only as whole words (generated, window, windeployqt are fine).
const std::regex& banned() {
    static const std::regex re(R"re(scada|\bwind\b|\bwind[ _-]|turbine|power[ _-]?curve|\brated\b|nacelle|\byaw|kelmarsh|penmanshiel)re",
                               std::regex::icase | std::regex::optimize);
    return re;
}

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

struct Literal {
    std::string text;
    int line = 0;
    bool translated = false;  // an argument of tr() or a QT_TR* macro
};

// String literals of a C++ file, adjacent ones joined ("a " "b").
std::vector<Literal> literals(const std::string& s) {
    std::vector<Literal> out;
    static const std::regex trBefore(R"re((\btr|QT_TR_NOOP|QT_TRANSLATE_NOOP)\s*\([^;)]*$)re");
    int line = 1;
    bool joinable = false;  // only whitespace or comments since the last literal
    for (std::size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == '\n') {
            ++line;
            ++i;
        } else if (s.compare(i, 2, "//") == 0 || s.compare(i, 8, "#include") == 0) {
            while (i < s.size() && s[i] != '\n') ++i;
        } else if (s.compare(i, 2, "/*") == 0) {
            const std::size_t end = s.find("*/", i + 2);
            for (; i < end && i < s.size(); ++i) line += s[i] == '\n';
            i += 2;
        } else if (c == '\'') {
            if (i > 0 && std::isalnum(static_cast<unsigned char>(s[i - 1]))) {  // 1'000'000
                ++i;
            } else {
                for (++i; i < s.size() && s[i] != '\''; ++i) i += s[i] == '\\';
                ++i;
            }
            joinable = false;
        } else if (c == '"') {
            const std::size_t start = i;
            Literal lit;
            lit.line = line;
            if (i > 0 && s[i - 1] == 'R') {
                const std::size_t open = s.find('(', i);
                const std::string close = ")" + s.substr(i + 1, open - i - 1) + "\"";
                const std::size_t end = s.find(close, open);
                if (open == std::string::npos || end == std::string::npos) break;
                lit.text = s.substr(open + 1, end - open - 1);
                for (char k : lit.text) line += k == '\n';
                i = end + close.size();
            } else {
                for (++i; i < s.size() && s[i] != '"'; ++i) {
                    if (s[i] == '\\') ++i;
                    if (i < s.size()) lit.text += s[i];
                }
                ++i;
            }
            if (joinable) {
                out.back().text += lit.text;
            } else {
                const std::size_t from = start > 80 ? start - 80 : 0;
                lit.translated = std::regex_search(s.substr(from, start - from), trBefore);
                out.push_back(lit);
            }
            joinable = true;
        } else {
            if (!std::isspace(static_cast<unsigned char>(c))) joinable = false;
            ++i;
        }
    }
    return out;
}

bool isInternal(const Literal& l) {
    static const std::regex identifier(R"re([a-z0-9_.:/%-]*)re");
    if (l.translated) return false;
    return std::regex_match(l.text, identifier) || l.text.find("SELECT ") != std::string::npos || l.text.find("FROM ") != std::string::npos;
}

std::vector<std::string> violations(const std::string& source) {
    std::vector<std::string> out;
    for (const auto& l : literals(source))
        if (!isInternal(l) && std::regex_search(l.text, banned())) out.push_back(std::to_string(l.line) + ": " + l.text);
    return out;
}

}  // namespace

TEST(Wording, TheScannerFindsDomainWordsOnlyInUserVisibleStrings) {
    EXPECT_EQ(violations("x->setText(tr(\"Try the wi\"\n  \"nd farm\"));").size(), 1u);
    EXPECT_EQ(violations("f(tr(\"turbine\"));").size(), 1u) << "one translated word is shown to the user";
    EXPECT_EQ(violations("QT_TRANSLATE_NOOP(\"ctx\", \"rated\")").size(), 1u);
    EXPECT_EQ(violations("g(R\"(<h1>SCADA</h1>)\");").size(), 1u);
    EXPECT_EQ(violations("s = \"The Power\" /* c */ \" curve\";").size(), 1u);
    EXPECT_TRUE(violations("get(\"turbine\"); // \"the wind farm\"\n#include \"a/SyntheticScada.h\"\n").empty());
    EXPECT_TRUE(violations("q(\"SELECT turbine_id FROM t\"); tr(\"Generated in a new window\");").empty());
    EXPECT_TRUE(violations("char c = '\"'; tr(\"Make windows\"); int n = 1'000'000;").empty());
    EXPECT_EQ(violations("char c = '\"'; int n = 1'000; tr(\"Turbine\");").size(), 1u);
}

TEST(Wording, NoDomainWordsInUserVisibleText) {
    const fs::path root = EDA_SOURCE_DIR;
    std::string found;
    int files = 0;
    for (const auto& e : fs::recursive_directory_iterator(root / "src")) {
        if (!e.is_regular_file()) continue;
        const std::string rel = fs::relative(e.path(), root).generic_string();
        const std::string ext = e.path().extension().string();
        if (rel.rfind("src/data/synthetic/", 0) == 0 || e.path().filename().string().rfind("EnergyPack", 0) == 0)
            continue;
        if (ext == ".cpp" || ext == ".h") {
            ++files;
            for (const auto& v : violations(readFile(e.path()))) found += rel + ":" + v + "\n";
        } else if (ext == ".ui" || ext == ".ts") {
            const std::string text = readFile(e.path());
            std::smatch m;
            if (std::regex_search(text, m, banned())) found += rel + ": " + m.str() + "\n";
        }
    }
    EXPECT_GT(files, 100) << "src/ not found under " << root;
    std::vector<fs::path> texts = {root / "README.md", root / "STEP_GUIDE.md", root / "FEATURES.md", root / "scripts/package.ps1",
                                   root / "scripts/package_aipack.ps1"};
    if (fs::exists(root / "docs")) {  // the development repository; the clean code repository has no docs/
        texts.push_back(root / "docs/DEPENDENCIES.md");  // DEPENDENCIES.md ships in licenses/
        for (const auto& e : fs::directory_iterator(root / "docs"))
            if (e.path().filename().string().rfind("RELEASE_NOTES", 0) == 0) texts.push_back(e.path());
    }
    EXPECT_GE(texts.size(), 5u);
    for (const auto& p : texts) {
        std::istringstream in(readFile(p));
        std::string text;
        int n = 0;
        while (std::getline(in, text)) {
            ++n;
            if (std::regex_search(text, banned())) found += p.filename().string() + ":" + std::to_string(n) + ": " + text + "\n";
        }
        EXPECT_GT(n, 0) << p;
    }
    EXPECT_EQ(found, "") << "use general words here (docs/GENERALIZATION.md)";
}
