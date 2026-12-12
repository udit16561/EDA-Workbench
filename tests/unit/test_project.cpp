// Phase 1: the .edaproj folder format and project.json schema (src/project/ProjectFormat).
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <filesystem>
#include <set>
#include <string>

#include "project/ProjectFormat.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;

namespace {

QJsonObject readObj(const fs::path& p) {
    QFile f(QString::fromStdU16String(p.u16string()));
    EXPECT_TRUE(f.open(QIODevice::ReadOnly)) << p.string();
    return QJsonDocument::fromJson(f.readAll()).object();
}

void writeObj(const fs::path& p, const QJsonObject& o) { test::writeText(p, QJsonDocument(o).toJson().toStdString()); }

}  // namespace

TEST(ProjectFormat, CreateMakesTheDocumentedLayoutAndOpenReadsItBack) {
    test::TempDir tmp("proj");
    const fs::path dir = tmp / "Kelmarsh.edaproj";
    auto made = createProject(dir, "Kelmarsh 2020", "0.1.0");
    ASSERT_TRUE(made.isOk()) << made.status().toString();
    EXPECT_TRUE(fs::is_regular_file(dir / "project.json"));
    EXPECT_TRUE(fs::is_regular_file(dir / "recipe.json"));
    for (const char* sub : kSubfolders) EXPECT_TRUE(fs::is_directory(dir / sub)) << sub;
    EXPECT_TRUE(looksLikeProject(dir));

    const QJsonObject recipe = readObj(dir / "recipe.json");
    EXPECT_EQ(recipe.value("schema_version").toInt(), kSchemaVersion);
    EXPECT_TRUE(recipe.value("steps").isArray());
    EXPECT_EQ(recipe.value("steps").toArray().size(), 0);

    auto opened = openProject(dir);
    ASSERT_TRUE(opened.isOk()) << opened.status().toString();
    EXPECT_EQ(opened->schemaVersion, kSchemaVersion);
    EXPECT_EQ(opened->name, "Kelmarsh 2020");
    EXPECT_EQ(opened->appVersion, "0.1.0");
    EXPECT_EQ(opened->created, made->created);
    EXPECT_FALSE(opened->created.empty());
    EXPECT_EQ(opened->created.back(), 'Z');  // UTC
    // no temp files left behind by the atomic writes
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.is_regular_file()) EXPECT_TRUE(e.path().extension() == ".json") << e.path().string();
    }
}

TEST(ProjectFormat, CreateRefusesAWrongExtensionAnEmptyNameAndANonEmptyFolder) {
    test::TempDir tmp("proj-refuse");
    EXPECT_EQ(createProject(tmp / "plain-folder", "x", "0.1.0").status().code(), ErrorCode::InvalidArgument);
    EXPECT_FALSE(fs::exists(tmp / "plain-folder"));
    EXPECT_EQ(createProject(tmp / "a.edaproj", "", "0.1.0").status().code(), ErrorCode::InvalidArgument);
    EXPECT_FALSE(fs::exists(tmp / "a.edaproj"));

    const fs::path busy = tmp / "busy.edaproj";
    fs::create_directories(busy);
    test::writeText(busy / "notes.txt", "user file");
    EXPECT_EQ(createProject(busy, "x", "0.1.0").status().code(), ErrorCode::InvalidArgument);
    EXPECT_EQ(test::readBinary(busy / "notes.txt"), "user file");  // untouched
    EXPECT_FALSE(fs::exists(busy / "project.json"));

    const fs::path empty = tmp / "Empty.EDAPROJ";  // extension check ignores case; empty folder is fine
    fs::create_directories(empty);
    EXPECT_TRUE(createProject(empty, "x", "0.1.0").isOk());
}

