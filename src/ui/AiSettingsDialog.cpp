#include "ui/AiSettingsDialog.h"

#include <QScrollArea>
#include <QScreen>

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <set>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QVBoxLayout>

#include <memory>

#include "assistant/Assistant.h"
#include "assistant/CloudProvider.h"
#include "ui/JobController.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

using namespace eda::assistant;

namespace {

constexpr const char* kSettingsKey = "ai/settings";
constexpr const char* kNetworkKey = "ai/network";

QString qs(const std::string& s) { return QString::fromStdString(s); }

// Runs `f` on `ctx`'s thread and waits for it (the router's confirmations come from job threads).
bool onGui(QObject* ctx, const std::function<bool()>& f) {
    if (!ctx) return false;  // the window is gone: nothing is confirmed
    if (QThread::currentThread() == ctx->thread()) return f();
    bool r = false;
    QMetaObject::invokeMethod(ctx, [&] { r = f(); }, Qt::BlockingQueuedConnection);
    return r;
}

// A tab's page in a vertical scroll area: wrapped notes keep their full height at any size and font.
QScrollArea* scrolled(QWidget* page) {
    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setWidget(page);
    return area;
}

QString featureName(const std::string& id) {
    static const std::map<std::string, const char*> names = {
        {"ask", QT_TRANSLATE_NOOP("AiSettings", "Ask")},
        {"chart", QT_TRANSLATE_NOOP("AiSettings", "Chart from a sentence")},
        {"explain", QT_TRANSLATE_NOOP("AiSettings", "Explain")},
        {"next_steps", QT_TRANSLATE_NOOP("AiSettings", "Suggest next steps")},
        {"group_names", QT_TRANSLATE_NOOP("AiSettings", "Group names")},
        {"fields", QT_TRANSLATE_NOOP("AiSettings", "Field extraction")},
        {"discover", QT_TRANSLATE_NOOP("AiSettings", "Discover from a sentence")},
        {"help", QT_TRANSLATE_NOOP("AiSettings", "Help answers")},
        {"data_story", QT_TRANSLATE_NOOP("AiSettings", "Data story")},
        {"tools", QT_TRANSLATE_NOOP("AiSettings", "Assistant with tools")},
        {"pipeline_review", QT_TRANSLATE_NOOP("AiSettings", "Pipeline review")},
        {"images", QT_TRANSLATE_NOOP("AiSettings", "Image descriptions")},
        {"test", QT_TRANSLATE_NOOP("AiSettings", "Test connection")}};
    auto it = names.find(id);
    return it == names.end() ? qs(id) : QCoreApplication::translate("AiSettings", it->second);
}

QString money(double usd) { return QStringLiteral("USD %1").arg(usd, 0, 'f', usd < 0.1 ? 4 : 2); }

}  // namespace

// ---- storage ----

AiSettings loadAiSettings(const QString& iniPath) {
    QSettings st(iniPath, QSettings::IniFormat);
    const QByteArray raw = st.value(kSettingsKey).toByteArray();
    if (raw.isEmpty()) return AiSettings{};
    AiSettings s = aiSettingsFromJson(QJsonDocument::fromJson(raw).object());
    // Prices the user never edited follow the table of this release.
    for (const auto& [m, p] : defaultPrices()) s.prices.emplace(m, p);
    return s;
}

void saveAiSettings(const QString& iniPath, const AiSettings& s) {
    QSettings st(iniPath, QSettings::IniFormat);
    st.setValue(kSettingsKey, QJsonDocument(toJson(s)).toJson(QJsonDocument::Compact));
}

bool aiModeChosen(const QString& iniPath) { return QSettings(iniPath, QSettings::IniFormat).contains(kSettingsKey); }

NetworkOptions loadNetworkOptions(const QString& iniPath) {
    NetworkOptions o;
    const QJsonObject j = QJsonDocument::fromJson(QSettings(iniPath, QSettings::IniFormat).value(kNetworkKey).toByteArray()).object();
    o.proxyHost = j.value("proxy_host").toString().toStdString();
    o.proxyPort = j.value("proxy_port").toInt();
    o.noProxy = j.value("no_proxy").toString().toStdString();
    return o;
}

void saveNetworkOptions(const QString& iniPath, const NetworkOptions& o) {
    QSettings st(iniPath, QSettings::IniFormat);
    st.setValue(kNetworkKey, QJsonDocument(QJsonObject{{"proxy_host", qs(o.proxyHost)}, {"proxy_port", o.proxyPort}, {"no_proxy", qs(o.noProxy)}})
                                 .toJson(QJsonDocument::Compact));
}

QString callLogPath(const QString& iniPath) { return QFileInfo(iniPath).absoluteDir().filePath("ai_calls.jsonl"); }

ProjectAi projectAiFrom(const std::map<std::string, std::string>& settings) {
    const auto get = [&](const char* k) {
        auto it = settings.find(k);
        return it == settings.end() ? std::string() : it->second;
    };
    ProjectAi p;
    if (const std::string l = get("ai.level"); !l.empty()) p.level = std::clamp(std::atoi(l.c_str()), kLevelAggregates, kLevelRowText);
    p.redact = get("ai.redact") == "1";
    p.previewConfirmed = get("ai.preview_confirmed") == "1";
    for (const auto& v : QJsonDocument::fromJson(QByteArray::fromStdString(get("ai.sensitive"))).array()) p.sensitiveColumns.insert(v.toString().toStdString());
    for (const auto& v : QJsonDocument::fromJson(QByteArray::fromStdString(get("ai.level3_features"))).array())
        p.level3Features.insert(v.toString().toStdString());
    return p;
}

