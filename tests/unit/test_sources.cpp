// Phase 1: project source registry (sources.json) and import.csv params <-> CSV import spec.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <cctype>
#include <filesystem>
#include <string>

#include "project/ProjectSession.h"
#include "project/Sources.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;

TEST(Sources, IdsAreStablePerPathAndRecordsDetectChanges) {
    test::TempDir tmp("sources");
    const fs::path f = tmp / "a.csv";
    test::writeText(f, "x,y\n1,2\n");
    EXPECT_EQ(sourceIdFor(f), sourceIdFor(tmp / "." / "a.csv"));
#ifdef _WIN32
    EXPECT_EQ(sourceIdFor(f), sourceIdFor(fs::path(f.string() + "")));
    std::string upper = f.string();
    for (auto& c : upper) c = char(std::toupper(static_cast<unsigned char>(c)));
    EXPECT_EQ(sourceIdFor(f), sourceIdFor(upper));
#endif
    EXPECT_NE(sourceIdFor(f), sourceIdFor(tmp / "b.csv"));
    EXPECT_EQ(sourceIdFor(f).rfind("src_", 0), 0u);
    EXPECT_EQ(sourceIdFor(f).size(), 4u + 32u);

    auto rec = describeSource(f);
    ASSERT_TRUE(rec.isOk()) << rec.status().toString();
    EXPECT_EQ(rec->bytes, 8u);
    // SHA-256("x,y\n1,2\n")
    EXPECT_EQ(rec->sha256.size(), 64u);
    EXPECT_EQ(checkSource(*rec), SourceState::Unchanged);
    EXPECT_TRUE(*sourceIsByteIdentical(*rec));

    test::writeText(f, "x,y\n1,3\n");  // same size, other content
    EXPECT_FALSE(*sourceIsByteIdentical(*rec));
    test::writeText(f, "x,y\n1,2\n3,4\n");
    EXPECT_EQ(checkSource(*rec), SourceState::Changed);
    fs::remove(f);
    EXPECT_EQ(checkSource(*rec), SourceState::Missing);
    EXPECT_EQ(describeSource(f).status().code(), ErrorCode::NotFound);
}

TEST(Sources, RegistryIsSavedWithTheProjectAndReloaded) {
    test::TempDir tmp("sources-proj");
    const fs::path dir = tmp / "p.edaproj";
    test::writeText(tmp / "a.csv", "x\n1\n");
    auto s = ProjectSession::create(dir, "p", "0.1.0");
    ASSERT_TRUE(s.isOk());
    EXPECT_TRUE((*s)->sources().empty());
    auto rec = describeSource(tmp / "a.csv");
    ASSERT_TRUE(rec.isOk());
    ASSERT_TRUE((*s)->registerSource(*rec).isOk());
    ASSERT_TRUE((*s)->registerSource(*rec).isOk());  // same id: replaced, not duplicated
    EXPECT_EQ((*s)->sources().size(), 1u);
    auto again = ProjectSession::open(dir, "0.1.0");
    ASSERT_TRUE(again.isOk()) << again.status().toString();
    ASSERT_EQ((*again)->sources().size(), 1u);
    const SourceRecord* r = (*again)->source(rec->id);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->path, rec->path);
    EXPECT_EQ(r->sha256, rec->sha256);
    EXPECT_EQ(r->bytes, rec->bytes);
    EXPECT_EQ((*again)->source("src_nope"), nullptr);
}

TEST(Sources, CsvSpecRoundTripsThroughRecipeParams) {
    data::CsvImportSpec spec;
    spec.dialect.delimiter = ';';
    spec.dialect.decimal = ',';
    spec.dialect.thousands = '.';
    spec.dialect.skipLines = 9;
    spec.dialect.header = true;
    spec.dialect.encoding = "latin-1";
    spec.dialect.nullTokens = {"NaN", "-"};
    spec.columns = {{"Date and time", data::ColumnKind::Timestamp, "%Y-%m-%d %H:%M:%S"},
                    {"Power (kW)", data::ColumnKind::Double, ""},
                    {"Stop", data::ColumnKind::Duration, ""}};
    spec.columns[1].fillDown = true;  // v0.1.1: fill-down is part of the recorded import
    const QJsonObject p = csvImportParams(spec);

    // the params pass the recipe registry (import.csv) and give a content-addressed step
    Recipe recipe;
    auto step = appendStep(recipe, "import.csv", p, {"src_0123"}, "tester");
    ASSERT_TRUE(step.isOk()) << step.status().toString();

    auto back = csvImportSpecFromParams(step->params);
    ASSERT_TRUE(back.isOk()) << back.status().toString();
    EXPECT_EQ(back->dialect.delimiter, ';');
    EXPECT_EQ(back->dialect.decimal, ',');
    EXPECT_EQ(back->dialect.thousands, '.');
    EXPECT_EQ(back->dialect.skipLines, 9);
    EXPECT_EQ(back->dialect.encoding, "latin-1");
    EXPECT_EQ(back->dialect.nullTokens, spec.dialect.nullTokens);
    ASSERT_EQ(back->columns.size(), 3u);
    EXPECT_EQ(back->columns[0].name, "Date and time");
    EXPECT_EQ(back->columns[0].kind, data::ColumnKind::Timestamp);
    EXPECT_EQ(back->columns[0].format, "%Y-%m-%d %H:%M:%S");
    EXPECT_EQ(back->columns[2].kind, data::ColumnKind::Duration);
    EXPECT_FALSE(back->columns[0].fillDown);
    EXPECT_TRUE(back->columns[1].fillDown);

    // invalid params are refused, not guessed
    QJsonObject bad = p;
    bad["delimiter"] = ";;";
    EXPECT_FALSE(csvImportSpecFromParams(bad).isOk());
    bad = p;
    bad["encoding"] = "utf-32";
    EXPECT_FALSE(csvImportSpecFromParams(bad).isOk());
    bad = p;
    bad["columns"] = QJsonArray{QJsonObject{{"name", "t"}, {"type", "timestamp"}}};  // no format
    EXPECT_FALSE(csvImportSpecFromParams(bad).isOk());
    bad["columns"] = QJsonArray{QJsonObject{{"name", "t"}, {"type", "complex"}}};
    EXPECT_FALSE(csvImportSpecFromParams(bad).isOk());
}

