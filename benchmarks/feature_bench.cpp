// eda_feature_bench (test week T2): the latency of every feature as the app runs it, at 5M rows with the
// low-spec profile (DuckDB 2 threads / 3 GB, the AI pack's workers at their low-spec limits), in a quiet
// bench lane (dev_loop.ps1 -Mode benchfeatures). Each feature runs once cold, then `reps` warm times;
// results.json has the format of eda_bench, so scripts/make_budgets.py derives the budgets and --budgets
// gates them (warm median against the budget). Features whose add-on is missing are reported "skipped".
//
//   eda_feature_bench --rows 5000000 --reps 5 --out <dir> [--data-dir <dir>] [--budgets <file>] [--only REGEX]
//                     [--app <eda_workbench.exe>] [--repo <source dir>]

#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

#include "BudgetFile.h"
#include "analytics/Anomalies.h"
#include "analytics/Audit.h"
#include "analytics/Clusters.h"
#include "analytics/Drift.h"
#include "analytics/ModelAdvisor.h"
#include "analytics/Pca.h"
#include "analytics/Pipeline.h"
#include "analytics/SplitCheck.h"
#include "analytics/StatEngine.h"
#include "assistant/Analyst.h"
#include "assistant/Ask.h"
#include "assistant/ChartSpec.h"
#include "assistant/Assistant.h"
#include "assistant/Help.h"
#include "assistant/FieldExtract.h"
#include "assistant/AiClient.h"
#include "assistant/AiProvider.h"
#include "assistant/AiRouter.h"
#include "assistant/LlamaServer.h"
#include "core/HostSizing.h"
#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "data/import/CsvImport.h"
#include "data/import/CsvSniffer.h"
#include "data/import/Xlsx.h"
#include "data/rules/Rules.h"
#include "data/samples/Samples.h"
#include "data/transform/Cleaning.h"
#include "data/transform/Join.h"
#include "data/transform/TextExtract.h"
#include "data/transform/Pca.h"
#include "data/transform/Splits.h"
#include "data/transform/Windows.h"
#include "miniz.h"
#include "project/ProjectSession.h"
#include "project/Sources.h"
#include "project/StepParams.h"
#include "data/catalog/ColumnProfile.h"
#include "ui/DashboardView.h"
#include "ui/DataPage.h"
#include "ui/ChartGallery.h"
#include "ui/charts/GalleryChart.h"
#include "ui/ExplorePage.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/ChartBackend.h"
#include "ui/charts/ChartView.h"
#include "ui/charts/TimeSeriesExplorer.h"
#include "ui/JobController.h"
#include "ui/MainWindow.h"
#include "ui/QueryTableModel.h"
#include "workers/PipelineRun.h"
#include "workers/TextGroupJob.h"
#include "workers/WorkerClient.h"

namespace fs = std::filesystem;
using namespace eda;

namespace {

struct Options {
    std::uint64_t rows = 5000000;
    int reps = 5;
    fs::path out, dataDir, budgets, app, repo;
    std::string only;
    fs::path askEval;  // v1.1 R2: run Ask (the app's code) over an evaluation file, see runAskEval
    fs::path chartEval;  // v1.1 A5: chart from a sentence over an evaluation file, see runChartEval
    fs::path fieldsEval;  // v1.2 U4f: fields from texts over an evaluation file, see runFieldsEval
    fs::path analystEval;  // v1.5 L2: the analyst over the seven samples, see runAnalystEval
    std::string split = "dev";  // analyst eval: dev | heldout | all
    bool rules = false;  // analyst eval: AI off (the rule planner and the model-free answer)
    // v1.4 S5 scale runs: the engine profile (low-spec | workstation), one run per feature, texts for text grouping
    std::string profile = "low-spec";
    bool once = false;
    bool inMemory = false;  // v1.5 L9: no database file, as every run before v1.5 (to compare with them)
    std::string memoryLimit;  // v1.5 Z1: override the profile's DuckDB limit (reproduce a 100M failure at 10M)
    std::uint64_t textRows = 100000;
};

struct Outcome {
    std::string check;     // what the run produced (rows, groups, ...)
    double reportedMs = -1;  // >= 0: the time to record instead of the wall time (e.g. a page fetch)
};

// One feature: run() is timed. A non-ok status with code NotFound means "skipped" (add-on missing).
struct Feature {
    std::string id, group;
    std::uint64_t rows = 0;
    int reps = 0;  // 0 = the run's --reps
    std::function<Result<Outcome>()> run;
};

struct Row {
    std::string id, group, status = "ok", error, check;
    std::uint64_t rows = 0;
    std::vector<double> ms;  // [0] cold, rest warm
    double budget = -1;
    bool over = false;
    double peakMb = NAN, tempMb = NAN;  // v1.4 S5: the bench process's peak working set and DuckDB spill while it ran
    double ownMb = NAN;  // v1.5 Z1: the largest working set outside DuckDB's buffer manager (working set - duckdb_memory())
    std::vector<double> warm() const { return ms.size() > 1 ? std::vector<double>(ms.begin() + 1, ms.end()) : ms; }
};

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    const double idx = p * double(v.size() - 1);
    const auto lo = std::size_t(std::floor(idx)), hi = std::size_t(std::ceil(idx));
    return v[lo] + (v[hi] - v[lo]) * (idx - double(lo));
}

std::string fmt(double v, int digits = 1) {
    if (!std::isfinite(v)) return "-";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", digits, v);
    return b;
}

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (c == '\n') { o += "\\n"; continue; }
        o += c;
    }
    return o;
}

bool waitFor(const std::function<bool()>& pred, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (!pred() && t.elapsed() < timeoutMs) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    return pred();
}

// A 100k-row workbook (one sheet: time, machine, value, state), written with miniz.
Status writeXlsx(const fs::path& p, int rows) {
    const std::string ns = R"( xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships")";
    std::string sheet = "<worksheet" + ns + "><sheetData><row r=\"1\"><c r=\"A1\" t=\"inlineStr\"><is><t>when</t></is></c><c r=\"B1\" t=\"inlineStr\"><is><t>machine</t></is></c>"
                        "<c r=\"C1\" t=\"inlineStr\"><is><t>value</t></is></c><c r=\"D1\" t=\"inlineStr\"><is><t>state</t></is></c></row>";
    sheet.reserve(std::size_t(rows) * 170);
    for (int i = 0; i < rows; ++i) {
        const std::string r = std::to_string(i + 2);
        sheet += "<row r=\"" + r + "\"><c r=\"A" + r + "\" s=\"1\"><v>" + fmt(45292.0 + i / 144.0, 6) + "</v></c><c r=\"B" + r +
                 "\" t=\"inlineStr\"><is><t>M" + std::to_string(i % 20) + "</t></is></c><c r=\"C" + r + "\"><v>" + fmt(40 + (i * 37 % 1000) / 25.0, 2) +
                 "</v></c><c r=\"D" + r + "\" t=\"inlineStr\"><is><t>" + (i % 25 ? "running" : "idle") + "</t></is></c></row>";
    }
    sheet += "</sheetData></worksheet>";
    const std::vector<std::pair<std::string, std::string>> parts = {
        {"xl/workbook.xml", "<?xml version=\"1.0\"?><workbook" + ns + "><sheets><sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels", R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="ws" Target="worksheets/sheet1.xml"/></Relationships>)"},
        {"xl/styles.xml", "<styleSheet" + ns + R"(><cellXfs count="2"><xf numFmtId="0"/><xf numFmtId="22"/></cellXfs></styleSheet>)"},
        {"xl/worksheets/sheet1.xml", sheet}};
    mz_zip_archive z;
    mz_zip_zero_struct(&z);
    if (!mz_zip_writer_init_heap(&z, 0, 0)) return Status(ErrorCode::Internal, "zip init");
    for (const auto& [name, data] : parts)
        if (!mz_zip_writer_add_mem(&z, name.c_str(), data.data(), data.size(), mz_uint(MZ_DEFAULT_LEVEL))) return Status(ErrorCode::Internal, "zip add");
    void* buf = nullptr;
    size_t n = 0;
    if (!mz_zip_writer_finalize_heap_archive(&z, &buf, &n)) return Status(ErrorCode::Internal, "zip finalize");
    std::ofstream(p, std::ios::binary).write(static_cast<const char*>(buf), std::streamsize(n));
    mz_free(buf);
    mz_zip_writer_end(&z);
    return Status::ok();
}

Result<data::DatasetInfo> tableInfo(data::Connection& conn, data::DatasetCatalog& catalog, const std::string& name, const std::string& select) {
    return catalog.createDerived(conn, data::DatasetInfo{}, name, select);
}

// v1.1 R2 (docs/AI_EVAL.md): the Ask gate measures the app's own Ask, not the spike. The input (written by
// scripts/spikes/ask_eval.py --app-bench) is {"tables": {name: csv path}, "items": [{id, table, q}]}; each
// table is imported as the app imports it, one llama-server (the app's settings, 4 threads) answers all
// v1.3 K5: the backend of the evaluations. Without EDA_EVAL_PROVIDER: the local model (as before). With it (a
// preset id, e.g. groq-free): the app's router in Cloud mode with that preset and the charter, the key only from
// the environment (EDA_AI_KEY_<NAME>; never printed or written), the project at level 3 with the preview and
// field extraction already allowed (an evaluation has no one to ask), the call log without content in the output
// folder, a cost cap of USD 3 that stops the run, and calls spaced on a free tier (EDA_EVAL_PACE_MS, default 6500).
class PacedBackend : public assistant::IChatBackend {
public:
    PacedBackend(std::shared_ptr<assistant::IChatBackend> inner, int paceMs) : inner_(std::move(inner)), paceMs_(paceMs) {}
    Result<assistant::ChatReply> chat(const assistant::ChatRequest& r, const CancellationToken* t) override {
        if (last_.time_since_epoch().count() != 0) {
            const auto wait = std::chrono::milliseconds(paceMs_) - (std::chrono::steady_clock::now() - last_);
            if (wait.count() > 0) std::this_thread::sleep_for(wait);
        }
        auto out = inner_->chat(r, t);
        // A free tier's minute or day limit: the eval waits for it (60 s steps, at most 20 minutes) instead of
        // ending the run; the app itself never loops (it shows "free limit reached, resets at …").
        for (int i = 0; i < 20 && !out && assistant::AiClient::lastFailure() == assistant::CallFailure::RateLimited; ++i) {
            std::cerr << "[eval] free limit reached; waiting 60 s\n";
            std::this_thread::sleep_for(std::chrono::seconds(60));
            out = inner_->chat(r, t);
        }
        last_ = std::chrono::steady_clock::now();
        return out;
    }
    int dataLevel() const override { return inner_->dataLevel(); }
    int contextTokens() const override { return inner_->contextTokens(); }

private:
    std::shared_ptr<assistant::IChatBackend> inner_;
    int paceMs_;
    std::chrono::steady_clock::time_point last_{};
};

