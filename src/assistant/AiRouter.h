#pragma once
// v1.3 K2/K3: the Assistant's one backend. Every feature calls it; it sends the request to Local or
// to the chosen cloud provider by the AI mode, and applies the rules of ADR-017 to cloud calls:
//  * Off (the default): nothing runs. Local: llama-server on this PC, no network.
//  * Cloud: the project's data-sharing level (1 schema and aggregates, 2 + example values,
//    3 + row text; level 3 asks per feature the first time); columns marked sensitive are taken out
//    of the payload, and a feature that would send their row text is refused; optional redaction of
//    e-mails, phone numbers, long digit runs and links; before the first cloud call of a project the
//    exact payload (no key) is shown and must be confirmed.
//  * Cost: prices per model (editable), a session cap that pauses and asks, running totals.
//  * Call log: one JSON line per call, without content (content only with the debug switch).
//  * A failure is a clear message; another provider is tried only when the user switched the
//    fallback chain on, and only after a rate limit.

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "assistant/AiProvider.h"

class QJsonObject;

namespace eda::assistant {

enum class AiMode { Off, Local, Cloud };
const char* toString(AiMode m);
AiMode aiModeFromString(const std::string& s);  // unknown -> Off

struct Price {
    double inputPerMillion = 0;
    double outputPerMillion = 0;
};
// Prices read from the providers' price pages on kPricesRead (USD per million tokens).
inline constexpr const char* kPricesRead = "2026-12-29";
std::map<std::string, Price> defaultPrices();

// App-wide AI settings (Settings > AI). No key: keys live in Credential Manager.
struct AiSettings {
    AiMode mode = AiMode::Off;
    ProviderSpec cloud;
    ModelTier tier = ModelTier::Balanced;  // v1.5 L3: for a preset with tiers, cloud.model is that tier's model
    bool fallbackOn = false;
    std::vector<ProviderSpec> fallback;  // in the user's order, after `cloud`
    double sessionCapUsd = 1.00;
    bool contentLogging = false;  // debug switch: also log the content (warns when turned on)
    std::map<std::string, Price> prices = defaultPrices();
    // v1.3 K4: cloud extras, each behind its own switch (cloud mode only).
    bool dataStory = false;
    bool toolsAssistant = false;
    bool pipelineReview = false;
    bool imageDescriptions = false;  // Experimental
};
QJsonObject toJson(const AiSettings& s);
AiSettings aiSettingsFromJson(const QJsonObject& o);

// Per project (stored with the project).
struct ProjectAi {
    int level = kLevelAggregates;
    bool redact = false;
    std::set<std::string> sensitiveColumns;
    std::set<std::string> level3Features;  // features the user allowed to send row text
    bool previewConfirmed = false;          // the first cloud call's payload was shown and confirmed
};

// What the first cloud call of a project would send (the confirmation dialog).
struct PayloadPreview {
    std::string provider;
    std::string url;
    std::string model;
    std::string feature;
    int level = kLevelAggregates;
    std::string body;  // the request body exactly as sent (the key is a header, never in it)
};

struct CallRecord {
    std::string time;  // ISO local time
    std::string feature;
    std::string provider;
    std::string model;
    int inputTokens = 0;
    int outputTokens = 0;
    double costUsd = 0;
    std::uint64_t bytesSent = 0;
    std::uint64_t bytesReceived = 0;
    int charterVersion = 0;
    bool ok = true;
    std::string failure;  // short code: rate_limited, unauthorized, offline, …
    std::string route;    // v1.5 Z5: why this provider answered (the panel's tooltip; never content)
};

// v1.5 Z5: the one routing policy. The deterministic engine answers first in every feature (the model only
// explains engine results); then, in Cloud mode with the local model installed, a short structured task (a
// grammar or JSON schema, at most kShortTaskTokens to write) stays on this PC; long or open tasks go to the
// cloud model, then to the user's fallback chain (after a rate limit only).
inline constexpr int kShortTaskTokens = 512;
bool isShortStructuredTask(const ChatRequest& r);

// The payload rules on their own (tests, the preview).
std::string redactText(const std::string& text);
std::string removeSensitive(const std::string& text, const std::set<std::string>& columns);
double costOf(const std::map<std::string, Price>& prices, const ProviderSpec& spec, int inputTokens, int outputTokens);
// v1.5 L3: jobs of many calls (fields from texts, group names) run on the provider's Economy tier; the analyst and
// every other feature on the chosen tier. The same charter and schemas for every tier.
bool bulkFeature(const std::string& feature);
ProviderSpec specFor(const ProviderSpec& chosen, const std::string& feature);
// The analyst's cost before sending: a plan and an answer (with one re-ask allowed for), in USD.
double estimateQuestionCost(const std::map<std::string, Price>& prices, const ProviderSpec& spec);
// Before a job of many calls (> 20): the estimated cost of `calls` calls (USD; 0 on a free tier).
double estimateCost(const std::map<std::string, Price>& prices, const ProviderSpec& spec, int calls, int inputTokensPerCall,
                    int outputTokensPerCall);
inline constexpr int kEstimateAboveCalls = 20;

class AiRouter final : public IChatBackend {
public:
    // `local`: the llama-server backend, null when not installed. `cloudFactory`: builds the
    // provider for a spec (tests give a fake); empty = CloudProvider.
    explicit AiRouter(std::shared_ptr<IChatBackend> local,
                      std::function<std::shared_ptr<AiProvider>(const ProviderSpec&)> cloudFactory = {});

    Result<ChatReply> chat(const ChatRequest& request, const CancellationToken* token) override;
    int dataLevel() const override;

    void setSettings(const AiSettings& s);
    AiSettings settings() const;
    void setProject(const ProjectAi& p);
    ProjectAi project() const;
    void setLocal(std::shared_ptr<IChatBackend> local);
    bool hasLocal() const;
    // Off, Local or Cloud with a provider: what the header button shows.
    std::string modeLabel() const;
    // A model is on (Local installed and chosen, or Cloud).
    bool available() const;
    // Context of the chosen cloud model when small (compact schema card), 0 = large.
    int contextTokens() const override;

    // Hooks set by the app (called on the calling job thread; the app marshals to the GUI).
    // No hook = refused (tests set them).
    std::function<bool(const PayloadPreview&)> confirmFirstSend;
    std::function<bool(const std::string& feature, const AiPreset* preset)> confirmLevel3;
    std::function<bool(double spentUsd, double capUsd)> confirmOverCap;
    // Called after every call (the panel's cost meter and "answered by").
    std::function<void(const CallRecord&)> onCall;

    void setCallLog(const std::filesystem::path& file);
    std::vector<CallRecord> callsThisSession() const;
    double sessionCostUsd() const;
    static std::vector<CallRecord> readCallLog(const std::filesystem::path& file);

private:
    Result<ChatReply> cloudChat(const ChatRequest& request, const CancellationToken* token);
    void record(const CallRecord& r, const ChatRequest* contentOf, const ChatReply* reply);

    mutable std::mutex mutex_;
    std::shared_ptr<IChatBackend> local_;
    std::function<std::shared_ptr<AiProvider>(const ProviderSpec&)> factory_;
    AiSettings settings_;
    ProjectAi project_;
    double capUsd_ = 1.00;  // raised when the user continues past it
    double spentUsd_ = 0;
    std::vector<CallRecord> calls_;
    std::filesystem::path log_;
};

}  // namespace eda::assistant
