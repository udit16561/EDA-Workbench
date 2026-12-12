// Phase 1: recipe model v1 (src/project/Recipe): step contract, registry, content-addressed outputs.
#include <gtest/gtest.h>

#include <functional>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <filesystem>
#include <set>
#include <string>

#include "project/ProjectFormat.h"
#include "project/Recipe.h"
#include "project/StepParams.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;

namespace {

const QJsonObject kCsv{{"delimiter", ","}, {"header", true}, {"encoding", "utf-8"}};

QJsonObject readObj(const fs::path& p) {
    QFile f(QString::fromStdU16String(p.u16string()));
    EXPECT_TRUE(f.open(QIODevice::ReadOnly));
    return QJsonDocument::fromJson(f.readAll()).object();
}
void writeObj(const fs::path& p, const QJsonObject& o) { test::writeText(p, QJsonDocument(o).toJson().toStdString()); }

}  // namespace

TEST(Recipe, OutputIdIsContentAddressed) {
    const std::string a = outputIdFor("import.csv", kCsv, {"src_1"});
    EXPECT_EQ(a.rfind("ds_", 0), 0u);
    EXPECT_EQ(a.size(), 3u + 32u);  // 16 bytes of SHA-256 in hex
    EXPECT_EQ(a, outputIdFor("import.csv", kCsv, {"src_1"}));  // identical steps → identical ids

    // key order in params does not matter (canonical JSON)
    QJsonObject reordered;
    reordered.insert("encoding", "utf-8");
    reordered.insert("header", true);
    reordered.insert("delimiter", ",");
    EXPECT_EQ(a, outputIdFor("import.csv", reordered, {"src_1"}));

    // any change in op, params or inputs gives a new id
    QJsonObject semicolon = kCsv;
    semicolon.insert("delimiter", ";");
    std::set<std::string> ids{a, outputIdFor("import.csv", semicolon, {"src_1"}),
                              outputIdFor("import.csv", kCsv, {"src_2"}), outputIdFor("import.parquet", {}, {"src_1"})};
    EXPECT_EQ(ids.size(), 4u);
    // a number and a string with the same text are different params
    EXPECT_NE(outputIdFor("import.csv", QJsonObject{{"skip_rows", 1}}, {"src_1"}),
              outputIdFor("import.csv", QJsonObject{{"skip_rows", "1"}}, {"src_1"}));
}

TEST(Recipe, AppendBuildsValidStepsWithIncreasingIds) {
    Recipe r;
    auto s1 = appendStep(r, "import.csv", kCsv, {"src_a"}, "tester");
    ASSERT_TRUE(s1.isOk()) << s1.status().toString();
    auto s2 = appendStep(r, "import.parquet", {}, {"src_b"}, "tester");
    ASSERT_TRUE(s2.isOk()) << s2.status().toString();
    EXPECT_EQ(s1->id, "step_1");
    EXPECT_EQ(s2->id, "step_2");
    EXPECT_EQ(s1->output, outputIdFor("import.csv", kCsv, {"src_a"}));
    EXPECT_TRUE(s1->enabled);
    EXPECT_EQ(s1->created.back(), 'Z');
    EXPECT_TRUE(validateRecipe(r).isOk());
    // the same import twice is refused (same content), and the recipe is unchanged
    EXPECT_FALSE(appendStep(r, "import.csv", kCsv, {"src_a"}, "tester").isOk());
    EXPECT_EQ(r.steps.size(), 2u);
}

