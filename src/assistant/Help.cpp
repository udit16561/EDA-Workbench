#include "assistant/Help.h"

#include <QFile>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

static void initHelpPages() { Q_INIT_RESOURCE(assistant); }

namespace eda::assistant::help {
namespace {

std::string readResource(const std::string& name) {
    initHelpPages();
    QFile f(QString::fromStdString(":/help/" + name));
    return f.open(QIODevice::ReadOnly) ? f.readAll().toStdString() : std::string();
}

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

std::string slug(const std::string& title) {
    std::string out;
    for (const char c : title) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) out += static_cast<char>(std::tolower(u));
        else if (!out.empty() && out.back() != '-') out += '-';
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out;
}

const std::set<std::string>& stopWords() {
    static const std::set<std::string> w = {"a",   "an",   "the", "and", "or",  "of",   "to",   "in",  "on",   "for", "is",  "are",  "be",
                                            "do",  "does", "i",   "my",  "me",  "how",  "what", "can", "with", "it",  "its", "this", "that",
                                            "you", "your", "by",  "as",  "at",  "from", "into", "if",  "use",  "want", "get", "there", "which"};
    return w;
}

// Lower-cased words of letters and digits; plurals folded ("files" -> "file"); stop words dropped.
std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::string w;
    const auto flush = [&] {
        if (w.size() > 3 && w.back() == 's' && w[w.size() - 2] != 's') w.pop_back();
        if (!w.empty() && !stopWords().count(w)) out.push_back(w);
        w.clear();
    };
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) w += static_cast<char>(std::tolower(u));
        else flush();
    }
    flush();
    return out;
}

}  // namespace

std::vector<Section> parse(const std::string& page, const std::string& markdown) {
    std::vector<Section> out;
    std::string pageTitle;
    std::istringstream in(markdown);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("## ", 0) == 0) {
            Section s;
            s.page = page;
            s.pageTitle = pageTitle;
            s.title = trim(line.substr(3));
            s.id = page.substr(0, page.rfind('.')) + "#" + slug(s.title);
            out.push_back(std::move(s));
        } else if (line.rfind("# ", 0) == 0) {
            pageTitle = trim(line.substr(2));
        } else if (!out.empty()) {
            out.back().text += line + "\n";
        }
    }
    for (auto& s : out) s.text = trim(s.text);
    return out;
}

const std::vector<Section>& sections() {
    static const std::vector<Section> all = [] {
        std::vector<Section> v;
        std::istringstream index(readResource("index.txt"));
        std::string page;
        while (std::getline(index, page)) {
            page = trim(page);
            if (page.empty()) continue;
            auto s = parse(page, readResource(page));
            v.insert(v.end(), s.begin(), s.end());
        }
        return v;
    }();
    return all;
}

const Section* find(const std::string& id) {
    for (const auto& s : sections())
        if (s.id == id) return &s;
    return nullptr;
}

std::string pageMarkdown(const std::string& page) { return readResource(page); }

std::vector<Hit> keywordSearch(const std::string& query, const std::vector<Section>& sections, int top) {
    const auto q = words(query);
    if (q.empty() || sections.empty()) return {};
    // term frequencies per section (the title counts twice)
    std::vector<std::map<std::string, int>> tf(sections.size());
    std::vector<double> len(sections.size());
    std::map<std::string, int> df;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        auto w = words(sections[i].title);
        const auto t = words(sections[i].title + " " + sections[i].text);
        w.insert(w.end(), t.begin(), t.end());
        for (const auto& x : w) ++tf[i][x];
        len[i] = double(w.size());
        for (const auto& [x, n] : tf[i]) ++df[x];
    }
    double avg = 0;
    for (double l : len) avg += l;
    avg /= double(len.size());
    const double k1 = 1.2, b = 0.75, n = double(sections.size());
    std::vector<Hit> hits;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        double score = 0;
        for (const auto& x : std::set<std::string>(q.begin(), q.end())) {
            const auto it = tf[i].find(x);
            if (it == tf[i].end()) continue;
            const double idf = std::log(1 + (n - df[x] + 0.5) / (df[x] + 0.5));
            score += idf * it->second * (k1 + 1) / (it->second + k1 * (1 - b + b * len[i] / avg));
        }
        if (score >= kMinKeywordScore) hits.push_back({&sections[i], score});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& c) { return a.score > c.score; });
    if (!hits.empty()) std::erase_if(hits, [best = hits.front().score](const Hit& h) { return h.score < kRelativeKeywordScore * best; });
    if (static_cast<int>(hits.size()) > top) hits.resize(std::size_t(top));
    return hits;
}

}  // namespace eda::assistant::help
