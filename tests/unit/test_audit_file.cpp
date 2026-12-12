// AI week part 2: audit.json (schemas/audit.schema.json) round trip, dismissals and strict reading.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include "project/AuditFile.h"
#include "support/TestUtil.h"

using namespace eda;
namespace audit = eda::analytics::audit;

namespace {

audit::Result sample() {
    audit::Result r;
    r.dataset = "orders";
    r.rows = 1000;
    r.columns = 5;
    r.categoriesRun = {"structure", "completeness"};
    r.notApplicable = {"completeness/missing_by_period: no timestamp role"};
    audit::Finding f;
    f.id = "completeness/placeholders/city";
    f.category = "completeness";
    f.check = "placeholders";
    f.severity = "warning";
    f.columns = {"city"};
    f.title = "Placeholder texts in city stand for missing values";
    f.evidence.numbers = {{"rows", 30}};
    f.evidence.text = "30 values look like a value but mean \"missing\"";
    f.evidence.rowsUsed = 1000;
    f.evidence.rowsTotal = 1000;
    f.evidence.method = "list of placeholders";
    f.action.op = "clean.column";
    f.action.params = {{"action", "sentinel"}, {"column", "city"}, {"values", "N/A"}};
    f.confidence = 1;
    f.affectedShare = 0.03;
    f.score = audit::rankScore(f);
    f.predicateTemplate = "lower(trim(\"city\")) IN ('n/a')";
    r.findings = {f};
    r.healthScore = audit::healthScore(r.findings);
    return r;
}

}  // namespace

TEST(AuditFile, RoundTripKeepsEveryFieldAndDismissalsSurviveANewAudit) {
    test::TempDir dir("auditfile");
    const auto r = sample();
    ASSERT_TRUE(project::writeAudit(dir.path(), r, "out_3", "1.5-dev").isOk());
    auto back = project::readAudit(dir.path(), "out_3");
    ASSERT_TRUE(back.isOk()) << back.status().message();
    ASSERT_EQ(back->result.findings.size(), 1u);
    const audit::Finding f = back->result.findings[0];  // a copy: `back` is read again below
    EXPECT_EQ(f.id, r.findings[0].id);
    EXPECT_EQ(f.action.params.at("values"), "N/A");
    EXPECT_EQ(f.evidence.numbers[0].value, 30);
    EXPECT_EQ(f.predicateTemplate, r.findings[0].predicateTemplate);
    EXPECT_EQ(back->result.healthScore, r.healthScore);
    EXPECT_EQ(back->result.notApplicable, r.notApplicable);
    EXPECT_EQ(project::readAudit(dir.path(), "out_9").status().code(), ErrorCode::NotFound);

    ASSERT_TRUE(project::setDismissed(dir.path(), "out_3", f.id, true).isOk());
    ASSERT_TRUE(project::writeAudit(dir.path(), r, "out_3", "1.5-dev").isOk());  // a new audit of the same version
    back = project::readAudit(dir.path(), "out_3");
    ASSERT_TRUE(back.isOk());
    EXPECT_EQ(back->dismissed.count(f.id), 1u) << "remembered";
    ASSERT_TRUE(project::setDismissed(dir.path(), "out_3", f.id, false).isOk());
    EXPECT_TRUE(project::readAudit(dir.path(), "out_3")->dismissed.empty());
}

TEST(AuditFile, TamperedFilesAreRefusedAndNotOverwritten) {
    test::TempDir dir("auditfile-bad");
    ASSERT_TRUE(project::writeAudit(dir.path(), sample(), "out_1", "1.5-dev").isOk());
    const auto file = dir.path() / project::kAuditFile;
    QFile f(QString::fromStdWString(file.wstring()));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    for (const auto& [key, value] : std::vector<std::pair<QString, QJsonValue>>{
             {"severity", "fatal"}, {"category", "astrology"}, {"affected_share", 7.0}, {"columns", "city"}, {"title", 3}}) {
        QJsonObject t = o;
        QJsonArray audits = t["audits"].toArray();
        QJsonObject e = audits[0].toObject();
        QJsonArray findings = e["findings"].toArray();
        QJsonObject fi = findings[0].toObject();
        fi[key] = value;
        findings[0] = fi;
        e["findings"] = findings;
        audits[0] = e;
        t["audits"] = audits;
        const QByteArray bytes = QJsonDocument(t).toJson();
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(bytes);
        f.close();
        EXPECT_FALSE(project::readAudit(dir.path(), "out_1").isOk()) << key.toStdString();
        EXPECT_FALSE(project::writeAudit(dir.path(), sample(), "out_2", "1.5-dev").isOk()) << key.toStdString();
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        EXPECT_EQ(f.readAll(), bytes) << "not overwritten: " << key.toStdString();
        f.close();
    }
}
