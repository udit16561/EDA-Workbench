#include "ui/PipelineDialog.h"

#include <QButtonGroup>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QStyle>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>
#include <map>

#include "assistant/Assistant.h"
#include "project/PipelineExport.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/theme/Tokens.h"
#include "workers/PipelineRun.h"

namespace eda::ui {

namespace pl = analytics::pipeline;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

QString stageName(const std::string& s) {
    static const std::map<std::string, const char*> n = {
        {"cleaning", QT_TRANSLATE_NOOP("PipelineDialog", "Cleaning")},       {"selection", QT_TRANSLATE_NOOP("PipelineDialog", "Inputs left out and selection")},
        {"imputation", QT_TRANSLATE_NOOP("PipelineDialog", "Missing values")}, {"encoding", QT_TRANSLATE_NOOP("PipelineDialog", "Categories")},
        {"features", QT_TRANSLATE_NOOP("PipelineDialog", "New inputs")},      {"scaling", QT_TRANSLATE_NOOP("PipelineDialog", "Scaling")},
        {"tuning", QT_TRANSLATE_NOOP("PipelineDialog", "Tuning")},            {"explainability", QT_TRANSLATE_NOOP("PipelineDialog", "Explanation")}};
    const auto it = n.find(s);
    return it == n.end() ? qs(s) : QCoreApplication::translate("PipelineDialog", it->second);
}

QString metricName(const QString& m) {
    if (m == "average_precision") return PipelineDialog::tr("average precision (PR-AUC)");
    if (m == "balanced_accuracy") return PipelineDialog::tr("balanced accuracy");
    if (m == "f1_macro") return PipelineDialog::tr("F1 (macro)");
    if (m == "roc_auc") return PipelineDialog::tr("ROC-AUC");
    if (m == "mae") return PipelineDialog::tr("mean absolute error");
    if (m == "rmse") return PipelineDialog::tr("root mean squared error");
    if (m == "mape_safe") return PipelineDialog::tr("mean absolute percentage error");
    return m;
}

QString number(const QJsonValue& v) { return v.isDouble() ? QLocale().toString(v.toDouble(), 'f', 4) : QStringLiteral("–"); }

}  // namespace

