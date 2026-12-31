// v1.3 K2/K3: the Assistant's router (AiRouter.h).
#include "assistant/AiRouter.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <fstream>
#include <regex>

#include "assistant/AiClient.h"
#include "assistant/Assistant.h"
#include "assistant/CloudProvider.h"
#include "core/Logger.h"

namespace eda::assistant {

const char* toString(AiMode m) {
    switch (m) {
        case AiMode::Off: return "off";
        case AiMode::Local: return "local";
        case AiMode::Cloud: return "cloud";
    }
    return "off";
}

AiMode aiModeFromString(const std::string& s) {
    if (s == "local") return AiMode::Local;
    if (s == "cloud") return AiMode::Cloud;
    return AiMode::Off;
}

std::map<std::string, Price> defaultPrices() {
    return {
        {"claude-sonnet-5-5", {2.00, 10.00}}, {"claude-haiku-5-5", {0.10, 0.50}}, {"claude-opus-5-5", {4.00, 20.00}},
        {"gpt-5.5", {5.00, 30.00}},           {"gpt-5.4-mini", {0.75, 4.50}},     {"gpt-5.6-terra", {2.00, 12.00}},
        {"gpt-4.1", {2.00, 8.00}},            {"gpt-4o-mini", {0.15, 0.60}},      {"gemini-4-hydrogen", {1.50, 7.50}},
        {"gemini-3.8-flash", {0.75, 3.75}},   {"gemini-3.5-flash-lite", {0.30, 2.50}},
        // v1.5 L3 tiers (docs/MODEL_TIERS.md)
        {"claude-sonnet-5-6", {2.00, 10.00}}, {"claude-opus-5-6", {4.00, 20.00}},  {"gpt-6-luna", {0.10, 0.50}},
        {"gpt-6.1-terra", {1.00, 5.00}},      {"gpt-6.3-astra", {8.00, 40.00}},    {"gemini-4-carbon", {4.00, 20.00}},
        {"openai/gpt-oss-120b", {0.33, 0.71}}, {"openai/gpt-oss-20b", {0.17, 0.36}},
    };
}

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string str(const QJsonValue& v) { return v.toString().toStdString(); }

QJsonObject specJson(const ProviderSpec& p) {
    return QJsonObject{{"kind", toString(p.kind)}, {"preset", qs(p.preset)},  {"label", qs(p.label)},
                       {"base_url", qs(p.baseUrl)}, {"model", qs(p.model)},  {"key_name", qs(p.keyName)},
                       {"schema", p.schema == SchemaMode::JsonSchema ? "json_schema" : p.schema == SchemaMode::JsonObject ? "json_object" : "none"},
                       {"free", p.freeTier},        {"context", p.contextTokens}};
}

ProviderSpec specFromJson(const QJsonObject& o) {
    ProviderSpec p;
    p.kind = providerKindFromString(str(o.value("kind")));
    p.preset = str(o.value("preset"));
    p.label = str(o.value("label"));
    p.baseUrl = str(o.value("base_url"));
    p.model = str(o.value("model"));
    p.keyName = str(o.value("key_name"));
    const QString sm = o.value("schema").toString();
    p.schema = sm == "json_object" ? SchemaMode::JsonObject : sm == "none" ? SchemaMode::None : SchemaMode::JsonSchema;
    p.freeTier = o.value("free").toBool();
    p.contextTokens = o.value("context").toInt();
    return p;
}

std::string failureCode(CallFailure f) {
    switch (f) {
        case CallFailure::None: return "";
        case CallFailure::NoKey: return "no_key";
        case CallFailure::Offline: return "offline";
        case CallFailure::Tls: return "tls";
        case CallFailure::Timeout: return "timeout";
        case CallFailure::Unauthorized: return "unauthorized";
        case CallFailure::RateLimited: return "rate_limited";
        case CallFailure::Server: return "server";
        case CallFailure::BadRequest: return "bad_request";
        case CallFailure::Cancelled: return "cancelled";
        case CallFailure::Proxy: return "proxy";
    }
    return "error";
}

bool wordChar(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

// Whole-word occurrences of `name` in `text`.
bool containsWord(const std::string& text, const std::string& name) {
    if (name.empty()) return false;
    for (std::size_t p = text.find(name); p != std::string::npos; p = text.find(name, p + 1)) {
        const bool left = p == 0 || !wordChar(static_cast<unsigned char>(text[p - 1]));
        const std::size_t e = p + name.size();
        const bool right = e >= text.size() || !wordChar(static_cast<unsigned char>(text[e]));
        if (left && right) return true;
    }
    return false;
}

std::string replaceWord(std::string text, const std::string& name, const std::string& with) {
    if (name.empty()) return text;
    for (std::size_t p = text.find(name); p != std::string::npos;) {
        const bool left = p == 0 || !wordChar(static_cast<unsigned char>(text[p - 1]));
        const std::size_t e = p + name.size();
        const bool right = e >= text.size() || !wordChar(static_cast<unsigned char>(text[e]));
        if (left && right) {
            text.replace(p, name.size(), with);
            p = text.find(name, p + with.size());
        } else {
            p = text.find(name, p + 1);
        }
    }
    return text;
}

// JSON: drops keys named like a sensitive column and objects/strings that name one.
bool namesSensitive(const QJsonValue& v, const std::set<std::string>& cols) {
    if (v.isString()) return cols.count(v.toString().toStdString()) > 0;
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        for (const char* k : {"column", "name", "col", "x", "y", "target"})
            if (o.value(k).isString() && cols.count(str(o.value(k)))) return true;
    }
    return false;
}

QJsonValue filterJson(const QJsonValue& v, const std::set<std::string>& cols) {
    if (v.isObject()) {
        QJsonObject out;
        const QJsonObject o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (cols.count(it.key().toStdString())) continue;
            if (it.value().isObject() && namesSensitive(it.value(), cols)) continue;
            out.insert(it.key(), filterJson(it.value(), cols));
        }
        return out;
    }
    if (v.isArray()) {
        QJsonArray out;
        for (const auto& e : v.toArray())
            if (!namesSensitive(e, cols)) out.append(filterJson(e, cols));
        return out;
    }
    return v;
}

}  // namespace

