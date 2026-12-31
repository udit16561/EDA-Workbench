// v1.5 L2 the analyst (src/assistant/Analyst): the model's plan is schema-checked and validated against the data
// (unknown tools and columns dropped, the rules plan when nothing fits), the planner sees only names and roles,
// the answer cites result ids and every number is checked (one re-ask, then the results' own sentences),
// the data-sharing level, follow-ups and Explain simply / technically. A scripted backend: no model, no network.
#include <gtest/gtest.h>

#include <QJsonDocument>

#include <algorithm>
#include <deque>

#include "assistant/Analyst.h"
#include "data/samples/Samples.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::assistant;
using namespace eda::assistant::analyst;
namespace insight = eda::analytics::insight;

namespace {

class Script : public IChatBackend {
public:
    std::deque<std::string> replies;
    std::vector<ChatRequest> requests;
    int level = kLevelRowText;
    Result<ChatReply> chat(const ChatRequest& r, const CancellationToken*) override {
        requests.push_back(r);
        ChatReply reply;
        reply.provider = "Scripted";
        reply.costUsd = 0.001;
        if (!replies.empty()) reply.text = replies.front(), replies.pop_front();
        return reply;
    }
    int dataLevel() const override { return level; }
};

struct AnalystTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    data::DatasetCatalog catalog;
    data::DatasetInfo ds;
    insight::RoleCard card;
    void SetUp() override {
        auto t = catalog.createDerived(db.conn, data::DatasetInfo{}, "lab", data::samples::sampleSql(data::samples::Sample::LabExperiment));
        ASSERT_TRUE(t.isOk()) << t.status().toString();
        ds = *t;
        auto c = insight::detectRoles(db.conn, ds);
        ASSERT_TRUE(c.isOk());
        card = *c;
    }
};

const char* kPlan = R"({"calls": [{"tool": "compare", "measure": "yield_pct", "group": "treatment", "a": "additive_A", "b": "control"}], "clarify": "", "choices": []})";

}  // namespace