PipelineDialog::PipelineDialog(Services services, const data::DatasetInfo& base, pl::Request request, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), base_(base), request_(std::move(request)) {
    setObjectName("pipelineDialog");
    setWindowTitle(tr("Build pipeline: %1").arg(qs(request_.plan.target)));
    if (request_.audit) {  // keep our own copy: the caller's may change
        audit_ = *request_.audit;
        request_.audit = &*audit_;
    }
    auto* l = new QVBoxLayout(this);
    l->setSpacing(theme::space::s);
    summary_ = new QLabel(this);
    summary_->setObjectName("pipeline.summary");
    summary_->setWordWrap(true);
    l->addWidget(summary_);
    auto* budget = new QHBoxLayout;
    quick_ = new QRadioButton(tr("Quick (about 5 minutes, at most 20,000 rows, no tuning)"), this);
    quick_->setObjectName("pipeline.quick");
    thorough_ = new QRadioButton(tr("Thorough (up to 15 minutes, more folds, tuning inside the folds)"), this);
    thorough_->setObjectName("pipeline.thorough");
    (request_.budget == pl::Budget::Thorough ? thorough_ : quick_)->setChecked(true);
    auto* group = new QButtonGroup(this);
    group->addButton(quick_);
    group->addButton(thorough_);
    budget->addWidget(quick_);
    budget->addWidget(thorough_);
    budget->addStretch(1);
    l->addLayout(budget);
    steps_ = new QTreeWidget(this);
    steps_->setObjectName("pipeline.steps");
    steps_->setColumnCount(3);
    steps_->setHeaderLabels({tr("Step"), tr("Columns"), tr("Why")});
    steps_->setWordWrap(true);
    steps_->setUniformRowHeights(false);
    steps_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    l->addWidget(steps_, 2);
    warnings_ = new QLabel(this);
    warnings_->setObjectName("pipeline.warnings");
    warnings_->setWordWrap(true);
    warnings_->setProperty("severity", "warning");
    l->addWidget(warnings_);
    busy_ = new QProgressBar(this);
    busy_->setRange(0, 0);
    busy_->setMaximumHeight(6);
    busy_->setTextVisible(false);
    busy_->hide();
    l->addWidget(busy_);
    outcome_ = new QLabel(this);
    outcome_->setObjectName("pipeline.outcome");
    outcome_->setWordWrap(true);
    outcome_->setTextFormat(Qt::RichText);
    l->addWidget(outcome_);
    scores_ = new QTableWidget(this);
    scores_->setObjectName("pipeline.scores");
    scores_->hide();
    scores_->verticalHeader()->hide();
    scores_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    l->addWidget(scores_, 1);
    problem_ = new QLabel(this);
    problem_->setObjectName("pipeline.problem");
    problem_->setWordWrap(true);
    problem_->setProperty("severity", "danger");
    problem_->hide();
    l->addWidget(problem_);
    note_ = new QLabel(this);
    note_->setObjectName("assistantNote");
    note_->setWordWrap(true);
    note_->hide();
    l->addWidget(note_);
    answer_ = new QLabel(this);  // the Assistant's answer: plain text, never rendered as HTML
    answer_->setObjectName("suggestionExplanation");
    answer_->setTextFormat(Qt::PlainText);
    answer_->setWordWrap(true);
    answer_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    answer_->setAccessibleName(tr("Assistant answer"));
    answer_->hide();
    l->addWidget(answer_);
    cited_ = new QLabel(this);
    cited_->setObjectName("assistantCited");
    cited_->setTextFormat(Qt::PlainText);
    cited_->setWordWrap(true);
    cited_->hide();
    l->addWidget(cited_);

    auto* buttons = new QDialogButtonBox(this);
    export_ = buttons->addButton(tr("Export as code…"), QDialogButtonBox::ActionRole);
    export_->setObjectName("pipeline.export");
    export_->setToolTip(tr("A Python script and a notebook that rerun this pipeline and check that they get the same scores"));
    export_->setEnabled(false);
    why_ = buttons->addButton(tr("Why this model?"), QDialogButtonBox::ActionRole);
    why_->setObjectName("pipeline.why");
    explainStep_ = buttons->addButton(tr("Explain step"), QDialogButtonBox::ActionRole);
    explainStep_->setObjectName("pipeline.explainStep");
    if (services_.ai && services_.ai->settings().mode == assistant::AiMode::Cloud && services_.ai->settings().pipelineReview) {
        review_ = buttons->addButton(tr("Review the pipeline"), QDialogButtonBox::ActionRole);
        review_->setObjectName("pipeline.review");
        review_->setProperty("ghost", true);
        connect(review_, &QPushButton::clicked, this, [this] { ask(-2); });
    }
    for (auto* b : {why_, explainStep_}) b->setProperty("ghost", true);
    cancel_ = buttons->addButton(tr("Cancel run"), QDialogButtonBox::ActionRole);
    cancel_->setObjectName("pipeline.cancel");
    cancel_->hide();
    run_ = buttons->addButton(tr("Run pipeline"), QDialogButtonBox::AcceptRole);
    run_->setObjectName("pipeline.run");
    run_->setProperty("primary", true);
    auto* close = buttons->addButton(QDialogButtonBox::Close);
    l->addWidget(buttons);
    if (const std::string why = services_.pipelineRunner ? std::string() : workers::pipelineUnavailableReason(services_.worker); !why.empty()) {
        run_->setEnabled(false);
        run_->setToolTip(qs(why));
        setProblem(tr("The card can be read and exported later, but running it needs the AI pack: %1").arg(qs(why)));
    }
    connect(quick_, &QRadioButton::toggled, this, [this] { rebuildCard(); });
    connect(run_, &QPushButton::clicked, this, &PipelineDialog::run);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (job_ && services_.jobs) services_.jobs->cancel(job_);
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(why_, &QPushButton::clicked, this, [this] { ask(-1); });
    connect(explainStep_, &QPushButton::clicked, this, [this] {
        if (auto* item = steps_->currentItem(); item && item->data(0, Qt::UserRole).isValid()) ask(item->data(0, Qt::UserRole).toInt());
    });
    connect(steps_, &QTreeWidget::currentItemChanged, this, [this] { updateAssistantButtons(); });
    connect(export_, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder for the pipeline code"));
        if (!dir.isEmpty()) exportTo(dir);
    });
    resize(980, 720);
    rebuildCard();
    updateAssistantButtons();
}

QString PipelineDialog::answerText() const { return answer_->isHidden() || answer_->property("state").toString() == QLatin1String("rejected") ? QString() : answer_->text(); }