QJsonObject toJson(const AiSettings& s) {
    QJsonArray fb;
    for (const auto& p : s.fallback) fb.append(specJson(p));
    QJsonObject prices;
    for (const auto& [m, p] : s.prices) prices.insert(qs(m), QJsonArray{p.inputPerMillion, p.outputPerMillion});
    return QJsonObject{{"mode", toString(s.mode)},
                       {"cloud", specJson(s.cloud)},
                       {"tier", toString(s.tier)},
                       {"fallback_on", s.fallbackOn},
                       {"fallback", fb},
                       {"session_cap_usd", s.sessionCapUsd},
                       {"content_logging", s.contentLogging},
                       {"prices", prices},
                       {"prices_read", kPricesRead},
                       {"data_story", s.dataStory},
                       {"tools_assistant", s.toolsAssistant},
                       {"pipeline_review", s.pipelineReview},
                       {"image_descriptions", s.imageDescriptions}};
}

AiSettings aiSettingsFromJson(const QJsonObject& o) {
    AiSettings s;
    s.mode = aiModeFromString(str(o.value("mode")));
    if (o.value("cloud").isObject()) s.cloud = specFromJson(o.value("cloud").toObject());
    s.tier = modelTierFromString(str(o.value("tier")));
    s.fallbackOn = o.value("fallback_on").toBool();
    for (const auto& v : o.value("fallback").toArray()) s.fallback.push_back(specFromJson(v.toObject()));
    s.sessionCapUsd = o.contains("session_cap_usd") ? o.value("session_cap_usd").toDouble() : 1.00;
    s.contentLogging = o.value("content_logging").toBool();
    const QJsonObject prices = o.value("prices").toObject();
    for (auto it = prices.begin(); it != prices.end(); ++it) {
        const QJsonArray a = it.value().toArray();
        if (a.size() == 2) s.prices[it.key().toStdString()] = {a.at(0).toDouble(), a.at(1).toDouble()};
    }
    s.dataStory = o.value("data_story").toBool();
    s.toolsAssistant = o.value("tools_assistant").toBool();
    s.pipelineReview = o.value("pipeline_review").toBool();
    s.imageDescriptions = o.value("image_descriptions").toBool();
    return s;
}

