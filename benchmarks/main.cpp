// eda_bench — reproducible Phase 0 benchmark harness.
//
// Driver mode (default): ensures deterministic fixtures exist for each row
// count, then runs every scenario in a *separate child process* so that
//   - the first repetition is a cold-engine run (fresh process + fresh DuckDB
//     instance; the OS file cache is NOT flushed - that needs admin rights),
//   - peak memory is measured per scenario, not polluted by earlier scenarios.
// Child mode (--child <id>): runs one scenario reps+1 times and writes a
// key=value result file read back by the driver.
//
// Outputs <out>/results.json and <out>/report.md. Exit code 0 = all scenarios
// succeeded, checksums consistent and (if --budgets) within budget.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include <arrow/config.h>

#include "BudgetFile.h"
#include "Scenarios.h"
#include "core/HostSizing.h"
#include "core/Logger.h"
#include "core/ProcessMetrics.h"
#include "core/Stopwatch.h"
#include "data/duckdb/SqlGate.h"
#include "data/duckdb/DuckDb.h"
#include "data/samples/Samples.h"
#include "data/synthetic/SyntheticScada.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::bench;

namespace {

struct Options {
    std::string suite = "full";
    std::vector<std::uint64_t> rows{100000, 1000000, 5000000};
    int reps = 5;
    int threads = 0;
    std::string memoryLimit;
    std::string profile = "low-spec";  // low-spec (budgets) | host (informational)
    fs::path dataDir = "benchmarks/data";
    fs::path outDir;
    fs::path budgets;
    std::string only;  // regex filter on scenario id
    std::string child;
    fs::path resultFile;
    // --make-fixture DIR: write the synthetic SCADA fixture files for spikes and exit.
    fs::path makeFixture;
    std::uint32_t turbines = 50;
    std::uint32_t days = 0;
    std::uint64_t seed = 42;
    // --make-samples DIR: write the three built-in samples as CSV (Ask evaluation) and exit.
    fs::path makeSamples;
    // --gate-sql IN --gate-data PARQUET|CSV --gate-out OUT: Spike C, run queries through the SQL gate.
    fs::path gateSql, gateData, gateOut;
    std::string gateTable = "scada";
};

std::vector<std::uint64_t> parseRows(const std::string& s) {
    std::vector<std::uint64_t> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) out.push_back(std::stoull(item));
    return out;
}

std::string jsonEscape(const std::string& in) {
    std::string out;
    for (const unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += char(c);
                }
        }
    }
    return out;
}

// Spike C: every query in `-- @id NAME` blocks passes the production SQL gate (data/duckdb/SqlGate);
// allowed ones run (row limit 1000) and their rows come back as one JSON array.
int runGateSql(const Options& o) {
    std::ifstream in(o.gateSql);
    if (!in) {
        std::cerr << "cannot read " << o.gateSql.string() << std::endl;
        return 2;
    }
    std::vector<std::pair<std::string, std::string>> queries;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("-- @id ", 0) == 0) queries.push_back({line.substr(7), {}});
        else if (!queries.empty()) queries.back().second += line + "\n";
    }
    data::DatabaseConfig cfg;
    cfg.threads = o.threads;
    cfg.memoryLimit = o.memoryLimit;
    auto db = data::Database::open(cfg);
    if (!db) return 2;
    auto conn = data::Connection::connect(*db);
    if (!conn) return 2;
    if (!data::executeStatement(*conn, "CREATE TABLE " + data::quoteIdentifier(o.gateTable) + " AS SELECT * FROM " +
                                           (o.gateData.extension() == ".csv" ? "read_csv_auto(" : "read_parquet(") +
                                           data::quoteLiteral(o.gateData.generic_string()) + ")").isOk()) {
        std::cerr << "cannot load " << o.gateData.string() << std::endl;
        return 2;
    }
    std::ofstream out(o.gateOut);
    int allowed = 0;
    for (const auto& [id, sql] : queries) {
        const auto v = data::checkReadOnlyQuery(*conn, sql, {o.gateTable});
        std::string rows, error;
        if (v.allowed) {
            ++allowed;
            std::string body = sql;
            while (!body.empty() && (std::isspace(static_cast<unsigned char>(body.back())) || body.back() == ';')) body.pop_back();
            auto r = data::queryString(*conn, "SELECT CAST(coalesce(to_json(list(t)), '[]') AS VARCHAR) FROM (SELECT * FROM (" + body + ") LIMIT 1000) t");
            if (r) rows = *r;
            else error = r.status().message();
        }
        out << "{\"id\":\"" << jsonEscape(id) << "\",\"allowed\":" << (v.allowed ? "true" : "false") << ",\"reason\":\""
            << jsonEscape(v.reason) << "\",\"error\":\"" << jsonEscape(error) << "\",\"rows\":" << (rows.empty() ? "null" : rows) << "}\n";
    }
    std::cout << "gate: " << queries.size() << " queries, " << allowed << " allowed" << std::endl;
    return 0;
}