void PipelineDialog::updateAssistantButtons() {
    if (!services_.assistant) {
        const QString why = tr("Locked: %1").arg(qs(services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                                          : services_.assistantLockedReason));
        for (auto* b : {why_, explainStep_, review_}) {
            if (!b) continue;
            b->setEnabled(false);
            icons::set(b, QStringLiteral("lock"));
            b->setToolTip(why);
        }
        return;
    }
    const auto* item = steps_->currentItem();
    why_->setEnabled(!asking_ && !running_ && hasResult());
    why_->setToolTip(hasResult() ? tr("Why the chosen model was chosen and how it was tested, from the Assistant, using only this card and its scores")
                                 : tr("Run the pipeline first: the answer explains the chosen model"));
    explainStep_->setEnabled(!asking_ && card_ && item && item->data(0, Qt::UserRole).isValid());
    explainStep_->setToolTip(tr("What the selected step does and why it is in the pipeline, from the Assistant"));
    if (review_) {
        review_->setEnabled(!asking_ && !running_ && card_);
        review_->setToolTip(tr("Risks a reviewer would raise (leakage, the split, imbalance, too little data), from the cloud model, "
                               "using only this card and its scores"));
    }
}

void PipelineDialog::ask(int step) {
    if (!services_.assistant || !card_ || asking_) return;
    asking_ = true;
    updateAssistantButtons();
    note_->setText(step == -2 ? tr("The cloud model is reviewing the pipeline…")
                   : step < 0 ? tr("The Assistant is explaining the chosen model…") : tr("The Assistant is explaining this step…"));
    note_->show();
    answer_->hide();
    cited_->hide();
    auto backend = services_.assistant;
    const QJsonObject facts = assistant::pipelineFacts(*card_, result_, step < 0 ? -1 : step);
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    services_.jobs->submit(
        step == -2 ? tr("Review the pipeline") : step < 0 ? tr("Why this model") : tr("Explain a pipeline step"), JobLane::Background,
        [backend, facts, out, review = step == -2](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(assistant::Explanation e, review ? assistant::reviewPipeline(*backend, facts, &ctx.token())
                                                                 : assistant::explainPipeline(*backend, facts, &ctx.token()));
            *out = std::move(e);
            return Status::ok();
        },
        [self = QPointer<PipelineDialog>(this), out](const JobSnapshot& snap) {
            if (!self) return;
            self->asking_ = false;
            self->updateAssistantButtons();
            self->note_->hide();
            if (snap.state != JobState::Completed || !*out) {
                self->note_->setText(tr("The Assistant could not answer: %1").arg(qs(snap.error)));
                self->note_->setVisible(snap.state != JobState::Cancelled);
                return;
            }
            const auto& e = **out;
            self->answer_->setProperty("state", e.shown ? "" : "rejected");
            self->answer_->style()->unpolish(self->answer_);
            self->answer_->style()->polish(self->answer_);
            self->answer_->show();
            if (!e.shown) {  // A3: never show an answer whose numbers are not on the card
                self->answer_->setText(tr("Could not answer this from the card."));
                return;
            }
            self->answer_->setText(qs(e.text));
            QStringList c;
            for (const auto& x : e.cited) c << (x.value.empty() ? qs(x.field) : qs(x.field) + QStringLiteral(" = ") + qs(x.value));
            self->cited_->setText(tr("From the card: %1").arg(c.join(QStringLiteral(" · "))));
            self->cited_->setVisible(!c.isEmpty());
        });
}

PipelineDialog::~PipelineDialog() {
    if (job_ && running_ && services_.jobs) services_.jobs->cancel(job_);
}

QString PipelineDialog::problem() const { return problem_->isHidden() ? QString() : problem_->text(); }

void PipelineDialog::setProblem(const QString& text) {
    problem_->setText(text);
    problem_->setVisible(!text.isEmpty());
}

void PipelineDialog::rebuildCard() {
    request_.budget = thorough_->isChecked() ? pl::Budget::Thorough : pl::Budget::Quick;
    auto c = pl::build(request_);
    if (!c) {
        card_.reset();
        run_->setEnabled(false);
        return setProblem(qs(c.status().message()));
    }
    card_ = *c;
    inputs_ = pl::dataInputs(*card_, request_);
    result_ = {};
    scores_->hide();
    outcome_->clear();
    export_->setEnabled(false);
    note_->hide();
    answer_->hide();
    cited_->hide();
    showCard();
    updateAssistantButtons();
}

