// EDA & ML Intelligence Workbench — application entry point.
//
// Owns engine lifetime and ordering:
//   Logger -> DuckDB Database (session file + spill dir) -> JobManager -> UI.
// Shutdown is the reverse: UI destroyed, jobs cancelled and joined, database
// closed, session files removed.

#include <QApplication>
#include <QTimer>
#include <fstream>
#include <QCommandLineParser>
#include <QDateTime>
#include <QMessageBox>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string_view>
#include <thread>

#include "assistant/AiClient.h"
#include "assistant/AiRouter.h"
#include "assistant/LlamaServer.h"
#include "core/CpuFeatures.h"
#include "core/CrashHandler.h"
#include "core/SafeText.h"
#include "core/DllSearch.h"
#include "core/HostInfo.h"
#include "core/WorkPlanner.h"
#include "core/HostSizing.h"
#include "core/JobManager.h"
#include "core/BuildSignature.h"
#include "core/Logger.h"
#include "core/ProcessMetrics.h"
#include "data/samples/Samples.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "ui/AiSettingsDialog.h"
#include "ui/DataPage.h"
#include "ui/JobsPage.h"
#include "ui/LongJobDialog.h"
#include "ui/JobController.h"
#include "ui/DiagnosticsDialog.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"
#include "ui/ExplorePage.h"
#include "ui/Region.h"
#include "ui/SelfCheck.h"
#include "ui/SuggestionsPanel.h"
#include "ui/charts/ChartView.h"
#include "data/import/CsvImport.h"
#include "data/transform/TextGroups.h"
#include "project/ProjectSession.h"
#include "project/JsonIo.h"
#include "project/Replay.h"
#include "project/RunValidation.h"
#include "workers/TextGroupJob.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTemporaryDir>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h>
#define EDA_GETPID _getpid
#else
#include <unistd.h>
#define EDA_GETPID getpid
#endif

namespace fs = std::filesystem;
using namespace eda;

namespace {

// Removes session directories left behind by crashed runs. A directory whose
// database file is still locked belongs to a running instance and is skipped.
void cleanStaleSessions(const fs::path& workspace, const fs::path& current) {
    std::error_code ec;
    if (!fs::exists(workspace, ec)) return;
    for (const auto& entry : fs::directory_iterator(workspace, ec)) {
        const auto name = entry.path().filename().string();
        if (!entry.is_directory() || name.rfind("session-", 0) != 0 || entry.path() == current) continue;
        const fs::path dbFile = entry.path() / "workspace.duckdb";
        std::error_code rmEc;
        if (fs::exists(dbFile) && !fs::remove(dbFile, rmEc)) continue;  // locked -> in use
        if (rmEc) continue;
        fs::remove_all(entry.path(), rmEc);
        logInfo("app", "Removed stale session", {field("dir", entry.path().generic_string())});
    }
}

}  // namespace

// One place for the version: --version, logs, project files and exported reports.
static constexpr const char* kAppVersion = "1.5.0-rc2";

// A default of the development build (EDAWorkbench.dev.txt next to the exe, see CMakeLists.txt); empty in a release.
static QString devDefault(const QString& key) {
    QFile f(QCoreApplication::applicationDirPath() + QStringLiteral("/EDAWorkbench.dev.txt"));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    for (const QByteArray& line : f.readAll().split('\n'))
        if (const QString s = QString::fromUtf8(line).trimmed(); s.startsWith(key + QLatin1Char('='))) return s.mid(key.size() + 1);
    return {};
}

// --make-sample-project: a ready-to-open project for the release (sample data inside the folder,
// so the project works wherever the release is unzipped).
static int makeSampleProject(const fs::path& dir, const fs::path& csv) {
    std::error_code ec;
    if (csv.empty() || !fs::is_regular_file(csv, ec)) {
        std::fprintf(stderr, "--make-sample-project needs --sample-csv <existing file>\n");
        return 2;
    }
    auto session = project::ProjectSession::create(dir, "Sample project", kAppVersion);
    if (!session) {
        std::fprintf(stderr, "%s\n", session.status().toString().c_str());
        return 1;
    }
    fs::create_directories(dir / "data", ec);
    const fs::path inside = dir / "data" / csv.filename();
    fs::copy_file(csv, inside, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        std::fprintf(stderr, "copy failed: %s\n", ec.message().c_str());
        return 1;
    }
    auto sniff = data::sniffCsv(inside);
    auto src = project::describeSource(inside);
    if (!sniff || !src) {
        std::fprintf(stderr, "sample CSV not readable\n");
        return 1;
    }
    if (!(*session)->registerSource(*src).isOk()) return 1;
    QJsonObject params = project::csvImportParams(data::specFromSniff(*sniff));
    params.insert("name", QString::fromStdWString(csv.stem().wstring()));
    params.insert("storage", "imported");
    auto step = (*session)->appendStep("import.csv", params, {src->id}, "release");
    if (!step) {
        std::fprintf(stderr, "%s\n", step.status().toString().c_str());
        return 1;
    }
    std::printf("sample project created: %s\n", dir.string().c_str());
    return 0;
}