Options parseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
            return argv[++i];
        };
        if (a == "--suite") o.suite = next();
        else if (a == "--rows") o.rows = parseRows(next());
        else if (a == "--reps") o.reps = std::stoi(next());
        else if (a == "--threads") o.threads = std::stoi(next());
        else if (a == "--memory-limit") o.memoryLimit = next();
        else if (a == "--profile") o.profile = next();
        else if (a == "--data-dir") o.dataDir = next();
        else if (a == "--out") o.outDir = next();
        else if (a == "--budgets") o.budgets = next();
        else if (a == "--only") o.only = next();
        else if (a == "--child") o.child = next();
        else if (a == "--result") o.resultFile = next();
        else if (a == "--make-fixture") o.makeFixture = next();
        else if (a == "--turbines") o.turbines = std::uint32_t(std::stoul(next()));
        else if (a == "--days") o.days = std::uint32_t(std::stoul(next()));
        else if (a == "--seed") o.seed = std::stoull(next());
        else if (a == "--make-samples") o.makeSamples = next();
        else if (a == "--gate-sql") o.gateSql = next();
        else if (a == "--gate-data") o.gateData = next();
        else if (a == "--gate-out") o.gateOut = next();
        else if (a == "--gate-table") o.gateTable = next();
        else if (a == "--help") {
            std::cout << "eda_bench [--suite full|quick] [--rows 100000,1000000,5000000] [--reps 5] [--profile low-spec|host]\n"
                         "          [--threads N] [--memory-limit 3GB] [--data-dir DIR] [--out DIR] [--budgets file.json]\n"
                         "          [--only REGEX]\n"
                         "eda_bench --make-fixture DIR --turbines N --days D [--seed S]   (10-min SCADA fixture for spikes)\n"
                         "eda_bench --make-samples DIR   (the three built-in samples as CSV, for the Ask evaluation)\n"
                         "eda_bench --gate-sql IN --gate-data PARQUET|CSV --gate-out OUT [--gate-table scada]\n"
                         "          (Spike C: each '-- @id NAME' block of IN goes through the SQL gate; allowed ones run,\n"
                         "           at most 1000 rows; one JSON line per query in OUT)\n"
                         "  --profile low-spec (default): DuckDB threads=2, memory_limit=3GB, as the app on an 8 GB PC;\n"
                         "            budgets are generated from this profile.\n"
                         "  --profile host: sized from this machine like the app (informational numbers only).\n";
            std::exit(0);
        } else throw std::runtime_error("unknown argument " + a);
    }
    return o;
}


fs::path fixtureDir(const Options& o, std::uint64_t rows) { return o.dataDir / ("rows_" + std::to_string(rows)); }

