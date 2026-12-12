// Phase V gate: interactive chart latency at 5M rows under the low-spec profile (DuckDB 2 threads,
// 3 GB), measured on the real chart widgets (offscreen Qt). Each sample is the time from the user
// action (zoom/pan request, histogram brush) until the chart has re-queried DuckDB and repainted,
// including the explorer's 40 ms debounce. Budget: p95 < 100 ms.
//   eda_chart_bench --parquet bench_5000000_scada.parquet --out charts.md [--samples 30]
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "core/HostSizing.h"
#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "ui/JobController.h"
#include "ui/Services.h"
#include "ui/charts/DensityView.h"
#include "ui/charts/HistogramView.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/TimeSeriesExplorer.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::ui;

namespace {

bool waitFor(const std::function<bool()>& pred, int timeoutMs = 60000) {
    QElapsedTimer t;
    t.start();
    while (!pred() && t.elapsed() < timeoutMs) QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
    return pred();
}

struct Stats {
    double p50 = 0, p95 = 0, max = 0;
    std::size_t n = 0;
};
Stats stats(std::vector<double> v) {
    Stats s;
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    s.n = v.size();
    s.p50 = v[v.size() / 2];
    s.p95 = v[std::min(v.size() - 1, std::size_t(double(v.size()) * 0.95))];
    s.max = v.back();
    return s;
}

// Time from `action` until `view` emitted rendered() (and is idle).
double measure(ChartView* view, const std::function<void()>& action) {
    const int before = view->renders();
    QElapsedTimer t;
    t.start();
    action();
    waitFor([&] { return view->renders() > before && !view->isBusy(); });
    return double(t.nsecsElapsed()) / 1e6;
}

}  // namespace

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    std::string parquet, outFile;
    int samples = 30;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--parquet") parquet = argv[++i];
        else if (a == "--out") outFile = argv[++i];
        else if (a == "--samples") samples = std::atoi(argv[++i]);
    }
    if (parquet.empty()) {
        std::cerr << "usage: eda_chart_bench --parquet f.parquet --out charts.md [--samples 30]\n";
        return 2;
    }
    const fs::path work = fs::temp_directory_path() / ("eda_chart_bench_" + std::to_string(QCoreApplication::applicationPid()));
    fs::create_directories(work);
    data::DatabaseConfig cfg;
    cfg.path = (work / "charts.duckdb").string();
    cfg.tempDirectory = work / "spill";
    cfg.threads = lowSpecProfile().duckdbThreads;
    cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();

    std::string report;
    int rc = 0;
    {
        auto db = *data::Database::open(cfg);
        auto jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        JobController controller(jobs);
        data::DatasetCatalog catalog;
        Services services{db, &catalog, &controller, work, {}};
        auto conn = *data::Connection::connect(db);
        auto ds = catalog.importFile(conn, fs::path(parquet), {});
        if (!ds) {
            std::cerr << ds.status().toString() << "\n";
            return 1;
        }
        SelectionModel selection;
        std::mt19937 rng(42);

        // time-series explorer: 3 series, 1,200 px wide
        TimeSeriesExplorer ts(services, &selection, *ds);
        ts.resize(1400, 900);
        ts.show();
        QElapsedTimer open;
        open.start();
        if (!waitFor([&] { return ts.hasData() && !ts.isBusy(); })) {
            std::cerr << "time series did not load\n";
            return 1;
        }
        const double firstPaintMs = double(open.nsecsElapsed()) / 1e6;
        // the explorer builds its two summary levels in the background after opening
        if (!waitFor([&] { return ts.summariesReady() && !ts.isBusy(); }, 120000)) {
            std::cerr << "time-series summaries not ready\n";
            return 1;
        }
        const double summariesMs = double(open.nsecsElapsed()) / 1e6;
        const auto [f0, f1] = ts.fullRange();
        std::vector<double> zoom, pan, zoomQuery, zoomPaint, zoomQueue;
        for (int i = 0; i < samples; ++i) {
            std::uniform_real_distribution<double> width(0.002, 1.0), start(0.0, 1.0);
            const double w = (f1 - f0) * width(rng);
            const double a = f0 + (f1 - f0 - w) * start(rng);
            zoom.push_back(measure(&ts, [&] { ts.setRange(a, a + w); }));
            zoomQuery.push_back(ts.lastQueryMs());
            zoomPaint.push_back(ts.lastPaintMs());
            zoomQueue.push_back(ts.lastQueueMs());
            const auto [c0, c1] = ts.range();
            const double shift = (c1 - c0) * 0.25 * (i % 2 ? 1 : -1);
            pan.push_back(measure(&ts, [&] { ts.setRange(c0 + shift, c1 + shift); }));
        }

        // histogram brush (the histogram and a linked density both re-query with selection counts)
        HistogramView hist(services, &selection, *ds, "wind_speed");
        hist.resize(900, 500);
        hist.show();
        DensityView dens(services, &selection, *ds);
        dens.resize(900, 600);
        dens.show();
        waitFor([&] { return !hist.isBusy() && !hist.data().counts.empty() && !dens.isBusy() && !dens.data().bins.empty(); });
        std::vector<double> brushHist, brushLinked;
        for (int i = 0; i < samples; ++i) {
            std::uniform_real_distribution<double> lo(0.0, 15.0), len(0.5, 6.0);
            const double a = lo(rng), b = a + len(rng);
            const int hb = hist.renders(), db0 = dens.renders();
            QElapsedTimer t;
            t.start();
            hist.brush(a, b);
            waitFor([&] { return hist.renders() > hb && !hist.isBusy(); });
            brushHist.push_back(double(t.nsecsElapsed()) / 1e6);
            waitFor([&] { return dens.renders() > db0 && !dens.isBusy(); });
            brushLinked.push_back(double(t.nsecsElapsed()) / 1e6);
        }

        const Stats z = stats(zoom), p = stats(pan), bh = stats(brushHist), bl = stats(brushLinked);
        const Stats zq = stats(zoomQuery), zp = stats(zoomPaint), zw = stats(zoomQueue);
        std::fprintf(stderr, "[charts] zoom split: query p50 %.1f p95 %.1f ms; paint p50 %.1f p95 %.1f ms\n", zq.p50, zq.p95, zp.p50, zp.p95);
        const bool pass = z.p95 < 100 && p.p95 < 100 && bh.p95 < 100;
        char buf[2048];
        std::snprintf(buf, sizeof buf,
                      "## Chart interaction latency (eda_chart_bench)\n\n"
                      "Dataset: %llu rows (imported Parquet), DuckDB low-spec profile (threads=%d, memory_limit=%s). "
                      "Each sample: user action → DuckDB re-query → repaint (incl. the 20 ms zoom/pan debounce). Budget p95 < 100 ms.\n\n"
                      "| Interaction | n | p50 ms | p95 ms | max ms |\n|---|---:|---:|---:|---:|\n"
                      "| Time series zoom (random window 0.2–100 %%, 3 series) | %zu | %.1f | %.1f | %.1f |\n"
                      "| Time series pan (±25 %% of the window) | %zu | %.1f | %.1f | %.1f |\n"
                      "| Histogram brush (histogram with selection counts) | %zu | %.1f | %.1f | %.1f |\n"
                      "| Brush → linked power-curve density updated (informational) | %zu | %.1f | %.1f | %.1f |\n\n"
                      "Opening the time-series explorer: first paint %.0f ms; all summary levels ready after %.0f ms (built once in the "
                      "background; before that, zoom/pan query the rows).\n\n"
                      "Gate (zoom, pan, brush p95 < 100 ms): **%s**\n",
                      static_cast<unsigned long long>(ds->rowCount), cfg.threads, cfg.memoryLimit.c_str(), z.n, z.p50, z.p95, z.max, p.n,
                      p.p50, p.p95, p.max, bh.n, bh.p50, bh.p95, bh.max, bl.n, bl.p50, bl.p95, bl.max, firstPaintMs, summariesMs,
                      pass ? "PASS" : "FAIL");
        report = buf;
        rc = pass ? 0 : 3;
        jobs->shutdown();
    }
    std::cout << report;
    if (!outFile.empty()) std::ofstream(outFile) << report;
    std::error_code ec;
    fs::remove_all(work, ec);
    return rc;
}