// --write-samples: the built-in samples as CSV files (for the release package).
static int writeSamples(const fs::path& dir) {
    for (const auto s : data::samples::allSamples()) {
        if (Status st = data::samples::writeFile(data::samples::sampleSql(s), dir / (std::string(data::samples::fileStem(s)) + ".csv"), {}); !st.isOk()) {
            std::fprintf(stderr, "%s\n", st.toString().c_str());
            return 1;
        }
    }
    std::printf("samples written: %s\n", dir.string().c_str());
    return 0;
}

// Smoke runs: quitting while a job runs would ask "Cancel it and exit?", and nobody is there to answer.
static void quitWhenIdle(QApplication& app, ui::JobController& jobs) {
    auto* poll = new QTimer(&app);
    QObject::connect(poll, &QTimer::timeout, &app, [&app, &jobs, poll] {
        if (jobs.activeCount() > 0) return;
        poll->stop();
        app.quit();
    });
    poll->start(100);
}

// --smoke: the packaged app imports a CSV into a new project, opens every chart, runs the data checks,
// exports the report (HTML and PDF) and exits.
static void runSmoke(ui::MainWindow& window, QApplication& app, ui::JobController& jobs, const QString& csv, const QString& reportPath, int& rc) {
    struct State {
        QJsonObject report;
        QJsonObject charts;
        int pendingCharts = 0;
        bool checksDone = false, reportStarted = false, finished = false;
        QTemporaryDir dir;  // the project
    };
    auto st = std::make_shared<State>();
    auto finish = [st, &app, &jobs, &rc, reportPath](bool ok, const QString& why) {
        if (st->finished) return;
        st->finished = true;
        st->report.insert("charts", st->charts);
        st->report.insert("passed", ok);
        if (!why.isEmpty()) st->report.insert("error", why);
        if (!reportPath.isEmpty()) {
            QFile f(reportPath);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(st->report).toJson());
        }
        rc = ok ? 0 : 1;
        quitWhenIdle(app, jobs);
    };
    QTimer::singleShot(180000, &app, [finish] { finish(false, "timeout after 180 s"); });
    auto maybeDone = [st, finish, &window] {
        if (st->pendingCharts != 0 || !st->checksDone || st->reportStarted) return;
        st->reportStarted = true;
        for (auto it = st->charts.begin(); it != st->charts.end(); ++it)
            if (!it.value().toObject().value("rendered").toBool()) return finish(false, QStringLiteral("a chart did not render"));
        const QString html = window.exportReport();
        if (html.isEmpty()) return finish(false, QStringLiteral("no report (no project)"));
        auto* poll = new QTimer(&window);  // the job writes the HTML, then the PDF; the 180 s timeout covers a failure
        QObject::connect(poll, &QTimer::timeout, &window, [st, finish, poll, html] {
            QFile pdf(html.chopped(5) + ".pdf");  // .html -> .pdf
            if (!pdf.open(QIODevice::ReadOnly) || !pdf.readAll().trimmed().endsWith("%%EOF")) return;
            poll->stop();
            st->report.insert("report", QJsonObject{{"html_bytes", double(QFileInfo(html).size())}, {"pdf_bytes", double(pdf.size())}});
            finish(true, QString());
        });
        poll->start(200);
    };
    QObject::connect(window.suggestions(), &ui::SuggestionsPanel::checksFinished, &app,
                     [st, maybeDone](const data::DatasetInfo&, const std::vector<data::rules::Suggestion>& list) {
                         st->report.insert("suggestions", int(list.size()));
                         st->checksDone = true;
                         maybeDone();
                     });
    QObject::connect(window.dataPage(), &ui::DataPage::datasetLoaded, &app, [&window, st, maybeDone](const data::DatasetInfo& info) {
        st->report.insert("rows", double(info.rowCount));
        st->report.insert("columns", int(info.columns.size()));
        QTimer::singleShot(0, &window, [&window, st, maybeDone] {
            for (ui::ChartKind k : ui::allChartKinds()) {
                if (!window.explorePage()->canAdd(k)) continue;  // e.g. no time column
                ui::ChartView* v = window.explorePage()->addChart(k);
                const QString name = QString::fromLatin1(ui::toString(k));
                if (!v) {
                    st->charts.insert(name, QJsonObject{{"rendered", false}});
                    continue;
                }
                ++st->pendingCharts;
                QObject::connect(v, &ui::ChartView::rendered, v, [st, v, name, maybeDone] {
                    if (st->charts.contains(name)) return;
                    st->charts.insert(name, QJsonObject{{"rendered", true}, {"ms", v->lastRenderMs()}, {"badge", v->badgeText()}});
                    --st->pendingCharts;
                    maybeDone();
                });
            }
        });
    });
    QObject::connect(&jobs, &ui::JobController::jobUpdated, &app, [finish](const JobSnapshot& job) {
        if (job.state == JobState::Failed) finish(false, QString::fromStdString(job.name + ": " + job.error));
    });
    QTimer::singleShot(0, &window, [&window, st, finish, csv] {
        if (!window.newProject(fs::path(st->dir.filePath("Smoke.edaproj").toStdWString()), "Smoke"))
            return finish(false, QStringLiteral("cannot create a project"));
        window.dataPage()->importFiles({csv}, data::StorageMode::Imported);
    });
}