data::synthetic::ExportedFiles fixturePaths(const fs::path& dir, std::uint64_t rows) {
    const std::string b = "bench_" + std::to_string(rows);
    data::synthetic::ExportedFiles f;
    f.scadaCsv = dir / (b + "_scada.csv");
    f.scadaParquet = dir / (b + "_scada.parquet");
    f.tempsParquet = dir / (b + "_scada_temps.parquet");
    f.mastParquet = dir / (b + "_met_mast.parquet");
    f.mastCsv = dir / (b + "_met_mast.csv");
    f.turbinesCsv = dir / (b + "_turbines.csv");
    return f;
}

// ---------------------------------------------------------------- child mode
int runChild(const Options& o) {
    const auto& all = allScenarios();
    auto it = std::find_if(all.begin(), all.end(), [&](const Scenario& s) { return s.id == o.child; });
    std::ofstream out(o.resultFile);
    auto fail = [&](const std::string& msg) {
        out << "status=error\nerror=" << msg << "\n";
        return 1;
    };
    if (it == all.end()) return fail("unknown scenario");
    const Scenario& sc = *it;
    const std::uint64_t rows = o.rows.front();
    const fs::path dir = fixtureDir(o, rows);
    const fs::path work = dir / ("work_" + sc.id);
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);

    data::DatabaseConfig cfg;
    cfg.path = (work / "bench.duckdb").string();
    cfg.tempDirectory = work / "spill";
    cfg.threads = sc.threads > 0 ? sc.threads : o.threads;
    cfg.memoryLimit = o.memoryLimit;
    int rc = 0;
    {
        auto db = data::Database::open(cfg);
        if (!db) return fail(db.status().toString());
        auto conn = data::Connection::connect(*db);
        if (!conn) return fail(conn.status().toString());
        BenchContext ctx{&*conn, *db, fixturePaths(dir, rows), rows, work};

        Stopwatch setupSw;
        if (sc.setup) {
            if (Status st = sc.setup(ctx); !st.isOk()) return fail("setup: " + st.toString());
        }
        const double setupMs = setupSw.elapsedMs();
        const auto baseline = currentMemory();
        PeakSampler sampler(std::chrono::milliseconds(10), cfg.tempDirectory);
        std::vector<double> times;
        std::string check, firstCheck;
        std::uint64_t items = 0, bytes = 0;
        bool consistent = true;
        std::vector<double> waitMs, duckdbMs, waitCounts;
        for (int r = 0; r <= o.reps; ++r) {
            data::threadExecStats() = {};
            Stopwatch sw;
            auto m = sc.run(ctx);
            const double ms = sw.elapsedMs();
            const auto es = data::threadExecStats();
            waitMs.push_back(es.waitMs);
            duckdbMs.push_back(es.duckdbMs);
            waitCounts.push_back(double(es.waits));
            if (!m) {
                sampler.stop();
                return fail("rep " + std::to_string(r) + ": " + m.status().toString());
            }
            times.push_back(m->reportedMs >= 0 ? m->reportedMs : ms);
            if (r == 0) firstCheck = m->check;
            else if (m->check != firstCheck) consistent = false;  // nondeterminism would be a correctness bug
            check = m->check;
            items = m->items;
            bytes = m->bytes;
            if (sc.afterRep) {
                if (Status st = sc.afterRep(ctx); !st.isOk()) {
                    sampler.stop();
                    return fail("afterRep: " + st.toString());
                }
            }
        }
        sampler.stop();
        out << "status=" << (consistent ? "ok" : "error") << "\n";
        if (!consistent) out << "error=check value differed between repetitions\n";
        out << "times_ms=";
        for (std::size_t i = 0; i < times.size(); ++i) out << (i ? "," : "") << times[i];
        auto list = [&](const char* key, const std::vector<double>& v) {
            out << "\n" << key << "=";
            for (std::size_t i = 0; i < v.size(); ++i) out << (i ? "," : "") << v[i];
        };
        list("wait_ms", waitMs);
        list("duckdb_ms", duckdbMs);
        list("waits", waitCounts);
        out << "\ncheck=" << check << "\nitems=" << items << "\nbytes=" << bytes << "\nsetup_ms=" << setupMs
            << "\nbaseline_ws=" << baseline.workingSetBytes << "\npeak_ws=" << sampler.peakWorkingSet()
            << "\npeak_temp_bytes=" << sampler.peakDirBytes() << "\nthreads=" << cfg.threads << "\n";
        rc = consistent ? 0 : 1;
    }
    fs::remove_all(work, ec);  // database closed above
    return rc;
}

