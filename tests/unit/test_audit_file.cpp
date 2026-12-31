// AI week part 2: audit.json (schemas/audit.schema.json) round trip, dismissals and strict reading.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/CancellationToken.h"
#include "project/AuditFile.h"
#include "support/TestUtil.h"

using namespace eda;
namespace audit = eda::analytics::audit;
namespace fs = std::filesystem;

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

// v1.5 Z1b: the audit data of the checkpoint tests (the same in a child process) and a comparison that ignores
// the run time and the last bits of parallel sums (numbers equal to a relative 1e-9).
namespace {
const char* kAuditTableSql =
    "CREATE TABLE t AS SELECT range AS id, 'M' || (range % 4) AS machine, TIMESTAMP '2024-01-01' + INTERVAL (range / 4) MINUTE AS ts, "
    "CASE WHEN range % 9 = 0 THEN NULL ELSE (range % 97) * 1.5 END AS pressure, CASE WHEN range % 13 = 0 THEN 'N/A' ELSE 'ok' END AS note, "
    "CASE WHEN range % 50 = 0 THEN -9999 ELSE range % 31 END AS level FROM range(4000)";

data::DatasetInfo auditInfo() {
    data::DatasetInfo info;
    info.name = "t";
    info.relation = "t";
    info.rowCount = 4000;
    info.columns = {{"id", "BIGINT"}, {"machine", "VARCHAR"}, {"ts", "TIMESTAMP"}, {"pressure", "DOUBLE"}, {"note", "VARCHAR"}, {"level", "BIGINT"}};
    return info;
}

audit::Options auditOptions() {
    audit::Options o;
    o.nowEpochSeconds = 1767225600;
    return o;
}

QJsonValue normalised(const audit::Result& r) {
    QJsonObject j = project::auditJson(r, "v1", "time", "app");
    j.remove("ms");
    return j;
}

// "" when equal, else the path of the first difference and the two values.
std::string jsonDifference(const QJsonValue& a, const QJsonValue& b, const std::string& path = "") {
    const auto show = [](const QJsonValue& v) { return QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact).toStdString(); };
    if (a.isDouble() && b.isDouble()) {
        const double x = a.toDouble(), y = b.toDouble();
        return std::abs(x - y) <= 1e-9 * std::max({1e-300, std::abs(x), std::abs(y)}) ? "" : path + ": " + show(a) + " vs " + show(b);
    }
    if (a.type() != b.type()) return path + ": " + show(a) + " vs " + show(b);
    if (a.isArray()) {
        const QJsonArray x = a.toArray(), y = b.toArray();
        if (x.size() != y.size()) return path + ": " + std::to_string(x.size()) + " vs " + std::to_string(y.size()) + " items";
        for (qsizetype i = 0; i < x.size(); ++i)
            if (auto d = jsonDifference(x[i], y[i], path + "[" + std::to_string(i) + "]"); !d.empty()) return d;
        return "";
    }
    if (a.isObject()) {
        const QJsonObject x = a.toObject(), y = b.toObject();
        if (x.keys() != y.keys()) return path + ": other keys";
        for (auto it = x.begin(); it != x.end(); ++it)
            if (auto d = jsonDifference(it.value(), y.value(it.key()), path + "." + it.key().toStdString()); !d.empty()) return d;
        return "";
    }
    return a == b ? "" : path + ": " + show(a) + " vs " + show(b);
}
}  // namespace

