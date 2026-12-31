#include "project/AuditFile.h"

#include <QJsonArray>
#include <QString>

#include <algorithm>
#include <cmath>

#include "project/JsonIo.h"

namespace eda::project {

namespace audit = analytics::audit;
using detail::nowUtc;
using detail::readJsonObject;
using detail::writeJsonAtomic;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QJsonValue& v) { return v.toString().toStdString(); }

Status bad(const std::string& what) { return {ErrorCode::InvalidArgument, std::string(kAuditFile) + ": " + what}; }

QJsonObject findingJson(const audit::Finding& f) {
    QJsonArray cols;
    for (const auto& c : f.columns) cols.append(qs(c));
    QJsonArray nums;
    for (const auto& n : f.evidence.numbers) nums.append(QJsonObject{{"name", qs(n.name)}, {"value", std::isfinite(n.value) ? QJsonValue(n.value) : QJsonValue()}});
    QJsonObject params;
    for (const auto& [k, v] : f.action.params) params.insert(qs(k), qs(v));
    return QJsonObject{{"id", qs(f.id)},
                       {"category", qs(f.category)},
                       {"check", qs(f.check)},
                       {"severity", qs(f.severity)},
                       {"columns", cols},
                       {"title", qs(f.title)},
                       {"evidence", QJsonObject{{"numbers", nums},
                                                {"text", qs(f.evidence.text)},
                                                {"rows_used", double(f.evidence.rowsUsed)},
                                                {"rows_total", double(f.evidence.rowsTotal)},
                                                {"sampled", f.evidence.sampled},
                                                {"seed", double(f.evidence.seed)},
                                                {"method", qs(f.evidence.method)}}},
                       {"action", QJsonObject{{"op", qs(f.action.op)}, {"params", params}}},
                       {"confidence", f.confidence},
                       {"affected_share", f.affectedShare},
                       {"relevance", f.relevance},
                       {"score", f.score},
                       {"predicate_template", qs(f.predicateTemplate)}};
}

Result<audit::Finding> findingFrom(const QJsonObject& o) {
    audit::Finding f;
    for (const char* k : {"id", "category", "check", "severity", "title", "predicate_template"})
        if (!o.value(k).isString()) return bad(std::string("finding without a text ") + k);
    f.id = ss(o["id"]);
    f.category = ss(o["category"]);
    f.check = ss(o["check"]);
    f.severity = ss(o["severity"]);
    f.title = ss(o["title"]);
    f.predicateTemplate = ss(o["predicate_template"]);
    const auto& cats = audit::categories();
    if (std::find(cats.begin(), cats.end(), f.category) == cats.end()) return bad("unknown category " + f.category);
    if (f.severity != "critical" && f.severity != "warning" && f.severity != "info") return bad("unknown severity " + f.severity);
    if (!o["columns"].isArray()) return bad("columns is not a list");
    for (const auto& c : o["columns"].toArray()) {
        if (!c.isString()) return bad("a column is not a text");
        f.columns.push_back(ss(c));
    }
    const QJsonObject e = o["evidence"].toObject();
    if (!e["numbers"].isArray() || !e["text"].isString() || !e["method"].isString() || !e["sampled"].isBool()) return bad("evidence is incomplete");
    for (const auto& n : e["numbers"].toArray()) {
        const QJsonObject no = n.toObject();
        if (!no["name"].isString()) return bad("a number without a name");
        f.evidence.numbers.push_back({ss(no["name"]), no["value"].isDouble() ? no["value"].toDouble() : std::nan("")});
    }
    f.evidence.text = ss(e["text"]);
    f.evidence.method = ss(e["method"]);
    f.evidence.sampled = e["sampled"].toBool();
    f.evidence.rowsUsed = std::uint64_t(std::max(0.0, e["rows_used"].toDouble()));
    f.evidence.rowsTotal = std::uint64_t(std::max(0.0, e["rows_total"].toDouble()));
    f.evidence.seed = std::uint64_t(std::max(0.0, e["seed"].toDouble()));
    const QJsonObject a = o["action"].toObject();
    if (!a["op"].isString() || !a["params"].isObject()) return bad("action is incomplete");
    f.action.op = ss(a["op"]);
    const QJsonObject p = a["params"].toObject();
    for (auto it = p.begin(); it != p.end(); ++it) {
        if (!it.value().isString()) return bad("an action parameter is not a text");
        f.action.params[it.key().toStdString()] = ss(it.value());
    }
    for (const char* k : {"confidence", "affected_share", "relevance", "score"})
        if (!o.value(k).isDouble()) return bad(std::string("finding without a number ") + k);
    f.confidence = o["confidence"].toDouble();
    f.affectedShare = o["affected_share"].toDouble();
    f.relevance = o["relevance"].toDouble();
    f.score = o["score"].toDouble();
    if (f.confidence < 0 || f.confidence > 1 || f.affectedShare < 0 || f.affectedShare > 1) return bad("a share outside 0..1");
    return f;
}