// --------------------------------------------------------------- driver mode
struct ScenarioResult {
    std::string id, group, description, key, status = "error", error, check;
    std::uint64_t rows = 0, items = 0, bytes = 0, baselineWs = 0, peakWs = 0, peakTemp = 0;
    int threads = 0;
    double setupMs = 0;
    std::vector<double> times, waitMs, duckdbMs, waits;
    double cold() const { return times.empty() ? NAN : times.front(); }
    std::vector<double> warm() const { return times.size() > 1 ? std::vector<double>(times.begin() + 1, times.end()) : times; }
    double budgetMs = -1;
    bool overBudget = false;
};

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    const auto rank = static_cast<std::size_t>(std::ceil(p * double(v.size())));  // nearest-rank
    return v[std::clamp<std::size_t>(rank, 1, v.size()) - 1];
}

// Warm repetitions of a per-repetition list (repetition 0 is the cold one).
std::vector<double> warmOf(const std::vector<double>& v) {
    return v.size() > 1 ? std::vector<double>(v.begin() + 1, v.end()) : v;
}

// Current system timer resolution (ms), NAN if unavailable. A sleep shorter than this is rounded up.
double timerResolutionMs() {
#ifdef _WIN32
    using Fn = long(__stdcall*)(unsigned long*, unsigned long*, unsigned long*);
    static const auto fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryTimerResolution")));
    unsigned long minRes = 0, maxRes = 0, cur = 0;  // 100 ns units
    if (fn && fn(&minRes, &maxRes, &cur) == 0) return cur / 10000.0;
#endif
    return NAN;
}

std::map<std::string, std::string> readKv(const fs::path& p) {
    std::map<std::string, std::string> kv;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        const auto eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return kv;
}

std::string selfPath() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).string();
#else
    return "eda_bench";
#endif
}

int spawn(const std::vector<std::string>& args) {
#ifdef _WIN32
    std::wstring cmd;
    for (const auto& a : args) cmd += L"\"" + fs::path(a).wstring() + L"\" ";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return int(code);
#else
    std::string cmd;
    for (const auto& a : args) cmd += "'" + a + "' ";
    return std::system(cmd.c_str());
#endif
}

std::string fmt(double v, int prec = 1) {
    if (std::isnan(v)) return "-";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.*f", prec, v);
    return buf;
}
std::string mib(std::uint64_t b) { return fmt(double(b) / 1048576.0, 0); }

std::string nowUtc() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

