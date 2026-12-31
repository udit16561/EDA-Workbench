#pragma once
// v1.3 K1: one interface for every model the Assistant can use (ADR-017).
//  * Local: the pinned llama-server (LlamaServer.h), unchanged.
//  * Anthropic: the Messages API.
//  * OpenAI, Google Gemini and any OpenAI-compatible endpoint (OpenRouter, Groq, Cerebras, Mistral,
//    Azure OpenAI, a local Ollama or LM Studio): the Chat Completions wire format.
// complete = chat(); stream = chat() with ChatRequest::onText; structured output = ChatRequest::
// jsonSchema; read-only tool calls = ChatRequest::tools (cloud only).

#include <string>
#include <vector>

#include "assistant/ChatBackend.h"

namespace eda::assistant {

enum class ProviderKind { Local, Anthropic, OpenAI, Gemini, Compatible };
const char* toString(ProviderKind k);
ProviderKind providerKindFromString(const std::string& s);  // unknown -> Compatible

// How an OpenAI-compatible endpoint takes a JSON schema.
enum class SchemaMode { JsonSchema, JsonObject, None };

// A configured cloud provider (Settings > AI). Never holds the key.
struct ProviderSpec {
    ProviderKind kind = ProviderKind::Anthropic;
    std::string preset;   // preset id (aiPresets()), "" = custom
    std::string label;    // shown in the panel ("Anthropic", "Groq (free)")
    std::string baseUrl;  // ends before /messages or /chat/completions
    std::string model;
    std::string keyName;  // Credential Manager target EDAWorkbench/ai/<keyName>; env EDA_AI_KEY_<KEYNAME>
    SchemaMode schema = SchemaMode::JsonSchema;
    bool freeTier = false;
    int contextTokens = 0;  // 0 = large; small values switch on the compact schema card
};

// v1.3 K1b: one-click presets. Read from each provider's own documentation on 2026-12-17; free
// limits and models change often, so the model stays editable and the list is read from /models.
// v1.5 L3: three tiers per paid provider (docs/MODEL_TIERS.md). Balanced is the default; bulk jobs use Economy.
enum class ModelTier { Economy, Balanced, Best };
const char* toString(ModelTier t);                    // economy, balanced, best
ModelTier modelTierFromString(const std::string& s);  // unknown -> Balanced

struct AiPreset {
    std::string id;
    std::string name;
    ProviderSpec spec;
    std::string keyUrl;        // "Get a key" link: the provider's own key page
    std::string note;          // dated free-limit note
    std::string trainingNote;  // whether the free tier may use prompts for training
    std::string bulkModel;     // a cheaper model for jobs of many calls ("" = the same)
    // v1.5 L2: the analyst evaluation of this preset (docs/AI_EVAL.md section 9), shown in Settings; below = it missed the bar
    std::string analystEval;
    bool analystBelowBar = false;
    std::vector<std::string> tiers;  // v1.5 L3: Economy, Balanced, Best model ids (empty: a free or custom preset, one model)
    std::string tierModel(ModelTier t) const { return tiers.size() == 3 ? tiers[std::size_t(t)] : spec.model; }
};
const std::vector<AiPreset>& aiPresets();
const AiPreset* findPreset(const std::string& id);
// v1.5 L2: the local model's result on the analyst questions (docs/AI_EVAL.md section 9), shown in Settings > AI.
inline constexpr const char* kLocalAnalystEval =
    "Analyst questions (test of 2026-12-29): 26 of 32 right; weaker on Student results (8 of 11), so check the analyses it chose. "
    "No unchecked number reached an answer.";
inline constexpr bool kLocalAnalystBelowBar = true;

class AiProvider : public IChatBackend {
public:
    virtual ProviderKind kind() const = 0;
    virtual std::string label() const = 0;
    virtual std::string model() const = 0;
};

}  // namespace eda::assistant