TEST(Recipe, StepsAreCheckedAgainstTheRegistry) {
    Recipe r;
    auto expectBad = [&](const char* op, const QJsonObject& p, std::vector<std::string> in, const char* needle) {
        auto s = appendStep(r, op, p, in, "t");
        ASSERT_FALSE(s.isOk()) << needle;
        EXPECT_NE(s.status().message().find(needle), std::string::npos) << s.status().message();
    };
    expectBad("import.excel", {}, {"src_a"}, "unknown op");
    expectBad("import.csv", QJsonObject{{"header", true}}, {"src_a"}, "missing parameter 'delimiter'");
    expectBad("import.csv", QJsonObject{{"delimiter", ","}, {"header", "yes"}}, {"src_a"}, "'header' must be a boolean");
    QJsonObject extra = kCsv;
    extra.insert("sheet", "1");
    expectBad("import.csv", extra, {"src_a"}, "unknown parameter 'sheet'");
    expectBad("import.csv", kCsv, {}, "input(s), got 0");
    expectBad("import.csv", kCsv, {"src_a", "src_b"}, "input(s), got 2");
    expectBad("import.csv", kCsv, {"C:/data/x.csv"}, "neither a source");
    expectBad("import.csv", kCsv, {"ds_0123"}, "must be a registered source");
    EXPECT_TRUE(r.steps.empty());
    EXPECT_FALSE(registeredOps().empty());
    for (const auto& op : registeredOps()) EXPECT_NE(opSpec(op), nullptr) << op;
}

TEST(Recipe, SaveAndLoadRoundTripThroughTheProjectFolder) {
    test::TempDir tmp("recipe-rt");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    auto empty = loadRecipe(dir);
    ASSERT_TRUE(empty.isOk()) << empty.status().toString();
    EXPECT_TRUE(empty->steps.empty());

    Recipe r;
    ASSERT_TRUE(appendStep(r, "import.csv", kCsv, {"src_a"}, "tester").isOk());
    ASSERT_TRUE(appendStep(r, "import.parquet", {}, {"src_b"}, "tester").isOk());
    r.steps[1].enabled = false;
    ASSERT_TRUE(saveRecipe(dir, r).isOk());

    auto back = loadRecipe(dir);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    ASSERT_EQ(back->steps.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto &a = r.steps[i], &b = back->steps[i];
        EXPECT_EQ(a.id, b.id);
        EXPECT_EQ(a.op, b.op);
        EXPECT_EQ(a.params, b.params);
        EXPECT_EQ(a.inputs, b.inputs);
        EXPECT_EQ(a.output, b.output);
        EXPECT_EQ(a.created, b.created);
        EXPECT_EQ(a.author, b.author);
        EXPECT_EQ(a.enabled, b.enabled);
    }
    EXPECT_TRUE(openProject(dir).isOk());  // opening a project validates its recipe too
}

TEST(Recipe, LoadRejectsHandEditedOrBrokenRecipes) {
    test::TempDir tmp("recipe-bad");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    Recipe r;
    ASSERT_TRUE(appendStep(r, "import.csv", kCsv, {"src_a"}, "t").isOk());
    ASSERT_TRUE(saveRecipe(dir, r).isOk());
    const QJsonObject good = readObj(dir / "recipe.json");

    auto mutateStep = [&](auto fn, const char* needle) {
        QJsonObject o = good;
        QJsonArray steps = o.value("steps").toArray();
        QJsonObject s = steps[0].toObject();
        fn(s);
        steps[0] = s;
        o.insert("steps", steps);
        writeObj(dir / "recipe.json", o);
        auto l = loadRecipe(dir);
        ASSERT_FALSE(l.isOk()) << needle;
        EXPECT_NE(l.status().message().find(needle), std::string::npos) << l.status().message();
        EXPECT_FALSE(openProject(dir).isOk()) << needle;
    };
    mutateStep([](QJsonObject& s) { s.insert("params", QJsonObject{{"delimiter", ";"}, {"header", true}}); },
               "output id does not match");
    mutateStep([](QJsonObject& s) { s.insert("enabled", "true"); }, "enabled must be a boolean");
    mutateStep([](QJsonObject& s) { s.remove("op"); }, "op must be a string");
    mutateStep([](QJsonObject& s) { s.insert("created", "today"); }, "ISO-8601");

    QJsonObject newer = good;
    newer.insert("schema_version", kRecipeSchemaVersion + 1);
    writeObj(dir / "recipe.json", newer);
    EXPECT_NE(loadRecipe(dir).status().message().find("newer version"), std::string::npos);

    writeObj(dir / "recipe.json", good);
    EXPECT_TRUE(loadRecipe(dir).isOk());
}

