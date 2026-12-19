// v1.4 S2: Text health (src/data/transform/TextHealth) finds planted problems of known size, and the
// clean.column text actions (Cleaning.h) fix them.
#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "data/transform/Cleaning.h"
#include "data/transform/TextHealth.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

void run(test::DbFixture& f, const std::string& sql) {
    const Status st = executeStatement(f.conn, sql);
    ASSERT_TRUE(st.isOk()) << st.toString();
}

std::string word(int i) {  // distinct letters for every i, so base texts are no near-duplicates
    std::string w;
    for (int k = 0; k < 3; ++k, i /= 26) w += char('a' + i % 26);
    return w;
}

std::string sqlText(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("''") : std::string(1, c);
    return out + "'";
}

// 288 rows; the planted problems and their sizes are listed in the expectations below.
DatasetInfo planted(test::DbFixture& f) {
    std::vector<std::pair<std::string, std::string>> rows;  // text (SQL), label
    int w = 0;
    const auto add = [&](const std::string& text, const std::string& label = "ok") { rows.push_back({sqlText(text), label}); };
    for (int i = 0; i < 200; ++i) add("the parcel " + word(w++) + " was checked");
    for (int i = 0; i < 4; ++i) rows.push_back({"NULL", "ok"});
    for (int i = 0; i < 3; ++i) add("");
    for (int i = 0; i < 3; ++i) add("a");
    for (int i = 0; i < 9; ++i) add("the parcel duplicate was checked", i < 2 ? "bad" : "ok");  // 8 extra rows; 9 doubtful
    for (int i = 0; i < 7; ++i) add((i % 2 ? "Order " : "order ") + std::to_string(100 + i) + " arrived late today" + (i % 3 ? "!" : ""));  // 6 near
    for (int i = 0; i < 5; ++i) add("cafÃ© " + word(w++) + " is open");                                                                   // 5 encoding
    add("write to someone@example.org about " + word(w++));
    add("call +44 20 7946 0958 about " + word(w++));
    add("pay to DE89 3704 0044 0532 0130 00 for " + word(w++));
    add("card 4111 1111 1111 1111 for " + word(w++));  // 4 personal
    for (int i = 0; i < 30; ++i) add("the note " + word(w++) + " was read\nSent from my phone, please excuse typos");  // 30 boilerplate
    for (int i = 0; i < 7; ++i) add("the box  " + word(w++) + " was here");  // 7 whitespace
    for (int i = 0; i < 3; ++i) {
        std::string up = "THE PARCEL " + word(w++) + " WAS LOST";
        for (char& c : up) c = char(std::toupper(static_cast<unsigned char>(c)));
        add(up, i == 0 ? "bad" : "ok");  // 3 capitals
    }
    for (int i = 0; i < 4; ++i) add("привет мир " + word(w++), i == 0 ? "bad" : "ok");  // 4 Cyrillic
    for (int i = 0; i < 5; ++i) add("the crate " + word(w++) + " weighs 5 kg", i == 0 ? "bad" : "ok");
    for (int i = 0; i < 2; ++i) add("the crate " + word(w++) + " weighs 7 kgs");  // 2 in the less common unit spelling
    add(std::string(30000, 'q') + "ab");
    add(std::string(30000, 'z') + "cd");  // 2 very long
    std::string values;
    for (const auto& [t, l] : rows) values += (values.empty() ? "" : ", ") + std::string("(") + t + ", '" + l + "')";
    run(f, "CREATE TABLE notes (body VARCHAR, label VARCHAR)");
    run(f, "INSERT INTO notes VALUES " + values);
    DatasetInfo d;
    d.name = "notes";
    d.relation = "notes";
    d.columns = {{"body", "VARCHAR"}, {"label", "VARCHAR"}};
    d.rowCount = rows.size();
    return d;
}

std::map<std::string, TextHealthCard> byId(const TextHealth& h) {
    std::map<std::string, TextHealthCard> m;
    for (const auto& c : h.cards) m[c.id] = c;
    return m;
}

}  // namespace