bool bulkFeature(const std::string& feature) { return feature == "fields" || feature == "group_names"; }

ProviderSpec specFor(const ProviderSpec& chosen, const std::string& feature) {
    ProviderSpec s = chosen;
    if (!bulkFeature(feature)) return s;
    if (const AiPreset* p = findPreset(chosen.preset); p && p->tiers.size() == 3) s.model = p->tierModel(ModelTier::Economy);
    return s;
}

double estimateQuestionCost(const std::map<std::string, Price>& prices, const ProviderSpec& spec) {
    // measured on the analyst evaluation: a plan of about 2,500 input / 300 output tokens, an answer of about
    // 3,000 / 400, and a re-ask in a few answers; rounded up to 3 calls of 3,000 / 500
    return estimateCost(prices, spec, 3, 3000, 500);
}

std::string redactText(const std::string& text) {
    static const std::regex email(R"([A-Za-z0-9._%+\-]+@[A-Za-z0-9.\-]+\.[A-Za-z]{2,})");
    static const std::regex url(R"((https?://|www\.)[^\s"'<>]+)");
    static const std::regex phone(R"(\+?\(?\d{1,4}\)?[\s.\-]\d{2,4}[\s.\-]\d{2,4}(?:[\s.\-]\d{2,4})?)");
    static const std::regex digits(R"(\d{9,})");
    std::string s = std::regex_replace(text, email, "[email]");
    s = std::regex_replace(s, url, "[link]");
    s = std::regex_replace(s, phone, "[phone]");
    return std::regex_replace(s, digits, "[number]");
}

std::string removeSensitive(const std::string& text, const std::set<std::string>& columns) {
    if (columns.empty()) return text;
    std::string out;
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (doc.isObject() || doc.isArray()) {
        const QJsonValue f = filterJson(doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()), columns);
        out = (f.isObject() ? QJsonDocument(f.toObject()) : QJsonDocument(f.toArray())).toJson(QJsonDocument::Compact).toStdString();
    } else {
        // Text (schema cards, prompts): every line that names a sensitive column goes.
        std::size_t pos = 0;
        while (pos <= text.size()) {
            const std::size_t nl = text.find('\n', pos);
            const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            bool drop = false;
            for (const auto& c : columns) drop = drop || containsWord(line, c);
            if (!drop) out += line + (nl == std::string::npos ? "" : "\n");
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }
    for (const auto& c : columns) out = replaceWord(out, c, "[hidden column]");  // what is left (JSON values inside text)
    return out;
}

double costOf(const std::map<std::string, Price>& prices, const ProviderSpec& spec, int inputTokens, int outputTokens) {
    if (spec.freeTier) return 0;
    auto it = prices.find(spec.model);
    // Unknown model: the highest known price, so the session cap still protects.
    const Price p = it != prices.end() ? it->second : Price{5.00, 30.00};
    return (inputTokens * p.inputPerMillion + outputTokens * p.outputPerMillion) / 1e6;
}

double estimateCost(const std::map<std::string, Price>& prices, const ProviderSpec& spec, int calls, int inputTokensPerCall,
                    int outputTokensPerCall) {
    return calls * costOf(prices, spec, inputTokensPerCall, outputTokensPerCall);
}

AiRouter::AiRouter(std::shared_ptr<IChatBackend> local, std::function<std::shared_ptr<AiProvider>(const ProviderSpec&)> cloudFactory)
    : local_(std::move(local)), factory_(std::move(cloudFactory)) {
    if (!factory_) factory_ = [](const ProviderSpec& s) { return std::make_shared<CloudProvider>(s); };
}

void AiRouter::setSettings(const AiSettings& s) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (s.sessionCapUsd != settings_.sessionCapUsd || capUsd_ < s.sessionCapUsd) capUsd_ = s.sessionCapUsd;
    settings_ = s;
}

