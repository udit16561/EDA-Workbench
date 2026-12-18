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
struct AiPreset {
    std::string id;
    std::string name;
    ProviderSpec spec;
    std::string keyUrl;        // "Get a key" link: the provider's own key page
    std::string note;          // dated free-limit note
    std::string trainingNote;  // whether the free tier may use prompts for training
    std::string bulkModel;     // a cheaper model for jobs of many calls ("" = the same)
};
const std::vector<AiPreset>& aiPresets();
const AiPreset* findPreset(const std::string& id);

class AiProvider : public IChatBackend {
public:
    virtual ProviderKind kind() const = 0;
    virtual std::string label() const = 0;
    virtual std::string model() const = 0;
};

}  // namespace eda::assistant
