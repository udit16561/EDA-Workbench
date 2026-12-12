#pragma once
// AI week part 5: Help (offline). The user docs are built in (assets/help/*.md, one page per feature,
// split into sections at "## " headings). Keyword search (BM25) always works; with the AI pack, MiniLM
// retrieval ranks the sections instead (workers::searchHelp), and with the Assistant the local model
// answers in 1-5 sentences citing the sections (assistant::answerHelp). Qt Core only.

#include <string>
#include <vector>

namespace eda::assistant::help {

struct Section {
    std::string id;         // page#slug, e.g. combine#merge-two-files-by-a-key-join
    std::string page;       // file name, e.g. combine.md
    std::string pageTitle;  // the page's "# " heading
    std::string title;      // the section's "## " heading
    std::string text;       // the section body (Markdown)
};

// Sections of one page: everything under a "## " heading, in order.
std::vector<Section> parse(const std::string& page, const std::string& markdown);
// Every built-in page (assets/help/index.txt order).
const std::vector<Section>& sections();
const Section* find(const std::string& id);
// The whole page of a section, as Markdown (for the viewer).
std::string pageMarkdown(const std::string& page);

struct Hit {
    const Section* section = nullptr;
    double score = 0;
};
// BM25 over the title (counted twice) and the text; words are lower-cased, plurals folded, common words
// dropped. Only hits at or above kMinKeywordScore, best first, at most `top`.
inline constexpr double kMinKeywordScore = 1.0;
// ... and at least this share of the best hit's score, so a section sharing one word is not listed (W5 P3).
inline constexpr double kRelativeKeywordScore = 0.6;
std::vector<Hit> keywordSearch(const std::string& query, const std::vector<Section>& sections, int top = 5);

// MiniLM cosine similarity below which the best section does not answer the question ("I don't know").
inline constexpr double kMinSemanticScore = 0.30;  // observed: answered questions 0.354-0.734, off-topic 0.049

}  // namespace eda::assistant::help