AiSettings AiRouter::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

void AiRouter::setProject(const ProjectAi& p) {
    std::lock_guard<std::mutex> lock(mutex_);
    project_ = p;
    project_.level = std::clamp(project_.level, kLevelAggregates, kLevelRowText);
}

ProjectAi AiRouter::project() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return project_;
}

void AiRouter::setLocal(std::shared_ptr<IChatBackend> local) {
    std::lock_guard<std::mutex> lock(mutex_);
    local_ = std::move(local);
}

bool AiRouter::hasLocal() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return local_ != nullptr;
}

std::string AiRouter::modeLabel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    switch (settings_.mode) {
        case AiMode::Off: return "Off";
        case AiMode::Local: return "Local";
        case AiMode::Cloud: return "Cloud · " + (settings_.cloud.label.empty() ? std::string(toString(settings_.cloud.kind)) : settings_.cloud.label);
    }
    return "Off";
}

bool AiRouter::available() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return (settings_.mode == AiMode::Local && local_) || settings_.mode == AiMode::Cloud;
}

int AiRouter::contextTokens() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_.mode == AiMode::Cloud ? settings_.cloud.contextTokens : 0;
}

int AiRouter::dataLevel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_.mode == AiMode::Cloud ? project_.level : kLevelRowText;
}

void AiRouter::setCallLog(const std::filesystem::path& file) {
    std::lock_guard<std::mutex> lock(mutex_);
    log_ = file;
}

std::vector<CallRecord> AiRouter::callsThisSession() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return calls_;
}

double AiRouter::sessionCostUsd() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return spentUsd_;
}

bool isShortStructuredTask(const ChatRequest& r) {
    return (!r.grammar.empty() || !r.jsonSchema.empty()) && r.maxTokens <= kShortTaskTokens && r.tools.empty() && r.history.empty();
}

Result<ChatReply> AiRouter::chat(const ChatRequest& request, const CancellationToken* token) {
    AiMode mode;
    std::shared_ptr<IChatBackend> local;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mode = settings_.mode;
        local = local_;
    }
    if (mode == AiMode::Off) return Status(ErrorCode::InvalidArgument, "the Assistant is off: choose Local or Cloud in Settings > AI");
    const bool shortOnLocal = mode == AiMode::Cloud && local && isShortStructuredTask(request);
    if (mode == AiMode::Local || shortOnLocal) {
        if (!local) return Status(ErrorCode::NotFound, "the local Assistant is not installed (Help > Install Assistant…), or choose Cloud in Settings > AI");
        auto r = local->chat(request, token);
        if (r) {
            CallRecord rec;
            rec.feature = request.feature;
            rec.provider = "Local";
            rec.route = shortOnLocal ? "a short structured task: the model on this PC answers it, nothing is sent"
                                     : "AI mode is Local: nothing leaves this PC";
            if (r->provider.empty()) r->provider = "Local";
            rec.model = r->model;
            rec.inputTokens = r->promptTokens;
            rec.outputTokens = r->predictedTokens;
            rec.charterVersion = charterVersion();
            record(rec, nullptr, nullptr);  // the session list and the panel; Local calls are not written to the cloud call log
        }
        return r;
    }
    return cloudChat(request, token);
}