TEST(Recipe, SaveRefusesAnInvalidRecipeAndKeepsTheOldFile) {
    test::TempDir tmp("recipe-refuse");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    const std::string before = test::readBinary(dir / "recipe.json");
    Recipe r;
    ASSERT_TRUE(appendStep(r, "import.csv", kCsv, {"src_a"}, "t").isOk());
    r.steps[0].params.insert("delimiter", "|");  // changed after the id was computed
    EXPECT_FALSE(saveRecipe(dir, r).isOk());
    EXPECT_EQ(test::readBinary(dir / "recipe.json"), before);
}

TEST(Recipe, DatasetInputsMustComeFromEarlierEnabledSteps) {
    const QJsonObject flag{{"time_column", "ts"}, {"start", "2020-03-01T00:00:00Z"}, {"end", "2020-03-02T00:00:00Z"},
                           {"label", "icing"}, {"flag_column", "flag_icing"}};
    Recipe r;
    auto imp = appendStep(r, "import.parquet", {}, {"src_a"}, "t");
    ASSERT_TRUE(imp.isOk());
    // a dataset nobody produced
    auto orphan = appendStep(r, "flag.time_range", flag, {"ds_00000000000000000000000000000000"}, "t");
    ASSERT_FALSE(orphan.isOk());
    EXPECT_NE(orphan.status().message().find("not produced by an earlier step"), std::string::npos);
    // the import's output is fine while the import is enabled
    auto ok = appendStep(r, "flag.time_range", flag, {imp->output}, "t");
    ASSERT_TRUE(ok.isOk()) << ok.status().toString();
    EXPECT_TRUE(validateRecipe(r).isOk());
    // disabling the import makes the enabled flag step invalid; disabling both is fine again
    r.steps[0].enabled = false;
    const Status s = validateRecipe(r);
    ASSERT_FALSE(s.isOk());
    EXPECT_NE(s.message().find("depends on disabled step step_1"), std::string::npos) << s.message();
    r.steps[1].enabled = false;
    EXPECT_TRUE(validateRecipe(r).isOk());
    // a step cannot use the output of a later step (order is the execution order)
    Recipe swapped;
    swapped.steps = {r.steps[1], r.steps[0]};
    swapped.steps[0].enabled = swapped.steps[1].enabled = true;
    EXPECT_FALSE(validateRecipe(swapped).isOk());
}

TEST(Recipe, WindowStepTakesTypedParamsAndOneDataset) {
    Recipe r;
    auto imp = appendStep(r, "import.parquet", {}, {"src_a"}, "t");
    ASSERT_TRUE(imp.isOk());
    const QJsonObject ok{{"entity", "turbine"}, {"time", "ts"}, {"signals", QJsonArray{"power_kw"}}, {"length", 6}, {"stride", 6}, {"name", "w"}};
    auto w = appendStep(r, "window.fixed", ok, {imp->output}, "t");
    ASSERT_TRUE(w.isOk()) << w.status().toString();
    // the entity is optional; signals must be an array; length is required
    QJsonObject noEntity = ok;
    noEntity.remove("entity");
    EXPECT_TRUE(appendStep(r, "window.fixed", noEntity, {imp->output}, "t").isOk());
    QJsonObject badSignals = ok;
    badSignals["signals"] = "power_kw";
    EXPECT_FALSE(appendStep(r, "window.fixed", badSignals, {imp->output}, "t").isOk());
    QJsonObject noLength = ok;
    noLength.remove("length");
    EXPECT_FALSE(appendStep(r, "window.fixed", noLength, {imp->output}, "t").isOk());
    // a different length is a different output
    QJsonObject other = ok;
    other["length"] = 12;
    EXPECT_NE(outputIdFor("window.fixed", ok, {imp->output}), outputIdFor("window.fixed", other, {imp->output}));
}