Result<QJsonObject> readFile(const std::filesystem::path& dir) {
    const auto file = dir / kAuditFile;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return QJsonObject{{"schema_version", audit::kSchemaVersion}, {"audits", QJsonArray{}}};
    EDA_ASSIGN_OR_RETURN(QJsonObject o, readJsonObject(file));
    if (o["schema_version"].toInt(-1) != audit::kSchemaVersion || !o["audits"].isArray()) return bad("unknown schema version or no audits list");
    return o;
}

Result<audit::Result> entryFrom(const QJsonObject& e);

// Every entry is checked before the file is used, so a damaged file is never rewritten.
Result<QJsonObject> readChecked(const std::filesystem::path& dir) {
    EDA_ASSIGN_OR_RETURN(QJsonObject o, readFile(dir));
    if (o["audits"].toArray().size() > kMaxAudits) return bad("too many audits");
    for (const auto& v : o["audits"].toArray()) {
        if (!v.isObject()) return bad("an audit is not an object");
        EDA_ASSIGN_OR_RETURN(auto r, entryFrom(v.toObject()));
        (void)r;
    }
    return o;
}

}  // namespace

QJsonObject auditJson(const audit::Result& r, const std::string& datasetOutput, const std::string& timeUtc, const std::string& appVersion) {
    QJsonArray findings, na, cats;
    for (const auto& f : r.findings) findings.append(findingJson(f));
    for (const auto& s : r.notApplicable) na.append(qs(s));
    for (const auto& s : r.categoriesRun) cats.append(qs(s));
    QJsonArray assoc;
    for (const auto& a : r.associations)
        assoc.append(QJsonObject{{"a", qs(a.a)}, {"b", qs(a.b)}, {"method", qs(a.method)}, {"value", std::isfinite(a.value) ? QJsonValue(a.value) : QJsonValue()}});
    return QJsonObject{{"dataset", qs(r.dataset)},
                       {"dataset_output", qs(datasetOutput)},
                       {"time_utc", qs(timeUtc)},
                       {"app_version", qs(appVersion)},
                       {"rows", double(r.rows)},
                       {"columns", double(r.columns)},
                       {"health_score", r.healthScore},
                       {"complete", r.complete},
                       {"ms", r.ms},
                       {"categories_run", cats},
                       {"not_applicable", na},
                       {"findings", findings},
                       {"associations", assoc},
                       {"dismissed", QJsonArray{}}};
}

Result<audit::Result> auditFromJson(const QJsonObject& o) {
    audit::Result r;
    if (!o["dataset"].isString() || !o["findings"].isArray() || !o["health_score"].isDouble() || !o["complete"].isBool()) return bad("an audit entry is incomplete");
    r.dataset = ss(o["dataset"]);
    r.rows = std::uint64_t(std::max(0.0, o["rows"].toDouble()));
    r.columns = std::uint64_t(std::max(0.0, o["columns"].toDouble()));
    r.healthScore = o["health_score"].toDouble();
    if (r.healthScore < 0 || r.healthScore > 100) return bad("health score outside 0..100");
    r.complete = o["complete"].toBool();
    r.ms = o["ms"].toDouble();
    for (const auto& v : o["categories_run"].toArray()) r.categoriesRun.push_back(ss(v));
    for (const auto& v : o["not_applicable"].toArray()) r.notApplicable.push_back(ss(v));
    if (!o["associations"].isArray()) return bad("associations is not a list");
    for (const auto& v : o["associations"].toArray()) {
        const QJsonObject a = v.toObject();
        if (!a["a"].isString() || !a["b"].isString() || !a["method"].isString()) return bad("an association is incomplete");
        r.associations.push_back({ss(a["a"]), ss(a["b"]), ss(a["method"]), a["value"].isDouble() ? a["value"].toDouble() : std::nan("")});
    }
    for (const auto& v : o["findings"].toArray()) {
        if (!v.isObject()) return bad("a finding is not an object");
        EDA_ASSIGN_OR_RETURN(auto f, findingFrom(v.toObject()));
        r.findings.push_back(std::move(f));
    }
    return r;
}