Result<std::shared_ptr<assistant::IChatBackend>> evalBackend(const fs::path& tools, const fs::path& out) {
    const std::string provider = qEnvironmentVariable("EDA_EVAL_PROVIDER").toStdString();
    if (provider.empty()) {
        auto acfg = assistant::defaultAssistantConfig(tools);
        acfg.threads = 4;
        acfg.logDir = out;
        if (const auto a = assistant::checkAvailability(acfg); !a.available) return Status(ErrorCode::NotFound, a.reason);
        return std::shared_ptr<assistant::IChatBackend>(std::make_shared<assistant::LlamaServer>(acfg));
    }
    const assistant::AiPreset* preset = assistant::findPreset(provider);
    if (!preset) return Status(ErrorCode::InvalidArgument, "unknown preset " + provider);
    if (assistant::AiClient::keySource(preset->spec.keyName).empty())
        return Status(ErrorCode::NotFound, "no key for " + provider + " (EDA_AI_KEY_* in the environment)");
    auto router = std::make_shared<assistant::AiRouter>(nullptr);
    assistant::AiSettings s;
    s.mode = assistant::AiMode::Cloud;
    s.cloud = preset->spec;
    if (const QString m = qEnvironmentVariable("EDA_EVAL_MODEL"); !m.isEmpty()) s.cloud.model = m.toStdString();
    s.sessionCapUsd = 3.0;  // K5: at most USD 3 per run
    router->setSettings(s);
    assistant::ProjectAi p;
    p.level = assistant::kLevelRowText;
    p.previewConfirmed = true;
    p.level3Features = {"fields", "group_names", "tools"};
    router->setProject(p);
    router->confirmOverCap = [](double spent, double cap) {
        std::cerr << "[eval] cost cap reached: about USD " << spent << " of " << cap << "; stopping\n";
        return false;
    };
    router->setCallLog((out / "ai_calls.jsonl").wstring());
    std::cerr << "[eval] provider " << preset->name << ", model " << s.cloud.model << "\n";
    const int pace = preset->spec.freeTier ? qEnvironmentVariableIntValue("EDA_EVAL_PACE_MS") : 0;
    return std::shared_ptr<assistant::IChatBackend>(
        std::make_shared<PacedBackend>(router, preset->spec.freeTier && pace == 0 && qEnvironmentVariableIsEmpty("EDA_EVAL_PACE_MS") ? 6500 : pace));
}

// items, and each item gives one JSON line: id, sql, answered, problem, repaired, wall_s, rows.
int runAskEval(const Options& o, const fs::path& tools) {
    QFile in(QString::fromStdWString(o.askEval.wstring()));
    if (!in.open(QIODevice::ReadOnly)) return std::cerr << "cannot read " << o.askEval.string() << "\n", 2;
    const QJsonObject spec = QJsonDocument::fromJson(in.readAll()).object();
    data::DatabaseConfig cfg;
    cfg.threads = lowSpecProfile().duckdbThreads;
    cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
    cfg.tempDirectory = o.out / "duckdb_tmp";
    auto db = *data::Database::open(cfg);
    auto conn = *data::Connection::connect(db);
    data::DatasetCatalog catalog;
    std::map<std::string, data::DatasetInfo> tables;
    const QJsonObject files = spec.value("tables").toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        data::ImportOptions io;
        io.displayName = it.key().toStdString();
        auto info = catalog.importFile(conn, fs::path(it.value().toString().toStdWString()), io);
        if (!info) return std::cerr << "import " << io.displayName << ": " << info.status().toString() << "\n", 3;
        tables[io.displayName] = *info;
    }
    auto backend = evalBackend(tools, o.out);  // v1.3 K5: the local model, or EDA_EVAL_PROVIDER through the router
    if (!backend) return std::cerr << "assistant: " << backend.status().message() << "\n", 4;
    assistant::IChatBackend& server = **backend;
    std::ofstream out(o.out / "ask-app.jsonl", std::ios::binary);
    int n = 0;
    for (const auto& v : spec.value("items").toArray()) {
        const QJsonObject item = v.toObject();
        const auto t = tables.find(item.value("table").toString().toStdString());
        if (t == tables.end()) return std::cerr << "unknown table in " << item.value("id").toString().toStdString() << "\n", 2;
        QElapsedTimer timer;
        timer.start();
        auto a = assistant::ask(server, conn, t->second.relation, t->second.name, item.value("q").toString().toStdString(), nullptr);
        if (!a) return std::cerr << "ask " << item.value("id").toString().toStdString() << ": " << a.status().toString() << "\n", 5;
        const QJsonObject line{{"id", item.value("id")},           {"sql", QString::fromStdString(a->sql)},
                               {"answered", a->answered},          {"problem", QString::fromStdString(a->problem)},
                               {"repaired", a->repaired},          {"wall_s", timer.elapsed() / 1000.0},
                               {"rows", a->rows}};
        out << QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString() << "\n";
        out.flush();
        std::cerr << "[ask] " << item.value("id").toString().toStdString() << (a->answered ? " answered " : " not answered ")
                  << timer.elapsed() / 1000.0 << " s\n";
        ++n;
    }
    std::cout << "[ask-eval] " << n << " questions through the app's Ask\n";
    return 0;
}

// v1.1 A5: the app's chart-from-a-sentence (assistant::makeChartSpec) over {"tables": {name: file},
// "items": [{id, table, q}]}; one JSON line per item in chart-app.jsonl (the spec as drawn, or the problem).
int runChartEval(const Options& o, const fs::path& tools) {
    QFile in(QString::fromStdWString(o.chartEval.wstring()));
    if (!in.open(QIODevice::ReadOnly)) return std::cerr << "cannot read " << o.chartEval.string() << "\n", 2;
    const QJsonObject spec = QJsonDocument::fromJson(in.readAll()).object();
    data::DatabaseConfig cfg;
    cfg.threads = lowSpecProfile().duckdbThreads;
    cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
    cfg.tempDirectory = o.out / "duckdb_tmp";
    auto db = *data::Database::open(cfg);
    auto conn = *data::Connection::connect(db);
    data::DatasetCatalog catalog;
    std::map<std::string, data::DatasetInfo> tables;
    const QJsonObject files = spec.value("tables").toObject();
    for (auto it = files.begin(); it != files.end(); ++it) {
        data::ImportOptions io;
        io.displayName = it.key().toStdString();
        auto info = catalog.importFile(conn, fs::path(it.value().toString().toStdWString()), io);
        if (!info) return std::cerr << "import " << io.displayName << ": " << info.status().toString() << "\n", 3;
        tables[io.displayName] = *info;
    }
    auto backend = evalBackend(tools, o.out);  // v1.3 K5: the local model, or EDA_EVAL_PROVIDER through the router
    if (!backend) return std::cerr << "assistant: " << backend.status().message() << "\n", 4;
    assistant::IChatBackend& server = **backend;
    std::ofstream out(o.out / "chart-app.jsonl", std::ios::binary);
    int n = 0;
    for (const auto& v : spec.value("items").toArray()) {
        const QJsonObject item = v.toObject();
        const auto t = tables.find(item.value("table").toString().toStdString());
        if (t == tables.end()) return std::cerr << "unknown table in " << item.value("id").toString().toStdString() << "\n", 2;
        QElapsedTimer timer;
        timer.start();
        auto a = assistant::makeChartSpec(server, conn, t->second, item.value("q").toString().toStdString(), nullptr);
        if (!a) return std::cerr << "chart " << item.value("id").toString().toStdString() << ": " << a.status().toString() << "\n", 5;
        QJsonObject line{{"id", item.value("id")}, {"reply", QString::fromStdString(a->reply)}, {"problem", QString::fromStdString(a->problem)},
                         {"repaired", a->repaired}, {"wall_s", timer.elapsed() / 1000.0}};
        if (a->spec) {
            const auto& s = *a->spec;
            QJsonArray measures;
            for (const auto& m : s.measures) measures.append(QString::fromStdString(m));
            line["spec"] = QJsonObject{{"kind", data::charts::galleryKindId(s.kind)}, {"x", QString::fromStdString(s.x)}, {"measures", measures},
                                       {"agg", QString::fromStdString(s.agg)}, {"split", QString::fromStdString(s.split)},
                                       {"bucket", QString::fromStdString(s.timeBucket)}, {"rose_value", QString::fromStdString(s.roseValue)}};
            // drawn: the gallery's own query must accept it
            auto table = data::charts::galleryData(conn, t->second, s);
            line["drawn"] = table.isOk();
            if (!table) line["draw_error"] = QString::fromStdString(table.status().toString());
            line["described"] = QString::fromStdString(assistant::describeChartSpec(s));
        }
        out << QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString() << "\n";
        out.flush();
        std::cerr << "[chart] " << item.value("id").toString().toStdString() << (a->spec ? " spec " : " none ") << timer.elapsed() / 1000.0 << " s\n";
        ++n;
    }
    std::cout << "[chart-eval] " << n << " requests through the app's chart from a sentence\n";
    return 0;
}

