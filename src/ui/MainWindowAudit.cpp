// AI week part 2: the data audit in the main window (Overview → Run full audit): the job, partial
// results, audit.json, and Show rows / Apply / Dismiss of a finding. Part of MainWindow.

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>

#include <memory>

#include "analytics/Audit.h"
#include "assistant/Assistant.h"
#include "data/rules/Rules.h"
#include "data/transform/Sample.h"
#include "project/AuditFile.h"
#include "project/ProjectSession.h"
#include "ui/AuditPanel.h"
#include "ui/CleanDialog.h"
#include "ui/DataPage.h"
#include "ui/JobController.h"
#include "ui/LongJobDialog.h"
#include "ui/MainWindow.h"
#include "ui/ModelAdvisorDialog.h"
#include "ui/OverviewPage.h"
#include "ui/PipelineDialog.h"
#include "project/PipelineResults.h"
#include "ui/SuggestionsPanel.h"

namespace eda::ui {

namespace audit = analytics::audit;

namespace {
std::string appVersionString() {  // as in MainWindow.cpp
    const QString v = QCoreApplication::applicationVersion();
    return v.isEmpty() ? std::string("dev") : v.toStdString();
}
}  // namespace

void MainWindow::showAuditFor(const std::optional<data::DatasetInfo>& ds) {
    AuditPanel* panel = overview_->auditPanel();
    if (auditJob_ && auditDataset_ != (ds ? ds->id : -1)) {  // the dataset changed while an audit ran: it belongs to the old one
        services_.jobs->cancel(auditJob_);
        auditJob_ = 0;
    }
    panel->clearResult();
    panel->setDataset(ds ? QString::fromStdString(ds->name) : QString());
    if (!ds) return;
    if (const auto it = audits_.find(ds->id); it != audits_.end()) {
        panel->setResult(it->second.first, it->second.second);
        return;
    }
    // a saved audit of this dataset version
    const auto out = datasetOutput_.find(ds->id);
    if (project_ && out != datasetOutput_.end()) {
        auto saved = project::readAudit(project_->dir(), out->second);
        if (saved) {
            audits_[ds->id] = {saved->result, saved->dismissed};
            panel->setResult(saved->result, saved->dismissed);
        }
    }
}

void MainWindow::askAboutAudit(const std::string& key, const std::optional<audit::Finding>& finding) {
    AuditPanel* panel = overview_->auditPanel();
    const auto ds = dataPage_->currentBaseDataset();
    if (!services_.assistant || !ds || !panel->result() || panel->isRunning()) return;
    const auto it = audits_.find(ds->id);
    const QJsonObject facts = finding ? QJsonObject{} : assistant::auditFacts(*panel->result(), it != audits_.end() ? it->second.second : std::set<std::string>{});
    panel->setAnswer(key, AuditPanel::AnswerState::Working);
    auto backend = services_.assistant;
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    const QString title = finding ? tr("Explain: %1").arg(QString::fromStdString(finding->title))
                          : key == "summary" ? tr("Summarise the audit") : tr("What to do next");
    services_.jobs->submit(
        title, JobLane::Assistant,
        [backend, key, finding, facts, out](JobContext& ctx) -> Status {
            auto r = finding ? assistant::explainFinding(*backend, *finding, &ctx.token())
                     : key == "summary" ? assistant::summariseDataset(*backend, facts, &ctx.token())
                                        : assistant::whatNext(*backend, facts, &ctx.token());
            if (!r) return r.status();
            *out = std::move(*r);
            return Status::ok();
        },
        [this, view = QPointer<AuditPanel>(panel), key, datasetId = ds->id, out](const JobSnapshot& snap) {
            const auto current = dataPage_->currentBaseDataset();
            if (!view || !current || current->id != datasetId || !view->result()) return;  // the user moved on
            if (snap.state == JobState::Cancelled) return view->setAnswer(key, AuditPanel::AnswerState::Failed, tr("cancelled."));
            if (snap.state != JobState::Completed || !*out) return view->setAnswer(key, AuditPanel::AnswerState::Failed, QString::fromStdString(snap.error));
            const auto& e = **out;
            if (!e.shown) return view->setAnswer(key, AuditPanel::AnswerState::Rejected);
            QStringList cited;
            for (const auto& c : e.cited) cited << QString::fromStdString(c.value.empty() ? c.field : c.field + " = " + c.value);
            view->setAnswer(key, AuditPanel::AnswerState::Shown, QString::fromStdString(e.text), cited);
        });
}

void MainWindow::refreshAuditIfCurrent(int datasetId) {
    const auto ds = dataPage_->currentBaseDataset();
    if (ds && ds->id == datasetId && !audits_.count(datasetId) && !auditJob_) showAuditFor(ds);
}

plan::Shape MainWindow::shapeOf(const data::DatasetInfo& ds) const {
    plan::Shape s;
    s.rows = ds.rowCount;
    s.columns = int(ds.columns.size());
    s.sourceIsText = ds.mode == data::StorageMode::Linked && ds.format == data::SourceFormat::Csv;
    return s;
}

bool MainWindow::handleSmallerOrConvert(const data::DatasetInfo& ds, plan::Choice choice) {
    if (choice == plan::Choice::Convert) {
        dataPage_->importFiles({QString::fromStdWString(ds.source.wstring())}, data::StorageMode::Imported);
        showStatus(tr("Copying %1 into the workspace; run it again on the copy when the import is done").arg(QString::fromStdString(ds.name)), 10000);
        return true;
    }
    if (choice != plan::Choice::Smaller) return false;
    const plan::Shape shape = shapeOf(ds);
    const auto advice = plan::advise(plan::estimate(plan::Op::Audit, shape, services_.machine), shape, services_.machine);
    const std::uint64_t rows = smallerRowsFor(ds.rowCount, advice.quickRows);
    const QJsonObject params{{"rows", double(rows)}, {"seed", 20261220.0},
                             {"name", QString::fromStdString(ds.name) + tr(" · sample of %1 rows").arg(QLocale().toString(qulonglong(rows)))}};
    sampleRows(ds, params, {});
    showStatus(tr("Making a smaller version with %1 random rows; it opens when ready").arg(QLocale().toString(qulonglong(rows))), 10000);
    return true;
}

void MainWindow::runAudit() {
    const auto ds = dataPage_->currentBaseDataset();
    if (!ds || auditJob_) return;
    // v1.5 Z1b: ask first when the audit is long or large on this PC
    std::uint64_t quickRows = 0;
    const plan::Shape shape = shapeOf(*ds);
    const auto choice = askBeforeLongJob(this, layoutFilePath(), tr("The audit"), plan::Op::Audit, shape, services_.machine);
    if (!choice || *choice == plan::Choice::Cancel) return;
    if (handleSmallerOrConvert(*ds, *choice)) return;
    if (*choice == plan::Choice::Quick) quickRows = plan::advise(plan::estimate(plan::Op::Audit, shape, services_.machine), shape, services_.machine).quickRows;
    AuditPanel* panel = overview_->auditPanel();
    audit::Options opt;
    opt.rules = suggestions_->effectiveOptions();
    // the data checks the Suggestions panel already ran on this dataset (41 of 48 s at 5M rows)
    auto pre = std::make_shared<std::optional<data::rules::RuleRun>>();
    // not a quick check's (sampled) results, and not for a quick audit, which checks its own sample
    if (!quickRows && suggestions_->hasResults() && !suggestions_->sampledRows() && suggestions_->dataset() && suggestions_->dataset()->id == ds->id) {
        data::rules::RuleRun r;
        r.suggestions = suggestions_->suggestions();
        *pre = r;
    }
    auto out = std::make_shared<std::optional<audit::Result>>();
    auto db = services_.database;
    const data::DatasetInfo info = *ds;
    QPointer<AuditPanel> view(panel);
    panel->setRunning({}, 0, {});
    auditDataset_ = info.id;
    // v1.5 Z1b: a project audit keeps a checkpoint after each step and resumes from it after a restart.
    std::filesystem::path projectDir;
    std::string output;
    if (const auto o = datasetOutput_.find(info.id); !quickRows && project_ && o != datasetOutput_.end()) {
        projectDir = project_->dir();
        output = o->second;
    }
    auditJob_ = services_.jobs->submit(
        tr("Audit: %1 · %2").arg(QString::fromStdString(info.name),
                                 quickRows ? tr("≈ quick answer from %1 random rows").arg(QLocale().toString(qulonglong(quickRows)))
                                           : QString::fromStdString(plan::estimate(plan::Op::Audit, shape, services_.machine).summary)),
        JobLane::Background,
        [db, info, opt, pre, out, view, projectDir, output, quickRows](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::DatasetInfo target = info;
            if (quickRows) {  // the quick answer: the same audit on a random sample of the rows, in a table of this connection only
                EDA_ASSIGN_OR_RETURN(std::string sample, data::transform::sampleSelectSql(quickRows, 20261220, info));
                EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP TABLE audit_quick_sample AS " + sample));
                target.relation = "audit_quick_sample";
                target.rowCount = std::min(info.rowCount, quickRows);
            }
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Audit";
            audit::Options o = opt;
            if (*pre) o.precomputedRules = &**pre;
            o.waitIfPaused = [&ctx] { ctx.waitIfPaused(); };
            std::optional<project::AuditCheckpoint> resume;
            if (!projectDir.empty()) {
                if (auto cp = project::readAuditCheckpoint(projectDir, output); cp.isOk()) {
                    resume = std::move(cp).value();
                    o.resumeFrom = &resume->partial;
                    o.resumeStepsDone = resume->stepsDone;
                }
                o.onCheckpoint = [projectDir, output](int, const audit::Result& partial) {
                    (void)project::writeAuditCheckpoint(projectDir, partial, output);  // best effort: a lost checkpoint only means a fresh run
                };
            }
            EDA_ASSIGN_OR_RETURN(audit::Result r, audit::run(conn, target, o, ex, [&ctx, view](const std::string& cat, double fraction, const std::vector<audit::Finding>& soFar) {
                ProgressUpdate p;
                p.fraction = fraction;
                p.stage = cat;
                ctx.reportProgress(p);
                // partial results on screen as they arrive
                QMetaObject::invokeMethod(view, [view, c = QString::fromStdString(cat), fraction, soFar] {
                    if (view && view->isRunning()) view->setRunning(c, fraction, soFar);
                }, Qt::QueuedConnection);
            }));
            if (r.complete && !projectDir.empty()) project::removeAuditCheckpoint(projectDir);
            if (quickRows) r.sampleRows = target.rowCount;
            *out = std::move(r);
            return Status::ok();
        },
        [this, info, out, view](const JobSnapshot& snap) {
            auditJob_ = 0;
            if (!view) return;
            const auto current = dataPage_->currentBaseDataset();
            if (!current || current->id != info.id) return;  // the user moved on
            if (!*out) {
                if (snap.state == JobState::Cancelled) view->clearResult();
                else view->setFailed(QString::fromStdString(snap.error));
                return;
            }
            auto& [result, dismissed] = audits_[info.id];
            result = **out;
            const auto o = datasetOutput_.find(info.id);
            if (project_ && o != datasetOutput_.end() && !result.sampleRows) {  // a quick answer is not kept
                if (auto saved = project::readAudit(project_->dir(), o->second)) dismissed = saved->dismissed;
                if (Status st = project::writeAudit(project_->dir(), result, o->second, appVersionString()); !st.isOk())
                    reportProjectError(tr("Could not save the audit"), st.message());
            }
            view->setResult(result, dismissed);
            showStatus(result.complete ? tr("Audit of %1: health %2 / 100, %3 findings").arg(QString::fromStdString(info.name)).arg(int(result.healthScore)).arg(result.findings.size())
                                       : tr("Audit of %1 cancelled; %2 findings so far").arg(QString::fromStdString(info.name)).arg(result.findings.size()),
                       10000);
        });
}

void MainWindow::applyFinding(const audit::Finding& f) {
    const auto base = dataPage_->currentBaseDataset();
    if (!base) return;
    const auto p = [&](const char* k) {
        const auto it = f.action.params.find(k);
        return it == f.action.params.end() ? std::string() : it->second;
    };
    const std::string name = base->name + " · " + f.check + (f.columns.empty() ? "" : " " + f.columns.front());
    if (f.action.op == "suggestion.apply") {
        const std::string kind = p("kind").empty() ? f.check : p("kind");
        QJsonObject params{{"suggestion_id", QString::fromStdString(f.id)}, {"kind", QString::fromStdString(kind)},
                           {"action", QString::fromStdString(p("action"))}, {"column", QString::fromStdString(p("column"))},
                           {"predicate", QString::fromStdString(f.predicateTemplate.empty() ? std::string(data::rules::kWholeColumn) : f.predicateTemplate)},
                           {"flag_column", QString::fromStdString(data::rules::defaultFlagColumn(kind, p("column")))},
                           {"name", QString::fromStdString(name)}};
        applySuggestion(*base, params, {});
        return;
    }
    if (f.action.op == "clean.column") {
        const std::string action = p("action");
        if (action == "unit") {  // the units are the user's to choose
            if (CleanDialog* dlg = createCleanDialog(p("column"))) {
                connect(dlg, &QDialog::accepted, this, [this, dlg] { acceptCleanDialog(dlg); });
                dlg->open();
            }
            return;
        }
        QJsonObject params{{"action", QString::fromStdString(action)}, {"column", QString::fromStdString(p("column"))}, {"name", QString::fromStdString(name)}};
        if (action == "sentinel") {
            QJsonArray values;
            std::string v = p("values");
            for (std::size_t start = 0;;) {
                const std::size_t end = v.find('\x1f', start);
                values.append(QString::fromStdString(v.substr(start, end - start)));
                if (end == std::string::npos) break;
                start = end + 1;
            }
            params.insert("values", values);
        } else if (action == "outlier_flag") {
            params.insert("method", QString::fromStdString(p("method").empty() ? "iqr" : p("method")));
            params.insert("k", p("k").empty() ? 3.0 : std::stod(p("k")));
        } else if (action == "mask") {
            params.insert("method", QString::fromStdString(p("method").empty() ? "pseudonym" : p("method")));
        }
        cleanColumn(*base, params, {});
    }
}

void MainWindow::dismissFinding(const audit::Finding& f, bool dismissed) {
    const auto ds = dataPage_->currentBaseDataset();
    if (!ds) return;
    auto it = audits_.find(ds->id);
    if (it != audits_.end()) {
        if (dismissed) it->second.second.insert(f.id);
        else it->second.second.erase(f.id);
    }
    overview_->auditPanel()->setDismissed(f.id, dismissed);
    const auto o = datasetOutput_.find(ds->id);
    if (!project_ || o == datasetOutput_.end()) return;  // session only: remembered until the app closes
    if (Status st = project::setDismissed(project_->dir(), o->second, f.id, dismissed); !st.isOk() && st.code() != ErrorCode::NotFound)
        reportProjectError(tr("Could not record the dismissal"), st.message());
}

// Findings of the latest audit of a dataset about personal data that is not masked or dismissed.
std::vector<audit::Finding> MainWindow::personalDataFindings(int datasetId) const {
    std::vector<audit::Finding> out;
    const auto it = audits_.find(datasetId);
    if (it == audits_.end()) return out;
    for (const auto& f : it->second.first.findings)
        if (f.check == "personal_data" && !it->second.second.count(f.id)) out.push_back(f);
    return out;
}

// Before data leaves the app (report, export): unmasked personal data found by the audit is named and
// the user chooses. Returns true to go on.
bool MainWindow::confirmPersonalData(const QString& what) {
    const auto ds = dataPage_->currentBaseDataset();
    if (!ds) return true;
    const auto found = personalDataFindings(ds->id);
    if (found.empty()) return true;
    QStringList cols;
    for (const auto& f : found)
        if (!f.columns.empty()) cols << QString::fromStdString(f.columns.front());
    QMessageBox box(QMessageBox::Warning, what,
                    tr("The audit found personal data in %1 of %2: %3.").arg(cols.size()).arg(QString::fromStdString(ds->name), cols.join(QStringLiteral(", "))),
                    QMessageBox::NoButton, this);
    box.setInformativeText(tr("Mask these columns first (Overview → the finding → Mask column), or dismiss the finding if the data may be shared."));
    QPushButton* anyway = box.addButton(tr("%1 anyway").arg(what), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == anyway;
}

ModelAdvisorDialog* MainWindow::openPipelineBuilder() {
    ModelAdvisorDialog* dlg = createModelAdvisorDialog();
    if (!dlg) {
        showStatus(tr("Open or import a dataset first."));
        return nullptr;
    }
    dlg->setPipelineMode(true);
    dlg->open();
    return dlg;
}

PipelineDialog* MainWindow::openPipelineDialog(ModelAdvisorDialog* advisor) {
    const auto base = dataPage_->currentBaseDataset();
    if (!base || !advisor) return nullptr;
    analytics::pipeline::Request rq;
    rq.plan = advisor->plan();
    rq.facts = advisor->facts();
    rq.chosen = advisor->chosenInputs();
    if (const auto a = audits_.find(base->id); a != audits_.end()) rq.audit = &a->second.first;
    const auto roles = rolesOf(services_, *base);
    for (const auto& c : rq.chosen) {
        if (std::find(roles.texts.begin(), roles.texts.end(), c) != roles.texts.end()) rq.textColumns.push_back(c);
        for (const auto& col : base->columns)
            if (col.name == c && (col.type.rfind("TIMESTAMP", 0) == 0 || col.type == "DATE")) rq.timeColumns.push_back(c);
    }
    auto* dlg = new PipelineDialog(services_, *base, rq, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &PipelineDialog::finished, this, [this, id = base->id, name = base->name](const QJsonObject& run) {
        const auto o = datasetOutput_.find(id);
        if (!project_) return showStatus(tr("Pipeline run kept in this window; create a project to save runs."));
        const QJsonObject entry = project::pipelineResultJson(QJsonDocument(run["card"].toObject()).toJson(QJsonDocument::Compact).toStdString(),
                                                              run["result"].toObject(), name, o == datasetOutput_.end() ? std::string() : o->second,
                                                              QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString(), appVersionString());
        if (Status st = project::appendPipelineResult(project_->dir(), entry); !st.isOk())
            return reportProjectError(tr("Could not save the pipeline run"), st.message());
        showStatus(tr("Pipeline run saved in the project (also in the report)."), 8000);
    });
    connect(dlg, &PipelineDialog::exported, this, [this](bool ok, const QString& message) {
        if (ok) showStatus(message, 10000);
        else reportProjectError(tr("Could not export the pipeline"), message.toStdString());
    });
    dlg->open();
    return dlg;
}

}  // namespace eda::ui