TEST_F(AnalystTest, ThePlanIsCheckedAgainstTheData) {
    const auto p = parsePlan(R"(```json
{"calls": [{"tool": "compare", "measure": "yield_pct", "group": "treatment"}, {"tool": "drop_table"}, {"tool": "distribution", "measure": "salary"},
 {"tool": "compare", "measure": "yield_pct", "group": "treatment"}], "clarify": "", "choices": []}
```)", card, ds);
    ASSERT_EQ(p.calls.size(), 1u) << "unknown tools and columns are left out, repeats too";
    EXPECT_EQ(p.calls[0].group, "treatment");
    EXPECT_NE(p.reason.find("drop_table"), std::string::npos);
    EXPECT_NE(p.reason.find("salary"), std::string::npos);
    EXPECT_TRUE(parsePlan("not json", card, ds).calls.empty());
    const auto c = parsePlan(R"({"calls": [{"tool": "distribution", "measure": "yield_pct"}], "clarify": "Which one?", "choices": ["yield_pct", "temperature_c"]})", card, ds);
    EXPECT_TRUE(c.calls.empty()) << "a clarifying question comes alone";
    EXPECT_EQ(c.choices.size(), 2u);
    EXPECT_TRUE(parsePlan(R"({"calls": [], "clarify": "Which?", "choices": ["nope", "nada"]})", card, ds).clarify.empty()) << "choices must be columns";
    std::string many = R"({"calls": [)";
    for (int i = 0; i < 9; ++i) many += std::string(i ? "," : "") + R"({"tool": "ranking", "group": "batch", "n": )" + std::to_string(3 + i) + "}";
    EXPECT_EQ(parsePlan(many + "]}", card, ds).calls.size(), kMaxCalls);
    const auto schema = QJsonDocument::fromJson(QByteArray::fromStdString(planSchema()));
    EXPECT_TRUE(schema.isObject());
    EXPECT_EQ(schema["properties"]["calls"]["maxItems"].toInt(), 6);
}

TEST_F(AnalystTest, ThePlannerSeesNamesAndRolesOnlyAndTheAnswerIsChecked) {
    Script s;
    s.replies = {kPlan, "additive_A raises the yield by 5.13 points over control [r1]."};
    auto run = ask(&s, db.conn, ds, card, "Does additive A improve the yield?", {}, nullptr);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    ASSERT_EQ(s.requests.size(), 3u) << "plan, answer, one re-ask";
    EXPECT_EQ(s.requests[0].dataLevel, kLevelAggregates);
    EXPECT_FALSE(s.requests[0].jsonSchema.empty());
    EXPECT_NE(s.requests[0].system.find("yield_pct: rate"), std::string::npos);
    EXPECT_EQ(s.requests[0].system.find("additive_A"), std::string::npos) << "no values in the plan request";
    EXPECT_EQ(s.requests[1].dataLevel, kLevelExamples);
    EXPECT_EQ(run->planBy, "model");
    ASSERT_EQ(run->results.size(), 1u);
    EXPECT_EQ(run->results[0].id, "r1");
    // the scripted number is not the real one: re-asked once, then the results' own sentences
    EXPECT_FALSE(run->answer.fromModel);
    EXPECT_TRUE(run->answer.reasked);
    EXPECT_NE(run->answer.text.find("[r1]"), std::string::npos);
    EXPECT_NE(run->answer.note.find("not in the results"), std::string::npos);
    EXPECT_NEAR(run->costUsd, 0.003, 1e-9) << "plan + answer + re-ask";

    const double diff = run->results[0].number("difference")->value;
    char good[200];
    std::snprintf(good, sizeof good, "Yes: additive_A gives about %.1f points more yield than control, a clear difference [r1].", diff);
    Script s2;
    s2.replies = {kPlan, good};
    run = ask(&s2, db.conn, ds, card, "Does additive A improve the yield?", {}, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_TRUE(run->answer.fromModel) << run->answer.note;
    EXPECT_FALSE(run->answer.reasked);
    EXPECT_EQ(run->answer.provider, "Scripted");
    EXPECT_TRUE(uncheckedNumbers(run->answer.text, resultsJson(run->results), run->question).empty());

    Script s3;  // a sentence with the right number but no citation: not accepted
    s3.replies = {kPlan, std::string(good).substr(0, std::string(good).find(" [r1]")) + "."};
    run = ask(&s3, db.conn, ds, card, "Does additive A improve the yield?", {}, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_FALSE(run->answer.fromModel);
}

TEST_F(AnalystTest, OffAndLowSharingLevelsUseTheRulesAndTheResultsOwnWords) {
    auto off = ask(nullptr, db.conn, ds, card, "Does the treatment improve the yield?", {}, nullptr);
    ASSERT_TRUE(off.isOk());
    EXPECT_EQ(off->planBy, "rules");
    ASSERT_FALSE(off->results.empty());
    EXPECT_EQ(off->results[0].tool, "compare");
    EXPECT_FALSE(off->answer.fromModel);
    EXPECT_NE(off->answer.text.find("[r1]"), std::string::npos);
    EXPECT_TRUE(uncheckedNumbers(off->answer.text, resultsJson(off->results), off->question).empty()) << off->answer.text;

    Script low;
    low.level = kLevelAggregates;
    low.replies = {kPlan};
    auto run = ask(&low, db.conn, ds, card, "Does additive A improve the yield?", {}, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_EQ(low.requests.size(), 1u) << "results with group names are not sent at level 1";
    EXPECT_NE(run->answer.note.find("data-sharing level"), std::string::npos);

    Script bad;  // a plan that does not fit: the rules plan instead
    bad.replies = {R"({"calls": [{"tool": "compare", "measure": "nope", "group": "treatment"}]})", ""};
    run = ask(&bad, db.conn, ds, card, "Does the treatment improve the yield?", {}, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_EQ(run->planBy, "rules");
    EXPECT_NE(run->plan.reason.find("the rules planned instead"), std::string::npos);
    ASSERT_FALSE(run->results.empty());
}

TEST_F(AnalystTest, FollowUpsClarifyAndExplain) {
    Script s;
    s.replies = {R"({"calls": [], "clarify": "By 'result' do you mean yield_pct or concentration_ppm?", "choices": ["yield_pct", "concentration_ppm"]})"};
    auto run = ask(&s, db.conn, ds, card, "Which one is higher?", {}, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_TRUE(run->results.empty());
    EXPECT_EQ(run->plan.choices.size(), 2u) << "the model's clarifying question, with its choices";
    Script vague;  // a vague word the rules recognise is asked about before any model call
    run = ask(&vague, db.conn, ds, card, "How good is the result?", {}, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_TRUE(vague.requests.empty());
    EXPECT_FALSE(run->plan.clarify.empty());
    EXPECT_GE(run->plan.choices.size(), 2u);

    Script f;
    f.replies = {R"({"calls": [{"tool": "compare", "measure": "yield_pct", "group": "batch"}]})", ""};
    AskOptions o;
    o.previousQuestion = "Does additive A improve the yield?";
    o.previousCalls = {{.tool = "compare", .measure = "yield_pct", .group = "treatment"}};
    o.firstResult = 3;
    run = ask(&f, db.conn, ds, card, "And between batches?", o, nullptr);
    ASSERT_TRUE(run.isOk());
    EXPECT_NE(f.requests[0].user.find("Earlier question: Does additive A"), std::string::npos);
    EXPECT_NE(f.requests[0].user.find(R"("group":"treatment")"), std::string::npos);
    ASSERT_FALSE(run->results.empty());
    EXPECT_EQ(run->results[0].id, "r3") << "follow-ups continue the numbering";
    EXPECT_TRUE(std::any_of(run->results.begin(), run->results.end(), [](const auto& r) { return r.tool == "compare" && r.columns.size() > 1 && r.columns[1] == "batch"; }))
        << "the model's call ran (after the call of the kind the rules recognise)";

    const auto simple = explain(nullptr, *run, Style::Simple, nullptr), technical = explain(nullptr, *run, Style::Technical, nullptr);
    EXPECT_GT(technical.text.size(), simple.text.size()) << "technical adds the notes";
    EXPECT_NE(answerCharter(Style::Simple).find("no p-values"), std::string::npos);
    EXPECT_NE(answerCharter(Style::Technical).find("effect sizes"), std::string::npos);
}

TEST(AnalystCheck, NumbersMustComeFromTheResults) {
    QJsonObject res{{"r1", QJsonObject{{"numbers", QJsonObject{{"difference", -3.07}, {"p", 0.0001}}}, {"summary", "new averages 11.2 days against 14.3 days"}}}};
    EXPECT_TRUE(uncheckedNumbers("Recovery is 3.1 days shorter with new (11.2 against 14.3 days) [r1].", res, "q").empty());
    EXPECT_TRUE(uncheckedNumbers("The 95% interval and p < 0.001 [r1].", res, "q").empty()) << "common constants";
    EXPECT_EQ(uncheckedNumbers("It is 42.5 days [r1].", res, "q"), std::vector<std::string>{"42.5"});
    EXPECT_FALSE(uncheckedNumbers("It is 11.2 days [r7].", res, "q").empty()) << "a citation of no result";
    EXPECT_TRUE(uncheckedNumbers("Since 2024 it is 11.2 [r1].", res, "What changed since 2024?").empty()) << "numbers of the question";
}
