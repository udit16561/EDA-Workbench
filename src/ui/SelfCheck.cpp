#include "ui/SelfCheck.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryFile>
#include <QVBoxLayout>

#include <arrow/config.h>

#include "core/BuildSignature.h"
#include "core/CpuFeatures.h"
#include "core/DllImports.h"
#include "core/ProcessMetrics.h"
#include "core/SignedManifest.h"
#include "data/duckdb/DuckDb.h"
#include "ui/JobController.h"
#include "workers/ModelCompare.h"
#include "workers/TextGroupJob.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace eda::ui {
namespace fs = std::filesystem;

namespace {

QString q(const std::string& s) { return QString::fromStdString(s); }
QString q(const fs::path& p) { return QDir::toNativeSeparators(QString::fromStdWString(p.wstring())); }

// Empty, or why nothing can be written there. Creates the folder, because the app does that too.
QString writeProblem(const fs::path& dir) {
    if (!QDir().mkpath(q(dir))) return QStringLiteral("the folder cannot be created");
    QTemporaryFile f(QDir(q(dir)).filePath(QStringLiteral("eda-check-XXXXXX.tmp")));
    if (!f.open()) return f.errorString();
    if (f.write("ok", 2) != 2 || !f.flush()) return f.errorString();
    return {};
}

}  // namespace

QString hideHomeFolder(QString text, const QString& home) {
    if (QDir::cleanPath(home).size() < 4) return text;  // not a drive root
    text.replace(QDir::toNativeSeparators(QDir::cleanPath(home)), QStringLiteral("%USERPROFILE%"), Qt::CaseInsensitive);
    text.replace(QDir::cleanPath(home), QStringLiteral("%USERPROFILE%"), Qt::CaseInsensitive);
    return text;
}

SelfCheckInput collectSelfCheck(const Services& services, const QString& databaseError) {
    SelfCheckInput in;
    in.appVersion = QCoreApplication::applicationVersion();
    in.appDir = QCoreApplication::applicationDirPath().toStdWString();
    in.assistantDir = services.assistantDir;
    in.databaseError = databaseError;
    const auto location = [](QStandardPaths::StandardLocation l) { return fs::path(QStandardPaths::writableLocation(l).toStdWString()); };
    in.folders = {{QStringLiteral("Workspace"), services.workspaceDir, true},
                  {QStringLiteral("Settings"), location(QStandardPaths::AppConfigLocation), true},
                  {QStringLiteral("Temporary files"), QDir::tempPath().toStdWString(), true},
                  {QStringLiteral("Documents"), location(QStandardPaths::DocumentsLocation), false},
                  {QStringLiteral("App"), in.appDir, false}};
    for (const QScreen* s : QGuiApplication::screens())
        in.screens << QStringLiteral("%1 x %2 pixels, scaling %3%, %4 dpi")
                          .arg(qRound(s->size().width() * s->devicePixelRatio()))
                          .arg(qRound(s->size().height() * s->devicePixelRatio()))
                          .arg(qRound(s->devicePixelRatio() * s->logicalDotsPerInch() / 96.0 * 100.0))
                          .arg(qRound(s->logicalDotsPerInch() * s->devicePixelRatio()));
    const auto feature = [&in](const QString& name, const std::string& reason) {
        if (reason.empty()) in.unlocked << name;
        else in.locked << name + QStringLiteral(": ") + q(reason);
    };
    feature(QStringLiteral("Import, data checks, charts, statistics, report"), databaseError.isEmpty() ? std::string() : "the database cannot be opened.");
    feature(QStringLiteral("Group similar texts"), workers::textGroupUnavailableReason(services.textGroups));
    feature(QStringLiteral("Read PDF files"), workers::pdfUnavailableReason(services.textGroups));
    feature(QStringLiteral("Check labels"), workers::labelIssuesUnavailableReason(services.textGroups));
    feature(QStringLiteral("Clusters with HDBSCAN, agglomerative or DBSCAN"), workers::packClustersUnavailableReason(services.textGroups));  // v1.2 U1
    feature(QStringLiteral("Unusual rows with Isolation Forest or LOF"), workers::packAnomaliesUnavailableReason(services.textGroups));  // v1.2 U2
    feature(QStringLiteral("Maps with UMAP or t-SNE"), workers::packMapUnavailableReason(services.textGroups));  // v1.2 U3
    feature(QStringLiteral("Near-duplicates and search by meaning"), workers::similarTextsUnavailableReason(services.textGroups));  // v1.2 U4d/e
    feature(QStringLiteral("Log templates"), workers::logTemplatesUnavailableReason(services.textGroups));  // v1.2 U5
    feature(QStringLiteral("Compare models"), workers::modelCompareUnavailableReason(services.worker));
    const std::string assistantReason =
        services.assistant ? std::string() : services.assistantLockedReason.empty() ? std::string("not installed.") : services.assistantLockedReason;
    feature(QStringLiteral("Explain and Recommend (Assistant)"), assistantReason);
    feature(QStringLiteral("Ask (Assistant, beta)"), assistantReason);  // v1.1 R2 (QUESTIONS #71)
    return in;
}

