// eda_ui_bench — GUI responsiveness under load, using the application's own
// JobController / QueryTableModel / UiLagProbe (offscreen Qt platform).
//
//   eda_ui_bench --csv <scada.csv> --parquet <scada.parquet> --out <file.md> [--samples 20]
//
// Measures:
//  1. GUI event-loop lag (10 ms probe) while a CSV import runs on the background lane.
//  2. Grid page latency (request -> dataChanged) for random pages of an imported
//     table, both while the import runs ("under load") and afterwards ("idle").
//  3. Cancellation latency of a second import cancelled 1 s after it starts.

#include <QApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include "core/JobManager.h"
#include "core/ProcessMetrics.h"
#include "data/catalog/DatasetCatalog.h"
#include "ui/JobController.h"
#include "ui/MetricsMonitor.h"
#include "ui/QueryTableModel.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::ui;

namespace {

double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const auto rank = static_cast<std::size_t>(std::ceil(p * double(v.size())));
    return v[std::clamp<std::size_t>(rank, 1, v.size()) - 1];
}

void spin(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
}

// Requests one random page and returns ms until it is served (-1 on timeout).
double pageLatency(QueryTableModel& model, std::uint64_t rows) {
    const int row = int(QRandomGenerator::global()->bounded(quint64(rows)));
    QElapsedTimer t;
    t.start();
    model.data(model.index(row, 0), Qt::DisplayRole);
    while (t.elapsed() < 30000) {
        if (model.data(model.index(row, 0), Qt::DisplayRole).toString() != QStringLiteral("…")) return double(t.nsecsElapsed()) / 1e6;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
    }
    return -1;
}

}  // namespace

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QString csv, parquet, outFile;
    int samples = 20;
    for (int i = 1; i + 1 < argc; ++i) {
        const QString a = argv[i];
        if (a == "--csv") csv = argv[++i];
        else if (a == "--parquet") parquet = argv[++i];
        else if (a == "--out") outFile = argv[++i];
        else if (a == "--samples") samples = std::atoi(argv[++i]);
    }
    if (csv.isEmpty() || parquet.isEmpty()) {
        std::cerr << "usage: eda_ui_bench --csv f.csv --parquet f.parquet --out report.md\n";
        return 2;
    }

    const fs::path work = fs::temp_directory_path() / ("eda_ui_bench_" + std::to_string(QCoreApplication::applicationPid()));
    fs::create_directories(work);
    const SystemInfo si = querySystemInfo();
    data::DatabaseConfig cfg;
    cfg.path = (work / "ui.duckdb").string();
    cfg.tempDirectory = work / "spill";
    cfg.threads = int(si.logicalCores);
    cfg.memoryLimit = std::to_string(std::max<std::uint64_t>(1024, si.totalRamBytes / 1048576 * 4 / 10)) + "MiB";

    std::string report;
    {
        auto db = *data::Database::open(cfg);
        auto jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        JobController controller(jobs);
        data::DatasetCatalog catalog;
        Services services{db, &catalog, &controller, work, {}};

        // Untimed: import the Parquet file so the grid has a large table to page through.
        auto conn = *data::Connection::connect(db);
        auto grid = catalog.importFile(conn, parquet.toStdWString(), {});
        if (!grid) {
            std::cerr << grid.status().toString() << "\n";
            return 1;
        }
        QueryTableModel model(services);
        model.setDataset(*grid);

        auto runImport = [&](bool cancelAfter1s, double& importMs, double& cancelMs, std::vector<double>& loadLatencies,
                             UiLagProbe& probe) {
            std::atomic<bool> done{false};
            JobId id = controller.submit("bench import", JobLane::Background,
                [&, db](JobContext& ctx) -> Status {
                    EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(db));
                    data::ExecuteOptions o;
                    o.token = &ctx.token();
                    o.progress = ctx.progressFn();
                    data::ImportOptions io;
                    return catalog.importFile(c, csv.toStdWString(), io, o).status();
                },
                [&](const JobSnapshot&) { done = true; });
            QElapsedTimer t;
            t.start();
            probe.reset();
            while (!done) {
                if (cancelAfter1s && t.elapsed() > 1000) {
                    controller.cancel(id);
                    cancelAfter1s = false;
                }
                if (!cancelAfter1s && loadLatencies.size() < std::size_t(samples) && !done) {
                    const double l = pageLatency(model, grid->rowCount);
                    if (l >= 0 && !done) loadLatencies.push_back(l);
                }
                spin(100);
            }
            const auto snap = *jobs->snapshot(id);
            importMs = snap.runMs;
            cancelMs = snap.cancelLatencyMs;
            return snap.state;
        };

        UiLagProbe probe(10, 100000);
        probe.start();
        double importMs = 0, cancelMs = 0;
        std::vector<double> underLoad;
        const JobState s1 = runImport(false, importMs, cancelMs, underLoad, probe);
        const double lagP50 = probe.percentileLagMs(0.5), lagP95 = probe.percentileLagMs(0.95),
                     lagP99 = probe.percentileLagMs(0.99), lagMax = probe.maxLagMs();
        const int lagN = probe.sampleCount();

        std::vector<double> idle;
        for (int i = 0; i < samples; ++i) idle.push_back(pageLatency(model, grid->rowCount));

        double importMs2 = 0, cancelMs2 = 0;
        std::vector<double> ignore;
        const JobState s2 = runImport(true, importMs2, cancelMs2, ignore, probe);
        jobs->shutdown();

        char buf[2048];
        std::snprintf(buf, sizeof(buf),
            "## GUI responsiveness (eda_ui_bench)\n\n"
            "Grid table: %llu rows (imported Parquet). Background job: CSV import of `%s` (%s).\n\n"
            "| Metric | Value |\n|---|---|\n"
            "| CSV import on background lane | %.2f s (%s) |\n"
            "| GUI event-loop lag during import (10 ms probe, %d samples) | p50 %.2f ms · p95 %.2f ms · p99 %.2f ms · max %.2f ms |\n"
            "| Grid page latency **under load** (%zu random pages) | median %.1f ms · p95 %.1f ms · max %.1f ms |\n"
            "| Grid page latency **idle** (%zu random pages) | median %.1f ms · p95 %.1f ms · max %.1f ms |\n"
            "| Cancel import 1 s after start | %s, cancel latency %.1f ms |\n",
            (unsigned long long)grid->rowCount, fs::path(csv.toStdWString()).filename().string().c_str(),
            formatBytes(fs::file_size(csv.toStdWString())).c_str(), importMs / 1000.0, toString(s1), lagN, lagP50, lagP95,
            lagP99, lagMax, underLoad.size(), pct(underLoad, 0.5), pct(underLoad, 0.95), pct(underLoad, 1.0), idle.size(),
            pct(idle, 0.5), pct(idle, 0.95), pct(idle, 1.0), toString(s2), cancelMs2);
        report = buf;
    }
    std::error_code ec;
    fs::remove_all(work, ec);
    std::cout << report;
    if (!outFile.isEmpty()) std::ofstream(outFile.toStdWString()) << report;
    return 0;
}