// v1.2 U4f: the app's field extraction (assistant::extractFields) over {"fields": [{name, type, description,
// allowed}], "items": [{id, text}]}; one JSON line per item in fields-app.jsonl (the values, invalid, problem).
int runFieldsEval(const Options& o, const fs::path& tools) {
    QFile in(QString::fromStdWString(o.fieldsEval.wstring()));
    if (!in.open(QIODevice::ReadOnly)) return std::cerr << "cannot read " << o.fieldsEval.string() << "\n", 2;
    const QJsonObject spec = QJsonDocument::fromJson(in.readAll()).object();
    std::vector<assistant::FieldDef> fields;
    for (const auto& v : spec.value("fields").toArray()) {
        const QJsonObject f = v.toObject();
        assistant::FieldDef d{f.value("name").toString().toStdString(), f.value("type").toString().toStdString(),
                              f.value("description").toString().toStdString(), {}};
        for (const auto& a : f.value("allowed").toArray()) d.allowed.push_back(a.toString().toStdString());
        fields.push_back(std::move(d));
    }
    if (const std::string why = assistant::fieldsProblem(fields, {}); !why.empty()) return std::cerr << "fields: " << why << "\n", 2;
    auto backend = evalBackend(tools, o.out);  // v1.3 K5: the local model, or EDA_EVAL_PROVIDER through the router
    if (!backend) return std::cerr << "assistant: " << backend.status().message() << "\n", 4;
    assistant::IChatBackend& server = **backend;
    std::ofstream out(o.out / "fields-app.jsonl", std::ios::binary);
    int n = 0;
    for (const auto& v : spec.value("items").toArray()) {
        const QJsonObject item = v.toObject();
        QElapsedTimer timer;
        timer.start();
        auto r = assistant::extractFields(server, fields, item.value("text").toString().toStdString(), nullptr);
        if (!r) return std::cerr << "fields " << item.value("id").toString().toStdString() << ": " << r.status().toString() << "\n", 5;
        QJsonObject values;
        for (std::size_t i = 0; i < fields.size(); ++i)
            values[QString::fromStdString(fields[i].name)] = r->values[i] ? QJsonValue(QString::fromStdString(*r->values[i])) : QJsonValue();
        const QJsonObject line{{"id", item.value("id")}, {"values", values}, {"invalid", r->invalid}, {"problem", QString::fromStdString(r->problem)},
                               {"wall_s", timer.elapsed() / 1000.0}};
        out << QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString() << "\n";
        out.flush();
        std::cerr << "[fields] " << item.value("id").toString().toStdString() << (r->invalid ? " invalid " : " ok ") << timer.elapsed() / 1000.0 << " s\n";
        ++n;
    }
    std::cout << "[fields-eval] " << n << " texts through the app's field extraction\n";
    return 0;
}