Result<ChatReply> AiRouter::cloudChat(const ChatRequest& request, const CancellationToken* token) {
    AiSettings s;
    ProjectAi p;
    bool hasLocalModel;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        s = settings_;
        p = project_;
        hasLocalModel = local_ != nullptr;
    }
    const AiPreset* preset = findPreset(s.cloud.preset);
    if (request.dataLevel > p.level)
        return Status(ErrorCode::InvalidArgument, "this needs data-sharing level " + std::to_string(request.dataLevel) +
                                                      " (the project's level is " + std::to_string(p.level) +
                                                      "): raise it in the Assistant panel, or use Local");
    for (const auto& c : request.rowTextColumns)
        if (p.sensitiveColumns.count(c))
            return Status(ErrorCode::InvalidArgument, "'" + c + "' is marked sensitive, so its text is never sent to a cloud model");
    if (request.dataLevel >= kLevelRowText && !p.level3Features.count(request.feature)) {
        if (!confirmLevel3 || !confirmLevel3(request.feature, preset))
            return Status(ErrorCode::Cancelled, "not sent: row text was not allowed for this feature");
        std::lock_guard<std::mutex> lock(mutex_);
        project_.level3Features.insert(request.feature);
    }

    // The payload rules: sensitive columns out, optional redaction.
    ChatRequest rq = request;
    auto clean = [&](std::string t) {
        t = removeSensitive(t, p.sensitiveColumns);
        return p.redact ? redactText(t) : t;
    };
    rq.system = clean(rq.system);
    rq.user = clean(rq.user);
    for (auto& t : rq.history) t.text = clean(t.text);

    std::vector<ProviderSpec> chain{specFor(s.cloud, rq.feature)};
    if (s.fallbackOn)
        for (const auto& f : s.fallback) chain.push_back(f);

    if (!p.previewConfirmed) {
        PayloadPreview pv;
        const HttpCall call = buildCall(s.cloud, rq, static_cast<bool>(rq.onText));
        pv.provider = s.cloud.label;
        pv.url = call.url;
        pv.model = s.cloud.model;
        pv.feature = rq.feature;
        pv.level = p.level;
        pv.body = call.body;
        if (!confirmFirstSend || !confirmFirstSend(pv)) return Status(ErrorCode::Cancelled, "not sent: the first cloud request was not confirmed");
        std::lock_guard<std::mutex> lock(mutex_);
        project_.previewConfirmed = true;
    }

    {
        double spent, cap;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            spent = spentUsd_;
            cap = capUsd_;
        }
        if (cap > 0 && spent >= cap) {
            if (!confirmOverCap || !confirmOverCap(spent, cap)) return Status(ErrorCode::Cancelled, "paused: the session's cost cap was reached");
            std::lock_guard<std::mutex> lock(mutex_);
            capUsd_ = spentUsd_ + std::max(0.01, s.sessionCapUsd);
        }
    }

    // Requests larger than a small context are refused with the reason, never cut.
    const std::size_t approxTokens = (rq.system.size() + rq.user.size()) / 4 + static_cast<std::size_t>(rq.maxTokens);
    if (s.cloud.contextTokens > 0 && approxTokens > static_cast<std::size_t>(s.cloud.contextTokens))
        return Status(ErrorCode::InvalidArgument, "the request (about " + std::to_string(approxTokens) + " tokens) is larger than " +
                                                      s.cloud.label + " allows (" + std::to_string(s.cloud.contextTokens) +
                                                      " tokens); nothing was cut or sent. Choose fewer columns, or another provider");

    Status last;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        const ProviderSpec& spec = chain[i];
        auto provider = factory_(spec);
        auto r = provider->chat(rq, token);
        CallRecord rec;
        rec.feature = rq.feature;
        rec.provider = spec.label;
        rec.model = spec.model;
        rec.charterVersion = charterVersion();
        if (r) {
            rec.model = r->model.empty() ? spec.model : r->model;
            rec.inputTokens = r->promptTokens;
            rec.outputTokens = r->predictedTokens;
            rec.costUsd = costOf(s.prices, spec, r->promptTokens, r->predictedTokens);
            rec.bytesSent = r->bytesSent;
            rec.bytesReceived = r->bytesReceived;
            r->costUsd = rec.costUsd;
            if (r->provider.empty()) r->provider = spec.label;
            rec.route = i == 0 ? (hasLocalModel ? "a long or open task: sent to the cloud model you chose"
                                                : "sent to the cloud model you chose (no local model is installed)")
                               : "fallback: " + chain[i - 1].label + " was rate-limited";
            record(rec, s.contentLogging ? &rq : nullptr, s.contentLogging ? &*r : nullptr);
            return r;
        }
        rec.ok = false;
        const CallFailure f = AiClient::lastFailure();
        rec.failure = r.status().isCancelled() ? "cancelled" : failureCode(f);
        record(rec, nullptr, nullptr);
        last = r.status();
        if (r.status().isCancelled()) return last;
        if (f != CallFailure::RateLimited) break;  // only a rate limit moves on to the next provider
    }
    std::string msg = last.message();
    if (hasLocalModel) msg += " The local Assistant is installed: you can switch to Local in Settings > AI.";
    return Status(last.code(), msg);
}