namespace {
Result<audit::Result> entryFrom(const QJsonObject& e) {
    if (!e["dataset_output"].isString() || !e["time_utc"].isString() || !e["dismissed"].isArray()) return bad("an audit entry is incomplete");
    for (const auto& d : e["dismissed"].toArray())
        if (!d.isString()) return bad("a dismissed id is not a text");
    return auditFromJson(e);
}
}  // namespace

Result<SavedAudit> readAudit(const std::filesystem::path& dir, const std::string& datasetOutput) {
    EDA_ASSIGN_OR_RETURN(QJsonObject file, readChecked(dir));
    for (const auto& v : file["audits"].toArray()) {
        const QJsonObject e = v.toObject();
        if (ss(e["dataset_output"]) != datasetOutput) continue;
        SavedAudit s;
        EDA_ASSIGN_OR_RETURN(s.result, auditFromJson(e));
        s.datasetOutput = datasetOutput;
        s.timeUtc = ss(e["time_utc"]);
        s.appVersion = ss(e["app_version"]);
        for (const auto& d : e["dismissed"].toArray()) s.dismissed.insert(ss(d));
        return s;
    }
    return Status{ErrorCode::NotFound, "no audit of this dataset version"};
}

Status writeAudit(const std::filesystem::path& dir, const audit::Result& r, const std::string& datasetOutput, const std::string& appVersion) {
    EDA_ASSIGN_OR_RETURN(QJsonObject file, readChecked(dir));
    QJsonArray audits = file["audits"].toArray(), kept;
    QJsonArray dismissed;
    for (const auto& v : audits) {
        if (ss(v.toObject()["dataset_output"]) == datasetOutput) dismissed = v.toObject()["dismissed"].toArray();
        else kept.append(v);
    }
    QJsonObject entry = auditJson(r, datasetOutput, nowUtc(), appVersion);
    entry["dismissed"] = dismissed;
    kept.append(entry);
    while (kept.size() > kMaxAudits) kept.removeFirst();
    file["audits"] = kept;
    return writeJsonAtomic(dir / kAuditFile, file);
}

Status writeAuditCheckpoint(const std::filesystem::path& dir, const audit::Result& partial, const std::string& datasetOutput) {
    QJsonObject o{{"dataset_output", qs(datasetOutput)},
                  {"steps_done", partial.stepsDone},
                  {"steps_total", partial.stepsTotal},
                  {"entry", auditJson(partial, datasetOutput, nowUtc(), "")}};
    return writeJsonAtomic(dir / kAuditCheckpointFile, o);
}

Result<AuditCheckpoint> readAuditCheckpoint(const std::filesystem::path& dir, const std::string& datasetOutput) {
    std::error_code ec;
    if (!std::filesystem::exists(dir / kAuditCheckpointFile, ec)) return Status(ErrorCode::NotFound, "no audit checkpoint");
    auto o = readJsonObject(dir / kAuditCheckpointFile);
    if (!o || ss((*o)["dataset_output"]) != datasetOutput || !(*o)["entry"].isObject()) return Status(ErrorCode::NotFound, "no audit checkpoint for this version");
    auto r = auditFromJson((*o)["entry"].toObject());
    if (!r) return Status(ErrorCode::NotFound, "unreadable audit checkpoint");
    AuditCheckpoint c;
    c.partial = std::move(*r);
    c.datasetOutput = datasetOutput;
    c.stepsDone = (*o)["steps_done"].toInt();
    c.stepsTotal = (*o)["steps_total"].toInt();
    c.partial.stepsDone = c.stepsDone, c.partial.stepsTotal = c.stepsTotal;
    if (c.stepsDone <= 0 || c.stepsDone > c.stepsTotal) return Status(ErrorCode::NotFound, "empty audit checkpoint");
    return c;
}

void removeAuditCheckpoint(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::remove(dir / kAuditCheckpointFile, ec);
}

Status setDismissed(const std::filesystem::path& dir, const std::string& datasetOutput, const std::string& id, bool dismissed) {
    EDA_ASSIGN_OR_RETURN(QJsonObject file, readChecked(dir));
    QJsonArray audits = file["audits"].toArray();
    for (qsizetype i = 0; i < audits.size(); ++i) {
        QJsonObject e = audits[i].toObject();
        if (ss(e["dataset_output"]) != datasetOutput) continue;
        QJsonArray d = e["dismissed"].toArray(), out;
        for (const auto& v : d)
            if (ss(v) != id) out.append(v);
        if (dismissed) out.append(qs(id));
        e["dismissed"] = out;
        audits[i] = e;
        file["audits"] = audits;
        return writeJsonAtomic(dir / kAuditFile, file);
    }
    return Status{ErrorCode::NotFound, "no audit of this dataset version"};
}

}  // namespace eda::project