// v1.5 L2 (docs/AI_EVAL.md section 9): the analyst as the app runs it (roles detected, analyst::ask) over the
// seven analyst samples. The set (scripts/spikes/analyst_eval_set.json) gives per question the accepted tools,
// the columns the call must name, and optionally the top label, a note, or "clarify". An item passes when a
// call of an accepted tool ran and names every column (and the top and note match), or, for "clarify", when
// the plan asks instead of answering; a model answer must also have every number checked. --rules = AI off;
// otherwise the local model or EDA_EVAL_PROVIDER (cap USD 3, see evalBackend). Writes analyst-<split>.jsonl
// and report-analyst-<split>.md (by domain).
int runAnalystEval(const Options& o, const fs::path& tools) {
    namespace an = assistant::analyst;
    namespace in = analytics::insight;
    QFile f(QString::fromStdWString(o.analystEval.wstring()));
    if (!f.open(QIODevice::ReadOnly)) return std::cerr << "cannot read " << o.analystEval.string() << "\n", 2;
    const QJsonArray items = QJsonDocument::fromJson(f.readAll()).object().value("items").toArray();
    data::DatabaseConfig cfg;
    cfg.threads = lowSpecProfile().duckdbThreads;
    cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
    cfg.tempDirectory = o.out / "duckdb_tmp";
    auto db = *data::Database::open(cfg);
    auto conn = *data::Connection::connect(db);
    data::DatasetCatalog catalog;
    std::map<std::string, std::pair<data::DatasetInfo, in::RoleCard>> sets;
    for (const auto s : data::samples::analystSamples()) {
        auto t = catalog.createDerived(conn, data::DatasetInfo{}, data::samples::fileStem(s), data::samples::sampleSql(s));
        if (!t) return std::cerr << "sample " << data::samples::fileStem(s) << ": " << t.status().toString() << "\n", 3;
        auto card = in::detectRoles(conn, *t);
        if (!card) return std::cerr << "roles " << data::samples::fileStem(s) << ": " << card.status().toString() << "\n", 3;
        sets[data::samples::fileStem(s)] = {*t, *card};
    }
    std::shared_ptr<assistant::IChatBackend> backend;
    std::string label = "rules";
    if (!o.rules) {
        auto b = evalBackend(tools, o.out);
        if (!b) return std::cerr << "assistant: " << b.status().message() << "\n", 4;
        backend = *b;
        label = qEnvironmentVariableIsEmpty("EDA_EVAL_PROVIDER") ? "local" : qEnvironmentVariable("EDA_EVAL_PROVIDER").toStdString();
    }
    struct Tally { int n = 0, pass = 0, modelAnswers = 0, unchecked = 0, reasked = 0, rulesPlans = 0; };
    std::map<std::string, Tally> byDomain;
    Tally all;
    double cost = 0, wall = 0;
    std::ofstream out(o.out / ("analyst-" + o.split + ".jsonl"), std::ios::binary);
    for (const auto& v : items) {
        const QJsonObject item = v.toObject();
        const std::string split = item.value("split").toString().toStdString();
        if (o.split != "all" && split != o.split) continue;
        const std::string id = item.value("id").toString().toStdString(), sample = item.value("sample").toString().toStdString();
        const auto s = sets.find(sample);
        if (s == sets.end()) return std::cerr << "unknown sample in " << id << "\n", 2;
        QElapsedTimer timer;
        timer.start();
        auto run = an::ask(backend.get(), conn, s->second.first, s->second.second, item.value("q").toString().toStdString(), an::AskOptions{}, nullptr);
        const double secs = timer.elapsed() / 1000.0;
        wall += secs;
        std::string why;
        bool pass = false;
        QJsonArray calls;
        if (!run) {
            why = "ask failed: " + run.status().toString();
        } else {
            for (const auto& c : run->plan.calls) calls.append(QString::fromStdString(c.tool + "(" + c.measure + "|" + c.group + "|" + c.outcome + "|" + c.x + "|" + c.y + "|" + c.time + "|" + c.column + ")"));
            if (item.value("clarify").toBool()) {
                pass = !run->plan.clarify.empty();
                if (!pass) why = "answered instead of asking";
            } else if (!run->plan.clarify.empty()) {
                why = "asked: " + run->plan.clarify;
            } else {
                std::vector<std::string> accept, need;
                for (const auto& t : item.value("tools").toArray()) accept.push_back(t.toString().toStdString());
                for (const auto& c : item.value("columns").toArray()) need.push_back(c.toString().toStdString());
                const std::string top = item.value("top").toString().toStdString(), note = item.value("note").toString().toStdString();
                why = "no accepted tool with the columns";
                for (const auto& c : run->plan.calls) {
                    if (std::find(accept.begin(), accept.end(), c.tool) == accept.end()) continue;
                    std::vector<std::string> named{c.measure, c.group, c.outcome, c.x, c.y, c.time, c.entity, c.column};
                    named.insert(named.end(), c.controls.begin(), c.controls.end());
                    if (!std::all_of(need.begin(), need.end(), [&](const std::string& n) { return std::find(named.begin(), named.end(), n) != named.end(); })) continue;
                    const auto res = std::find_if(run->results.begin(), run->results.end(), [&](const in::Insight& r) { return r.tool == c.tool || (c.tool == "relationship" && r.tool == "compare"); });
                    if (res == run->results.end()) { why = c.tool + " did not run"; continue; }
                    if (!top.empty() && (res->tool == "ranking" || res->tool == "drivers") && (res->categories.empty() || res->categories[0] != top)) {
                        why = "top is " + (res->categories.empty() ? std::string("none") : res->categories[0]) + ", not " + top;
                        continue;
                    }
                    if (!note.empty() && std::none_of(res->notes.begin(), res->notes.end(), [&](const std::string& n) { return n.find(note) != std::string::npos; })) {
                        why = "no note with '" + note + "'";
                        continue;
                    }
                    pass = true;
                    why.clear();
                    break;
                }
            }
            if (pass && run->answer.fromModel && !run->answer.unchecked.empty()) {
                pass = false;
                why = "unchecked numbers in the answer";
            }
        }
        const std::string domain = sample.substr(std::string("sample_").size());
        for (Tally* t : {&byDomain[domain], &all}) {
            ++t->n;
            t->pass += pass;
            if (run) {
                t->modelAnswers += run->answer.fromModel;
                t->unchecked += run->answer.fromModel && !run->answer.unchecked.empty();
                t->reasked += run->answer.reasked;
                t->rulesPlans += run->planBy == "rules";
            }
        }
        if (run) cost += run->costUsd;
        const QJsonObject line{{"id", QString::fromStdString(id)}, {"split", QString::fromStdString(split)}, {"pass", pass},
                               {"why", QString::fromStdString(why)}, {"plan_by", run ? QString::fromStdString(run->planBy) : QString()},
                               {"calls", calls}, {"clarify", run ? QString::fromStdString(run->plan.clarify) : QString()},
                               {"failed", run ? QString::fromStdString([&] { std::string s; for (const auto& x : run->failed) s += x + "; "; return s; }()) : QString()},
                               {"answer_from_model", run && run->answer.fromModel}, {"reasked", run && run->answer.reasked},
                               {"answer_note", run ? QString::fromStdString(run->answer.note) : QString()},
                               {"cost_usd", run ? run->costUsd : 0.0}, {"wall_s", secs}};
        out << QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString() << "\n";
        out.flush();
        std::cerr << "[analyst] " << id << (pass ? " pass " : " FAIL ") << secs << " s " << why << "\n";
    }
    std::ofstream md(o.out / ("report-analyst-" + o.split + ".md"), std::ios::binary);
    auto pct = [](int a, int b) { std::ostringstream s; s << (b ? 100.0 * a / b : 0.0); return s.str(); };
    md << "# Analyst evaluation: " << label << ", split " << o.split << "\n\n| Domain | Questions | Right | % | Model answers | Unchecked | Re-asked | Rules plans |\n|---|---|---|---|---|---|---|---|\n";
    for (const auto& [d, t] : byDomain)
        md << "| " << d << " | " << t.n << " | " << t.pass << " | " << pct(t.pass, t.n) << " | " << t.modelAnswers << " | " << t.unchecked << " | " << t.reasked << " | " << t.rulesPlans << " |\n";
    md << "| **all** | " << all.n << " | " << all.pass << " | " << pct(all.pass, all.n) << " | " << all.modelAnswers << " | " << all.unchecked << " | " << all.reasked << " | " << all.rulesPlans << " |\n\n";
    md << "Cost about USD " << cost << "; wall " << wall << " s.\n";
    std::cout << "[analyst-eval] " << label << " " << o.split << ": " << all.pass << "/" << all.n << " right (" << pct(all.pass, all.n) << " %), "
              << all.unchecked << " answers with unchecked numbers, cost USD " << cost << "\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--rows") o.rows = std::stoull(next());
        else if (a == "--reps") o.reps = std::stoi(next());
        else if (a == "--out") o.out = next();
        else if (a == "--data-dir") o.dataDir = next();
        else if (a == "--budgets") o.budgets = next();
        else if (a == "--only") o.only = next();
        else if (a == "--app") o.app = next();
        else if (a == "--repo") o.repo = next();
        else if (a == "--ask-eval") o.askEval = next();
        else if (a == "--chart-eval") o.chartEval = next();
        else if (a == "--fields-eval") o.fieldsEval = next();
        else if (a == "--analyst-eval") o.analystEval = next();
        else if (a == "--split") o.split = next();
        else if (a == "--rules") o.rules = true;
        else if (a == "--profile") o.profile = next();
        else if (a == "--once") o.once = true;
        else if (a == "--memory-limit") o.memoryLimit = next();
        else if (a == "--in-memory") o.inMemory = true;
        else if (a == "--text-rows") o.textRows = std::stoull(next());
        else {
            std::cerr << "eda_feature_bench --rows N --reps N --out DIR [--data-dir DIR] [--budgets FILE] [--only REGEX] [--app EXE] [--repo DIR] [--profile low-spec|workstation] [--once] [--text-rows N] | --ask-eval FILE --out DIR\n";
            return 2;
        }
    }
    if (o.out.empty()) o.out = fs::current_path() / "feature-bench";
    if (o.dataDir.empty()) o.dataDir = o.out / "data";
    if (o.repo.empty()) o.repo = EDA_SOURCE_DIR;
    o.out = fs::absolute(o.out);  // the workers run in their own folders
    o.dataDir = fs::absolute(o.dataDir);
    if (!o.app.empty()) o.app = fs::absolute(o.app);
    const fs::path tools = qEnvironmentVariableIsEmpty("EDA_TOOLS_ROOT") ? fs::path() : fs::path(qgetenv("EDA_TOOLS_ROOT").toStdString());
    fs::create_directories(o.out);
    if (!o.askEval.empty()) return runAskEval(o, tools);
    if (!o.chartEval.empty()) return runChartEval(o, tools);
    if (!o.fieldsEval.empty()) return runFieldsEval(o, tools);
    if (!o.analystEval.empty()) return runAnalystEval(o, tools);
    fs::create_directories(o.dataDir);
    const fs::path work = o.out / "work";
    fs::remove_all(work);
    fs::create_directories(work);

    // ---- the app's engine with the low-spec profile
    data::DatabaseConfig cfg;
    cfg.threads = lowSpecProfile().duckdbThreads;
    cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
    if (o.profile == "workstation") cfg.threads = 32, cfg.memoryLimit = "64GiB";  // v1.4 S5: e.g. 32 cores, 64 GB
    else if (o.profile != "low-spec") {
        std::cerr << "unknown profile " << o.profile << "\n";
        return 2;
    }
    if (!o.memoryLimit.empty()) cfg.memoryLimit = o.memoryLimit;
    cfg.tempDirectory = work / "duckdb_tmp";
    if (!o.inMemory) cfg.path = (work / "bench.duckdb").string();  // v1.5 Z1: a database file, as the app's session (an in-memory database kept every table in the memory limit)
    const std::regex only(o.only.empty() ? ".*" : o.only);
    const auto wanted = [&](const std::string& id) { return std::regex_search(id, only); };
    auto db = *data::Database::open(cfg);
    auto conn = *data::Connection::connect(db);
    data::DatasetCatalog catalog;
    auto jobs = std::make_shared<JobManager>(JobManagerConfig{2, 1});
    ui::JobController controller(jobs);
    ui::Services services{db, &catalog, &controller, work / "workspace", {}};

    // ---- input files (generated once per data dir; the app's own sample generator)
    const std::string stem = "sensors_" + std::to_string(o.rows);
    const fs::path parquet = o.dataDir / (stem + ".parquet"), csv = o.dataDir / (stem + ".csv"), xlsx = o.dataDir / "sheet_100000.xlsx";
    data::samples::SensorSpec sensors;
    sensors.rows = o.rows;
    sensors.machines = 50;
    for (const auto& f : {parquet, csv}) {
        if (fs::exists(f) || (f == csv && !wanted("import_csv"))) continue;  // the CSV only when it is measured
        std::cerr << "[setup] writing " << f.filename().string() << "\n";
        // written under another name and renamed when complete, so a stopped run leaves no half file behind
        const fs::path part = f.parent_path() / ("partial_" + f.filename().string());  // same extension: it picks the format
        if (Status st = data::samples::writeFile(data::samples::sensorSql(sensors), part, cfg); !st.isOk()) {
            std::cerr << "setup failed: " << st.toString() << "\n";
            return 3;
        }
        fs::rename(part, f);
    }
    if (wanted("import_excel") && !fs::exists(xlsx) && !writeXlsx(xlsx, 100000).isOk()) return 3;

    // the imported 5M table every other feature uses
    data::ImportOptions io;
    io.displayName = "sensors";
    auto base = catalog.importFile(conn, parquet, io);
    if (!base) {
        std::cerr << "import failed: " << base.status().toString() << "\n";
        return 3;
    }
    const data::DatasetInfo T = *base;
    const std::string rel = T.relation;

    workers::TextGroupConfig labelCfg{o.repo / "python_label_worker" / ".venv" / "Scripts" / "python.exe",
                                      o.repo / "python_label_worker" / "label_job.py", {}, 4};
    if (o.profile == "workstation") labelCfg.threads = 32, labelCfg.timeout = std::chrono::hours(4);  // v1.4 S5: up to 1M texts
    workers::WorkerConfig wcfg;
    wcfg.python = o.repo / "python_worker" / ".venv" / "Scripts" / "python.exe";
    wcfg.workerSrc = o.repo / "python_worker" / "src";
    wcfg.jobsRoot = work / "worker-jobs";
    wcfg.timeout = std::chrono::seconds(600);
    wcfg.memory.heavy.maxBytes = lowSpecProfile().workerHeavyMaxBytes;

    std::vector<Feature> features;
    auto add = [&](std::string id, std::string group, std::uint64_t rows, int reps, std::function<Result<Outcome>()> run) {
        features.push_back({std::move(id), std::move(group), rows, reps, std::move(run)});
    };
    int seq = 0;
    auto fresh = [&](const std::string& prefix) { return prefix + "_" + std::to_string(++seq); };

    // ---- import
    add("import_csv", "import", o.rows, 3, [&]() -> Result<Outcome> {
        EDA_ASSIGN_OR_RETURN(data::CsvSniffResult s, data::sniffCsv(csv));
        data::ImportOptions opt;
        opt.displayName = fresh("csv");
        opt.csv = data::specFromSniff(s);
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.importFile(conn, csv, opt));
        const auto n = d.rowCount;
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(n)};
    });
    add("import_parquet", "import", o.rows, 3, [&]() -> Result<Outcome> {
        data::ImportOptions opt;
        opt.displayName = fresh("pq");
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.importFile(conn, parquet, opt));
        const auto n = d.rowCount;
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(n)};
    });
    add("import_excel", "import", 100000, 3, [&]() -> Result<Outcome> {
        const fs::path sheetCsv = work / "sheet.csv";
        EDA_ASSIGN_OR_RETURN(auto st, data::xlsxSheetToCsv(xlsx, "Data", sheetCsv));
        (void)st;
        EDA_ASSIGN_OR_RETURN(data::CsvSniffResult s, data::sniffCsv(sheetCsv));
        data::ImportOptions opt;
        opt.displayName = fresh("xlsx");
        opt.csv = data::specFromSniff(s);
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.importFile(conn, sheetCsv, opt));
        const auto n = d.rowCount;
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(n)};
    });

    // ---- grid: a page at a far position, as QueryTableModel serves it (placeholder first, page job, data)
    ui::QueryTableModel grid(services);
    grid.setDataset(T);
    int jump = 0;
    add("grid_page_jump", "grid", o.rows, 20, [&]() -> Result<Outcome> {
        const int row = int((std::uint64_t(++jump) * 2654435761ull) % (o.rows - 10));
        const QModelIndex ix = grid.index(row, 2);
        (void)grid.data(ix, Qt::DisplayRole);  // asks for the page
        if (!waitFor([&] { return grid.data(ix, Qt::DisplayRole).toString() != QStringLiteral("…"); }, 30000))
            return Status(ErrorCode::Internal, "page not served in 30 s");
        return Outcome{"row=" + std::to_string(row)};
    });

    // ---- charts: open every chart type the dataset allows (query, aggregate, first paint); zoom, pan and
    // brush are measured by eda_chart_bench in the same dev_loop mode
    ui::SelectionModel selection;
    ui::ExplorePage explore(services, &selection);
    explore.resize(1400, 900);
    explore.show();
    explore.setDataset(T);
    const auto roles = data::rules::detectRoles(T);
    for (ui::ChartKind kind : ui::allChartKinds()) {
        if (!ui::chartPossible(kind, roles)) continue;
        std::string id = std::string("chart_open_") + ui::toString(kind);  // "box / violin" -> box_violin
        id = std::regex_replace(id, std::regex("[^A-Za-z0-9]+"), "_");
        add(id, "charts", o.rows, 3, [&explore, kind]() -> Result<Outcome> {
            ui::ChartView* v = explore.addChart(kind);
            if (!v) return Status(ErrorCode::Internal, "chart not created");
            if (!waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 300000)) return Status(ErrorCode::Internal, "chart not drawn in 300 s");
            return Outcome{"renders=" + std::to_string(v->renders())};
        });
    }

    // v1.1 C: every chart of the gallery the dataset allows, with its default columns (one DuckDB aggregate each)
    for (data::charts::GalleryKind kind : data::charts::galleryKinds()) {
        auto spec = ui::defaultGallerySpec(kind, roles);
        if (!spec && kind == data::charts::GalleryKind::Rose && roles.values.size() >= 2) {
            // the bench table has no direction column: the rose's one aggregate costs the same on any number column
            spec = data::charts::GallerySpec{};
            spec->kind = kind;
            spec->x = roles.values[0];
            spec->roseValue = roles.values[1];
        }
        if (!spec) continue;
        add(std::string("chart_open_gallery_") + data::charts::galleryKindId(kind), "charts", o.rows, 3, [&explore, s = *spec]() -> Result<Outcome> {
            ui::ChartView* v = explore.addGallery(s);
            if (!v) return Status(ErrorCode::Internal, "chart not created");
            if (!waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 300000)) return Status(ErrorCode::Internal, "chart not drawn in 300 s");
            return Outcome{"renders=" + std::to_string(v->renders())};
        });
    }

    // v1.4 S1: a line chart with every trend tool on (they work on the aggregate, so the query is the budget)
    if (auto spec = ui::defaultGallerySpec(data::charts::GalleryKind::Line, roles)) {
        add("chart_trend_tools", "charts", o.rows, 3, [&explore, s = *spec]() -> Result<Outcome> {
            auto* v = qobject_cast<ui::GalleryChart*>(explore.addGallery(s));
            if (!v) return Status(ErrorCode::Internal, "chart not created");
            ui::ChartFormat f;
            f.movingAverage = 7, f.trend = ui::ChartFormat::Trend::Linear, f.expectedRange = true, f.changePoints = true;
            f.compare = ui::ChartFormat::Compare::Previous;
            v->setFormat(f);
            if (!waitFor([&] { return v->renders() > 0 && !v->isBusy(); }, 300000)) return Status(ErrorCode::Internal, "chart not drawn in 300 s");
            const QByteArray png = v->pngBytes();  // paints the trend tools once
            return Outcome{"png=" + std::to_string(png.size())};
        });
    }

    // v1.4 S5: the column profile (the Data page's summary), time-series zoom (p95 of 10 random windows after the
    // explorer's summaries are built) and a dashboard page of four tiles opened at once
    add("column_profile", "checks", o.rows, 3, [&]() -> Result<Outcome> {
        EDA_ASSIGN_OR_RETURN(data::ColumnProfiles p, data::profileColumns(conn, T));
        return Outcome{"columns=" + std::to_string(p.columns.size())};
    });
    std::unique_ptr<ui::TimeSeriesExplorer> tsx;
    std::mt19937 zoomRng(42);
    add("timeseries_zoom", "charts", o.rows, 3, [&]() -> Result<Outcome> {
        if (!tsx) {
            tsx = std::make_unique<ui::TimeSeriesExplorer>(services, &selection, T);
            tsx->resize(1400, 900);
            tsx->show();
            if (!waitFor([&] { return tsx->hasData() && tsx->summariesReady() && !tsx->isBusy(); }, 1800000))
                return Status(ErrorCode::Internal, "time series not ready in 30 min");
        }
        const auto [f0, f1] = tsx->fullRange();
        std::vector<double> ms;
        for (int i = 0; i < 10; ++i) {
            std::uniform_real_distribution<double> width(0.002, 1.0), start(0.0, 1.0);
            const double w = (f1 - f0) * width(zoomRng), a = f0 + (f1 - f0 - w) * start(zoomRng);
            const int before = tsx->renders();
            QElapsedTimer t;
            t.start();
            tsx->setRange(a, a + w);
            if (!waitFor([&] { return tsx->renders() > before && !tsx->isBusy(); }, 300000)) return Status(ErrorCode::Internal, "zoom not drawn in 300 s");
            ms.push_back(double(t.nsecsElapsed()) / 1e6);
        }
        Outcome out{"zooms=10"};
        out.reportedMs = percentile(ms, 0.95);
        return out;
    });
    ui::DashboardView dash(services, &selection);
    dash.resize(1400, 900);
    dash.show();
    dash.setDataset(T);
    add("dashboard_open", "charts", o.rows, 3, [&]() -> Result<Outcome> {
        const int page = dash.addPage();
        if (page < 0) return Status(ErrorCode::Internal, "no page");
        using data::charts::GalleryKind;
        for (const auto kind : {GalleryKind::Histogram, GalleryKind::Column, GalleryKind::Line, GalleryKind::Kpi})
            if (auto spec = ui::defaultGallerySpec(kind, roles)) dash.addChartTile(*spec);
        const auto views = dash.tileViews();
        if (views.empty()) return Status(ErrorCode::Internal, "no tiles");
        if (!waitFor([&] { return std::all_of(views.begin(), views.end(), [](ui::ChartView* v) { return v->renders() > 0 && !v->isBusy(); }); }, 600000))
            return Status(ErrorCode::Internal, "tiles not drawn in 600 s");
        dash.removePage(page);
        return Outcome{"tiles=" + std::to_string(views.size())};
    });

    // ---- suggestions and audit
    add("suggestions", "checks", o.rows, 3, [&]() -> Result<Outcome> {
        data::rules::RuleOptions ro;
        ro.onStep = [](const std::string& step, double ms) { std::fprintf(stderr, "[rules] %s %.0f ms\n", step.c_str(), ms); };
        EDA_ASSIGN_OR_RETURN(data::rules::RuleRun r, data::rules::runRules(conn, T, ro));
        return Outcome{"suggestions=" + std::to_string(r.suggestions.size())};
    });
    add("audit_full", "checks", o.rows, 3, [&]() -> Result<Outcome> {
        analytics::audit::Options ao;
        ao.rules.onStep = [](const std::string& step, double ms) { std::fprintf(stderr, "[audit-rules] %s %.0f ms\n", step.c_str(), ms); };
        const auto progress = [](const std::string& category, double fraction, const std::vector<analytics::audit::Finding>&) {
            std::fprintf(stderr, "[audit-progress] %s %.2f\n", category.c_str(), fraction);  // v1.5 Z1: names a failing step
        };
        EDA_ASSIGN_OR_RETURN(analytics::audit::Result r, analytics::audit::run(conn, T, ao, {}, progress));
        for (const auto& [step, ms] : r.stepMs) std::fprintf(stderr, "[audit] %s %.0f ms\n", step.c_str(), ms);
        return Outcome{"findings=" + std::to_string(r.findings.size())};
    });

    // ---- statistics: every test, on the whole table
    {
        using analytics::stats::TestSpec;
        auto two = "(SELECT * FROM " + rel + " WHERE machine IN ('Machine 01', 'Machine 02'))";
        std::vector<std::pair<std::string, TestSpec>> tests;
        auto spec = [&](std::string test, std::string relation) {
            TestSpec s;
            s.test = std::move(test);
            s.relation = std::move(relation);
            return s;
        };
        { auto s = spec("welch_t", two); s.value = "pressure_bar"; s.group = "machine"; tests.push_back({"stat_welch_t", s}); }
        { auto s = spec("mann_whitney", two); s.value = "pressure_bar"; s.group = "machine"; tests.push_back({"stat_mann_whitney", s}); }
        { auto s = spec("paired_t", rel); s.value = "pressure_bar"; s.value2 = "temperature_c"; tests.push_back({"stat_paired_t", s}); }
        { auto s = spec("anova", rel); s.value = "flow_l_min"; s.group = "machine"; tests.push_back({"stat_anova", s}); }
        { auto s = spec("welch_anova", rel); s.value = "flow_l_min"; s.group = "machine"; tests.push_back({"stat_welch_anova", s}); }
        { auto s = spec("kruskal", rel); s.value = "flow_l_min"; s.group = "machine"; tests.push_back({"stat_kruskal", s}); }
        { auto s = spec("tukey_hsd", rel); s.value = "flow_l_min"; s.group = "machine"; tests.push_back({"stat_tukey_hsd", s}); }
        { auto s = spec("chi2_independence", rel); s.outcome = "state"; s.group = "machine"; tests.push_back({"stat_chi2_independence", s}); }
        { auto s = spec("chi2_gof", rel); s.outcome = "state"; tests.push_back({"stat_chi2_gof", s}); }
        { auto s = spec("z_prop_1", rel); s.outcome = "state"; s.success = "running"; s.p0 = 0.9; tests.push_back({"stat_z_prop_1", s}); }
        { auto s = spec("z_prop_2", two); s.outcome = "state"; s.success = "running"; s.group = "machine"; tests.push_back({"stat_z_prop_2", s}); }
        { auto s = spec("z_mean", rel); s.value = "pressure_bar"; s.mu0 = 6; s.sigma = 1.5; tests.push_back({"stat_z_mean", s}); }
        { auto s = spec("pearson", rel); s.value = "pressure_bar"; s.value2 = "flow_l_min"; tests.push_back({"stat_pearson", s}); }
        { auto s = spec("spearman", rel); s.value = "pressure_bar"; s.value2 = "flow_l_min"; tests.push_back({"stat_spearman", s}); }
        { auto s = spec("normality", rel); s.value = "pressure_bar"; tests.push_back({"stat_normality", s}); }
        { auto s = spec("anova", rel); s.value = "flow_l_min"; s.group = "machine"; s.timeColumn = "ts"; s.entityColumn = "machine"; s.means = "hour";
          tests.push_back({"stat_anova_hourly_means", s}); }
        for (const auto& [id, s] : tests)
            add(id, "statistics", o.rows, 3, [&conn, s = s]() -> Result<Outcome> {
                EDA_ASSIGN_OR_RETURN(analytics::stats::TestResult r, analytics::stats::runTest(conn, s));
                return Outcome{"p=" + fmt(r.p, 4)};
            });
    }

    // ---- transforms: PCA, compare, split, join, as-of join, cleaning (counts first, then the new version)
    add("pca_fit_and_scores", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        EDA_ASSIGN_OR_RETURN(analytics::PcaFit fit, analytics::fitPca(conn, T, {"pressure_bar", "flow_l_min", "temperature_c", "vibration_mm_s"}, true));
        EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::pcaSelectSql(analytics::pcaSpec(fit, 2), T));
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("pca"), sel));
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"components=" + std::to_string(fit.suggested)};
    });
    // v1.2 U8: Discover's core methods over all rows, as the dialogs run them: k-means / Gaussian mixture
    // (50,000-row sample, the k scan, the fit, then the assignment of every row as a new version), robust z /
    // Mahalanobis (the fit, then the scores), text features and a pattern (one new version each).
    const std::vector<std::string> discoverColumns = {"pressure_bar", "flow_l_min", "temperature_c", "vibration_mm_s"};
    for (const auto method : {data::transform::ClusterMethod::KMeans, data::transform::ClusterMethod::Mixture})
        add(method == data::transform::ClusterMethod::KMeans ? "discover_kmeans" : "discover_mixture", "discover", o.rows, 3, [&, method]() -> Result<Outcome> {
            analytics::ClusterSampleOptions so;
            so.columns = discoverColumns;
            EDA_ASSIGN_OR_RETURN(analytics::ClusterSample sample, analytics::loadClusterSample(conn, T, so));
            const analytics::KScan scan = analytics::scanK(sample.x, method);
            analytics::ClusterFit fit = method == data::transform::ClusterMethod::KMeans ? analytics::fitKMeans(sample.x, scan.suggested)
                                                                                          : analytics::fitMixture(sample.x, scan.suggested);
            EDA_RETURN_IF_ERROR(analytics::refineKMeansOnAllRows(conn, sample, fit));  // v1.5 Z4: k-means only
            EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::clusterSelectSql(analytics::clusterSpec(sample, fit), T));
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("clusters"), sel));
            EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
            return Outcome{"k=" + std::to_string(scan.suggested)};
        });
    for (const auto method : {data::transform::AnomalyMethod::RobustZ, data::transform::AnomalyMethod::Mahalanobis})
        add(method == data::transform::AnomalyMethod::RobustZ ? "discover_robust_z" : "discover_mahalanobis", "discover", o.rows, 3, [&, method]() -> Result<Outcome> {
            analytics::AnomalyFitOptions fo;
            fo.columns = discoverColumns;
            fo.method = method;
            EDA_ASSIGN_OR_RETURN(analytics::AnomalyFit fit, analytics::fitAnomalies(conn, T, fo));
            EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::anomalySelectSql(fit.spec, T));
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("anomalies"), sel));
            EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
            return Outcome{"flagged=" + std::to_string(fit.flagged)};
        });
    for (const bool allFeatures : {true, false})
        add(allFeatures ? "discover_text_features" : "discover_text_pattern", "discover", o.rows, 3, [&, allFeatures]() -> Result<Outcome> {
            data::transform::TextExtractSpec s;
            s.column = "machine";
            if (allFeatures) {
                for (const auto& f : data::transform::textFeatures()) s.features.push_back(f.id);
            } else {
                s.kind = "pattern";
                s.pattern = "number";
                s.output = "machine_number";
            }
            EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::textExtractSelectSql(s, T));
            EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("text"), sel));
            EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
            return Outcome{"columns=" + std::to_string(data::transform::textExtractColumns(s).size())};
        });

    add("compare_drift", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        const std::string a = "(SELECT * FROM " + rel + " WHERE ts < TIMESTAMP '2024-06-01')", b = "(SELECT * FROM " + rel + " WHERE ts >= TIMESTAMP '2024-06-01')";
        EDA_ASSIGN_OR_RETURN(auto r, analytics::drift::compare(conn, a, T.columns, b, T.columns));
        return Outcome{"columns=" + std::to_string(r.columns.size())};
    });
    // Next track N2: what "Can a model tell them apart?" does before the worker: choose the inputs
    // (identifiers left out) and export the fixed sample of both slices (the worker sees at most 50,000 rows).
    add("compare_adversarial_export", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        const std::string a = "(SELECT * FROM " + rel + " WHERE ts < TIMESTAMP '2024-06-01')", b = "(SELECT * FROM " + rel + " WHERE ts >= TIMESTAMP '2024-06-01')";
        analytics::drift::DriftResult kinds;
        for (const auto& c : T.columns) {
            analytics::drift::ColumnDrift d;
            d.column = c.name;
            d.typeA = d.typeB = c.type;
            const auto k = analytics::stats::kindOf(c.type);
            d.kind = k == analytics::stats::ColumnKind::Numeric ? "numeric" : k == analytics::stats::ColumnKind::None ? "other" : "category";
            kinds.columns.push_back(d);
        }
        EDA_ASSIGN_OR_RETURN(auto inputs, analytics::drift::adversarialInputs(conn, a, kinds, "ts"));
        const fs::path out = work / (fresh("adv") + ".parquet");
        EDA_RETURN_IF_ERROR(data::executeStatement(conn, analytics::drift::adversarialCopySql(a, b, inputs, out)));
        std::error_code ec;
        fs::remove(out, ec);
        return Outcome{"inputs=" + std::to_string(inputs.size())};
    });
    add("split_and_check", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        data::transform::SplitSpec s;
        s.method = data::transform::SplitMethod::Group;
        s.group = "machine";
        s.time = "ts";
        EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::splitSelectSql(s, T));
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("split"), sel));
        EDA_ASSIGN_OR_RETURN(auto check, analytics::checkSplit(conn, s, d));
        (void)check;
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(d.rowCount)};
    });
    auto dim = tableInfo(conn, catalog, "machines", "SELECT 'Machine ' || lpad(CAST(i AS VARCHAR), 2, '0') AS machine, 'site ' || (i % 5) AS site FROM range(1, 51) t(i)");
    auto mast = tableInfo(conn, catalog, "mast", "SELECT TIMESTAMP '2024-01-01' + INTERVAL 7 MINUTE * i AS mast_ts, 10 + sin(i / 50.0) AS wind FROM range(" +
                                                     std::to_string(o.rows / 50 * 10 / 7 + 10) + ") t(i)");
    if (!dim || !mast) return 3;
    add("join_by_key", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        data::transform::JoinSpec j;
        j.keys = {{"machine", "machine"}};
        EDA_ASSIGN_OR_RETURN(auto preview, data::transform::previewJoin(conn, j, T, *dim));
        (void)preview;
        EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::joinSelectSql(j, T, *dim));
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("join"), sel));
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(d.rowCount)};
    });
    add("join_as_of", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        data::transform::JoinSpec j;
        j.asof = data::transform::AsOfSpec{"ts", "mast_ts", "backward", 600};
        EDA_ASSIGN_OR_RETURN(auto preview, data::transform::previewJoin(conn, j, T, *mast));
        (void)preview;
        EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::joinSelectSql(j, T, *mast));
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("asof"), sel));
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(d.rowCount)};
    });
    add("clean_sentinel", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        data::transform::CleanSpec c;
        c.action = "sentinel";
        c.column = "temperature_c";
        c.values = {"-999"};
        EDA_ASSIGN_OR_RETURN(auto counts, data::transform::cleanCounts(conn, c, T));
        (void)counts;
        EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::cleanSelectSql(c, T));
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("clean"), sel));
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(d.rowCount)};
    });
    add("clean_outlier_flag", "transform", o.rows, 3, [&]() -> Result<Outcome> {
        data::transform::CleanSpec c;
        c.action = "outlier_flag";
        c.column = "flow_l_min";
        EDA_ASSIGN_OR_RETURN(auto counts, data::transform::cleanCounts(conn, c, T));
        (void)counts;
        EDA_ASSIGN_OR_RETURN(std::string sel, data::transform::cleanSelectSql(c, T));
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("outlier"), sel));
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"rows=" + std::to_string(d.rowCount)};
    });

    // ---- AI pack: text grouping (100k texts), pipeline Quick (50k rows), Help by meaning
    add("text_grouping", "ai_pack", o.textRows, 1, [&]() -> Result<Outcome> {
        if (const auto why = workers::textGroupUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
        workers::TextGroupJob job;
        job.jobDir = work / fresh("textjob");
        job.dataPath = work / "texts.parquet";
        job.outputPath = job.jobDir / "groups.parquet";
        job.cacheDir = work / fresh("emb");  // a new cache: every text is embedded
        if (!fs::exists(job.dataPath))
            EDA_RETURN_IF_ERROR(data::executeStatement(conn, "COPY (SELECT i::BIGINT AS id, ['pressure', 'flow', 'temperature', 'vibration', 'service', 'grid'][i % 6 + 1] || ' ' || "
                                                             "['alarm high', 'warning low', 'sensor fault', 'stopped by operator', 'restart after trip'][i % 5 + 1] || ' on machine ' || (i % 50) || "
                                                             "' case ' || i AS text FROM range(" + std::to_string(o.textRows) + ") t(i)) TO " + data::sqlPath(job.dataPath) + " (FORMAT parquet)"));
        EDA_ASSIGN_OR_RETURN(auto r, workers::runTextGroups(labelCfg, job, nullptr));
        return Outcome{"groups=" + std::to_string(r.clusters.size())};
    });
    // v1.2 U8: Discover's AI-pack methods at 100,000 rows (the scaled rows written once, as the steps write them).
    const fs::path packRows = work / "discover_rows.parquet", logRows = work / "discover_log.parquet";
    const auto writePackRows = [&]() -> Status {
        if (fs::exists(packRows)) return Status::ok();
        return data::executeStatement(conn, "COPY (SELECT rowid AS id, true AS fit, (pressure_bar - 6) / 1.5 AS x0, (flow_l_min - 50) / 10 AS x1, "
                                            "(temperature_c - 60) / 10 AS x2, vibration_mm_s AS x3 FROM " + rel + " WHERE pressure_bar IS NOT NULL AND "
                                            "flow_l_min IS NOT NULL AND temperature_c IS NOT NULL AND vibration_mm_s IS NOT NULL LIMIT 100000) TO " +
                                            data::sqlPath(packRows) + " (FORMAT parquet)");
    };
    for (const char* method : {"hdbscan", "agglomerative"})
        add(std::string("discover_pack_") + method, "ai_pack", 100000, 1, [&, method]() -> Result<Outcome> {
            if (const auto why = workers::packClustersUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
            EDA_RETURN_IF_ERROR(writePackRows());
            workers::PackClusterJob job;
            job.jobDir = work / fresh("packc");
            job.dataPath = packRows;
            job.outputPath = job.jobDir / "out.parquet";
            job.method = method;
            EDA_ASSIGN_OR_RETURN(auto r, workers::runPackClusters(labelCfg, job, nullptr));
            return Outcome{"clusters=" + std::to_string(r.clusters.size())};
        });
    for (const char* method : {"isolation_forest", "lof"})
        add(std::string("discover_pack_") + method, "ai_pack", 100000, 1, [&, method]() -> Result<Outcome> {
            if (const auto why = workers::packAnomaliesUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
            EDA_RETURN_IF_ERROR(writePackRows());
            workers::PackAnomalyJob job;
            job.jobDir = work / fresh("packa");
            job.dataPath = packRows;
            job.outputPath = job.jobDir / "out.parquet";
            job.method = method;
            EDA_ASSIGN_OR_RETURN(auto r, workers::runPackAnomalies(labelCfg, job, nullptr));
            return Outcome{"flagged=" + std::to_string(r.flagged)};
        });
    for (const char* method : {"umap", "tsne"})
        add(std::string("discover_pack_") + method, "ai_pack", 100000, 1, [&, method]() -> Result<Outcome> {
            if (const auto why = workers::packMapUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
            EDA_RETURN_IF_ERROR(writePackRows());
            workers::PackMapJob job;
            job.jobDir = work / fresh("packm");
            job.dataPath = packRows;
            job.outputPath = job.jobDir / "out.parquet";
            job.method = method;
            EDA_ASSIGN_OR_RETURN(auto r, workers::runPackMap(labelCfg, job, nullptr));
            return Outcome{"fitted=" + std::to_string(r.fittedRows) + " placed=" + std::to_string(r.placedRows)};
        });
    add("discover_pack_log_templates", "ai_pack", 100000, 1, [&]() -> Result<Outcome> {
        if (const auto why = workers::logTemplatesUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
        if (!fs::exists(logRows))
            EDA_RETURN_IF_ERROR(data::executeStatement(conn, "COPY (SELECT i::BIGINT AS id, ['GET /cart took ', 'payment ok for order ', 'cache miss for key ', "
                                                             "'user login from 10.0.', 'retry ' ][i % 5 + 1] || (i * 7919 % 1000) || ' ms' AS text FROM range(100000) t(i)) TO " +
                                                             data::sqlPath(logRows) + " (FORMAT parquet)"));
        workers::LogTemplatesJob job;
        job.jobDir = work / fresh("logs");
        job.dataPath = logRows;
        job.outputPath = job.jobDir / "out.parquet";
        EDA_ASSIGN_OR_RETURN(auto r, workers::runLogTemplates(labelCfg, job, nullptr));
        return Outcome{"templates=" + std::to_string(r.templates)};
    });
    // near-duplicates compare at most 50,000 distinct texts (the step's cap), so 50,000 here
    add("discover_pack_near_duplicates", "ai_pack", 50000, 1, [&]() -> Result<Outcome> {
        if (const auto why = workers::similarTextsUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
        workers::NearDupJob job;
        job.jobDir = work / fresh("neardup");
        job.dataPath = work / "texts50k.parquet";
        job.outputPath = job.jobDir / "out.parquet";
        job.cacheDir = work / fresh("emb");  // a new cache: every text is embedded
        if (!fs::exists(job.dataPath))  // the text grouping's texts, every 20th one repeated with a small change
            EDA_RETURN_IF_ERROR(data::executeStatement(conn, "COPY (SELECT i::BIGINT AS id, ['pressure', 'flow', 'temperature', 'vibration', 'service', 'grid'][i % 6 + 1] || ' ' || "
                                                             "['alarm high', 'warning low', 'sensor fault', 'stopped by operator', 'restart after trip'][i % 5 + 1] || ' on machine ' || (i % 50) || "
                                                             "' case ' || (CASE WHEN i % 20 = 0 THEN i - 1 ELSE i END) || CASE WHEN i % 20 = 0 THEN '.' ELSE '' END AS text "
                                                             "FROM range(50000) t(i)) TO " + data::sqlPath(job.dataPath) + " (FORMAT parquet)"));
        EDA_ASSIGN_OR_RETURN(auto r, workers::runNearDuplicates(labelCfg, job, nullptr));
        return Outcome{"groups=" + std::to_string(r.groups)};
    });
    add("pipeline_quick", "ai_pack", 50000, 2, [&]() -> Result<Outcome> {
        if (const auto a = workers::checkAvailability(wcfg); !a.available) return Status(ErrorCode::NotFound, a.reason);
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo d, catalog.createDerived(conn, T, fresh("p50k"), "SELECT * FROM " + rel + " WHERE machine <= 'Machine 10' LIMIT 50000"));
        analytics::AdvisorPlan plan{"flow_l_min", analytics::ModelTask::Regression, "ts", "machine", 5, {}};
        for (auto c : analytics::kConfirmations) plan.confirmed.insert(c);
        EDA_ASSIGN_OR_RETURN(auto facts, analytics::inspectInputs(conn, d, data::rules::detectRoles(d), plan));
        analytics::pipeline::Request rq;
        rq.plan = plan;
        rq.facts = facts;
        for (const auto& i : facts.inputs)
            if (i.proposed) rq.chosen.push_back(i.column);
        EDA_ASSIGN_OR_RETURN(auto card, analytics::pipeline::build(rq));
        workers::PipelineJob job{card, analytics::pipeline::dataInputs(card, rq), work / (fresh("pipe") + ".parquet")};
        EDA_RETURN_IF_ERROR(data::executeStatement(conn, analytics::pipeline::copySql(card, d, job.inputs, job.dataPath)));
        EDA_ASSIGN_OR_RETURN(auto r, workers::runPipeline(wcfg, job));
        EDA_RETURN_IF_ERROR(catalog.drop(conn, d.id));
        return Outcome{"holdout=" + fmt(r.holdout, 3)};
    });
    std::vector<std::pair<std::string, std::string>> helpSections;
    for (const auto& s : assistant::help::sections()) helpSections.push_back({s.id, s.title + ". " + s.text});
    add("help_keyword", "help", 0, 20, [&]() -> Result<Outcome> {
        const auto hits = assistant::help::keywordSearch("how do I merge two files by a key", assistant::help::sections());
        return Outcome{"hits=" + std::to_string(hits.size())};
    });
    add("help_by_meaning", "help", 0, 5, [&]() -> Result<Outcome> {
        if (const auto why = workers::helpSearchUnavailableReason(labelCfg); !why.empty()) return Status(ErrorCode::NotFound, why);
        workers::HelpSearchJob job{"how do I merge two files?", helpSections, work / "help-cache", work / fresh("helpjob"), 3};
        EDA_ASSIGN_OR_RETURN(auto hits, workers::searchHelp(labelCfg, job, nullptr));
        return Outcome{hits.empty() ? "none" : hits.front().id};
    });

    // ---- AI Assistant: start + first answer (a new server each time), then tokens/s of the answer
    double tokensPerSecond = NAN;
    add("assistant_first_answer", "assistant", 0, 2, [&]() -> Result<Outcome> {
        auto acfg = assistant::defaultAssistantConfig(tools);
        acfg.threads = 4;
        acfg.logDir = work;
        if (const auto a = assistant::checkAvailability(acfg); !a.available) return Status(ErrorCode::NotFound, a.reason);
        assistant::LlamaServer server(acfg);
        data::rules::Suggestion s;
        s.kind = "stuck_sensor";
        s.severity = "warning";
        s.column = "pressure_bar";
        s.entity = "Machine 02";
        s.title = "pressure_bar is stuck on Machine 02";
        s.evidence = "pressure_bar stayed at 7.5 for 31 consecutive intervals.";
        s.rowsAffected = 31;
        s.rowsUsed = std::int64_t(o.rows);
        EDA_ASSIGN_OR_RETURN(auto e, assistant::explainSuggestion(server, s, nullptr));
        assistant::ChatRequest rq;
        rq.system = "Answer in one sentence.";
        rq.user = "What does a stuck sensor mean?";
        rq.maxTokens = 64;
        EDA_ASSIGN_OR_RETURN(auto reply, server.chat(rq, nullptr));
        tokensPerSecond = reply.tokensPerSecond;
        std::string why;
        for (const auto& r : e.rejected) why += (why.empty() ? "" : ", ") + r;
        if (!e.shown) std::fprintf(stderr, "[assistant] not shown; rejected: %s; last answer: %s\n", why.c_str(), e.rejectedText.c_str());
        return Outcome{"tok/s=" + fmt(reply.tokensPerSecond, 2) + (e.shown ? "" : " (no answer: " + why + ")")};
    });

    // ---- the app: report export (HTML + PDF), project open with 10 steps, startup cold and warm
    const fs::path projDir = work / "Bench.edaproj";
    std::unique_ptr<ui::MainWindow> window;
    add("report_export", "app", o.rows, 3, [&]() -> Result<Outcome> {
        if (!window) {
            window = std::make_unique<ui::MainWindow>(services);
            if (!window->newProject(work / "Report.edaproj", "Report")) return Status(ErrorCode::Internal, "no project");
            window->dataPage()->importFiles({QString::fromStdWString(parquet.wstring())}, data::StorageMode::Imported);
            if (!waitFor([&] { return window->dataPage()->datasetCount() == 1 && controller.activeCount() == 0; }, 600000))
                return Status(ErrorCode::Internal, "import for the report");
        }
        QElapsedTimer t;
        t.start();
        const fs::path html = window->exportReport().toStdU16String();
        if (!waitFor([&] { return controller.activeCount() == 0; }, 600000)) return Status(ErrorCode::Internal, "report");
        const double ms = double(t.nsecsElapsed()) / 1e6;
        fs::path pdf = html;
        pdf.replace_extension(".pdf");
        if (!fs::exists(html) || !fs::exists(pdf)) return Status(ErrorCode::Internal, "report files missing");
        return Outcome{"pdf_bytes=" + std::to_string(fs::file_size(pdf)), ms};
    });
    add("project_open_10_steps", "app", o.rows, 3, [&]() -> Result<Outcome> {
        if (!fs::exists(projDir)) {  // import + 9 derived steps, recorded as the app records them
            EDA_ASSIGN_OR_RETURN(auto session, project::ProjectSession::create(projDir, "Bench", "bench"));
            EDA_ASSIGN_OR_RETURN(project::SourceRecord src, project::describeSource(parquet));
            EDA_RETURN_IF_ERROR(session->registerSource(src));
            EDA_ASSIGN_OR_RETURN(auto st, session->appendStep("import.parquet", QJsonObject{{"name", "sensors"}, {"storage", "imported"}}, {src.id}, "bench"));
            std::string last = st.output;
            auto step = [&](const std::string& op, const QJsonObject& params) -> Status {
                EDA_ASSIGN_OR_RETURN(auto s2, session->appendStep(op, params, {last}, "bench"));
                last = s2.output;
                return Status::ok();
            };
            data::transform::CleanSpec c{"sentinel", "temperature_c", {"-999"}};
            EDA_RETURN_IF_ERROR(step("clean.column", project::cleanParams(c, "no sentinel")));
            for (const char* col : {"pressure_bar", "flow_l_min", "vibration_mm_s"}) {
                data::transform::CleanSpec f;
                f.action = "outlier_flag";
                f.column = col;
                EDA_RETURN_IF_ERROR(step("clean.column", project::cleanParams(f, std::string("flag ") + col)));
            }
            EDA_ASSIGN_OR_RETURN(analytics::PcaFit fit, analytics::fitPca(conn, T, {"pressure_bar", "flow_l_min", "temperature_c"}, true));
            EDA_RETURN_IF_ERROR(step("pca.scores", project::pcaParams(analytics::pcaSpec(fit, 2), "components")));
            data::transform::SplitSpec sp;
            sp.method = data::transform::SplitMethod::Group;
            sp.group = "machine";
            EDA_RETURN_IF_ERROR(step("split.assign", project::splitParams(sp, "split")));
            data::transform::CleanSpec idle{"sentinel", "state", {"idle"}};
            EDA_RETURN_IF_ERROR(step("clean.column", project::cleanParams(idle, "no idle")));
            data::transform::CleanSpec z;
            z.action = "outlier_flag";
            z.column = "temperature_c";
            z.method = "zscore";
            z.k = 4;
            EDA_RETURN_IF_ERROR(step("clean.column", project::cleanParams(z, "flag temperature")));
            data::transform::WindowSpec w{"machine", "ts", {"pressure_bar", "flow_l_min"}, 6, 6};
            EDA_RETURN_IF_ERROR(step("window.fixed", project::windowParams(w, "hourly")));
        }
        window.reset();
        for (const auto& d : catalog.list())
            if (d.id != T.id && d.name != "machines" && d.name != "mast") (void)catalog.drop(conn, d.id);
        ui::MainWindow w(services);
        QElapsedTimer t;
        t.start();
        // where the time goes: every job the replay starts, with its state and run time
        auto jobLog = QObject::connect(&controller, &ui::JobController::jobUpdated, [&t](const JobSnapshot& j) {
            if (isTerminal(j.state))
                std::fprintf(stderr, "[job] %s %s run %.0f ms, queued %.0f ms, ended at %.0f ms\n", j.name.c_str(), toString(j.state), j.runMs, j.queuedMs,
                             double(t.elapsed()));
        });
        struct Disconnect {
            QMetaObject::Connection c;
            ~Disconnect() { QObject::disconnect(c); }
        } jobLogOff{jobLog};
        if (!w.openProject(projDir)) return Status(ErrorCode::Internal, "open failed");
        if (!waitFor([&] { return w.dataPage()->datasetCount() == 10 && controller.activeCount() == 0; }, 1200000))
            return Status(ErrorCode::Internal, "replay: " + std::to_string(w.dataPage()->datasetCount()) + " of 10 datasets");
        const double ms = double(t.nsecsElapsed()) / 1e6;
        w.closeProject();
        return Outcome{"datasets=10", ms};
    });
    add("startup", "app", 0, 5, [&]() -> Result<Outcome> {
        if (o.app.empty() || !fs::exists(o.app)) return Status(ErrorCode::NotFound, "no --app");
        const fs::path file = work / "startup.txt";
        fs::remove(file);
        QProcess p;
        p.start(QString::fromStdWString(o.app.wstring()),
                {"--no-assistant", "--workspace", QString::fromStdWString((work / "startup-ws").wstring()), "--exit-after-start", QString::fromStdWString(file.wstring())});
        if (!p.waitForFinished(120000) || !fs::exists(file)) return Status(ErrorCode::Internal, "the app did not report its startup");
        double ms = 0;
        std::ifstream(file) >> ms;
        return Outcome{"exit=" + std::to_string(p.exitCode()), ms};
    });

    // ---- run
    const auto budgets = o.budgets.empty() ? std::map<std::string, double>{} : bench::readBudgets(o.budgets);
    std::vector<Row> rows;
    int over = 0, errors = 0;
    // v1.4 S5: a sampler (every 250 ms) of the process's working set and the DuckDB spill folder's size
    std::atomic<double> peakMb{0}, tempMb{0}, ownMb{0};
    std::atomic<bool> sampling{true};
    auto memConn = data::Connection::connect(db);  // v1.5 Z1: DuckDB's own memory, beside the process's
    std::thread sampler([&] {
        while (sampling) {
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS pmc{};
            if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
                const double ws = double(pmc.WorkingSetSize) / 1048576.0;
                peakMb = std::max(peakMb.load(), ws);
                if (memConn) {
                    if (auto duck = data::queryDouble(*memConn, "SELECT CAST(coalesce(sum(memory_usage_bytes), 0) AS DOUBLE) FROM duckdb_memory()"))
                        ownMb = std::max(ownMb.load(), ws - *duck / 1048576.0);
                }
            }
#endif
            std::error_code ec;
            std::uintmax_t bytes = 0;
            for (fs::recursive_directory_iterator it(cfg.tempDirectory, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec)) bytes += it->file_size(ec);
            tempMb = std::max(tempMb.load(), double(bytes) / 1048576.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    });
    for (const auto& f : features) {
        if (!wanted(f.id)) continue;
        Row r{f.id, f.group};
        r.rows = f.rows;
        peakMb = 0, tempMb = 0, ownMb = 0;
        const int reps = o.once ? 1 : 1 + (f.reps ? std::min(f.reps, std::max(o.reps, 2)) : o.reps);
        std::cout << f.id << " @" << f.rows << " ... " << std::flush;
        for (int i = 0; i < reps; ++i) {
            QElapsedTimer t;
            t.start();
            auto res = f.run();
            const double wall = double(t.nsecsElapsed()) / 1e6;
            if (!res) {
                r.status = res.status().code() == ErrorCode::NotFound ? "skipped" : "error";
                r.error = res.status().message();
                break;
            }
            r.ms.push_back(res->reportedMs >= 0 ? res->reportedMs : wall);
            r.check = res->check;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));  // one more sample
        r.peakMb = peakMb, r.tempMb = tempMb, r.ownMb = ownMb;
        if (auto b = budgets.find(bench::budgetKey(r.id, r.rows)); b != budgets.end() && r.status == "ok") {
            r.budget = b->second;
            r.over = percentile(r.warm(), 0.5) > r.budget;
        }
        over += r.over;
        errors += r.status == "error";
        std::cout << (r.status == "ok" ? "ok" : r.status + " " + r.error) << "  cold " << fmt(r.ms.empty() ? NAN : r.ms[0]) << " ms, warm median "
                  << fmt(percentile(r.warm(), 0.5)) << " ms, p95 " << fmt(percentile(r.warm(), 0.95)) << " ms" << (r.over ? "  ** OVER BUDGET **" : "") << std::endl;
        rows.push_back(std::move(r));
    }
    sampling = false;
    sampler.join();
    window.reset();
    jobs->shutdown();

    // ---- results.json (eda_bench's format) and report.md (worst first: warm p95 over budget, then slowest)
    const auto now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    std::ofstream js(o.out / "results.json");
    js << "{\n  \"generated_utc\": \"" << now << "\",\n  \"environment\": {\"profile\": \"" << o.profile << "\", \"duckdb_threads\": " << cfg.threads
       << ", \"duckdb_memory_limit\": \"" << esc(cfg.memoryLimit) << "\", \"assistant_tokens_per_s\": " << fmt(tokensPerSecond, 2) << "},\n  \"results\": [\n";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        const auto w = r.warm();
        js << "    {\"id\": \"" << r.id << "\", \"group\": \"" << r.group << "\", \"rows\": " << r.rows << ", \"status\": \"" << r.status << "\", \"error\": \""
           << esc(r.error) << "\", \"check\": \"" << esc(r.check) << "\", \"cold_ms\": " << fmt(r.ms.empty() ? NAN : r.ms[0], 3)
           << ", \"warm_median_ms\": " << fmt(percentile(w, 0.5), 3) << ", \"warm_p95_ms\": " << fmt(percentile(w, 0.95), 3)
           << ", \"warm_min_ms\": " << fmt(w.empty() ? NAN : *std::min_element(w.begin(), w.end()), 3)
           << ", \"warm_max_ms\": " << fmt(w.empty() ? NAN : *std::max_element(w.begin(), w.end()), 3) << ", \"reps\": " << w.size()
           << ", \"peak_ram_mb\": " << fmt(r.peakMb, 0) << ", \"app_own_mb\": " << fmt(r.ownMb, 0) << ", \"temp_disk_mb\": " << fmt(r.tempMb, 0) << ", \"budget_ms\": " << fmt(r.budget, 0) << ", \"over_budget\": " << (r.over ? "true" : "false") << "}" << (i + 1 < rows.size() ? "," : "") << "\n";
    }
    js << "  ],\n  \"over_budget\": " << over << ",\n  \"errors\": " << errors << "\n}\n";
    js.close();

    auto sorted = rows;
    std::sort(sorted.begin(), sorted.end(), [](const Row& a, const Row& b) {
        if (a.over != b.over) return a.over;
        return percentile(a.warm(), 0.95) > percentile(b.warm(), 0.95);
    });
    std::ofstream md(o.out / "report.md");
    md << "# Feature latency (eda_feature_bench)\n\nGenerated " << now << ", " << o.profile << " profile (DuckDB " << cfg.threads << " threads, " << cfg.memoryLimit
       << "), " << o.rows << " rows unless stated. Cold = first run, then warm runs: median and p95.\n\n"
       << "| Feature | Group | Rows | Cold ms | Warm p50 ms | Warm p95 ms | Runs | Peak RAM MB | Outside DuckDB MB | Spill MB | Budget | Status | Check |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& r : sorted) {
        const auto w = r.warm();
        md << "| `" << r.id << "` | " << r.group << " | " << r.rows << " | " << fmt(r.ms.empty() ? NAN : r.ms[0], 0) << " | " << fmt(percentile(w, 0.5), 0) << " | "
           << fmt(percentile(w, 0.95), 0) << " | " << w.size() << " | " << fmt(r.peakMb, 0) << " | " << fmt(r.ownMb, 0) << " | " << fmt(r.tempMb, 0) << " | " << (r.budget > 0 ? fmt(r.budget, 0) : "-") << " | "
           << (r.status == "ok" ? (r.over ? "OVER BUDGET" : "ok") : r.status + ": " + r.error) << " | `" << r.check << "` |\n";
    }
    std::cout << "[feature-bench] " << rows.size() << " features, " << over << " over budget, " << errors << " errors; " << (o.out / "report.md").string() << std::endl;
    return over || errors ? 1 : 0;
}