std::vector<std::pair<std::string, std::string>> projectAiValues(const ProjectAi& p) {
    const auto list = [](const std::set<std::string>& s) {
        QJsonArray a;
        for (const auto& x : s) a.append(qs(x));
        return a.isEmpty() ? std::string() : QJsonDocument(a).toJson(QJsonDocument::Compact).toStdString();
    };
    return {{"ai.level", std::to_string(p.level)},
            {"ai.redact", p.redact ? "1" : ""},
            {"ai.preview_confirmed", p.previewConfirmed ? "1" : ""},
            {"ai.sensitive", list(p.sensitiveColumns)},
            {"ai.level3_features", list(p.level3Features)}};
}

QString levelName(int level) {
    switch (level) {
        case kLevelExamples: return QObject::tr("2 · Plus example values");
        case kLevelRowText: return QObject::tr("3 · Plus row text");
        default: return QObject::tr("1 · Schema and aggregates");
    }
}

QString levelDetail(int level) {
    switch (level) {
        case kLevelExamples: return QObject::tr("Column names, types, counts, statistics and chart aggregates, plus the 3 most common values of each column.");
        case kLevelRowText:
            return QObject::tr("Also the text of rows, for field extraction, group names and explaining a row. Each feature asks the first time.");
        default: return QObject::tr("Column names, types, counts, statistics and chart aggregates. No values from your rows.");
    }
}

void installAiHooks(AiRouter& router, QWidget* window) {
    QPointer<QWidget> w(window);
    router.confirmFirstSend = [w](const PayloadPreview& pv) {
        return onGui(w, [&] {
            QDialog d(w);
            d.setObjectName("ai.previewDialog");
            d.setWindowTitle(QObject::tr("Send to %1?").arg(qs(pv.provider)));
            auto* l = new QVBoxLayout(&d);
            l->setSpacing(theme::space::s);
            auto* t = new QLabel(QObject::tr("This is the project's first request to a cloud model. Exactly the text below goes to %1 (%2), "
                                             "model %3, at data-sharing level %4. Your key travels separately and is not part of it.")
                                     .arg(qs(pv.provider), qs(pv.url), qs(pv.model), levelName(pv.level)),
                                 &d);
            t->setWordWrap(true);
            l->addWidget(t);
            auto* body = new QPlainTextEdit(&d);
            body->setObjectName("ai.previewBody");
            body->setReadOnly(true);
            body->setFont(theme::monoFont());
            const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(pv.body));
            body->setPlainText(doc.isNull() ? qs(pv.body) : QString::fromUtf8(doc.toJson(QJsonDocument::Indented)));
            body->setAccessibleName(QObject::tr("The request that will be sent"));
            body->setMinimumSize(560, 320);
            l->addWidget(body, 1);
            auto* b = new QDialogButtonBox(&d);
            auto* send = b->addButton(QObject::tr("Send"), QDialogButtonBox::AcceptRole);
            send->setProperty("primary", true);
            b->addButton(QObject::tr("Don't send"), QDialogButtonBox::RejectRole);
            QObject::connect(b, &QDialogButtonBox::accepted, &d, &QDialog::accept);
            QObject::connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);
            l->addWidget(b);
            return d.exec() == QDialog::Accepted;
        });
    };
    router.confirmLevel3 = [w](const std::string& feature, const AiPreset* preset) {
        return onGui(w, [&] {
            QString text = QObject::tr("%1 sends the text of rows (data-sharing level 3) to the cloud provider. Allow it for this project?")
                               .arg(featureName(feature));
            if (preset && preset->spec.freeTier) text += "\n\n" + qs(preset->trainingNote);
            QMessageBox box(QMessageBox::Question, QObject::tr("Send row text?"), text, QMessageBox::NoButton, w);
            box.setObjectName("ai.level3Dialog");
            auto* allow = box.addButton(QObject::tr("Allow for this project"), QMessageBox::AcceptRole);
            box.addButton(QObject::tr("Don't send"), QMessageBox::RejectRole);
            box.exec();
            return box.clickedButton() == allow;
        });
    };
    router.confirmOverCap = [w](double spent, double cap) {
        return onGui(w, [&] {
            QMessageBox box(QMessageBox::Warning, QObject::tr("Cost cap reached"),
                            QObject::tr("Cloud calls in this session cost about %1, and the cap is %2 (Settings > AI > Costs and log). "
                                        "Continue for another %2?")
                                .arg(money(spent), money(cap)),
                            QMessageBox::NoButton, w);
            box.setObjectName("ai.capDialog");
            auto* go = box.addButton(QObject::tr("Continue"), QMessageBox::AcceptRole);
            box.addButton(QObject::tr("Stop"), QMessageBox::RejectRole);
            box.exec();
            return box.clickedButton() == go;
        });
    };
}

// ---- the dialog ----

