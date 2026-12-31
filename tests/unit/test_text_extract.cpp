// v1.2 U4 a+b: structure out of a text column (src/data/transform/TextExtract): features per row, the
// built-in patterns typed as numbers and dates, the user's own pattern (its group, a clear error when it
// cannot be read, a quote that stays text), validation, the SQL gate and the 50-row preview.
#include <gtest/gtest.h>

#include "data/transform/TextExtract.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

struct TextExtractTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;
    DatasetInfo notes;

    void SetUp() override {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, "notes",
                                       "SELECT * FROM (VALUES (1, 'Call +49 30 1234567 or mail ops@plant.de on 01.03.2024'), "
                                       "(2, 'See https://example.org/a?b=1, pump P-1042 at 3,5 kg and 12 %'), "
                                       "(3, 'Paid € 1,200.50 on 2024-03-05'), (4, 'ABC def'), (5, NULL), (6, '')) t(id, note)");
        ASSERT_TRUE(t.isOk()) << t.status().toString();
        notes = *t;
    }
    DatasetInfo made(const TextExtractSpec& s, const std::string& name) {
        auto sql = textExtractSelectSql(s, notes);
        EXPECT_TRUE(sql.isOk()) << sql.status().toString();
        const Status checked = checkTextExtract(db.conn, s, notes);
        EXPECT_TRUE(checked.isOk()) << checked.toString();
        auto t = catalog.createDerived(db.conn, notes, name, *sql);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? *t : DatasetInfo{};
    }
    std::string col(const DatasetInfo& d, const std::string& c) {
        auto r = queryString(db.conn, "SELECT string_agg(coalesce(CAST(" + quoteIdentifier(c) + " AS VARCHAR), '-'), '|' ORDER BY id) FROM " + d.relation);
        return r.isOk() ? *r : "error: " + r.status().toString();
    }
    TextExtractSpec pattern(const std::string& id, const std::string& out) {
        TextExtractSpec s;
        s.column = "note";
        s.kind = "pattern";
        s.pattern = id;
        s.output = out;
        return s;
    }
};

}  // namespace

TEST_F(TextExtractTest, FeaturesAreNumbersAndFlagsPerRow) {
    TextExtractSpec s;
    s.column = "note";
    for (const auto& f : textFeatures()) s.features.push_back(f.id);
    const auto d = made(s, "features");
    EXPECT_EQ(col(d, "note_words"), "9|10|5|2|-|0") << "3,5 and 1,200.50 are one word each";
    EXPECT_EQ(col(d, "note_length"), "54|61|29|7|-|0");
    // capitals of the letters A-Z: 1 of 22, 2 of 32, 1 of 6, 3 of 6
    EXPECT_EQ(col(d, "note_upper_share"), "0.045454545454545456|0.0625|0.16666666666666666|0.5|-|-");
    EXPECT_EQ(col(d, "note_has_url"), "false|true|false|false|-|false");
    EXPECT_EQ(col(d, "note_has_email"), "true|false|false|false|-|false");
    EXPECT_EQ(col(d, "note_has_phone"), "true|false|false|false|-|false");
    EXPECT_EQ(col(d, "note_has_number"), "true|true|true|false|-|false");
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + d.relation), 6) << "no row is removed";
}

TEST_F(TextExtractTest, BuiltInPatternsAreTyped) {
    EXPECT_EQ(col(made(pattern("date", "day"), "d"), "day"), "2024-03-01|-|2024-03-05|-|-|-");
    EXPECT_EQ(col(made(pattern("unit", "weight"), "u"), "weight"), "-|3.5|-|-|-|-");
    EXPECT_EQ(col(made(pattern("percent", "share"), "p"), "share"), "-|12.0|-|-|-|-");
    EXPECT_EQ(col(made(pattern("money", "paid"), "m"), "paid"), "-|-|1200.5|-|-|-");
    EXPECT_EQ(col(made(pattern("email", "mail"), "e"), "mail"), "ops@plant.de|-|-|-|-|-");
    EXPECT_EQ(col(made(pattern("url", "link"), "w"), "link"), "-|https://example.org/a?b=1,|-|-|-|-");
    EXPECT_EQ(col(made(pattern("code", "pump"), "c"), "pump"), "-|-|-|-|-|-") << "a code has 2 to 5 capitals: P-1042 is not one";
    const auto d = made(pattern("date", "day2"), "d2");
    EXPECT_EQ(d.columns.back().type, "DATE");
}

TEST_F(TextExtractTest, OwnPatternsUseTheirGroupAndAreChecked) {
    auto own = pattern("own", "pump_no");
    own.regex = R"(P-(\d+))";
    own.type = "number";
    EXPECT_EQ(col(made(own, "own"), "pump_no"), "-|1042.0|-|-|-|-");
    own.regex = "(unclosed";
    const Status st = checkTextExtract(db.conn, own, notes);
    EXPECT_FALSE(st.isOk());
    EXPECT_NE(st.message().find("cannot be read"), std::string::npos) << st.message();
    // a quote in the pattern stays part of the pattern: no statement is cut short
    own.regex = R"(x'y; DROP TABLE notes; --)";
    own.type = "text";
    own.output = "quoted";
    EXPECT_EQ(col(made(own, "quoted"), "quoted"), "-|-|-|-|-|-");
    EXPECT_TRUE(queryInt64(db.conn, "SELECT count(*) FROM " + notes.relation).isOk());
}

TEST_F(TextExtractTest, ValidationAndPreview) {
    TextExtractSpec s;
    s.column = "id";
    s.features = {"length"};
    EXPECT_NE(validateTextExtractSpec(s, notes).message().find("not a text column"), std::string::npos);
    s.column = "note";
    s.features = {"length", "length"};
    EXPECT_FALSE(validateTextExtractSpec(s, notes).isOk());
    s.features = {"colour"};
    EXPECT_FALSE(validateTextExtractSpec(s, notes).isOk());
    auto p = pattern("email", "NOTE");
    EXPECT_NE(validateTextExtractSpec(p, notes).message().find("already has a column"), std::string::npos);
    p.pattern = "zip";
    EXPECT_FALSE(validateTextExtractSpec(p, notes).isOk());
    auto own = pattern("own", "x");
    own.regex = std::string(kMaxPatternLength + 1, 'a');
    EXPECT_FALSE(validateTextExtractSpec(own, notes).isOk());

    auto preview = previewTextExtract(db.conn, pattern("date", "day"), notes);
    ASSERT_TRUE(preview.isOk()) << preview.status().toString();
    EXPECT_EQ(preview->texts, 5u);
    EXPECT_EQ(preview->matched, 2u);
    ASSERT_EQ(preview->rows.size(), 5u);
    EXPECT_EQ(preview->rows[0].second, "2024-03-01");
    // v1.5 Z7: a whole number shows without ".0" in the preview
    auto numbers = previewTextExtract(db.conn, pattern("number", "n"), notes);
    ASSERT_TRUE(numbers.isOk()) << numbers.status().toString();
    ASSERT_FALSE(numbers->rows.empty());
    EXPECT_FALSE(numbers->rows[0].second.empty());
    EXPECT_FALSE(numbers->rows[0].second.ends_with(".0")) << numbers->rows[0].second;
    s.features = {"words", "has_url"};
    auto features = previewTextExtract(db.conn, s, notes);
    ASSERT_TRUE(features.isOk()) << features.status().toString();
    EXPECT_EQ(features->rows[1].second, "words 10.0 · has_url 1.0");
}