void AiRouter::record(const CallRecord& in, const ChatRequest* contentOf, const ChatReply* reply) {
    CallRecord r = in;
    r.time = QDateTime::currentDateTime().toString(Qt::ISODate).toStdString();
    std::filesystem::path log;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        spentUsd_ += r.costUsd;
        calls_.push_back(r);
        log = log_;
    }
    if (r.provider != "Local" && !log.empty()) {
        const QJsonObject o{{"time", qs(r.time)},
                            {"feature", qs(r.feature)},
                            {"provider", qs(r.provider)},
                            {"model", qs(r.model)},
                            {"input_tokens", r.inputTokens},
                            {"output_tokens", r.outputTokens},
                            {"cost_usd", r.costUsd},
                            {"bytes_sent", static_cast<double>(r.bytesSent)},
                            {"bytes_received", static_cast<double>(r.bytesReceived)},
                            {"charter_version", r.charterVersion},
                            {"ok", r.ok},
                            {"failure", qs(r.failure)},
                            {"route", qs(r.route)}};
        std::error_code ec;
        std::filesystem::create_directories(log.parent_path(), ec);
        std::ofstream f(log, std::ios::app | std::ios::binary);
        f << QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString() << "\n";
        if (contentOf && reply) {  // debug switch only
            auto content = log;
            content.replace_filename("ai_content_debug.jsonl");
            std::ofstream c(content, std::ios::app | std::ios::binary);
            c << QJsonDocument(QJsonObject{{"time", qs(r.time)}, {"system", qs(contentOf->system)}, {"user", qs(contentOf->user)},
                                           {"answer", qs(reply->text)}})
                     .toJson(QJsonDocument::Compact)
                     .toStdString()
              << "\n";
        }
    }
    if (onCall) onCall(r);
    logInfo("ai", "Call", {field("feature", r.feature), field("provider", r.provider), field("model", r.model), field("ok", r.ok ? "true" : "false"),
                           field("in", r.inputTokens), field("out", r.outputTokens), field("failure", r.failure)});
}

std::vector<CallRecord> AiRouter::readCallLog(const std::filesystem::path& file) {
    std::vector<CallRecord> out;
    std::ifstream f(file, std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        if (o.isEmpty()) continue;
        CallRecord r;
        r.time = str(o.value("time"));
        r.feature = str(o.value("feature"));
        r.provider = str(o.value("provider"));
        r.model = str(o.value("model"));
        r.inputTokens = o.value("input_tokens").toInt();
        r.outputTokens = o.value("output_tokens").toInt();
        r.costUsd = o.value("cost_usd").toDouble();
        r.bytesSent = static_cast<std::uint64_t>(o.value("bytes_sent").toDouble());
        r.bytesReceived = static_cast<std::uint64_t>(o.value("bytes_received").toDouble());
        r.charterVersion = o.value("charter_version").toInt();
        r.ok = o.value("ok").toBool(true);
        r.failure = str(o.value("failure"));
        r.route = str(o.value("route"));
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace eda::assistant