AiSettingsDialog::AiSettingsDialog(Services services, const QString& iniPath, const QString& localState, QWidget* parent)
    : QDialog(parent), services_(std::move(services)), ini_(iniPath) {
    setObjectName("aiSettingsDialog");
    setWindowTitle(tr("AI settings"));
    original_ = loadAiSettings(iniPath);
    if (!aiModeChosen(iniPath)) original_.mode = AiMode::Off;
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(theme::space::m);
    tabs_ = new QTabWidget(this);
    tabs_->setObjectName("ai.tabs");
    layout->addWidget(tabs_, 1);

    // -- Model
    auto* modelTab = new QWidget(tabs_);
    auto* ml = new QVBoxLayout(modelTab);
    ml->setSpacing(theme::space::s);
    auto* modeHead = new QLabel(tr("HOW THE ASSISTANT RUNS"), modelTab);
    modeHead->setObjectName("sectionHeader");
    ml->addWidget(modeHead);
    mode_ = new QButtonGroup(this);
    const auto addMode = [&](AiMode m, const QString& title, const QString& detail) {
        auto* r = new QRadioButton(title, modelTab);
        r->setObjectName(QStringLiteral("ai.mode.") + QString::fromLatin1(toString(m)));
        mode_->addButton(r, int(m));
        ml->addWidget(r);
        auto* d = new QLabel(detail, modelTab);
        d->setObjectName("muted");
        d->setWordWrap(true);
        d->setContentsMargins(theme::space::l, 0, 0, theme::space::xs);
        ml->addWidget(d);
        return r;
    };
    off_ = addMode(AiMode::Off, tr("&Off"), tr("Nothing runs: no model and no network."));
    local_ = addMode(AiMode::Local, tr("&Local"),
                     localState.isEmpty() ? tr("Runs on this PC. Nothing leaves this PC.")
                                          : tr("Runs on this PC, nothing leaves it. Not available now: %1").arg(localState));
    {  // v1.5 L2: the local model's analyst result (docs/AI_EVAL.md section 9)
        auto* eval = new QLabel(qs(kLocalAnalystEval), modelTab);
        eval->setObjectName("ai.localEval");
        eval->setWordWrap(true);
        eval->setProperty("severity", kLocalAnalystBelowBar ? "warning" : "");
        eval->setContentsMargins(theme::space::l, 0, 0, theme::space::xs);
        ml->addWidget(eval);
    }
    cloud_ = addMode(AiMode::Cloud, tr("&Cloud, with your own key"),
                     tr("Only what the project's data-sharing level allows is sent, to the provider you choose, under your own account. "
                        "The cost is billed to that account."));

    cloudBox_ = new QWidget(modelTab);
    auto* cf = new QFormLayout(cloudBox_);
    cf->setContentsMargins(0, theme::space::s, 0, 0);
    cf->setSpacing(theme::space::s);
    cf->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    preset_ = new QComboBox(cloudBox_);
    preset_->setObjectName("ai.preset");
    for (const auto& p : aiPresets()) preset_->addItem(qs(p.name), qs(p.id));
    auto* presetLabel = new QLabel(tr("&Provider:"), cloudBox_);
    presetLabel->setBuddy(preset_);
    cf->addRow(presetLabel, preset_);
    presetNote_ = new QLabel(cloudBox_);
    presetNote_->setObjectName("ai.presetNote");
    presetNote_->setWordWrap(true);
    keyLink_ = new QLabel(cloudBox_);
    keyLink_->setObjectName("ai.keyLink");
    keyLink_->setOpenExternalLinks(true);
    keyLink_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    auto* noteBox = new QVBoxLayout;
    noteBox->setSpacing(theme::space::xs);
    noteBox->addWidget(presetNote_);
    noteBox->addWidget(keyLink_);
    cf->addRow(QString(), noteBox);
    baseUrl_ = new QLineEdit(cloudBox_);
    baseUrl_->setObjectName("ai.baseUrl");
    baseUrl_->setPlaceholderText(tr("https://…/v1 (http only for this PC)"));
    baseUrlLabel_ = new QLabel(tr("&Base URL:"), cloudBox_);
    baseUrlLabel_->setBuddy(baseUrl_);
    cf->addRow(baseUrlLabel_, baseUrl_);
    tier_ = new QComboBox(cloudBox_);
    tier_->setObjectName("ai.tier");
    tier_->addItem(tr("Economy: the cheapest model"), "economy");
    tier_->addItem(tr("Balanced (recommended)"), "balanced");
    tier_->addItem(tr("Best: the most capable model"), "best");
    tier_->setToolTip(tr("The analyst and the Assistant use this tier; jobs of many calls (fields from texts, group names) use Economy"));
    tier_->setCurrentIndex(1);
    tierLabel_ = new QLabel(tr("&Tier:"), cloudBox_);
    tierLabel_->setBuddy(tier_);
    cf->addRow(tierLabel_, tier_);
    connect(tier_, &QComboBox::currentIndexChanged, this, [this] {
        if (const AiPreset* p = findPreset(preset_->currentData().toString().toStdString()); p && p->tiers.size() == 3)
            model_->setEditText(qs(p->tierModel(modelTierFromString(tier_->currentData().toString().toStdString()))));
        updateState();
    });
    model_ = new QComboBox(cloudBox_);
    model_->setObjectName("ai.model");
    model_->setEditable(true);
    model_->setToolTip(tr("Any model id of the provider. Test connection fills the list from the provider."));
    auto* modelLabel = new QLabel(tr("&Model:"), cloudBox_);
    modelLabel->setBuddy(model_);
    cf->addRow(modelLabel, model_);
    estimate_ = new QLabel(cloudBox_);
    estimate_->setObjectName("muted");
    estimate_->setWordWrap(true);
    cf->addRow(QString(), estimate_);
    connect(model_, &QComboBox::currentTextChanged, this, [this] { updateState(); });
    key_ = new QLineEdit(cloudBox_);
    key_->setObjectName("ai.key");
    key_->setEchoMode(QLineEdit::Password);
    key_->setPlaceholderText(tr("Paste the key here"));
    key_->setAccessibleName(tr("API key"));
    key_->setContextMenuPolicy(Qt::NoContextMenu);
    saveKey_ = new QPushButton(tr("Save &key"), cloudBox_);
    saveKey_->setObjectName("ai.saveKey");
    saveKey_->setToolTip(tr("Stores the key in Windows Credential Manager. It is never shown again and never saved in a project, a log or a report."));
    removeKey_ = new QPushButton(tr("&Remove key"), cloudBox_);
    removeKey_->setObjectName("ai.removeKey");
    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(key_, 1);
    keyRow->addWidget(saveKey_);
    keyRow->addWidget(removeKey_);
    auto* keyLabel = new QLabel(tr("API &key:"), cloudBox_);
    keyLabel->setBuddy(key_);
    cf->addRow(keyLabel, keyRow);
    keySource_ = new QLabel(cloudBox_);
    keySource_->setObjectName("muted");
    keySource_->setWordWrap(true);
    cf->addRow(QString(), keySource_);
    test_ = new QPushButton(tr("&Test connection"), cloudBox_);
    test_->setObjectName("ai.test");
    test_->setToolTip(tr("Reads the provider's list of models with your key. No data is sent."));
    testResult_ = new QLabel(cloudBox_);
    testResult_->setObjectName("ai.testResult");
    testResult_->setWordWrap(true);
    auto* testRow = new QHBoxLayout;
    testRow->addWidget(test_);
    testRow->addWidget(testResult_, 1);
    cf->addRow(QString(), testRow);
    fallbackOn_ = new QCheckBox(tr("When a free limit is reached, try my other providers with a key, in the list order"), cloudBox_);
    fallbackOn_->setObjectName("ai.fallbackOn");
    fallbackNote_ = new QLabel(cloudBox_);
    fallbackNote_->setObjectName("muted");
    fallbackNote_->setWordWrap(true);
    cf->addRow(QString(), fallbackOn_);
    cf->addRow(QString(), fallbackNote_);
    ml->addWidget(cloudBox_);
    ml->addStretch(1);
    auto* charter = new QPushButton(tr("Show the Assistant's &instructions…"), modelTab);
    charter->setObjectName("ai.showCharter");
    charter->setProperty("ghost", true);
    ml->addWidget(charter, 0, Qt::AlignLeft);
    tabs_->addTab(scrolled(modelTab), tr("Model"));

    // -- Cloud extras
    auto* extras = new QWidget(tabs_);
    auto* el = new QVBoxLayout(extras);
    el->setSpacing(theme::space::s);
    auto* exIntro = new QLabel(tr("Extra features for a cloud model, each off until you turn it on. They follow the project's data-sharing level "
                                  "and every call is in the call log."),
                               extras);
    exIntro->setObjectName("muted");
    exIntro->setWordWrap(true);
    el->addWidget(exIntro);
    story_ = new QCheckBox(tr("&Data story: a cited summary of the project for the report"), extras);
    story_->setObjectName("ai.dataStory");
    tools_ = new QCheckBox(tr("Assistant with &tools: answers by running read-only queries and profiles (at most 6 per question)"), extras);
    tools_->setObjectName("ai.tools");
    review_ = new QCheckBox(tr("&Pipeline review: improvements to the pipeline, the splits and the leakage report"), extras);
    review_->setObjectName("ai.pipelineReview");
    for (auto* c : {story_, tools_, review_}) el->addWidget(c);
    auto* expHead = new QLabel(tr("EXPERIMENTAL"), extras);
    expHead->setObjectName("sectionHeader");
    el->addWidget(expHead);
    images_ = new QCheckBox(tr("&Image descriptions and tags for an image folder (cloud vision model; level 3, asked per folder)"), extras);
    images_->setObjectName("ai.images");
    el->addWidget(images_);
    el->addStretch(1);
    tabs_->addTab(scrolled(extras), tr("Cloud extras"));

    // -- Costs and log
    auto* costs = new QWidget(tabs_);
    auto* col = new QVBoxLayout(costs);
    col->setSpacing(theme::space::s);
    auto* capRow = new QFormLayout;
    cap_ = new QDoubleSpinBox(costs);
    cap_->setObjectName("ai.cap");
    cap_->setRange(0.01, 1000);
    cap_->setDecimals(2);
    cap_->setPrefix("USD ");
    cap_->setToolTip(tr("When the cloud calls of this session reach the cap, the app pauses and asks before going on."));
    auto* capLabel = new QLabel(tr("Session cost &cap:"), costs);
    capLabel->setBuddy(cap_);
    capRow->addRow(capLabel, cap_);
    col->addLayout(capRow);
    auto* pricesHead = new QLabel(tr("PRICES PER MILLION TOKENS (USD, READ %1; EDITABLE)").arg(QString::fromLatin1(kPricesRead)), costs);
    pricesHead->setObjectName("sectionHeader");
    col->addWidget(pricesHead);
    prices_ = new QTableWidget(0, 3, costs);
    prices_->setObjectName("ai.prices");
    prices_->setHorizontalHeaderLabels({tr("Model"), tr("Input"), tr("Output")});
    prices_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    prices_->verticalHeader()->hide();
    prices_->setAccessibleName(tr("Prices per model"));
    col->addWidget(prices_, 1);
    auto* addPrice = new QPushButton(tr("&Add a model"), costs);
    addPrice->setProperty("ghost", true);
    connect(addPrice, &QPushButton::clicked, this, [this] {
        prices_->insertRow(prices_->rowCount());
        prices_->setCurrentCell(prices_->rowCount() - 1, 0);
        prices_->editItem(prices_->item(prices_->rowCount() - 1, 0));
    });
    auto* logBtn = new QPushButton(tr("Call &log…"), costs);
    logBtn->setObjectName("ai.callLog");
    logBtn->setToolTip(tr("Every cloud call: time, feature, provider, model, tokens, estimated cost and bytes. No content."));
    auto* rowB = new QHBoxLayout;
    rowB->addWidget(addPrice);
    rowB->addStretch(1);
    rowB->addWidget(logBtn);
    col->addLayout(rowB);
    contentLog_ = new QCheckBox(tr("Debug: also log the content of cloud calls (off by default)"), costs);
    contentLog_->setObjectName("ai.contentLog");
    col->addWidget(contentLog_);
    connect(contentLog_, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) return;
        const auto r = QMessageBox::warning(this, tr("Log the content?"),
                                            tr("The questions, the data sent and the answers will be written to ai_content_debug.jsonl next to the "
                                               "call log, in plain text. Turn this on only to find a problem, and off again after."),
                                            QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel);
        if (r != QMessageBox::Ok) {
            const QSignalBlocker b(contentLog_);
            contentLog_->setChecked(false);
        }
    });
    tabs_->addTab(scrolled(costs), tr("Costs and log"));

    // -- Network
    auto* net = new QWidget(tabs_);
    auto* nl = new QVBoxLayout(net);
    auto* netIntro = new QLabel(tr("The system proxy (including a PAC script) is used by default, and HTTPS_PROXY when it is set. "
                                   "Fill in a proxy here only when that does not work. Addresses on this PC never use a proxy."),
                                net);
    netIntro->setObjectName("muted");
    netIntro->setWordWrap(true);
    nl->addWidget(netIntro);
    auto* nf = new QFormLayout;
    nf->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    proxyHost_ = new QLineEdit(net);
    proxyHost_->setObjectName("ai.proxyHost");
    proxyPort_ = new QSpinBox(net);
    proxyPort_->setRange(0, 65535);
    proxyPort_->setSpecialValueText(tr("none"));
    proxyUser_ = new QLineEdit(net);
    proxyPass_ = new QLineEdit(net);
    proxyPass_->setEchoMode(QLineEdit::Password);
    proxyPass_->setPlaceholderText(tr("stored in Windows Credential Manager"));
    noProxy_ = new QLineEdit(net);
    noProxy_->setPlaceholderText(tr("example.org, .intranet (empty: NO_PROXY of Windows)"));
    const auto row = [&](const QString& label, QWidget* field) {
        auto* l = new QLabel(label, net);
        l->setBuddy(field);
        nf->addRow(l, field);
    };
    row(tr("Proxy &host:"), proxyHost_);
    row(tr("Proxy p&ort:"), proxyPort_);
    row(tr("Proxy &user:"), proxyUser_);
    row(tr("Proxy pass&word:"), proxyPass_);
    row(tr("&No proxy for:"), noProxy_);
    nl->addLayout(nf);
    nl->addStretch(1);
    tabs_->addTab(scrolled(net), tr("Network"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (!proxyUser_->text().isEmpty() || !proxyPass_->text().isEmpty()) {
            const Status st = AiClient::storeProxyCredentials(proxyUser_->text().toStdString(), proxyPass_->text().toStdString());
            if (!st.isOk()) QMessageBox::warning(this, tr("Proxy"), qs(st.message()));
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(charter, &QPushButton::clicked, this, &AiSettingsDialog::showCharter);
    connect(logBtn, &QPushButton::clicked, this, &AiSettingsDialog::showCallLog);
    connect(saveKey_, &QPushButton::clicked, this, &AiSettingsDialog::saveKey);
    connect(removeKey_, &QPushButton::clicked, this, &AiSettingsDialog::removeKey);
    connect(test_, &QPushButton::clicked, this, &AiSettingsDialog::testConnection);
    connect(key_, &QLineEdit::textChanged, this, &AiSettingsDialog::updateState);
    connect(mode_, &QButtonGroup::idToggled, this, [this](int, bool on) {
        if (on) updateState();
    });
    fill(original_);
    connect(preset_, &QComboBox::currentIndexChanged, this, &AiSettingsDialog::presetChosen);
    const NetworkOptions no = loadNetworkOptions(iniPath);
    proxyHost_->setText(qs(no.proxyHost));
    proxyPort_->setValue(no.proxyPort);
    noProxy_->setText(qs(no.noProxy));
    resize(QSize(720, 640).boundedTo(screen() ? screen()->availableSize() * 0.9 : QSize(720, 640)));
}

QRadioButton* AiSettingsDialog::modeButton(AiMode m) const {
    return m == AiMode::Local ? local_ : m == AiMode::Cloud ? cloud_ : off_;
}

void AiSettingsDialog::changeEvent(QEvent* e) {
    QDialog::changeEvent(e);
    // rich text takes the link colour when it is laid out: lay "Get a key" out again after a theme switch
    if (keyLink_ && (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange)) {
        const QString text = keyLink_->text();
        keyLink_->clear();
        keyLink_->setText(text);
    }
}

void AiSettingsDialog::fill(const AiSettings& s) {
    modeButton(s.mode)->setChecked(true);
    {
        const QSignalBlocker b(preset_);
        const int i = preset_->findData(qs(s.cloud.preset.empty() ? "anthropic" : s.cloud.preset));
        preset_->setCurrentIndex(std::max(0, i));
    }
    {
        const QSignalBlocker b(tier_);
        tier_->setCurrentIndex(std::max(0, tier_->findData(QString::fromLatin1(toString(s.tier)))));
    }
    edited_ = s;
    if (s.cloud.baseUrl.empty()) {
        presetChosen();
    } else {
        model_->setEditText(qs(s.cloud.model));
        baseUrl_->setText(qs(s.cloud.baseUrl));
    }
    fallbackOn_->setChecked(s.fallbackOn);
    story_->setChecked(s.dataStory);
    tools_->setChecked(s.toolsAssistant);
    review_->setChecked(s.pipelineReview);
    images_->setChecked(s.imageDescriptions);
    cap_->setValue(s.sessionCapUsd);
    {
        const QSignalBlocker b(contentLog_);
        contentLog_->setChecked(s.contentLogging);
    }
    prices_->setRowCount(0);
    for (const auto& [m, p] : s.prices) {
        const int r = prices_->rowCount();
        prices_->insertRow(r);
        prices_->setItem(r, 0, new QTableWidgetItem(qs(m)));
        prices_->setItem(r, 1, new QTableWidgetItem(QString::number(p.inputPerMillion)));
        prices_->setItem(r, 2, new QTableWidgetItem(QString::number(p.outputPerMillion)));
    }
    updateState();
}

void AiSettingsDialog::presetChosen() {
    const AiPreset* p = findPreset(preset_->currentData().toString().toStdString());
    if (!p) return;
    edited_.cloud = p->spec;
    model_->clear();
    for (const auto& m : p->tiers) model_->addItem(qs(m));
    if (p->tiers.empty() && !p->spec.model.empty()) model_->addItem(qs(p->spec.model));
    if (p->tiers.empty() && !p->bulkModel.empty()) model_->addItem(qs(p->bulkModel));
    model_->setEditText(qs(p->tierModel(modelTierFromString(tier_->currentData().toString().toStdString()))));
    baseUrl_->setText(qs(p->spec.baseUrl));
    testResult_->clear();
    updateState();
}

ProviderSpec AiSettingsDialog::spec() const {
    ProviderSpec s = edited_.cloud;
    if (const AiPreset* p = findPreset(preset_->currentData().toString().toStdString())) s = p->spec;
    s.model = model_->currentText().trimmed().toStdString();
    if (s.preset == "compatible") s.baseUrl = baseUrl_->text().trimmed().toStdString();  // only the custom endpoint's address is the user's
    return s;
}

void AiSettingsDialog::refreshKeySource() {
    const std::string src = AiClient::keySource(spec().keyName);
    keySource_->setText(src.empty() ? tr("No key yet. The key is stored in Windows Credential Manager, never in a project, a log or a report.")
                                    : tr("Key found in %1.").arg(qs(src)));
    removeKey_->setEnabled(src == "Windows Credential Manager");
}

void AiSettingsDialog::updateState() {
    const bool cloud = cloud_->isChecked();
    cloudBox_->setVisible(cloud);
    const AiPreset* p = findPreset(preset_->currentData().toString().toStdString());
    const ProviderSpec s = spec();
    if (p) {
        presetNote_->setText(qs(p->note) + (p->trainingNote.empty() ? QString() : "\n" + qs(p->trainingNote)) +
                             (p->analystEval.empty() ? QString() : "\n" + qs(p->analystEval)));
        presetNote_->setProperty("severity", p->analystBelowBar || (p->spec.freeTier && p->trainingNote.find("may") != std::string::npos) ? "warning" : "");
        presetNote_->style()->unpolish(presetNote_);
        presetNote_->style()->polish(presetNote_);
        keyLink_->setVisible(!p->keyUrl.empty());
        keyLink_->setText(QStringLiteral("<a href=\"%1\">%2</a>").arg(qs(p->keyUrl), p->spec.freeTier ? tr("Get a free key") : tr("Get a key")));
    }
    const bool tiered = p && p->tiers.size() == 3;
    tier_->setVisible(tiered);
    tierLabel_->setVisible(tiered);
    {
        AiSettings priced = edited_;
        const double usd = estimateQuestionCost(priced.prices, s);
        estimate_->setText(s.freeTier ? tr("Free tier: no cost, within the provider's limits.")
                           : usd <= 0 ? tr("No price is known for %1: the cost of a question is not estimated.").arg(qs(s.model))
                                      : tr("About USD %1 per analyst question with %2 (prices of %3; the Answer page shows the running total).")
                                            .arg(QString::number(usd, 'f', usd < 0.01 ? 4 : 3), qs(s.model), QString::fromLatin1(kPricesRead)));
    }
    const bool compat = s.preset == "compatible";  // the presets' own addresses are fixed
    baseUrl_->setVisible(compat);
    baseUrlLabel_->setVisible(compat);
    saveKey_->setEnabled(!key_->text().trimmed().isEmpty());
    test_->setEnabled(!testing_ && services_.jobs != nullptr);
    if (!services_.jobs) test_->setToolTip(tr("Not available here"));
    refreshKeySource();
    QStringList others;
    for (const auto& o : aiPresets())
        if (o.id != s.preset && !AiClient::keySource(o.spec.keyName).empty()) others << qs(o.name);
    fallbackNote_->setText(others.isEmpty() ? tr("Off unless you add a key for another provider. Then the panel shows which provider answered.")
                                            : tr("Then: %1. The panel shows which provider answered.").arg(others.join(", ")));
    fallbackOn_->setEnabled(!others.isEmpty());
}

void AiSettingsDialog::saveKey() {
    const std::string k = key_->text().trimmed().toStdString();
    if (k.empty()) return;
    const Status st = AiClient::storeKey(spec().keyName, k);
    key_->clear();
    if (!st.isOk()) {
        QMessageBox::warning(this, tr("Key not saved"), qs(st.message()));
        return;
    }
    testResult_->setText(tr("Key saved."));
    testResult_->setProperty("severity", "success");
    testResult_->style()->unpolish(testResult_);
    testResult_->style()->polish(testResult_);
    updateState();
}

void AiSettingsDialog::removeKey() {
    if (QMessageBox::question(this, tr("Remove key"), tr("Remove the key for %1 from Windows Credential Manager?").arg(preset_->currentText())) !=
        QMessageBox::Yes)
        return;
    const Status st = AiClient::removeKey(spec().keyName);
    if (!st.isOk()) QMessageBox::warning(this, tr("Key not removed"), qs(st.message()));
    updateState();
}

void AiSettingsDialog::testConnection() {
    if (!services_.jobs || testing_) return;
    if (!key_->text().trimmed().isEmpty()) saveKey();
    testing_ = true;
    updateState();
    testResult_->setText(tr("Connecting…"));
    testResult_->setProperty("severity", "");
    saveNetworkOptions(ini_, network());
    AiClient::setNetworkOptions(network());
    const ProviderSpec s = spec();
    auto out = std::make_shared<Result<std::vector<std::string>>>(Status(ErrorCode::Internal, "not run"));
    QPointer<AiSettingsDialog> self(this);
    services_.jobs->submit(
        tr("Test connection"), JobLane::Interactive,
        [s, out](JobContext& ctx) -> Status {
            auto r = CloudProvider(s).listModels(&ctx.token());
            if (!r && AiClient::lastFailure() == CallFailure::BadRequest) {  // no models endpoint (some compatible servers): one tiny call
                ChatRequest rq;
                rq.feature = "test";
                rq.user = "Reply with OK.";
                rq.maxTokens = 5;
                auto c = CloudProvider(s).chat(rq, &ctx.token());
                r = c ? Result<std::vector<std::string>>(std::vector<std::string>{}) : Result<std::vector<std::string>>(c.status());
            }
            *out = std::move(r);
            return Status::ok();
        },
        [self, out, s](const JobSnapshot&) {
            if (!self) return;
            self->testing_ = false;
            const bool ok = out->isOk();
            if (ok) {
                std::vector<std::string> ids = **out;
                if (s.preset == "openrouter-free")
                    ids.erase(std::remove_if(ids.begin(), ids.end(), [](const std::string& m) { return m.find(":free") == std::string::npos; }), ids.end());
                const QString current = self->model_->currentText();
                self->model_->clear();
                for (const auto& m : ids) self->model_->addItem(qs(m));
                self->model_->setEditText(current.isEmpty() && !ids.empty() ? qs(ids.front()) : current);
                self->testResult_->setText(ids.empty() ? tr("Connected.") : (ids.size() == 1 ? tr("Connected: 1 model available.") : tr("Connected: %1 models available.").arg(ids.size())));
            } else {
                self->testResult_->setText(qs(out->status().message()));
            }
            self->testResult_->setProperty("severity", ok ? "success" : "danger");
            self->testResult_->style()->unpolish(self->testResult_);
            self->testResult_->style()->polish(self->testResult_);
            self->updateState();
        });
}

void AiSettingsDialog::showCharter() {
    QDialog d(this);
    d.setObjectName("ai.charterDialog");
    d.setWindowTitle(tr("The Assistant's instructions (version %1)").arg(charterVersion()));
    auto* l = new QVBoxLayout(&d);
    auto* intro = new QLabel(tr("Every provider gets these instructions first; Local gets the short first part. Each feature adds its own task "
                                "after them. Read only."),
                             &d);
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    l->addWidget(intro);
    auto* t = new QPlainTextEdit(qs(charterText()), &d);
    t->setObjectName("ai.charterText");
    t->setReadOnly(true);
    t->setMinimumSize(560, 360);
    l->addWidget(t, 1);
    auto* b = new QDialogButtonBox(QDialogButtonBox::Close, &d);
    connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    l->addWidget(b);
    d.exec();
}

void AiSettingsDialog::showCallLog() {
    AiCallLogDialog d(callLogPath(ini_), this);
    d.exec();
}

AiSettings AiSettingsDialog::settings() const {
    AiSettings s = edited_;
    s.mode = AiMode(mode_->checkedId() < 0 ? 0 : mode_->checkedId());
    s.cloud = spec();
    s.tier = modelTierFromString(tier_->currentData().toString().toStdString());
    s.fallbackOn = fallbackOn_->isChecked() && fallbackOn_->isEnabled();
    s.fallback.clear();
    std::set<std::string> keys{s.cloud.keyName};  // one fallback per key (the free and paid Gemini presets share one)
    for (const auto& o : aiPresets())
        if (o.id != s.cloud.preset && !AiClient::keySource(o.spec.keyName).empty() && keys.insert(o.spec.keyName).second) s.fallback.push_back(o.spec);
    s.dataStory = story_->isChecked();
    s.toolsAssistant = tools_->isChecked();
    s.pipelineReview = review_->isChecked();
    s.imageDescriptions = images_->isChecked();
    s.sessionCapUsd = cap_->value();
    s.contentLogging = contentLog_->isChecked();
    s.prices.clear();
    for (int r = 0; r < prices_->rowCount(); ++r) {
        const auto* m = prices_->item(r, 0);
        if (!m || m->text().trimmed().isEmpty()) continue;
        const auto num = [&](int c) { return prices_->item(r, c) ? prices_->item(r, c)->text().toDouble() : 0.0; };
        s.prices[m->text().trimmed().toStdString()] = {num(1), num(2)};
    }
    return s;
}

NetworkOptions AiSettingsDialog::network() const {
    NetworkOptions o = AiClient::networkOptions();
    o.proxyHost = proxyHost_->text().trimmed().toStdString();
    o.proxyPort = proxyPort_->value();
    o.noProxy = noProxy_->text().trimmed().toStdString();
    return o;
}

bool AiSettingsDialog::modeChanged() const { return settings().mode != original_.mode || !aiModeChosen(ini_); }

// ---- call log ----

AiCallLogDialog::AiCallLogDialog(const QString& logPath, QWidget* parent) : QDialog(parent) {
    setObjectName("ai.callLogDialog");
    setWindowTitle(tr("Cloud call log"));
    auto* l = new QVBoxLayout(this);
    const auto rows = AiRouter::readCallLog(logPath.toStdWString());
    double total = 0;
    for (const auto& r : rows) total += r.costUsd;
    auto* intro = new QLabel(rows.size() == 1 ? tr("1 cloud call, estimated %1 in total. The log has no content: no questions, data or answers.").arg(money(total))
                                              : tr("%1 cloud calls, estimated %2 in total. The log has no content: no questions, data or answers.")
                                                    .arg(rows.size())
                                                    .arg(money(total)),
                             this);
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    l->addWidget(intro);
    table_ = new QTableWidget(int(rows.size()), 9, this);
    table_->setObjectName("ai.callLogTable");
    table_->setHorizontalHeaderLabels({tr("Time"), tr("Feature"), tr("Provider"), tr("Model"), tr("Input tokens"), tr("Output tokens"),
                                       tr("Cost (USD)"), tr("Bytes sent"), tr("Result")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->setAccessibleName(tr("Cloud calls"));
    for (int i = 0; i < int(rows.size()); ++i) {
        const auto& r = rows[std::size_t(rows.size()) - 1 - std::size_t(i)];  // newest first
        const QStringList cells{qs(r.time), featureName(r.feature), qs(r.provider), qs(r.model), QString::number(r.inputTokens),
                                QString::number(r.outputTokens), QString::number(r.costUsd, 'f', 5), QString::number(qulonglong(r.bytesSent)),
                                r.ok ? tr("ok") : qs(r.failure)};
        for (int c = 0; c < cells.size(); ++c) table_->setItem(i, c, new QTableWidgetItem(cells[c]));
    }
    table_->resizeColumnsToContents();
    l->addWidget(table_, 1);
    auto* b = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto* exp = b->addButton(tr("&Export CSV…"), QDialogButtonBox::ActionRole);
    exp->setObjectName("ai.exportCallLog");
    exp->setEnabled(!rows.empty());
    connect(exp, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getSaveFileName(this, tr("Export the call log"), "ai_calls.csv", tr("CSV files (*.csv)"));
        if (file.isEmpty()) return;
        QSaveFile f(file);
        if (!f.open(QIODevice::WriteOnly)) return;
        QStringList head;
        for (int c = 0; c < table_->columnCount(); ++c) head << table_->horizontalHeaderItem(c)->text();
        f.write((head.join(',') + "\r\n").toUtf8());
        for (int r = 0; r < table_->rowCount(); ++r) {
            QStringList cells;
            for (int c = 0; c < table_->columnCount(); ++c) cells << "\"" + table_->item(r, c)->text().replace("\"", "\"\"") + "\"";
            f.write((cells.join(',') + "\r\n").toUtf8());
        }
        f.commit();
    });
    connect(b, &QDialogButtonBox::rejected, this, &QDialog::reject);
    l->addWidget(b);
    resize(820, 420);
}

// ---- first run ----

AiFirstRunDialog::AiFirstRunDialog(bool localInstalled, QWidget* parent) : QDialog(parent) {
    setObjectName("ai.firstRun");
    setWindowTitle(tr("The Assistant"));
    auto* l = new QVBoxLayout(this);
    l->setSpacing(theme::space::m);
    auto* title = new QLabel(tr("How do you want to use the Assistant?"), this);
    title->setObjectName("cardTitle");
    l->addWidget(title);
    auto* intro = new QLabel(tr("The Assistant explains results, answers questions about your data and suggests next steps. You can change this "
                                "any time in Settings > AI."),
                             this);
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    l->addWidget(intro);
    const auto option = [&](AiMode m, const QString& name, const QString& detail, bool primary) {
        auto* box = new QFrame(this);
        box->setObjectName("card");
        auto* bl = new QHBoxLayout(box);
        bl->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
        auto* text = new QLabel(QStringLiteral("<b>%1</b><br>%2").arg(name, detail), box);
        text->setWordWrap(true);
        text->setTextFormat(Qt::RichText);
        text->setOpenExternalLinks(true);
        bl->addWidget(text, 1);
        auto* b = new QPushButton(tr("Choose"), box);
        b->setObjectName(QStringLiteral("ai.firstRun.") + QString::fromLatin1(toString(m)));
        b->setAccessibleName(tr("Choose %1").arg(name));
        if (primary) b->setProperty("primary", true);
        connect(b, &QPushButton::clicked, this, [this, m] {
            choice_ = m;
            accept();
        });
        bl->addWidget(b);
        l->addWidget(box);
    };
    option(AiMode::Off, tr("Off"), tr("No Assistant. Nothing runs and nothing is sent."), true);
    option(AiMode::Local, tr("Local (offline)"),
           localInstalled ? tr("Runs on this PC; nothing leaves it. Installed.")
                          : tr("Runs on this PC; nothing leaves it. About 2.5 GB to download once: the app asks next, and an interrupted download continues later."),
           false);
    option(AiMode::Cloud, tr("Cloud (your own key)"),
           tr("Stronger models from Anthropic, OpenAI, Google or an OpenAI-compatible service, with your key (free keys exist: Settings > AI "
              "shows where to get one). Only what the project's data-sharing level allows is sent (schema and aggregates by default), and "
              "the cost is billed to your account."),
           false);
}

}  // namespace eda::ui