void PipelineDialog::showCard() {
    const auto& c = *card_;
    const auto& v = c.validation;
    QStringList metrics;
    for (const auto& m : c.metrics) metrics << metricName(qs(m));
    summary_->setText(tr("<b>%1</b> (%2) from %3 inputs, %4 left out. <b>Tested:</b> %5, %6 folds; %7. %8 "
                         "<b>Judged by</b> %9 (then %10).")
                          .arg(qs(c.plan.target).toHtmlEscaped(), qs(analytics::toString(c.plan.task)))
                          .arg(c.inputs.size())
                          .arg(c.dropped.size())
                          .arg(qs(v.splitter))
                          .arg(v.folds)
                          .arg(tr("holdout: %1").arg(qs(v.holdout).toHtmlEscaped()), qs(v.reason).toHtmlEscaped(), metrics.value(0),
                               metrics.mid(1).join(QStringLiteral(", "))));
    summary_->setTextFormat(Qt::RichText);
    steps_->clear();
    std::map<std::string, QTreeWidgetItem*> stages;
    const auto findingTitle = [&](const std::string& id) {
        if (audit_)
            for (const auto& f : audit_->findings)
                if (f.id == id) return qs(f.title);
        return qs(id);
    };
    for (std::size_t si = 0; si < c.steps.size(); ++si) {
        const auto& s = c.steps[si];
        QTreeWidgetItem*& stage = stages[s.stage];
        if (!stage) {
            stage = new QTreeWidgetItem(steps_, {stageName(s.stage)});
            stage->setFirstColumnSpanned(true);
            stage->setExpanded(true);
        }
        QStringList cols;
        for (const auto& col : s.columns) cols << qs(col);
        QString kind = qs(s.kind).replace(QLatin1Char('_'), QLatin1Char(' '));
        if (!kind.isEmpty()) kind[0] = kind[0].toUpper();
        auto* item = new QTreeWidgetItem(stage, {kind, cols.join(QStringLiteral(", ")), qs(s.reason)});
        item->setData(0, Qt::UserRole, int(si));  // Explain step
        item->setToolTip(1, cols.join(QStringLiteral(", ")));
        item->setToolTip(2, qs(s.reason));
        if (!s.findings.empty()) {
            QStringList found;
            for (const auto& id : s.findings) found << findingTitle(id);
            item->setToolTip(2, qs(s.reason) + QStringLiteral("\n") + tr("From the audit: %1").arg(found.join(QStringLiteral("; "))));
            item->setText(2, qs(s.reason) + tr(" (audit)"));
        }
    }
    auto* models = new QTreeWidgetItem(steps_, {tr("Models compared")});
    models->setFirstColumnSpanned(true);
    models->setExpanded(true);
    for (const auto& m : c.candidates) {
        auto* item = new QTreeWidgetItem(models, {qs(m.title), QString(), qs(m.reason)});
        item->setToolTip(2, qs(m.reason));
        if (!m.available) item->setDisabled(true);
    }
    steps_->resizeColumnToContents(0);
    QStringList w;
    for (const auto& x : c.warnings) w << QStringLiteral("⚠ ") + qs(x);
    warnings_->setText(w.join(QLatin1Char('\n')));
    warnings_->setVisible(!w.isEmpty());
}

void PipelineDialog::run() {
    if (!card_ || running_ || !services_.jobs || !services_.database) return;
    setProblem({});
    std::error_code ec;
    std::filesystem::path root = services_.workspaceDir;
    if (root.empty()) root = std::filesystem::temp_directory_path(ec) / "eda-workbench";
    workers::PipelineJob job{*card_, inputs_, root / workers::makeJobId("pipeline-data") / "data.parquet"};
    data_ = job.dataPath;
    running_ = true;
    busy_->show();
    cancel_->show();
    run_->setEnabled(false);
    quick_->setEnabled(false);
    thorough_->setEnabled(false);
    updateAssistantButtons();
    outcome_->setText(tr("Running %1 models on up to %2 rows…").arg(card_->candidates.size()).arg(QLocale().toString(qulonglong(card_->rowLimit))));
    auto out = std::make_shared<workers::PipelineOutcome>();
    job_ = services_.jobs->submit(
        tr("Pipeline for %1").arg(qs(card_->plan.target)), JobLane::Background,
        [db = services_.database, base = base_, job, config = services_.worker, runner = services_.pipelineRunner, out](JobContext& ctx) -> Status {
            std::error_code dirError;
            std::filesystem::create_directories(job.dataPath.parent_path(), dirError);
            {
                EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
                data::ExecuteOptions ex;
                ex.token = &ctx.token();
                ex.stage = "Exporting the rows";
                EDA_RETURN_IF_ERROR(data::executeStatement(conn, pl::copySql(job.card, base, job.inputs, job.dataPath), ex));
            }
            EDA_ASSIGN_OR_RETURN(*out, runner ? runner(job, &ctx.token()) : workers::runPipeline(config, job, &ctx.token()));
            return Status::ok();
        },
        [self = QPointer<PipelineDialog>(this), out](const JobSnapshot& snap) {
            if (!self) return;
            self->running_ = false;
            self->job_ = 0;
            self->busy_->hide();
            self->cancel_->hide();
            self->run_->setEnabled(true);
            self->quick_->setEnabled(true);
            self->thorough_->setEnabled(true);
            if (snap.state != JobState::Completed) {
                self->outcome_->clear();
                return self->setProblem(snap.state == JobState::Cancelled ? tr("The run was cancelled.") : tr("The run failed: %1").arg(qs(snap.error)));
            }
            self->result_ = out->result;
            self->showResult();
            self->updateAssistantButtons();
            emit self->finished(QJsonObject{{"card", QJsonDocument::fromJson(QByteArray::fromStdString(pl::toJson(*self->card_))).object()}, {"result", self->result_}});
        });
}

