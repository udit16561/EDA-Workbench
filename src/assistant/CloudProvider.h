#pragma once
// v1.3 K1: cloud providers with the user's own key, through AiClient only (ADR-017).
//  * Anthropic: POST {base}/messages, anthropic-version 2026-10-21, structured output through
//    output_config.format (json_schema), tools with input_schema, SSE events (message_start,
//    content_block_*, message_delta). Read from platform.claude.com on 2026-12-17.
//  * OpenAI, Gemini (its OpenAI-compatible endpoint) and any OpenAI-compatible base URL:
//    POST {base}/chat/completions, response_format json_schema (or json_object / none, per preset),
//    function tools, SSE "data:" chunks ending with [DONE]. Read from the providers' docs 2026-12-17.
// The charter goes first in the system prompt. Answers are never trusted: the feature validates
// them with its own schema (SqlGate, validateChartSpec, the field schema).

#include <string>
#include <vector>

#include "assistant/AiClient.h"
#include "assistant/AiProvider.h"

namespace eda::assistant {

inline constexpr const char* kAnthropicVersion = "2026-10-21";

// The request body (exposed for the payload preview and the tests). `stream` adds the stream flag.
std::string requestBody(const ProviderSpec& spec, const ChatRequest& request, bool stream);
// The call for a request: URL, headers, body, auth (no key: AiClient adds it).
HttpCall buildCall(const ProviderSpec& spec, const ChatRequest& request, bool stream);
// A complete (non-stream) answer body -> reply. Error = not the expected JSON.
Result<ChatReply> parseAnswer(const ProviderSpec& spec, const std::string& body);
// A user-facing message for an HTTP error answer (no key, no request content).
std::string errorMessage(const ProviderSpec& spec, const HttpResult& r, CallFailure failure, int retryAfterSeconds);

class CloudProvider final : public AiProvider {
public:
    explicit CloudProvider(ProviderSpec spec) : spec_(std::move(spec)) {}
    Result<ChatReply> chat(const ChatRequest& request, const CancellationToken* token) override;
    ProviderKind kind() const override { return spec_.kind; }
    std::string label() const override { return spec_.label; }
    std::string model() const override { return spec_.model; }
    const ProviderSpec& spec() const { return spec_; }

    // Model ids from the provider's models endpoint (sorted). Test connection uses it too.
    Result<std::vector<std::string>> listModels(const CancellationToken* token) const;

private:
    ProviderSpec spec_;
};

}  // namespace eda::assistant