TEST(TextHealth, FindsEveryPlantedProblemWithItsSize) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = planted(f);
    TextHealthOptions o;
    o.column = "body";
    o.labelColumn = "label";
    auto h = textHealth(f.conn, ds, o);
    ASSERT_TRUE(h.isOk()) << h.status().toString();
    EXPECT_EQ(h->rows, 288u);
    auto c = byId(*h);
    EXPECT_EQ(c["empty"].affected, 10u);
    EXPECT_EQ(c["empty"].fix, "text_drop_empty");
    EXPECT_EQ(c["duplicates"].affected, 8u);
    EXPECT_EQ(c["near_dup"].affected, 6u);
    EXPECT_EQ(c["encoding"].affected, 5u);
    EXPECT_EQ(c["personal"].affected, 4u) << c["personal"].detail;
    EXPECT_EQ(c["boilerplate"].affected, 30u);
    ASSERT_EQ(c["boilerplate"].fixValues.size(), 1u);
    EXPECT_EQ(c["boilerplate"].fixValues[0], "Sent from my phone, please excuse typos");
    EXPECT_EQ(c["whitespace"].affected, 7u);
    EXPECT_EQ(c["casing"].affected, 3u) << c["casing"].detail;
    EXPECT_EQ(c["scripts"].affected, 4u) << c["scripts"].detail;
    EXPECT_EQ(c["units"].affected, 2u) << c["units"].detail;
    EXPECT_GE(c["lengths"].affected, 2u);
    EXPECT_EQ(c["labels_imbalance"].affected, 5u) << c["labels_imbalance"].detail;
    EXPECT_EQ(c["labels_doubtful"].affected, 9u);
    for (const char* id : {"empty", "duplicates", "near_dup", "encoding", "personal", "boilerplate", "whitespace"}) {
        EXPECT_FALSE(c[id].examples.empty()) << id;
        EXPECT_FALSE(c[id].why.empty()) << id;
        EXPECT_NE(c[id].severity, "ok") << id;
    }
    EXPECT_GT(h->score, 0);
    EXPECT_LT(h->score, 80) << "a column with all these problems is not healthy";
    const auto rank = [](const std::string& s) { return s == "high" ? 0 : s == "medium" ? 1 : s == "low" ? 2 : 3; };
    for (std::size_t i = 1; i < h->cards.size(); ++i)
        EXPECT_LE(rank(h->cards[i - 1].severity), rank(h->cards[i].severity)) << "worst first, checks that found nothing last";
}