// v1.5 Z1b: an audit stopped after a few steps (the app closed, the PC slept) and resumed from nothing but the
// checkpoint file gives the same saved result as an audit run straight through.
TEST(AuditFile, ResumedAuditFromTheCheckpointFileEqualsAnUninterruptedOne) {
    test::TempDir dir("audit-resume");
    auto db = test::openMemoryDb();
    ASSERT_TRUE(data::executeStatement(db.conn, kAuditTableSql).isOk());
    const data::DatasetInfo info = auditInfo();
    const audit::Options o = auditOptions();
    auto full = audit::run(db.conn, info, o);
    ASSERT_TRUE(full.isOk()) << full.status().message();
    ASSERT_GT(full->stepsTotal, 10);
    ASSERT_GT(full->findings.size(), 3u);

    // run again, writing a checkpoint after every step, and stop after 5 steps
    CancellationToken stop;
    data::ExecuteOptions ex;
    ex.token = &stop;
    audit::Options c = o;
    c.onCheckpoint = [&](int done, const audit::Result& partial) {
        ASSERT_TRUE(project::writeAuditCheckpoint(dir.path(), partial, "v1").isOk());
        if (done == 5) stop.requestCancel();
    };
    auto cut = audit::run(db.conn, info, c, ex);
    ASSERT_TRUE(cut.isOk());
    EXPECT_FALSE(cut->complete);

    // a new start: only the file is left
    EXPECT_EQ(project::readAuditCheckpoint(dir.path(), "another version").status().code(), ErrorCode::NotFound);
    auto saved = project::readAuditCheckpoint(dir.path(), "v1");
    ASSERT_TRUE(saved.isOk()) << saved.status().message();
    EXPECT_EQ(saved->stepsDone, 5);
    EXPECT_EQ(saved->stepsTotal, full->stepsTotal);
    audit::Options r = o;
    r.resumeFrom = &saved->partial;
    r.resumeStepsDone = saved->stepsDone;
    int firstRun = 0;
    r.onCheckpoint = [&](int done, const audit::Result&) {
        if (!firstRun) firstRun = done;
    };
    auto resumed = audit::run(db.conn, info, r);
    ASSERT_TRUE(resumed.isOk()) << resumed.status().message();
    EXPECT_EQ(firstRun, 6) << "the five finished steps were not run again";
    EXPECT_TRUE(resumed->complete);
    EXPECT_EQ(jsonDifference(normalised(*resumed), normalised(*full)), "");
    project::removeAuditCheckpoint(dir.path());
    EXPECT_EQ(project::readAuditCheckpoint(dir.path(), "v1").status().code(), ErrorCode::NotFound);
}

// The child of the next test: an audit that writes a checkpoint after each step and is slowed down, so the
// parent can kill it part-way. Run only by that test (EDA_TEST_AUDIT_DIR names the folder).
TEST(AuditFile, DISABLED_AuditChildWritesCheckpoints) {
    wchar_t dir[32768]{};
    ASSERT_GT(GetEnvironmentVariableW(L"EDA_TEST_AUDIT_DIR", dir, 32768), 0u);
    auto db = test::openMemoryDb();
    ASSERT_TRUE(data::executeStatement(db.conn, kAuditTableSql).isOk());
    audit::Options o = auditOptions();
    o.onCheckpoint = [&](int, const audit::Result& partial) {
        (void)project::writeAuditCheckpoint(dir, partial, "v1");  // as the app: a lost checkpoint only means more work
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
    };
    (void)audit::run(db.conn, auditInfo(), o);
}

// v1.5 Z1b: the process running the audit is killed (TerminateProcess: no clean-up runs); a new process resumes
// from the checkpoint file alone and gets the same result as an uninterrupted audit.
TEST(AuditFile, ResumedAfterTheProcessWasKilledEqualsAnUninterruptedOne) {
    test::TempDir dir("audit-kill");
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, 32768);
    SetEnvironmentVariableW(L"EDA_TEST_AUDIT_DIR", dir.path().c_str());
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --gtest_also_run_disabled_tests --gtest_filter=AuditFile.DISABLED_AuditChildWritesCheckpoints";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    ASSERT_TRUE(CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    // kill it once three steps are saved (polling the file's existence, then reading it: a read that makes one
    // of the child's saves fail only costs that checkpoint)
    int seen = 0;
    const bool reached = test::waitUntil([&] {
        if (!fs::exists(dir.path() / project::kAuditCheckpointFile)) return false;
        auto cp = project::readAuditCheckpoint(dir.path(), "v1");
        if (cp.isOk()) seen = cp->stepsDone;
        return seen >= 3;
    }, std::chrono::seconds(60));
    TerminateProcess(pi.hProcess, 9);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ASSERT_TRUE(reached) << "the child saved " << seen << " steps";

    auto saved = project::readAuditCheckpoint(dir.path(), "v1");
    ASSERT_TRUE(saved.isOk()) << saved.status().message();
    ASSERT_GE(saved->stepsDone, 3);
    ASSERT_LT(saved->stepsDone, saved->stepsTotal) << "killed before the end";
    auto db = test::openMemoryDb();
    ASSERT_TRUE(data::executeStatement(db.conn, kAuditTableSql).isOk());
    audit::Options r = auditOptions();
    r.resumeFrom = &saved->partial;
    r.resumeStepsDone = saved->stepsDone;
    auto resumed = audit::run(db.conn, auditInfo(), r);
    auto full = audit::run(db.conn, auditInfo(), auditOptions());
    ASSERT_TRUE(resumed.isOk() && full.isOk());
    EXPECT_TRUE(resumed->complete);
    EXPECT_EQ(jsonDifference(normalised(*resumed), normalised(*full)), "");
}
