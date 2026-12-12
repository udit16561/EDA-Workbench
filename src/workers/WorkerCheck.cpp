#include "workers/WorkerCheck.h"

#include <algorithm>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/Stopwatch.h"
#include "data/arrow/ArrowIpc.h"
#include "data/synthetic/SyntheticScada.h"

namespace eda::workers {

namespace fs = std::filesystem;

std::string WorkerCheckReport::toJson() const {
    QJsonObject o;
    o["passed"] = passed;
    o["total_ms"] = totalMs;
    QJsonArray s;
    for (const auto& st : steps) s.append(QJsonObject{{"name", QString::fromStdString(st.name)}, {"passed", st.passed},
                                                      {"detail", QString::fromStdString(st.detail)}});
    o["steps"] = s;
    QJsonArray j;
    for (const auto& r : jobs) {
        QJsonObject jo{{"job_id", QString::fromStdString(r.jobId)}, {"status", QString::fromStdString(r.status)},
                       {"model", QString::fromStdString(r.modelName)}, {"rows", qint64(r.rows)},
                       {"process_ms", r.process.elapsedMs}, {"peak_job_memory_bytes", qint64(r.process.peakJobMemoryBytes)},
                       {"processes_in_job", qint64(r.process.processesInJob)}};
        QJsonObject vm, bm;
        for (const auto& [k, v] : r.validationMetrics) vm[QString::fromStdString(k)] = v;
        for (const auto& [k, v] : r.baselineMetrics) bm[QString::fromStdString(k)] = v;
        jo["validation_metrics"] = vm;
        jo["baseline_metrics"] = bm;
        if (!r.errorMessage.empty()) jo["error"] = QString::fromStdString(r.errorKind + ": " + r.errorMessage);
        j.append(jo);
    }
    o["jobs"] = j;
    return QJsonDocument(o).toJson(QJsonDocument::Indented).toStdString();
}

Result<WorkerCheckReport> runWorkerIntegrationCheck(const std::shared_ptr<data::Database>& db, const WorkerConfig& config,
                                                    const CancellationToken* token, const ProgressFn& progress) {
    Stopwatch sw;
    WorkerCheckReport rep;
    auto step = [&](const std::string& name, bool ok, std::string detail) {
        rep.steps.push_back({name, ok, std::move(detail)});
        return ok;
    };
    auto report = [&](double f, const std::string& stage) {
        if (progress) progress({f, 0, 0, stage});
    };

    const auto avail = checkAvailability(config);
    if (!step("worker environment available", avail.available, avail.reason)) return rep;

    EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
    data::ExecuteOptions exec;
    exec.token = token;
    report(0.05, "Generating synthetic data");
    data::synthetic::ScadaSpec spec;
    spec.rows = 20000;
    spec.turbines = 5;
    EDA_RETURN_IF_ERROR(data::synthetic::generateAll(conn, spec, "wcheck_", exec));

    std::error_code ec;
    const fs::path dir = config.jobsRoot / "integration-check-data";
    fs::create_directories(dir, ec);
    const fs::path ipc = dir / "scada.arrow", parquet = dir / "scada.parquet";
    const std::string select =
        "SELECT ts, turbine_id, wind_speed, rotor_rpm, ambient_temp, power_kw, curtailed::INTEGER AS curtailed "
        "FROM wcheck_scada WHERE power_kw IS NOT NULL AND ambient_temp IS NOT NULL";
    report(0.15, "Exporting Arrow IPC and Parquet");
    auto ex = data::exportToIpcFile(conn, data::StreamSource::query(select), ipc, exec);
    step("native Arrow IPC export", ex.isOk(), ex.isOk() ? std::to_string(ex->rows) + " rows" : ex.status().toString());
    const Status pq = data::executeStatement(conn, "COPY (" + select + ") TO " + data::sqlPath(parquet) + " (FORMAT parquet)", exec);
    step("native Parquet export", pq.isOk(), pq.toString());
    for (const char* t : {"scada", "scada_temps", "met_mast", "turbines"})
        (void)data::executeStatement(conn, std::string("DROP TABLE IF EXISTS wcheck_") + t);
    if (!ex.isOk() || !pq.isOk()) return rep;

    const std::vector<WorkerJob> jobs = {
        {"check-regression", ipc, "regression", "power_kw", {"wind_speed", "rotor_rpm", "ambient_temp"}, "ts", "lightgbm"},
        {"check-classification", parquet, "classification", "curtailed", {"wind_speed", "power_kw"}, "ts", "xgboost"},
    };
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        report(0.3 + 0.35 * double(i), "Worker job " + jobs[i].jobId);
        auto r = runWorkerJob(config, jobs[i], token);
        if (!r) {
            step("worker job " + jobs[i].jobId, false, r.status().toString());
            return rep;
        }
        const WorkerResult& w = *r;
        step("worker job " + w.jobId + " returned a schema-valid ok result", w.ok(), w.status + " " + w.errorMessage);
        if (w.ok()) {
            step(w.jobId + ": chronological split (train before validation)", w.trainBeforeValidation,
                 std::to_string(w.trainRows) + " train / " + std::to_string(w.validationRows) + " validation rows");
            if (w.task == "regression") {
                const double mae = w.validationMetrics.count("mae") ? w.validationMetrics.at("mae") : 1e300;
                const double base = w.baselineMetrics.count("mae") ? w.baselineMetrics.at("mae") : 0;
                step(w.jobId + ": validation MAE beats the train-mean baseline", mae < base,
                     "MAE " + std::to_string(mae) + " vs baseline " + std::to_string(base));
            } else {
                const double ba = w.validationMetrics.count("balanced_accuracy") ? w.validationMetrics.at("balanced_accuracy") : 0;
                step(w.jobId + ": balanced accuracy reported in [0, 1]", ba >= 0 && ba <= 1, std::to_string(ba));
            }
        }
        rep.jobs.push_back(w);
    }
    fs::remove_all(dir, ec);
    rep.totalMs = sw.elapsedMs();
    rep.passed = std::all_of(rep.steps.begin(), rep.steps.end(), [](const WorkerCheckStep& s) { return s.passed; });
    return rep;
}

}  // namespace eda::workers
