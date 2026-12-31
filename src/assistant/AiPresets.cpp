// v1.3 K1b: provider presets. Every value below was read from the provider's own documentation on
// 2026-12-17 (docs/AI_PROVIDERS.md lists the pages). GitHub Models is not offered: GitHub retired
// its inference API on 2026-07-30 (QUESTIONS #105).
#include "assistant/AiProvider.h"

namespace eda::assistant {

const char* toString(ProviderKind k) {
    switch (k) {
        case ProviderKind::Local: return "local";
        case ProviderKind::Anthropic: return "anthropic";
        case ProviderKind::OpenAI: return "openai";
        case ProviderKind::Gemini: return "gemini";
        case ProviderKind::Compatible: return "compatible";
    }
    return "compatible";
}

ProviderKind providerKindFromString(const std::string& s) {
    if (s == "local") return ProviderKind::Local;
    if (s == "anthropic") return ProviderKind::Anthropic;
    if (s == "openai") return ProviderKind::OpenAI;
    if (s == "gemini") return ProviderKind::Gemini;
    return ProviderKind::Compatible;
}

namespace {

AiPreset preset(std::string id, std::string name, ProviderKind kind, std::string baseUrl, std::string model, std::string keyName,
                SchemaMode schema, bool free, int context, std::string keyUrl, std::string note, std::string training,
                std::string bulk = {}) {
    AiPreset p;
    p.id = id;
    p.name = name;
    p.spec.kind = kind;
    p.spec.preset = std::move(id);
    p.spec.label = std::move(name);
    p.spec.baseUrl = std::move(baseUrl);
    p.spec.model = std::move(model);
    p.spec.keyName = std::move(keyName);
    p.spec.schema = schema;
    p.spec.freeTier = free;
    p.spec.contextTokens = context;
    p.keyUrl = std::move(keyUrl);
    p.note = std::move(note);
    p.trainingNote = std::move(training);
    p.bulkModel = std::move(bulk);
    return p;
}

}  // namespace

const char* toString(ModelTier t) {
    switch (t) {
        case ModelTier::Economy: return "economy";
        case ModelTier::Best: return "best";
        default: return "balanced";
    }
}

ModelTier modelTierFromString(const std::string& s) {
    if (s == "economy") return ModelTier::Economy;
    if (s == "best") return ModelTier::Best;
    return ModelTier::Balanced;
}

namespace {
AiPreset withEval(AiPreset p, std::string eval, bool belowBar = false) {  // v1.5 L2: docs/AI_EVAL.md section 9
    p.analystEval = std::move(eval);
    p.analystBelowBar = belowBar;
    return p;
}
constexpr const char* kNotMeasured = "Analyst questions: not measured (no test key); every number it writes is still checked.";
AiPreset withTiers(AiPreset p, std::vector<std::string> tiers) {
    p.analystEval = kNotMeasured;
    p.tiers = std::move(tiers);
    p.spec.model = p.tiers[1];  // Balanced by default
    p.bulkModel = p.tiers[0];   // bulk jobs: Economy
    return p;
}
}  // namespace

const std::vector<AiPreset>& aiPresets() {
    static const std::vector<AiPreset> presets = {
        withEval(preset("gemini-free", "Google Gemini (AI Studio, free tier)", ProviderKind::Gemini,
               "https://generativelanguage.googleapis.com/v1beta/openai", "gemini-3.8-flash", "gemini", SchemaMode::JsonSchema, true, 0,
               "https://aistudio.google.com/apikey",
               "Free tier for the Flash models, with per-minute and per-day limits shown in AI Studio (read 2026-12-17).",
               "On the free tier Google may use prompts and answers to improve its products, and people may review them; "
               "do not send confidential data (Gemini API terms, effective 2026-03-23)."),
                 "Analyst questions: not measured (2026-12-29: the free tier answered 9 of 32 before its daily limit, 7 right)."),
        withEval(preset("groq-free", "Groq (free tier)", ProviderKind::Compatible, "https://api.groq.com/openai/v1", "openai/gpt-oss-120b", "groq",
               SchemaMode::JsonSchema, true, 8000, "https://console.groq.com/keys",
               "Free plan: about 10 requests a minute, 100 a day and 8,000 tokens a minute per model (read 2026-12-17).",
               "Groq does not keep inference data by default; troubleshooting logs up to 30 days (Your data page, read 2026-12-17)."),
                 "Analyst questions (held-out, 2026-12-29): 31 of 32 right, both held-out domains 11 of 11; no unchecked number reached an answer."),
        preset("cerebras-free", "Cerebras (free tier)", ProviderKind::Compatible, "https://api.cerebras.ai/v1", "gpt-oss-120b", "cerebras",
               SchemaMode::JsonSchema, true, 8000, "https://cloud.cerebras.ai/",
               "Free tier with per-minute and per-day limits shown in the Cerebras console (read 2026-12-17).",
               "Cerebras says it does not keep inference inputs and outputs; it may use de-identified data for research "
               "(privacy policy effective 2024-08-27)."),
        preset("openrouter-free", "OpenRouter (:free models)", ProviderKind::Compatible, "https://openrouter.ai/api/v1", "", "openrouter",
               SchemaMode::JsonSchema, true, 0, "https://openrouter.ai/settings/keys",
               "Models ending in :free: 20 requests a minute and 50 a day (1,000 a day after buying 10 credits) (read 2026-12-17).",
               "Some providers behind free models may log or train on prompts; turn that off in OpenRouter's privacy settings, "
               "which then skips such providers."),
        preset("mistral-free", "Mistral (free Experiment tier)", ProviderKind::Compatible, "https://api.mistral.ai/v1", "mistral-small-latest",
               "mistral", SchemaMode::JsonObject, true, 0, "https://console.mistral.ai/api-keys",
               "Free mode with low rate limits shown in the Mistral console (read 2026-12-17).",
               "In free mode Mistral may use inputs and outputs to train its models; you can opt out in the console."),
        withTiers(preset("anthropic", "Anthropic (paid)", ProviderKind::Anthropic, "https://api.anthropic.com/v1", "", "anthropic",
                         SchemaMode::JsonSchema, false, 0, "https://platform.claude.com/settings/keys",
                         "Billed to your Anthropic account, per million input / output tokens: Economy Claude Haiku 5.5 USD 0.10 / 0.50, "
                         "Balanced Claude Sonnet 5.6 USD 2 / 10, Best Claude Opus 5.6 USD 4 / 20 (needs 30-day data retention) (read 2026-12-10).",
                         "Anthropic does not train on API data by default."),
                  {"claude-haiku-5-5", "claude-sonnet-5-6", "claude-opus-5-6"}),
        withTiers(preset("openai", "OpenAI (paid)", ProviderKind::OpenAI, "https://api.openai.com/v1", "", "openai", SchemaMode::JsonSchema, false, 0,
                         "https://platform.openai.com/api-keys",
                         "Billed to your OpenAI account, per million input / output tokens: Economy gpt-6-luna USD 0.10 / 0.50, "
                         "Balanced gpt-6.1-terra USD 1 / 5, Best gpt-6.3-astra USD 8 / 40 (read 2026-12-29).",
                         "OpenAI does not train on API data by default."),
                  {"gpt-6-luna", "gpt-6.1-terra", "gpt-6.3-astra"}),
        withTiers(preset("gemini", "Google Gemini (paid)", ProviderKind::Gemini, "https://generativelanguage.googleapis.com/v1beta/openai", "", "gemini",
                         SchemaMode::JsonSchema, false, 0, "https://aistudio.google.com/apikey",
                         "Billed to your Google Cloud account, per million input / output tokens: Economy gemini-3.5-flash-lite USD 0.30 / 2.50, "
                         "Balanced gemini-3.8-flash USD 0.75 / 3.75 (1.50 / 7.50 from 2027-01-01), Best gemini-4-carbon USD 4 / 20 (read 2026-12-29).",
                         "On the paid tier Google does not use prompts to improve its products (Gemini API terms)."),
                  {"gemini-3.5-flash-lite", "gemini-3.8-flash", "gemini-4-carbon"}),
        preset("compatible", "OpenAI-compatible (any base URL)", ProviderKind::Compatible, "http://127.0.0.1:11434/v1", "", "compat",
               SchemaMode::JsonSchema, false, 0, "",
               "Any endpoint with /chat/completions: Azure OpenAI, OpenRouter, a local Ollama or LM Studio.",
               "Depends on the endpoint you choose."),
    };
    return presets;
}

const AiPreset* findPreset(const std::string& id) {
    for (const auto& p : aiPresets())
        if (p.id == id) return &p;
    return nullptr;
}

}  // namespace eda::assistant