// --smoke-texts: imports a CSV, groups the texts of its text column (e.g. message) with the installed worker (the AI
// pack next to the exe) and exits. The grouped dataset only appears when the worker succeeded.
static void runTextSmoke(ui::MainWindow& window, QApplication& app, ui::JobController& jobs, const QString& csv, const QString& reportPath, int& rc) {
    auto dir = std::make_shared<QTemporaryDir>();
    auto finish = [&app, &jobs, &rc, reportPath, dir](bool ok, QJsonObject report) {
        if (rc >= 0) return;  // already finished
        report.insert("passed", ok);
        QFile f(reportPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(report).toJson());
        rc = ok ? 0 : 1;
        quitWhenIdle(app, jobs);
    };
    QTimer::singleShot(600000, &app, [finish] { finish(false, {{"error", "timeout after 600 s"}}); });
    QObject::connect(window.dataPage(), &ui::DataPage::datasetLoaded, &app, [&window, finish](const data::DatasetInfo& info) {
        const bool grouped = std::any_of(info.columns.begin(), info.columns.end(),
                                         [](const auto& c) { return c.name == data::transform::kTextGroupColumn; });
        if (grouped) return finish(true, {{"rows", double(info.rowCount)}});
        const auto texts = data::rules::detectRoles(info).texts;
        if (texts.empty()) return finish(false, {{"error", "no text column"}});
        QTimer::singleShot(0, &window, [&window, column = texts.front()] { window.groupTexts(column); });
    });
    QTimer::singleShot(0, &window, [&window, finish, dir, csv] {
        if (!window.newProject(fs::path(dir->filePath("Smoke.edaproj").toStdWString()), "Smoke"))
            return finish(false, {{"error", "cannot create a project"}});
        window.dataPage()->importFiles({csv}, data::StorageMode::Imported);
    });
}

static void attachParentConsole() {
#ifdef _WIN32
    // A GUI program has no console: show the messages in the one it was started from, unless they are redirected.
    if (_fileno(stdout) < 0 && AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        (void)freopen_s(&f, "CONOUT$", "w", stdout);
        (void)freopen_s(&f, "CONOUT$", "w", stderr);
    }
#endif
}

// --selfcheck: writes the report (next to the app, else into the workspace) and prints it. 0 = no problems,
// 1 = problems, 2 = the report could not be written.
static int runSelfCheckCommand(const ui::Services& services, const QString& databaseError, const QString& reportPath, const fs::path& workspace) {
    attachParentConsole();
    const ui::SelfCheckResult result = ui::runSelfCheck(ui::collectSelfCheck(services, databaseError));
    std::printf("%s\n", result.report.toUtf8().constData());
    const QString name = QStringLiteral("eda-system-check.txt");
    QStringList targets{reportPath};
    if (reportPath.isEmpty())
        targets = {QCoreApplication::applicationDirPath() + QLatin1Char('/') + name, QString::fromStdWString((workspace / name.toStdWString()).wstring())};
    const QByteArray bytes = result.report.toUtf8();
    for (const QString& target : targets) {
        QSaveFile f(target);
        if (f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit()) {
            std::printf("Report: %s\n", target.toUtf8().constData());
            return result.passed ? 0 : 1;
        }
    }
    std::fprintf(stderr, "The report could not be written.\n");
    return 2;
}

// --run: replays a recipe without a window (project/Replay.h), then checks the validation rules saved next to it
// (project/RunValidation.h). 0 = done, 1 = failed, 2 = wrong options, 4 = a validation rule failed.
static int runRecipe(const data::DatabaseConfig& dbConfig, const project::ReplayOptions& options) {
    attachParentConsole();
    if (options.recipe.empty() || options.out.empty()) {
        std::fprintf(stderr, "--run <recipe.json or project folder> also needs --out <new folder>\n");
        return 2;
    }
    auto db = data::Database::open(dbConfig);
    auto run = db ? project::replayRecipe(*db, options) : Result<QJsonObject>(db.status());
    if (!run) {
        logError("run", "Recipe run failed", {field("error", logSafeError(run.status().toString()))});
        std::fprintf(stderr, "%s\n", run.status().toString().c_str());
        return 1;
    }
    for (const auto& w : run->value("warnings").toArray()) std::fprintf(stderr, "warning: %s\n", w.toString().toUtf8().constData());
    for (const auto& d : run->value("datasets").toArray()) {
        const QJsonObject o = d.toObject();
        std::printf("%s  %s  %.0f rows\n", o.value("checksum").toString().toUtf8().constData(), o.value("file").toString().toUtf8().constData(),
                    o.value("rows").toDouble());
    }
    std::printf("checksum: %s\n", run->value("checksum").toString().toUtf8().constData());
    // v1.1 C4: the project's validation rules (validation.json next to recipe.json)
    std::error_code ec;
    const std::filesystem::path recipeDir = std::filesystem::is_directory(options.recipe, ec) ? options.recipe : options.recipe.parent_path();
    const QJsonArray ruleSets = project::readValidationRules(recipeDir);
    if (ruleSets.isEmpty()) return 0;
    auto checked = project::validateRun(*db, std::filesystem::absolute(options.out, ec), *run, ruleSets);
    if (!checked) {
        std::fprintf(stderr, "validation: %s\n", checked.status().toString().c_str());
        return 1;
    }
    if (const Status saved = project::detail::writeJsonAtomic(options.out / project::kRunFile, *run); !saved.isOk()) {
        std::fprintf(stderr, "%s\n", saved.toString().c_str());
        return 1;
    }
    for (const auto& line : checked->lines) std::fprintf(stderr, "validation failed: %s\n", line.c_str());
    std::printf("validation: %d dataset(s) checked, %d failed\n", checked->checked, checked->failed);
    return checked->failed ? project::kRunValidationFailed : 0;
}