int runDriver(Options o) {
    if (o.outDir.empty()) {
        std::string stamp = nowUtc();
        std::replace(stamp.begin(), stamp.end(), ':', '-');
        o.outDir = fs::path("benchmarks/results") / stamp;
    }
    std::error_code ec;
    fs::create_directories(o.outDir / "raw", ec);
    Logger::instance().openFile(o.outDir / "bench.jsonl");
    const SystemInfo si = querySystemInfo();
    const auto budgets = o.budgets.empty() ? std::map<std::string, double>{} : readBudgets(o.budgets);
    const std::regex only(o.only.empty() ? ".*" : o.only);

    std::vector<ScenarioResult> results;
    std::map<std::uint64_t, double> generateMs;
    std::map<std::uint64_t, std::uint64_t> fixtureBytes;

    for (const std::uint64_t rows : o.rows) {
        const fs::path dir = fixtureDir(o, rows);
        const auto files = fixturePaths(dir, rows);
        if (!fs::exists(files.scadaParquet) || !fs::exists(files.turbinesCsv) || !fs::exists(files.scadaCsv)) {
            std::cout << "== generating fixtures: " << rows << " rows -> " << dir.string() << std::endl;
            data::synthetic::ScadaSpec spec;
            spec.rows = rows;
            data::DatabaseConfig engine;
            engine.threads = o.threads;
            engine.memoryLimit = o.memoryLimit;
            Stopwatch sw;
            auto gen = data::synthetic::generateFixtureFiles(spec, dir, "bench_" + std::to_string(rows), engine);
            if (!gen) {
                std::cerr << "fixture generation failed: " << gen.status().toString() << std::endl;
                return 2;
            }
            generateMs[rows] = sw.elapsedMs();
        }
        for (const auto& p : {files.scadaCsv, files.scadaParquet, files.tempsParquet, files.mastParquet, files.turbinesCsv})
            fixtureBytes[rows] += fs::file_size(p, ec);

        for (const Scenario& sc : allScenarios()) {
            if (o.suite == "quick" && !sc.quick) continue;
            if (!std::regex_search(sc.id, only)) continue;
            const fs::path rf = o.outDir / "raw" / (sc.id + "_" + std::to_string(rows) + ".txt");
            std::cout << "-- " << sc.id << " @ " << rows << " rows ... " << std::flush;
            const int code = spawn({selfPath(), "--child", sc.id, "--rows", std::to_string(rows), "--reps",
                                    std::to_string(o.reps), "--profile", o.profile, "--threads", std::to_string(o.threads), "--memory-limit",
                                    o.memoryLimit, "--data-dir", o.dataDir.string(), "--result", rf.string()});
            auto kv = readKv(rf);
            ScenarioResult r;
            r.id = sc.id;
            r.group = sc.group;
            r.description = sc.description;
            r.key = sc.consistencyKey;
            r.rows = rows;
            r.status = kv.count("status") ? kv["status"] : "error";
            r.error = kv.count("error") ? kv["error"] : (code != 0 && !kv.count("status") ? "child exit code " + std::to_string(code) : "");
            r.check = kv["check"];
            auto parseList = [&](const char* key, std::vector<double>& v) {
                if (!kv.count(key)) return;
                std::stringstream ss(kv[key]);
                std::string t;
                while (std::getline(ss, t, ',')) v.push_back(std::stod(t));
            };
            parseList("times_ms", r.times);
            parseList("wait_ms", r.waitMs);
            parseList("duckdb_ms", r.duckdbMs);
            parseList("waits", r.waits);
            auto num = [&](const char* k) { return kv.count(k) ? std::stoull(kv[k]) : 0ull; };
            r.items = num("items");
            r.bytes = num("bytes");
            r.baselineWs = num("baseline_ws");
            r.peakWs = num("peak_ws");
            r.peakTemp = num("peak_temp_bytes");
            r.threads = int(num("threads"));
            r.setupMs = kv.count("setup_ms") ? std::stod(kv["setup_ms"]) : 0;
            if (auto b = budgets.find(budgetKey(sc.id, rows)); b != budgets.end()) {
                r.budgetMs = b->second;
                r.overBudget = r.status == "ok" && percentile(r.warm(), 0.5) > r.budgetMs;
            }
            std::cout << (r.status == "ok" ? "ok" : "ERROR " + r.error) << "  cold " << fmt(r.cold()) << " ms, warm median "
                      << fmt(percentile(r.warm(), 0.5)) << " ms" << (r.overBudget ? "  ** OVER BUDGET **" : "") << std::endl;
            results.push_back(std::move(r));
        }
    }

    // Cross-scenario correctness: same consistency key + same rows => same check value.
    std::vector<std::string> inconsistencies;
    std::map<std::string, std::pair<std::string, std::string>> firstByKey;
    for (const auto& r : results) {
        if (r.key.empty() || r.status != "ok") continue;
        const std::string k = r.key + "@" + std::to_string(r.rows);
        auto [it, inserted] = firstByKey.emplace(k, std::pair{r.id, r.check});
        if (!inserted && it->second.second != r.check)
            inconsistencies.push_back(k + ": " + it->second.first + "=" + it->second.second + " vs " + r.id + "=" + r.check);
    }

    // ---- JSON ----
    std::ofstream js(o.outDir / "results.json");
    js << "{\n  \"generated_utc\": \"" << nowUtc() << "\",\n  \"environment\": {\"os\": \"" << jsonEscape(si.osName)
       << "\", \"cpu\": \"" << jsonEscape(si.cpuName) << "\", \"physical_cores\": " << si.physicalCores
       << ", \"logical_cores\": " << si.logicalCores << ", \"ram_bytes\": " << si.totalRamBytes
       << ", \"compiler\": \"" << si.compiler << "\", \"duckdb\": \"" << data::Database::libraryVersion()
       << "\", \"arrow\": \"" << ARROW_VERSION_STRING << "\", \"duckdb_threads\": " << o.threads
       << ", \"duckdb_memory_limit\": \"" << o.memoryLimit << "\", \"profile\": \"" << o.profile << "\", \"timer_resolution_ms\": " << fmt(timerResolutionMs(), 3) << ", \"reps_warm\": " << o.reps << "},\n  \"results\": [\n";
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        const auto w = r.warm();
        js << "    {\"id\": \"" << r.id << "\", \"group\": \"" << r.group << "\", \"rows\": " << r.rows << ", \"status\": \""
           << r.status << "\", \"error\": \"" << jsonEscape(r.error) << "\", \"threads\": " << r.threads
           << ", \"cold_ms\": " << fmt(r.cold(), 3) << ", \"warm_median_ms\": " << fmt(percentile(w, 0.5), 3)
           << ", \"warm_p95_ms\": " << fmt(percentile(w, 0.95), 3) << ", \"warm_min_ms\": "
           << fmt(w.empty() ? NAN : *std::min_element(w.begin(), w.end()), 3) << ", \"warm_max_ms\": "
           << fmt(w.empty() ? NAN : *std::max_element(w.begin(), w.end()), 3) << ", \"peak_ws_bytes\": " << r.peakWs
           << ", \"baseline_ws_bytes\": " << r.baselineWs << ", \"peak_temp_bytes\": " << r.peakTemp
           << ", \"items\": " << r.items << ", \"bytes\": " << r.bytes << ", \"check\": \"" << jsonEscape(r.check)
           << "\", \"budget_ms\": " << r.budgetMs
           << ", \"warm_median_duckdb_ms\": " << fmt(percentile(warmOf(r.duckdbMs), 0.5), 3)
           << ", \"warm_median_wait_ms\": " << fmt(percentile(warmOf(r.waitMs), 0.5), 3)
           << ", \"warm_median_waits\": " << fmt(percentile(warmOf(r.waits), 0.5), 0)
           << "}" << (i + 1 < results.size() ? "," : "") << "\n";
    }
    js << "  ],\n  \"inconsistencies\": " << inconsistencies.size() << "\n}\n";
    js.close();

    // ---- Markdown ----
    std::ofstream md(o.outDir / "report.md");
    md << "# Phase 0 benchmark report\n\nGenerated " << nowUtc() << " by `eda_bench --suite " << o.suite << " --reps " << o.reps
       << "`.\n\n## Environment\n\n| Item | Value |\n|---|---|\n| OS | " << si.osName << " |\n| CPU | " << si.cpuName
       << " (" << si.physicalCores << " cores / " << si.logicalCores << " threads) |\n| RAM | " << formatBytes(si.totalRamBytes)
       << " (available at start: " << formatBytes(si.availableRamBytes) << ") |\n| Compiler | " << si.compiler
       << " (Release) |\n| DuckDB | " << data::Database::libraryVersion() << " (C API), threads="
       << (o.threads ? std::to_string(o.threads) : std::string("default")) << ", memory_limit=" << o.memoryLimit << ", profile=" << o.profile
       << " |\n| Arrow C++ | " << ARROW_VERSION_STRING << " |\n\n## Methodology\n\n"
       << "* Each scenario runs in a fresh child process with a fresh file-backed DuckDB database. Repetition 1 is reported as "
          "**cold** (cold engine/process; the OS page cache is *not* flushed, so file reads may be cached), the following "
       << o.reps << " repetitions as **warm** (median, p95 by nearest rank, min, max). With few repetitions p95 ≈ max.\n"
       << "* Untimed setup (e.g. importing tables) happens before measurement. Peak working set is sampled every 10 ms "
          "during the timed repetitions only; *baseline* is the working set right before them. Temp = peak DuckDB spill "
          "directory size.\n"
       << "* Every repetition returns a correctness value (integer checksums, row counts or first-row keys). Values must be "
          "identical across repetitions and across scenarios sharing a consistency key (e.g. CSV vs Parquet vs table).\n"
       << "* Cancellation scenarios report the latency from `requestCancel()` to the query returning, not total time.\n"
       << "* Fixtures: deterministic synthetic SCADA (10 columns, 50 turbines, 10-min cadence, ~1% NULL power), a "
          "second table missing ~2% of keys, an irregular met-mast series and a 50-row dimension table.\n\n";
    for (const auto& [rows, ms] : generateMs) md << "Fixture generation for " << rows << " rows: " << fmt(ms / 1000.0, 2) << " s.  \n";
    for (const auto& [rows, b] : fixtureBytes) md << "Fixture files for " << rows << " rows: " << formatBytes(b) << " on disk.  \n";
    md << "\n## Results\n\n| Scenario | Rows | Cold ms | Warm median | p95 | min | max | Throughput | Peak WS MiB (base) | Temp MiB | Check | Status |\n"
          "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---|\n";
    for (const auto& r : results) {
        const auto w = r.warm();
        const double med = percentile(w, 0.5);
        std::string thr = "-";
        if (r.status == "ok" && med > 0 && r.group != "cancel") {
            thr = r.bytes ? fmt(double(r.bytes) / 1048576.0 / (med / 1000.0), 0) + " MB/s"
                          : fmt(double(r.items) / (med / 1000.0) / 1e6, 1) + " M rows/s";
        }
        std::string check = r.check.size() > 48 ? r.check.substr(0, 45) + "..." : r.check;
        md << "| `" << r.id << "`" << (r.threads ? " (t=" + std::to_string(r.threads) + ")" : "") << " | " << r.rows << " | "
           << fmt(r.cold()) << " | " << fmt(med) << " | " << fmt(percentile(w, 0.95)) << " | "
           << fmt(w.empty() ? NAN : *std::min_element(w.begin(), w.end())) << " | "
           << fmt(w.empty() ? NAN : *std::max_element(w.begin(), w.end())) << " | " << thr << " | " << mib(r.peakWs) << " ("
           << mib(r.baselineWs) << ") | " << mib(r.peakTemp) << " | `" << check << "` | "
           << (r.status == "ok" ? (r.overBudget ? "OVER BUDGET (" + fmt(r.budgetMs, 0) + " ms)" : "ok") : "ERROR: " + r.error)
           << " |\n";
    }
    md << "\n## Wait/dispatch overhead (warm medians)\n\nTotal = steady_clock around the scenario; in-DuckDB = time inside "
          "DuckDB C API calls in execute(); wait = time the calling thread slept waiting for DuckDB's worker threads "
          "(execute() pending loop). System timer resolution at start: "
       << fmt(timerResolutionMs(), 3) << " ms.\n\n| Scenario | Total ms | In-DuckDB ms | Wait ms | Waits |\n|---|---:|---:|---:|---:|\n";
    for (const auto& r : results)
        md << "| `" << r.id << "` | " << fmt(percentile(r.warm(), 0.5)) << " | " << fmt(percentile(warmOf(r.duckdbMs), 0.5))
           << " | " << fmt(percentile(warmOf(r.waitMs), 0.5)) << " | " << fmt(percentile(warmOf(r.waits), 0.5), 0) << " |\n";
    md << "\n## Scenario descriptions\n\n";
    for (const Scenario& sc : allScenarios()) md << "* `" << sc.id << "` (" << sc.group << ") — " << sc.description << "\n";
    md << "\n## Correctness cross-checks\n\n";
    if (inconsistencies.empty()) md << "All scenarios sharing a consistency key produced identical check values.\n";
    for (const auto& s : inconsistencies) md << "* **MISMATCH** " << s << "\n";
    md.close();

    const bool anyError = std::any_of(results.begin(), results.end(), [](const auto& r) { return r.status != "ok"; });
    const bool anyOver = std::any_of(results.begin(), results.end(), [](const auto& r) { return r.overBudget; });
    std::cout << "\nReport: " << (o.outDir / "report.md").string() << "\nErrors: " << (anyError ? "yes" : "no")
              << ", checksum mismatches: " << inconsistencies.size() << ", over budget: " << (anyOver ? "yes" : "no") << std::endl;
    return (anyError || !inconsistencies.empty() || anyOver) ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        Options o = parseArgs(argc, argv);
        if (o.profile != "low-spec" && o.profile != "host") throw std::runtime_error("--profile must be low-spec or host");
        // Same policy objects as the app (core/HostSizing.h); explicit --threads/--memory-limit still win.
        const SystemInfo hostInfo = querySystemInfo();
        const HostSizing sizing = o.profile == "low-spec"
            ? lowSpecProfile()
            : sizeForHost(hostInfo.physicalCores ? hostInfo.physicalCores : hostInfo.logicalCores, hostInfo.totalRamBytes);
        if (o.memoryLimit.empty()) o.memoryLimit = sizing.duckdbMemoryLimit();
        if (o.threads <= 0) o.threads = sizing.duckdbThreads;
        if (!o.gateSql.empty()) return runGateSql(o);
        if (!o.makeSamples.empty()) {
            data::DatabaseConfig engine;
            engine.threads = o.threads;
            engine.memoryLimit = o.memoryLimit;
            fs::create_directories(o.makeSamples);
            for (const auto s : data::samples::allSamples()) {
                const auto file = o.makeSamples / (std::string(data::samples::fileStem(s)) + ".csv");
                if (const auto st = data::samples::writeFile(data::samples::sampleSql(s), file, engine); !st.isOk()) {
                    std::cerr << "sample failed: " << st.toString() << std::endl;
                    return 2;
                }
                std::cout << "sample: " << file.string() << std::endl;
            }
            return 0;
        }
        if (!o.makeFixture.empty()) {
            if (o.days == 0) throw std::runtime_error("--make-fixture needs --days");
            data::synthetic::ScadaSpec spec;
            spec.turbines = o.turbines;
            spec.rows = std::uint64_t(o.turbines) * o.days * 144;  // 10-minute cadence
            spec.seed = o.seed;
            data::DatabaseConfig engine;
            engine.threads = o.threads;
            engine.memoryLimit = o.memoryLimit;
            auto gen = data::synthetic::generateFixtureFiles(spec, o.makeFixture, "spike", engine);
            if (!gen) {
                std::cerr << "fixture generation failed: " << gen.status().toString() << std::endl;
                return 2;
            }
            std::cout << "fixture: " << gen->scadaParquet.string() << " (" << spec.rows << " rows, " << spec.turbines
                      << " turbines, " << o.days << " days)" << std::endl;
            return 0;
        }
        return o.child.empty() ? runDriver(o) : runChild(o);
    } catch (const std::exception& e) {
        std::cerr << "eda_bench: " << e.what() << std::endl;
        return 2;
    }
}