TEST(ProjectFormat, OpenRefusesANewerSchemaVersionWithAClearMessage) {
    test::TempDir tmp("proj-newer");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    QJsonObject o = readObj(dir / "project.json");
    o.insert("schema_version", kSchemaVersion + 1);
    writeObj(dir / "project.json", o);
    auto r = openProject(dir);
    ASSERT_FALSE(r.isOk());
    EXPECT_EQ(r.status().code(), ErrorCode::InvalidArgument);
    EXPECT_NE(r.status().message().find("newer version"), std::string::npos) << r.status().message();
}

TEST(ProjectFormat, OpenRejectsMalformedOrIncompleteFiles) {
    test::TempDir tmp("proj-bad");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    const QJsonObject good = readObj(dir / "project.json");
    const QJsonObject goodRecipe = readObj(dir / "recipe.json");

    auto expectBad = [&](const char* what) {
        auto r = openProject(dir);
        EXPECT_FALSE(r.isOk()) << what;
        writeObj(dir / "project.json", good);
        writeObj(dir / "recipe.json", goodRecipe);
    };
    test::writeText(dir / "project.json", "{ not json");
    expectBad("invalid JSON");
    QJsonObject o = good;
    o.remove("name");
    writeObj(dir / "project.json", o);
    expectBad("missing name");
    o = good;
    o.insert("schema_version", "1");
    writeObj(dir / "project.json", o);
    expectBad("schema_version as a string");
    o = good;
    o.insert("schema_version", 1.5);
    writeObj(dir / "project.json", o);
    expectBad("fractional schema_version");
    o = good;
    o.insert("created", "yesterday");
    writeObj(dir / "project.json", o);
    expectBad("created not ISO-8601");
    o = good;
    o.insert("settings", QJsonObject{{"theme", 3}});
    writeObj(dir / "project.json", o);
    expectBad("non-string setting");
    fs::remove(dir / "recipe.json");
    expectBad("recipe.json missing");
    QJsonObject rc = goodRecipe;
    rc.insert("steps", QJsonObject{});
    writeObj(dir / "recipe.json", rc);
    expectBad("steps not an array");

    EXPECT_TRUE(openProject(dir).isOk());  // the restored files are fine again
    EXPECT_EQ(openProject(tmp / "missing.edaproj").status().code(), ErrorCode::NotFound);
}

TEST(ProjectFormat, SaveKeepsUnknownKeysAndUpdatesModified) {
    test::TempDir tmp("proj-save");
    const fs::path dir = tmp / "p.edaproj";
    auto made = createProject(dir, "p", "0.1.0");
    ASSERT_TRUE(made.isOk());
    QJsonObject o = readObj(dir / "project.json");
    o.insert("future_key", QJsonObject{{"x", 1}});
    o.insert("modified", "2020-01-01T00:00:00Z");
    writeObj(dir / "project.json", o);

    auto info = openProject(dir);
    ASSERT_TRUE(info.isOk()) << info.status().toString();
    info->settings["timezone"] = "UTC";
    info->name = "renamed";
    ASSERT_TRUE(saveProjectInfo(dir, *info).isOk());
    EXPECT_NE(info->modified, "2020-01-01T00:00:00Z");

    const QJsonObject after = readObj(dir / "project.json");
    EXPECT_EQ(after.value("future_key").toObject().value("x").toInt(), 1);
    EXPECT_EQ(after.value("created").toString().toStdString(), made->created);
    auto again = openProject(dir);
    ASSERT_TRUE(again.isOk());
    EXPECT_EQ(again->name, "renamed");
    EXPECT_EQ(again->settings.at("timezone"), "UTC");

    test::writeText(dir / "project.json", "{ broken");
    EXPECT_FALSE(saveProjectInfo(dir, *again).isOk());  // never overwrite a file we cannot read
    EXPECT_EQ(test::readBinary(dir / "project.json"), "{ broken");
}