int main(int argc, char* argv[]) {
    const bool dllSearchRestricted = restrictDllSearch();  // before anything can load a DLL
    if (const std::string why = unsupportedCpuReason(queryCpuFeatures()); !why.empty()) {
        std::fprintf(stderr, "%s\n", why.c_str());
#ifdef _WIN32
        if (argc < 2) MessageBoxA(nullptr, why.c_str(), "EDA Workbench", MB_ICONERROR);  // with options nobody may be there to close it
#endif
        return 3;
    }
    // --run and --selfcheck have nobody to close a message box: wrong options go to stderr instead.
    for (int i = 1; i < argc; ++i)
        if (const std::string_view a = argv[i]; a == "--run" || a.starts_with("--run=") || a.starts_with("--selfcheck")) qputenv("QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES", "1");
    QApplication app(argc, argv);
    QApplication::setApplicationName("EDA Workbench");
    QApplication::setOrganizationName("EDA Workbench");
    QApplication::setApplicationVersion(kAppVersion);
    QLocale::setDefault(ui::regionLocale(QLocale::system()));

    QCommandLineParser parser;
    parser.setApplicationDescription("EDA & ML Intelligence Workbench (Phase 0)");
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption wsOpt("workspace", "Workspace directory.", "dir");
    QCommandLineOption threadsOpt("threads", "DuckDB worker threads (default: physical cores - 1; 2 on 8 GB PCs).", "n");
    QCommandLineOption memOpt("memory-limit", "DuckDB memory limit, e.g. 2GB (default: 40% of RAM; 3 GB on 8 GB PCs).", "size");
    QCommandLineOption profileOpt("resource-profile",
                                  "auto (size from the detected hardware) | low-spec (behave like the minimum "
                                  "supported PC: DuckDB 2 threads / 3 GB, worker 1.5 GB). Default auto.",
                                  "profile", "auto");
    QCommandLineOption logOpt("log-level", "debug | info | warn | error (default info).", "level", "info");
    QCommandLineOption openOpt("open", "Import a CSV/Parquet file at startup (repeatable).", "file");
    QCommandLineOption wPyOpt("worker-python", "Python interpreter of the ML worker venv.", "exe", devDefault("worker-python"));
    QCommandLineOption labelOpt("label-worker", "Folder of the text grouping worker (python_label_worker with its .venv).", "dir",
                                devDefault("label-worker"));
    QCommandLineOption smokeTextsOpt("smoke-texts", "AI pack smoke test: import <csv>, group its text column, write the "
                                                    "report given by --smoke-report and exit (0 = passed).", "csv");
    QCommandLineOption wSrcOpt("worker-src", "Directory containing the eda_worker package.", "dir", devDefault("worker-src"));
    QCommandLineOption wTimeoutOpt("worker-timeout", "Worker job timeout in seconds (default 600).", "seconds", "600");
    QCommandLineOption wReserveOpt("worker-memory-reserve", "Physical memory (MiB) kept free for Windows and this app "
                                   "when budgeting worker memory (default 768).", "MiB", "768");
    QCommandLineOption wCheckOpt("worker-check",
                                 "Run the worker integration check through the GUI's job system, write a JSON report "
                                 "and exit (0 = passed).", "report.json");
    QCommandLineOption smokeOpt("smoke", "Release smoke test: import <csv>, open every chart, run the data checks, write the "
                                         "report given by --smoke-report and exit (0 = all passed).", "csv");
    QCommandLineOption smokeReportOpt("smoke-report", "JSON report of --smoke.", "file");
    QCommandLineOption samplesOpt("write-samples", "Write the built-in sample datasets as CSV files into <dir>, then exit.", "dir");
    QCommandLineOption sampleOpt("make-sample-project", "Create a sample .edaproj folder <dir> importing --sample-csv, then exit.", "dir");
    QCommandLineOption sampleCsvOpt("sample-csv", "CSV for --make-sample-project (copied into the project's data folder).", "file");
    QCommandLineOption assistantOpt("assistant-root",
                                    "Folder with the Assistant (llama.cpp-" + QString(assistant::kLlamaBuild) +
                                        " and models/). Default: <app>/assistant if present, else EDA_TOOLS_ROOT.",
                                    "dir");
    QCommandLineOption noAssistantOpt("no-assistant", "Do not use the Assistant (its actions show as locked).");
    QCommandLineOption runOpt("run", "Run a recipe without a window: <recipe> is a recipe.json (with its sources.json) or a project "
                                     "folder. Writes every dataset as Parquet and run.json with checksums into --out, checks the validation "
                                     "rules saved in the project (validation.json), then exits "
                                     "(0 = done, 4 = a validation rule failed). Only run recipes you trust.", "recipe");
    QCommandLineOption inputOpt("input", "Folder with the source files for --run, found by file name (default: where they were).", "dir");
    QCommandLineOption outOpt("out", "Output folder for --run; must be new or empty.", "dir");
    QCommandLineOption selfCheckOpt("selfcheck", "Check this PC and the installation without a window, write a text report and "
                                                 "exit (0 = no problems).");
    QCommandLineOption selfCheckReportOpt("selfcheck-report", "Report file of --selfcheck (default: eda-system-check.txt next to "
                                                              "the app, else in the workspace).", "file");
    QCommandLineOption crashOpt("crash-test", "Crash on purpose after the window opens, to try the crash report.");
    crashOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    // Test week T2 (eda_feature_bench): startup time = process creation -> window shown and the event loop
    // running; written to <file> in milliseconds, then the app exits.
    QCommandLineOption startupOpt("exit-after-start", "Write the startup time (ms) to <file> once the window is shown, then exit.", "file");
    startupOpt.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOptions({crashOpt, startupOpt, selfCheckOpt, selfCheckReportOpt, wsOpt, threadsOpt, memOpt, profileOpt, logOpt, openOpt, wPyOpt, labelOpt, wSrcOpt, wTimeoutOpt, wReserveOpt, wCheckOpt,
                       smokeOpt, smokeTextsOpt, smokeReportOpt, samplesOpt, sampleOpt, sampleCsvOpt, assistantOpt, noAssistantOpt, runOpt, inputOpt, outOpt});
    parser.process(app);

    if (parser.isSet(samplesOpt)) return writeSamples(parser.value(samplesOpt).toStdWString());
    if (parser.isSet(sampleOpt)) return makeSampleProject(parser.value(sampleOpt).toStdWString(), parser.value(sampleCsvOpt).toStdWString());
    const fs::path workspace =
        parser.isSet(wsOpt)
            ? fs::path(parser.value(wsOpt).toStdWString())
            : fs::path(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdWString()) / "workspace";
    const fs::path session = workspace / ("session-" + std::to_string(EDA_GETPID()));
    const fs::path logFile = workspace / "logs" /
                             ("workbench-" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd").toStdString() + ".jsonl");

    auto& logger = Logger::instance();
    const QString lvl = parser.value(logOpt);
    logger.setMinLevel(lvl == "debug" ? LogLevel::Debug : lvl == "warn" ? LogLevel::Warn
                                                      : lvl == "error" ? LogLevel::Error : LogLevel::Info);
    if (!logger.openFile(logFile)) logger.setStderrEnabled(true);
    installCrashHandler(logFile.parent_path(), kAppVersion);  // an open project's logs folder comes first
    const SystemInfo si = querySystemInfo();
    logInfo("app", "Starting", {field("version", kAppVersion), field("os", si.osName), field("cpu", si.cpuName),
                                field("cpu_features", describe(queryCpuFeatures())),
                                field("logical_cores", static_cast<int>(si.logicalCores)),
                                field("ram_bytes", si.totalRamBytes), field("qt", qVersion())});

    logInfo("app", "Build", {field("signature", checkOwnSignature().label())});  // v1.5 Z8b: official or not, offline check
    if (!dllSearchRestricted) logWarn("app", "The DLL search could not be restricted");
    cleanStaleSessions(workspace, session);

    data::DatabaseConfig dbConfig;
    const auto dbPath = (session / "workspace.duckdb").u8string();  // DuckDB expects UTF-8
    dbConfig.path.assign(dbPath.begin(), dbPath.end());
    dbConfig.tempDirectory = session / "spill";
    // Defaults sized from the detected hardware (core/HostSizing.h); explicit options still win.
    // v1.5 Z1b: Settings > Low-spec mode (next start) acts like --resource-profile low-spec when no profile is given.
    const bool lowSpecSetting = !parser.isSet(profileOpt) &&
        QSettings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("layout.ini"), QSettings::IniFormat)
            .value(ui::kLowSpecModeKey).toBool();
    const HostSizing sizing = parser.value(profileOpt) == "low-spec" || lowSpecSetting
                                  ? lowSpecProfile()
                                  : sizeForHost(si.physicalCores ? si.physicalCores : si.logicalCores, si.totalRamBytes);
    dbConfig.threads = parser.isSet(threadsOpt) ? parser.value(threadsOpt).toInt() : sizing.duckdbThreads;
    dbConfig.memoryLimit = parser.isSet(memOpt) ? parser.value(memOpt).toStdString() : sizing.duckdbMemoryLimit();
    // v1.5 Z1: the spill folder stays in the session (removed with it after a crash); its drive is checked and
    // DuckDB may fill at most half of its free space, keeping 5 GiB and 10 % of the drive for everything else
    const DriveInfo spillDrive = probeDrive(session);
    dbConfig.maxTempDirectorySize = duckdbBytes(spillCapBytes(spillDrive));
    if (!chooseSpillDrive({spillDrive}, 2 * sizing.duckdbMemoryBytes))
        logWarn("app", "Little free space for spilling", {field("free_bytes", spillDrive.freeBytes), field("disk", diskKindName(spillDrive.kind))});
    logInfo("app", "Resource sizing",
            {field("profile", sizing.profile), field("physical_cores", static_cast<int>(si.physicalCores)),
             field("duckdb_threads", dbConfig.threads), field("duckdb_memory_limit", dbConfig.memoryLimit),
             field("worker_heavy_max_bytes", sizing.workerHeavyMaxBytes), field("spill_cap", dbConfig.maxTempDirectorySize),
             field("spill_disk", diskKindName(spillDrive.kind))});
    std::error_code ec;
    fs::create_directories(session, ec);

    // The text grouping worker: --label-worker, else the AI pack next to the exe, else the development one.
    const auto textGroupConfig = [&] {
        workers::TextGroupConfig c;
        const fs::path labelDir = parser.value(labelOpt).toStdWString();
        if (!labelDir.empty()) {  // an empty folder would mean the current one
            c.python = labelDir / ".venv" / "Scripts" / "python.exe";
            c.script = labelDir / "label_job.py";
        }
        if (!parser.isSet(labelOpt))
            if (auto pack = workers::findAiPack(QCoreApplication::applicationDirPath().toStdWString())) c = *pack;
        return c;
    };
    if (parser.isSet(runOpt)) {
        project::ReplayOptions run;
        run.recipe = parser.value(runOpt).toStdWString();
        run.input = parser.value(inputOpt).toStdWString();
        run.out = parser.value(outOpt).toStdWString();
        run.workDir = session / "run";
        run.appVersion = kAppVersion;
        run.textGroups = textGroupConfig();
        const int code = runRecipe(dbConfig, run);  // the database is closed again
        fs::remove_all(session, ec);
        return code;
    }

    // Workers and the local assistant, the same for the window and for --selfcheck.
    const auto configureServices = [&](ui::Services& services) {
        services.resourceProfile = sizing.profile;
        services.machine = plan::machineFor(dbConfig.threads, sizing.duckdbMemoryBytes, spillDrive, probePower());
        services.worker.python = parser.value(wPyOpt).toStdWString();
        services.worker.workerSrc = parser.value(wSrcOpt).toStdWString();
        // Without the development worker (and no explicit one): the one in the AI pack.
        if (!parser.isSet(wPyOpt) && !parser.isSet(wSrcOpt) && !workers::modelCompareUnavailableReason(services.worker).empty())
            workers::useAiPackWorker(QCoreApplication::applicationDirPath().toStdWString(), services.worker);
        services.worker.jobsRoot = session / "worker-jobs";
        services.worker.timeout = std::chrono::seconds(std::max(1, parser.value(wTimeoutOpt).toInt()));
        // Worker memory is budgeted per job from *currently available* memory (see ResourceBudget.h).
        services.worker.memory.reservePhysicalBytes = std::uint64_t(std::max(256, parser.value(wReserveOpt).toInt())) << 20;
        services.worker.memoryWait = std::chrono::seconds(30);
        services.worker.memory.heavy.maxBytes = sizing.workerHeavyMaxBytes;  // defer up to 30 s for memory before rejecting
        services.textGroups = textGroupConfig();
        const auto avail = workers::checkAvailability(services.worker);
        logInfo("app", "ML worker", {field("available", avail.available ? "true" : "false"), field("reason", avail.reason),
                                     field("python", services.worker.python.generic_string())});
        // Tier 1 local assistant (docs/AI_FEATURES.md §6): optional; locked with a reason when missing.
        if (parser.isSet(noAssistantOpt)) {
            services.assistantLockedReason = "the Assistant is turned off (--no-assistant).";
        } else if (si.totalRamBytes && si.totalRamBytes < (7ull << 30)) {
            services.assistantLockedReason = "the Assistant needs a PC with at least 8 GB of RAM.";
        } else {
            fs::path root = parser.value(assistantOpt).toStdWString();
            const fs::path bundled = fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "assistant";
            // Help > Install local assistant… downloads here (v1.0 item 5c).
            const fs::path userRoot =
                fs::path(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdWString()) / "assistant";
            if (root.empty()) {
                std::error_code aec;
                const auto has = [&](const fs::path& r) { return assistant::checkAvailability(assistant::defaultAssistantConfig(r)).available; };
                root = fs::exists(bundled / (std::string("llama.cpp-") + assistant::kLlamaBuild), aec) ? bundled
                       : has(userRoot)                                                               ? userRoot
                                                                                                     : fs::path(devDefault("tools-root").toStdWString());
                if (const QString env = qEnvironmentVariable("EDA_TOOLS_ROOT"); !env.isEmpty() && root != bundled && root != userRoot)
                    root = env.toStdWString();
            }
            auto acfg = assistant::defaultAssistantConfig(root);
            if (root.empty()) acfg.llamaDir = acfg.model = fs::path();  // not the current folder
            acfg.threads = std::clamp(static_cast<int>(si.physicalCores ? si.physicalCores : si.logicalCores), 1, 4);
            acfg.logDir = session;
            const auto a = assistant::checkAvailability(acfg);
            if (a.available) {
                services.assistant = std::make_shared<assistant::LlamaServer>(acfg);
                services.assistantDir = acfg.llamaDir;
            }
            else {
                services.assistantLockedReason = a.reason + " Use Help > Install Assistant… to download it.";
                services.assistantInstallRoot = userRoot;
            }
            logInfo("app", "Assistant", {field("available", a.available ? "true" : "false"), field("detail", a.reason),
                                               field("root", root.generic_string())});
        }
        if (!parser.isSet(noAssistantOpt)) {
            // v1.3 (ADR-017): every feature goes through the router; the mode (Off by default, Settings > AI)
            // decides whether the Assistant's actions are available.
            const QString ini = services.layoutFile.empty()
                                    ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("layout.ini")
                                    : QString::fromStdWString(services.layoutFile.wstring());
            const std::shared_ptr<assistant::IChatBackend> local = services.assistant;
            auto router = std::make_shared<assistant::AiRouter>(local);
            const assistant::AiSettings ai = ui::loadAiSettings(ini);
            router->setSettings(ai);
            router->setCallLog(ui::callLogPath(ini).toStdWString());
            assistant::AiClient::setNetworkOptions(ui::loadNetworkOptions(ini));
            services.ai = router;
            switch (ai.mode) {
                case assistant::AiMode::Off:
                    services.assistant = nullptr;
                    services.assistantLockedReason = "the Assistant is off: choose Local or Cloud in Settings > AI.";
                    break;
                case assistant::AiMode::Local:
                    services.assistant = local ? std::shared_ptr<assistant::IChatBackend>(router) : nullptr;
                    break;
                case assistant::AiMode::Cloud:
                    services.assistant = router;
                    services.assistantLockedReason.clear();
                    break;
            }
            logInfo("app", "AI mode", {field("mode", assistant::toString(ai.mode)), field("label", router->modeLabel())});
        }
    };
    if (parser.isSet(selfCheckOpt)) {
        int code = 1;
        {
            auto db = data::Database::open(dbConfig);
            ui::Services services;
            if (db) services.database = *db;
            services.workspaceDir = session;
            services.logFile = logFile;
            configureServices(services);
            code = runSelfCheckCommand(services, db ? QString() : QString::fromStdString(db.status().toString()),
                                       parser.value(selfCheckReportOpt), workspace);
        }
        fs::remove_all(session, ec);
        return code;
    }

    int rc = 1;
    {
        auto db = data::Database::open(dbConfig);
        if (!db) {
            logError("app", "Cannot open workspace database", {field("error", db.status().toString())});
            std::fprintf(stderr, "%s\n", db.status().toString().c_str());
            // a scripted run has nobody to close a message box
            if (!parser.isSet(smokeOpt) && !parser.isSet(smokeTextsOpt) && !parser.isSet(wCheckOpt))
                QMessageBox::critical(nullptr, "EDA Workbench", QString::fromStdString(db.status().toString()));
            return 1;
        }

        // Thread budget: DuckDB parallelizes each query across `threads`, so one
        // background job at a time avoids oversubscription; a separate
        // interactive lane keeps grid page fetches from queueing behind imports.
        auto jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        data::DatasetCatalog catalog;
        ui::JobController controller(jobs);

        ui::applyTheme(app);
        // The bundled fonts must load (Space Grotesk, Inter, JetBrains Mono): log what Qt has.
        logInfo("app", "Fonts", {field("bundled", ui::theme::loadFonts().join(", ").toStdString()),
                                 field("missing", ui::theme::missingFonts().join(", ").toStdString())});
        {
            ui::Services services{*db, &catalog, &controller, session, logFile};
            if (parser.isSet(smokeOpt) || parser.isSet(smokeTextsOpt)) services.layoutFile = session / "layout.ini";  // keeps the user's layout and recent projects out of it
            configureServices(services);
            // v1.3 K7: the first start asks how to use the Assistant (never in a scripted run); Off stays the default.
            const bool interactive = QGuiApplication::platformName() == QLatin1String("windows") && !parser.isSet(smokeOpt) &&
                                     !parser.isSet(smokeTextsOpt) && !parser.isSet(wCheckOpt) && !parser.isSet(startupOpt);
            bool openAiSettings = false;
            bool offerDownload = false;  // v1.5 L4: Local chosen and the model not downloaded yet
            if (interactive && services.ai) {
                const QString ini = services.layoutFile.empty()
                                        ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("layout.ini")
                                        : QString::fromStdWString(services.layoutFile.wstring());
                if (!ui::aiModeChosen(ini)) {
                    ui::AiFirstRunDialog first(services.ai->hasLocal());
                    first.exec();
                    assistant::AiSettings a = ui::loadAiSettings(ini);
                    a.mode = first.choice();
                    if (a.mode == assistant::AiMode::Cloud && a.cloud.baseUrl.empty()) a.cloud = assistant::findPreset("anthropic")->spec;
                    ui::saveAiSettings(ini, a);
                    openAiSettings = a.mode == assistant::AiMode::Cloud;  // the key comes next
                    offerDownload = a.mode == assistant::AiMode::Local && !services.ai->hasLocal();
                    services.ai->setSettings(a);
                    const bool on = a.mode == assistant::AiMode::Cloud || (a.mode == assistant::AiMode::Local && services.ai->hasLocal());
                    services.assistant = on ? std::shared_ptr<assistant::IChatBackend>(services.ai) : nullptr;
                    if (on) services.assistantLockedReason.clear();
                }
            }
            ui::MainWindow window(services);
            window.show();
            if (openAiSettings) QTimer::singleShot(0, &window, [&window] { window.showAiSettings(); });
            if (offerDownload) QTimer::singleShot(0, &window, [&window] { window.installAssistant(); });
            // a scripted or windowless run has nobody to close a message box
            setCrashMessageBox(QGuiApplication::platformName() == QLatin1String("windows") && !parser.isSet(smokeOpt) &&
                               !parser.isSet(smokeTextsOpt) && !parser.isSet(wCheckOpt));
            // v1.1 A6: the tour once at the first start (never in a scripted run)
            if (QGuiApplication::platformName() == QLatin1String("windows") && !parser.isSet(smokeOpt) && !parser.isSet(smokeTextsOpt) &&
                !parser.isSet(wCheckOpt))
                QTimer::singleShot(0, &window, [&window] { window.startTourOnFirstStart(); });
            if (parser.isSet(crashOpt))
                QTimer::singleShot(1000, &window, [] {
                    logWarn("app", "Crashing on purpose (--crash-test)");
                    volatile int* volatile nowhere = nullptr;
                    *nowhere = 1;
                });
            QStringList toOpen = parser.values(openOpt);
            if (!toOpen.isEmpty()) window.dataPage()->importFiles(toOpen, data::StorageMode::Imported);
            int checkRc = -1;
            if (parser.isSet(wCheckOpt)) {
                // Scripted end-to-end check: exactly the code path of Help → Diagnostics → Run worker integration check.
                const std::filesystem::path reportPath = parser.value(wCheckOpt).toStdWString();
                QTimer::singleShot(0, &window, [&window, reportPath, &checkRc, &app] {
                    window.diagnostics()->runWorkerCheck([reportPath, &checkRc, &app](const workers::WorkerCheckReport& r,
                                                                                   const JobSnapshot& snap) {
                        std::ofstream(reportPath) << r.toJson();
                        logInfo("app", "Worker check finished", {field("passed", r.passed ? "true" : "false"),
                                                                 field("job_state", toString(snap.state))});
                        checkRc = r.passed && snap.state == JobState::Completed ? 0 : 1;
                        app.quit();
                    });
                });
            }
            if (parser.isSet(startupOpt)) {
                QTimer::singleShot(0, &window, [&app, file = parser.value(startupOpt)] {
                    FILETIME created{}, exited{}, kernel{}, user{}, now{};
                    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
                    GetSystemTimePreciseAsFileTime(&now);
                    const auto ticks = [](const FILETIME& f) { return (std::uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
                    std::ofstream(file.toStdWString()) << double(ticks(now) - ticks(created)) / 1e4;  // 100 ns ticks -> ms
                    app.quit();
                });
            }
            int smokeRc = -1;
            if (parser.isSet(smokeOpt)) runSmoke(window, app, controller, parser.value(smokeOpt), parser.value(smokeReportOpt), smokeRc);
            if (parser.isSet(smokeTextsOpt)) runTextSmoke(window, app, controller, parser.value(smokeTextsOpt), parser.value(smokeReportOpt), smokeRc);
            rc = app.exec();
            if (checkRc >= 0) rc = checkRc;
            if (smokeRc >= 0) rc = smokeRc;
        }
        jobs->shutdown();  // cancels and joins before the database closes
    }

    fs::remove_all(session, ec);
    logInfo("app", "Exited", {field("exit_code", rc), field("session_removed", ec ? "false" : "true")});
    return rc;
}