SelfCheckResult runSelfCheck(const SelfCheckInput& in) {
    SelfCheckResult r;
    QString out;
    const auto line = [&out](const QString& s = {}) { out += s + QLatin1Char('\n'); };
    const auto item = [&line](const QString& name, const QString& value) { line(QStringLiteral("  %1: %2").arg(name, value)); };
    const auto problem = [&](const QString& s) {
        r.problems << s;
        line(QStringLiteral("  PROBLEM: ") + s);
    };

    const SystemInfo si = querySystemInfo();
    const CpuFeatures cpu = queryCpuFeatures();
    line(QStringLiteral("This PC"));
    item(QStringLiteral("Windows"), QSysInfo::prettyProductName() + QStringLiteral(", build ") + QSysInfo::kernelVersion());
    item(QStringLiteral("Processor"), q(si.cpuName).trimmed() + QStringLiteral(", %1 cores, %2 threads").arg(si.physicalCores).arg(si.logicalCores));
    item(QStringLiteral("Processor features"), q(describe(cpu)));
    if (const std::string why = unsupportedCpuReason(cpu); !why.empty()) problem(q(why));
    item(QStringLiteral("Memory"), q(formatBytes(si.totalRamBytes)) + QStringLiteral(", ") + q(formatBytes(si.availableRamBytes)) + QStringLiteral(" free"));
    if (si.totalRamBytes && si.totalRamBytes < (7ull << 30)) line(QStringLiteral("  NOTE: less than the supported minimum of 8 GB"));
    for (const QString& s : in.screens) item(QStringLiteral("Screen"), s);
    const QLocale locale = QLocale::system();
    item(QStringLiteral("Region"), locale.name() + QStringLiteral(", decimal sign \"") + locale.decimalPoint() + QLatin1Char('"'));
#ifdef _WIN32
    item(QStringLiteral("App code page"), QString::number(GetACP()) + (GetACP() == 65001 ? QStringLiteral(" (UTF-8)") : QString()));
    if (GetACP() != 65001)  // the manifest (cmake/windows-utf8.manifest) is not used: Windows before 1903
        line(QStringLiteral("  NOTE: this Windows is too old for file names in every language (Windows 10 version 1903 or newer is needed)"));
#endif

    line();
    line(QStringLiteral("Folders"));
    for (const SelfCheckFolder& f : in.folders) {
        if (f.path.empty()) continue;
        // Only a required folder is created; any other one that does not exist is only reported.
        std::error_code ec;
        const bool exists = fs::is_directory(f.path, ec);
        const QString why = f.required || exists ? writeProblem(f.path) : QStringLiteral("the folder does not exist");
        const QString where = f.name + QStringLiteral(" folder ") + q(f.path);
        if (why.isEmpty()) line(QStringLiteral("  %1: can be written").arg(where));
        else if (f.required) problem(QStringLiteral("%1 cannot be written: %2").arg(where, why));
        else line(QStringLiteral("  %1: read-only for this user (%2)").arg(where, why));
        const fs::space_info space = fs::space(f.path, ec);
        if (why.isEmpty() && f.required && !ec && space.available < (1ull << 30))
            line(QStringLiteral("  NOTE: only %1 free on the drive of the %2 folder").arg(q(formatBytes(space.available)), f.name));
    }

    line();
    line(QStringLiteral("Program files (every imported DLL and function)"));
    const fs::path pack = in.appDir / "aipack";
    std::error_code ec;
    const auto scan = [&](const QString& name, const fs::path& dir, const std::vector<fs::path>& extra, const std::vector<fs::path>& skip) {
        const ImportScan s = scanImports(dir, extra, skip);
        line(QStringLiteral("  %1: %2 files, %3 imports checked").arg(name).arg(s.files).arg(s.imports));
        if (s.files == 0) problem(name + QStringLiteral(": no program files were found in ") + q(dir));
        int shown = 0;
        for (const auto& f : s.unreadable) problem(name + QStringLiteral(": cannot be read: ") + q(f));
        for (const auto& m : s.missing) {
            if (m.optional) {
                if (++shown <= 10) line(QStringLiteral("  NOTE: ") + q(m.text()));
            } else {
                problem(q(m.text()));
            }
        }
    };
    scan(QStringLiteral("App"), in.appDir, {in.appDir}, {pack, in.appDir / "assistant"});

    const bool packFolder = fs::exists(pack, ec);
    const bool packComplete = workers::findAiPack(in.appDir).has_value();
    if (packFolder) scan(QStringLiteral("AI pack"), pack, foldersWithDlls(pack), {});
    if (!in.assistantDir.empty()) scan(QStringLiteral("Assistant"), in.assistantDir, {in.assistantDir}, {});

    line();
    line(QStringLiteral("Add-ons"));
    item(QStringLiteral("AI pack"), packComplete ? QStringLiteral("installed") : packFolder ? QStringLiteral("incomplete") : QStringLiteral("not installed (optional)"));
    if (packFolder && !packComplete) problem(QStringLiteral("the AI pack is incomplete: delete the folder aipack and unzip the pack again."));
    if (packComplete) {  // v1.5 Z8b: its signed manifest (hashes only in builds without the release key)
        const auto check = manifest::checkFolder(pack, manifest::builtInPublicKey());
        if (!check.ok())
            problem(QStringLiteral("the AI pack was changed after its release or is not an official one (%1): delete the folder aipack and unzip the pack again.")
                        .arg(q(check.failures.front())));
    }
    item(QStringLiteral("Assistant"), in.assistantDir.empty() ? QStringLiteral("not available (optional)") : QStringLiteral("installed"));

    line();
    line(QStringLiteral("Features"));
    if (!in.databaseError.isEmpty()) problem(QStringLiteral("the database cannot be opened: ") + in.databaseError);
    for (const QString& f : in.unlocked) line(QStringLiteral("  available  ") + f);
    for (const QString& f : in.locked) line(QStringLiteral("  locked     ") + f);

    r.passed = r.problems.isEmpty();
    QString head = QStringLiteral("EDA Workbench %1 - system check, %2\n").arg(in.appVersion, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    head += QStringLiteral("Qt %1, DuckDB %2, Arrow %3\n").arg(QString::fromLatin1(qVersion()), q(data::Database::libraryVersion()), QString::fromLatin1(ARROW_VERSION_STRING));
    head += QStringLiteral("Build: %1\n").arg(q(checkOwnSignature().label()));  // v1.5 Z8b
    head += r.passed ? QStringLiteral("Result: OK\n\n") : QStringLiteral("Result: problems found: %1\n\n").arg(r.problems.size());
    r.report = hideHomeFolder(head + out, QDir::homePath());
    for (QString& p : r.problems) p = hideHomeFolder(p, QDir::homePath());
    return r;
}

SelfCheckDialog::SelfCheckDialog(Services services, QWidget* parent) : QDialog(parent), services_(std::move(services)) {
    setObjectName("selfCheckDialog");
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("System check"));
    resize(820, 620);
    auto* layout = new QVBoxLayout(this);
    summary_ = new QLabel(tr("Checking this PC and the program files…"), this);
    summary_->setObjectName("selfCheckSummary");
    summary_->setWordWrap(true);
    layout->addWidget(summary_);
    text_ = new QPlainTextEdit(this);
    text_->setObjectName("selfCheckReport");
    text_->setReadOnly(true);
    text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(text_, 1);
    auto* note = new QLabel(tr("The report contains no data and no computer name. Your user folder appears as %USERPROFILE%."), this);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    save_ = buttons->addButton(tr("Save report…"), QDialogButtonBox::ActionRole);
    save_->setObjectName("selfCheckSave");
    save_->setEnabled(false);
    connect(save_, &QPushButton::clicked, this, &SelfCheckDialog::saveReport);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    auto result = std::make_shared<SelfCheckResult>();
    const SelfCheckInput input = collectSelfCheck(services_);
    QPointer<SelfCheckDialog> self(this);
    services_.jobs->submit(
        tr("System check"), JobLane::Background,
        [result, input](JobContext&) -> Status {
            *result = runSelfCheck(input);
            return Status::ok();
        },
        [self, result](const JobSnapshot& snap) {
            if (!self) return;  // closed meanwhile
            if (snap.state != JobState::Completed) {
                self->summary_->setText(tr("The check did not finish (%1).").arg(QString::fromLatin1(toString(snap.state))));
                return;
            }
            self->summary_->setText(result->passed ? tr("No problems found.")
                                                   : tr("Problems found: %1. They are marked PROBLEM below.").arg(result->problems.size()));
            self->text_->setPlainText(result->report);
            self->save_->setEnabled(true);
            emit self->finished(result->passed);
        });
}

QString SelfCheckDialog::reportText() const { return text_->toPlainText(); }

void SelfCheckDialog::saveReport() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Save the system check report"), QStringLiteral("eda-system-check.txt"), tr("Text (*.txt)"));
    if (path.isEmpty()) return;
    QSaveFile f(path);
    const QByteArray bytes = text_->toPlainText().toUtf8();
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
        QMessageBox::warning(this, windowTitle(), tr("The report could not be saved: %1").arg(f.errorString()));
}

}  // namespace eda::ui