// docs/TEST_PLAN.md S3
TEST(TamperedSources, PathsOutsideTheProjectAndBadNumbersAreRefused) {
    test::TempDir tmp("tampered-sources");
    const fs::path dir = tmp / "p.edaproj";
    fs::create_directories(dir / "data");
    const auto tryOne = [&](const QJsonObject& change) {
        QJsonObject s{{"id", "src_1"}, {"path", "data/a.csv"}, {"bytes", 8.0}, {"modified", "2026-01-01T00:00:00Z"}, {"sha256", QString(64, QLatin1Char('a'))}};
        for (auto it = change.begin(); it != change.end(); ++it) s.insert(it.key(), it.value());
        QFile f(QString::fromStdWString((dir / kSourcesFile).wstring()));
        EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(QJsonObject{{"schema_version", 1}, {"sources", QJsonArray{s}}}).toJson());
        f.close();
        return loadSources(dir);
    };
    auto good = tryOne({});
    ASSERT_TRUE(good.isOk()) << good.status().toString();
    EXPECT_EQ((*good)[0].path, (dir / "data" / "a.csv").lexically_normal());
    EXPECT_TRUE(tryOne({{"path", "data/../data/a.csv"}}).isOk());
    EXPECT_TRUE(tryOne({{"path", "D:/data/a.csv"}}).isOk()) << "a full path to the user's own data is normal";
    for (const char* bad : {"../secret.csv", "data/../../secret.csv", "..\\secret.csv", "data\\..\\..\\x.csv", "/Windows/win.ini", "C:secret.csv", "",
                            "\\\\.\\PhysicalDrive0", "//./pipe/x", "\\\\?\\C:\\x.csv", "data/a.csv:stream", "data/NUL"})
        EXPECT_FALSE(tryOne({{"path", bad}}).isOk()) << bad;
    for (const QJsonValue& v : {QJsonValue(-1.0), QJsonValue(1e300), QJsonValue(0.5), QJsonValue("8"), QJsonValue(QJsonArray{})})
        EXPECT_FALSE(tryOne({{"bytes", v}}).isOk()) << QJsonDocument(QJsonObject{{"v", v}}).toJson().toStdString();
    for (const char* key : {"id", "path", "modified", "sha256"}) EXPECT_FALSE(tryOne({{key, QJsonArray{1}}}).isOk()) << key;
    test::writeText(dir / kSourcesFile, "{\"schema_version\": 1, \"sources\": {}}");
    EXPECT_FALSE(loadSources(dir).isOk());
    test::writeText(dir / kSourcesFile, "{\"schema_version\": 1, \"sources\": [5]}");
    EXPECT_FALSE(loadSources(dir).isOk());
}

TEST(Sources, OtherServersAreNamedButNotTheOneOfTheProject) {
    const auto at = [](const char* p) {
        SourceRecord r;
        r.path = p;
        return r;
    };
    using Names = std::vector<std::string>;
    EXPECT_EQ(networkSources("C:/p.edaproj", {at("C:/a.csv"), at("D:\\b.csv")}), Names{});
    EXPECT_EQ(networkSources("C:/p.edaproj", {at("\\\\Evil\\share\\a.csv"), at("//evil/other/b.csv"), at("//10.0.0.1/x/c.csv")}), (Names{"evil", "10.0.0.1"}));
    EXPECT_EQ(networkSources("\\\\files\\team\\p.edaproj", {at("\\\\FILES\\team\\a.csv"), at("C:/b.csv")}), Names{});
    EXPECT_EQ(networkSources("\\\\files\\team\\p.edaproj", {at("\\\\other\\x\\a.csv")}), Names{"other"});
}