void PipelineDialog::showResult() {
    const auto title = [this](const QString& id) {
        if (card_)
            for (const auto& m : card_->candidates)
                if (qs(m.id) == id) return qs(m.title);
        return id;
    };
    run_->setText(tr("Run again"));
    const QString metric = result_["metric"].toString();
    const bool higher = result_["higher_is_better"].toBool();
    const QJsonArray models = result_["models"].toArray();
    QJsonObject dummy;
    for (const QJsonValue m : models)
        if (m.toObject()["model"].toString() == "dummy") dummy = m.toObject();
    QStringList important;
    for (const QJsonValue v : result_["importances"].toArray()) {
        if (important.size() == 5) break;
        important << v.toObject()["input"].toString().toHtmlEscaped();
    }
    outcome_->setText(tr("<b>Chosen: %1</b>, the simplest model within one standard error of the best. On the %2 held-out rows, never used to fit "
                         "or choose: %3 %4 (the baseline scored %5 in the folds; %6 is better).%7")
                          .arg(title(result_["chosen"].toString()).toHtmlEscaped())
                          .arg(result_["holdout_rows"].toInt())
                          .arg(metricName(metric), number(result_["holdout"].toObject()[metric]), number(dummy["mean"]),
                               higher ? tr("higher") : tr("lower"),
                               important.isEmpty() ? QString() : tr("<br>Most important inputs on the holdout: %1.").arg(important.join(QStringLiteral(", ")))));
    scores_->clear();
    scores_->setColumnCount(4);
    scores_->setHorizontalHeaderLabels({tr("Model"), tr("Mean %1").arg(metricName(metric)), tr("Varies by (±)"), tr("Tuning")});
    scores_->setRowCount(int(models.size()));
    for (int r = 0; r < models.size(); ++r) {
        const QJsonObject m = models[r].toObject();
        const auto cell = [&](int c, const QString& text, bool numberCell) {
            auto* item = new QTableWidgetItem(text);
            if (numberCell) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            scores_->setItem(r, c, item);
        };
        cell(0, title(m["model"].toString()) + (m["model"].toString() == result_["chosen"].toString() ? tr(" (chosen)") : QString()), false);
        cell(1, number(m["mean"]), true);
        cell(2, number(m["std"]), true);
        cell(3, m["trials"].toInt() ? tr("%1 settings tried").arg(m["trials"].toInt()) : tr("defaults"), false);
    }
    scores_->resizeColumnsToContents();
    scores_->horizontalHeader()->setStretchLastSection(true);
    scores_->show();
    QStringList skipped;
    for (const QJsonValue s : result_["skipped"].toArray()) skipped << title(s.toObject()["model"].toString()) + ": " + s.toObject()["reason"].toString();
    if (!skipped.isEmpty()) outcome_->setText(outcome_->text() + tr("<br>Not run: %1.").arg(skipped.join(QStringLiteral("; ")).toHtmlEscaped()));
    export_->setEnabled(!data_.empty());
}

void PipelineDialog::exportTo(const QString& folder) {
    if (!card_ || result_.isEmpty()) return;
    project::PipelineExport e{std::filesystem::path(folder.toStdWString()), pl::toJson(*card_), inputs_, data_, result_};
    auto files = project::exportPipelineCode(e);
    if (!files) {
        setProblem(tr("Could not export: %1").arg(qs(files.status().message())));
        emit exported(false, qs(files.status().message()));
        return;
    }
    emit exported(true, tr("Pipeline code written to %1 (run_pipeline.py, pipeline.ipynb)").arg(QDir::toNativeSeparators(folder)));
}

}  // namespace eda::ui