// v1.1 C3: split.assign params round-trip; numbers from a tampered file are refused, not cast.
TEST(Recipe, SplitStepRoundTripsAndRefusesBadNumbers) {
    data::transform::SplitSpec spec;
    spec.method = data::transform::SplitMethod::Group;
    spec.trainPercent = 60, spec.validationPercent = 20, spec.testPercent = 20;
    spec.seed = 7;
    spec.group = "turbine";
    spec.time = "ts";
    const QJsonObject p = splitParams(spec, "s");
    Recipe r;
    auto imp = appendStep(r, "import.parquet", {}, {"src_a"}, "t");
    ASSERT_TRUE(imp.isOk());
    auto st = appendStep(r, "split.assign", p, {imp->output}, "t");
    ASSERT_TRUE(st.isOk()) << st.status().toString();
    auto back = splitSpecFromParams(p);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->method, spec.method);
    EXPECT_EQ(back->trainPercent, 60);
    EXPECT_EQ(back->seed, 7);
    EXPECT_EQ(back->group, "turbine");
    EXPECT_EQ(back->time, "ts");
    EXPECT_TRUE(back->target.empty());
    EXPECT_EQ(back->column, "split");
    for (const auto& [key, value] : std::vector<std::pair<QString, QJsonValue>>{
             {"seed", 1e30}, {"seed", -1}, {"seed", 1.5}, {"train", 1e12}, {"test", 12.5}, {"method", "shuffle"}}) {
        QJsonObject bad = p;
        bad[key] = value;
        EXPECT_FALSE(splitSpecFromParams(bad).isOk()) << key.toStdString();
    }
}

// docs/TEST_PLAN.md S3: ids and outputs from the file must not become paths, and no number may overflow.
TEST(TamperedRecipe, PathsWrongTypesAndHugeNumbersAreRefused) {
    test::TempDir tmp("tampered-recipe");
    Recipe r;
    ASSERT_TRUE(appendStep(r, "import.parquet", {}, {"src_a"}, "t").isOk());
    const fs::path file = tmp / "recipe.json";
    const auto tryStep = [&](const std::function<void(QJsonObject&)>& change) {
        QJsonObject step{{"id", "step_1"}, {"op", "import.parquet"}, {"params", r.steps[0].params},
                         {"inputs", QJsonArray{"src_a"}}, {"output", QString::fromStdString(r.steps[0].output)},
                         {"created", QString::fromStdString(r.steps[0].created)}, {"author", "t"}, {"enabled", true}};
        change(step);
        QFile f(QString::fromStdWString(file.wstring()));
        EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(QJsonObject{{"schema_version", 1}, {"steps", QJsonArray{step}}}).toJson());
        f.close();
        return loadRecipeFile(file);
    };
    ASSERT_TRUE(tryStep([](QJsonObject&) {}).isOk()) << tryStep([](QJsonObject&) {}).status().toString();
    for (const char* bad : {"../../x", "C:/Windows/x", "a/b", "a\\b", "out_..", ""})
        EXPECT_FALSE(tryStep([&](QJsonObject& s) { s["output"] = bad; }).isOk()) << bad;
    for (const char* bad : {"../x", "a/b", "a\\b", "", "step 1", "step_1\n"})
        EXPECT_FALSE(tryStep([&](QJsonObject& s) { s["id"] = bad; }).isOk()) << bad;
    for (const char* key : {"id", "op", "output", "inputs", "params", "enabled"})
        EXPECT_FALSE(tryStep([&](QJsonObject& s) { s[key] = QJsonValue(QJsonArray{QJsonObject{}}); }).isOk()) << key;
    // the next number after a huge one must not overflow
    auto huge = tryStep([](QJsonObject& s) { s["id"] = "step_2147483647"; });
    if (huge) {
        auto next = appendStep(*huge, "import.parquet", {}, {"src_b"}, "t");
        ASSERT_TRUE(next.isOk()) << next.status().toString();
        EXPECT_EQ(next->id.find('-'), std::string::npos) << next->id;
    }
}