TEST(ProjectFormat, NonAsciiNameAndPathRoundTrip) {
    test::TempDir tmp("proj-utf8");
    const fs::path dir = tmp.path() / fs::path(u8"Windpark Prüfung ñ 風.edaproj");
    const std::string name = reinterpret_cast<const char*>(u8"Prüfung – 風力");
    ASSERT_TRUE(createProject(dir, name, "0.1.0").isOk());
    auto r = openProject(dir);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->name, name);
}

TEST(ProjectFormat, SchemaFileMatchesWhatTheCodeWrites) {
    const fs::path schema = fs::path(EDA_SCHEMAS_DIR_DEFAULT) / "project.schema.json";
    const QJsonObject s = readObj(schema);
    ASSERT_FALSE(s.isEmpty()) << schema.string();
    EXPECT_EQ(s.value("properties").toObject().value("schema_version").toObject().value("const").toInt(),
              kSchemaVersion);

    test::TempDir tmp("proj-schema");
    ASSERT_TRUE(createProject(tmp / "p.edaproj", "p", "0.1.0").isOk());
    const QJsonObject written = readObj(tmp / "p.edaproj" / "project.json");
    std::set<QString> keys, required, props;
    for (const QString& k : written.keys()) keys.insert(k);
    for (const auto& v : s.value("required").toArray()) required.insert(v.toString());
    for (const QString& k : s.value("properties").toObject().keys()) props.insert(k);
    EXPECT_EQ(keys, required);  // every key written is required, and every required key is written
    EXPECT_EQ(keys, props);
}

// ---- projects that someone changed by hand or on purpose (docs/TEST_PLAN.md S3)

TEST(TamperedProject, HugeAndDeepFilesAreRefused) {
    test::TempDir tmp("tampered-files");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    const std::string good = test::readBinary(dir / "project.json");
    const auto tryText = [&](const std::string& text) {
        test::writeText(dir / "project.json", text);
        auto r = openProject(dir);
        return r ? std::string() : r.status().message();
    };
    EXPECT_NE(tryText("{\"a\": " + std::string(200000, '[') + std::string(200000, ']') + "}"), "");
    EXPECT_NE(tryText("{\"a\":" + std::string(5000, '[')), "");
    EXPECT_NE(tryText(std::string(1, '\0') + good), "");
    // Over 64 MB: refused before it is read (a project file is a few KB).
    EXPECT_NE(tryText(good + std::string(65u << 20, ' ')).find("too large"), std::string::npos);
    EXPECT_EQ(tryText(good), "");
}

TEST(TamperedProject, NumbersOutOfRangeAndWrongTypesAreRefused) {
    test::TempDir tmp("tampered-types");
    const fs::path dir = tmp / "p.edaproj";
    ASSERT_TRUE(createProject(dir, "p", "0.1.0").isOk());
    const QJsonObject good = readObj(dir / "project.json"), recipe = readObj(dir / "recipe.json");
    for (const QJsonValue& v : {QJsonValue(1e300), QJsonValue(-1e300), QJsonValue(4294967297.0), QJsonValue(true), QJsonValue(QJsonArray{1}),
                                QJsonValue(QJsonObject{}), QJsonValue()}) {
        QJsonObject o = good;
        o.insert("schema_version", v);
        writeObj(dir / "project.json", o);
        EXPECT_FALSE(openProject(dir).isOk()) << QJsonDocument(QJsonObject{{"v", v}}).toJson().toStdString();
        writeObj(dir / "project.json", good);
        QJsonObject r = recipe;
        r.insert("schema_version", v);
        writeObj(dir / "recipe.json", r);
        EXPECT_FALSE(openProject(dir).isOk());
        writeObj(dir / "recipe.json", recipe);
    }
    for (const char* key : {"name", "created", "modified", "app_version"}) {
        QJsonObject o = good;
        o.insert(key, QJsonObject{{"x", 1}});
        writeObj(dir / "project.json", o);
        EXPECT_FALSE(openProject(dir).isOk()) << key;
    }
    writeObj(dir / "project.json", good);
    EXPECT_TRUE(openProject(dir).isOk());
}