TEST(TextHealth, CleanTextActionsFixWhatTheCardsFound) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = planted(f);
    const auto fixed = [&](const std::string& action, const std::string& method = {}, std::vector<std::string> values = {}, double k = 3) {
        CleanSpec s;
        s.action = action, s.column = "body", s.method = method, s.values = std::move(values), s.k = k;
        auto counts = cleanCounts(f.conn, s, ds);
        EXPECT_TRUE(counts.isOk()) << action << ": " << counts.status().toString();
        auto sql = cleanSelectSql(s, ds);
        EXPECT_TRUE(sql.isOk()) << sql.status().toString();
        const std::string name = "fixed_" + action + method;
        run(f, "CREATE TABLE " + name + " AS " + *sql);
        DatasetInfo out = ds;
        out.name = out.relation = name;
        TextHealthOptions o;
        o.column = "body";
        auto h = textHealth(f.conn, out, o);
        EXPECT_TRUE(h.isOk());
        return std::make_pair(counts.isOk() ? *counts : CleanCounts{}, byId(*h));
    };
    auto [dropped, afterDrop] = fixed("text_drop_empty");
    EXPECT_EQ(dropped.affected, 10u);
    EXPECT_EQ(afterDrop["empty"].affected, 0u);
    auto [dedup, afterDedup] = fixed("text_dedupe", "exact");
    EXPECT_EQ(dedup.affected, 8u + 2u + 2u) << "8 repeats, and the empty text and \"a\" twice each (missing texts are kept)";
    EXPECT_EQ(afterDedup["duplicates"].affected, 0u);
    auto [near, afterNear] = fixed("text_dedupe", "near");
    EXPECT_EQ(afterNear["near_dup"].affected, 0u);
    EXPECT_GE(near.affected, 14u);
    auto [masked, afterMask] = fixed("text_mask_personal");
    EXPECT_EQ(masked.affected, 4u);
    EXPECT_EQ(afterMask["personal"].affected, 0u);
    auto [repaired, afterRepair] = fixed("text_encoding");
    EXPECT_EQ(repaired.affected, 5u);
    EXPECT_EQ(afterRepair["encoding"].affected, 0u);
    auto [stripped, afterStrip] = fixed("text_boilerplate", {}, {"Sent from my phone, please excuse typos"});
    EXPECT_EQ(stripped.affected, 30u);
    EXPECT_EQ(afterStrip["boilerplate"].affected, 0u);
    auto [normal, afterNormal] = fixed("text_normalize");
    EXPECT_GE(normal.affected, 7u);
    EXPECT_EQ(afterNormal["whitespace"].affected, 0u);
    // the repair gives the right letters back
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM fixed_text_encoding WHERE body LIKE 'café %'"), 5);
    // a text action on a number column is refused
    CleanSpec bad;
    bad.action = "text_normalize", bad.column = "missing";
    EXPECT_FALSE(cleanSelectSql(bad, ds).isOk());
}

TEST(TextHealth, LogsAndDocumentsGetTheirOwnCards) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE log AS SELECT i AS line, CASE WHEN i % 10 = 0 THEN NULL ELSE TIMESTAMP '2026-01-01' + to_seconds(i) END AS time, "
           "CASE WHEN i % 25 = 0 THEN NULL ELSE 'INFO' END AS level, CASE WHEN i = 7 THEN 'disk failure on node' ELSE 'request ' || i || ' served in ' || (i % 7) || ' ms' END "
           "AS message FROM range(100) r(i)");
    DatasetInfo log;
    log.name = log.relation = "log";
    log.format = SourceFormat::Log;
    log.columns = {{"line", "BIGINT"}, {"time", "TIMESTAMP"}, {"level", "VARCHAR"}, {"message", "VARCHAR"}};
    EXPECT_EQ(textHealthKind(log), TextHealthOptions::Kind::Log);
    EXPECT_EQ(defaultTextColumn(f.conn, log), "message");
    TextHealthOptions o;
    o.column = "message";
    o.kind = TextHealthOptions::Kind::Log;
    auto h = textHealth(f.conn, log, o);
    ASSERT_TRUE(h.isOk()) << h.status().toString();
    auto c = byId(*h);
    EXPECT_EQ(c["log_unparsed"].affected, 10u + 4u - 2u) << "i % 10 == 0 or i % 25 == 0 (0 and 50 counted once)";
    EXPECT_EQ(c["log_rare"].affected, 1u) << c["log_rare"].detail;

    run(f, "CREATE TABLE docs AS SELECT 'a.pdf' AS document, p AS page, CASE WHEN p = 3 THEN '' WHEN p = 4 THEN 'short' ELSE repeat('word ', 40) END AS text "
           "FROM range(1, 6) r(p)");
    DatasetInfo docs;
    docs.name = docs.relation = "docs";
    docs.format = SourceFormat::Documents;
    docs.columns = {{"document", "VARCHAR"}, {"page", "BIGINT"}, {"text", "VARCHAR"}};
    o.column = "text";
    o.kind = TextHealthOptions::Kind::Document;
    auto d = textHealth(f.conn, docs, o);
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    auto dc = byId(*d);
    EXPECT_EQ(dc["doc_chunks"].affected, 1u);
    EXPECT_EQ(dc["doc_pages"].affected, 1u);
}
