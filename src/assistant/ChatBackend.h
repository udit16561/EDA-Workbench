#pragma once
// The assistant talks to a chat backend: the local llama-server (LlamaServer.h), a cloud provider
// with the user's own key (CloudProvider.h, ADR-017), the router that picks one of them by the AI
// mode (AiRouter.h), or a fake in tests. Requests are short and independent (no conversation state).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::assistant {

// A read-only tool the model may call (v1.3 K4b). `schema`: the JSON schema of its arguments.
struct ToolDef {
    std::string name;
    std::string description;
    std::string schema;
};
struct ToolCall {
    std::string id;
    std::string name;
    std::string arguments;  // JSON text, untrusted: parse and validate before use
};
// An earlier turn of a tool loop: the model's tool calls, or one tool's result.
struct ChatTurn {
    std::string role;  // "assistant" (calls) or "tool" (result)
    std::string text;
    std::vector<ToolCall> calls;
    std::string toolCallId;
};

// What a request may contain (v1.3 K2): 1 schema and aggregates, 2 + example values, 3 + row text.
inline constexpr int kLevelAggregates = 1;
inline constexpr int kLevelExamples = 2;
inline constexpr int kLevelRowText = 3;

struct ChatRequest {
    std::string system;
    std::string user;
    int maxTokens = 256;
    // Non-empty: a JSON schema the answer must follow (llama-server turns it into a grammar; cloud
    // providers use their native structured output). The caller validates the answer itself.
    std::string jsonSchema;
    // Non-empty: a llama.cpp GBNF grammar the answer must follow (Ask: one SELECT/WITH statement).
    // Cloud providers ignore it; the caller's own checks (SqlGate, validateChartSpec…) still apply.
    std::string grammar;
    // v1.3: the feature asking (call log, cost); the highest data level the payload contains;
    // the columns whose row text is in it (refused when marked sensitive).
    std::string feature = "assistant";
    int dataLevel = kLevelAggregates;
    std::vector<std::string> rowTextColumns;
    // v1.3 K4b: read-only tools (cloud only) and the earlier turns of the loop.
    std::vector<ToolDef> tools;
    std::vector<ChatTurn> history;
    // Streaming: called with each piece of text as it arrives (on the calling thread).
    std::function<void(const std::string&)> onText;
};

struct ChatReply {
    std::string text;  // thinking already removed
    int promptTokens = 0;
    int predictedTokens = 0;
    double tokensPerSecond = 0;
    double ms = 0;
    std::vector<ToolCall> toolCalls;
    std::string provider;  // which provider answered ("Local", "Anthropic", …)
    std::string model;
    double costUsd = 0;
    std::uint64_t bytesSent = 0;  // cloud: request and answer sizes (the call log)
    std::uint64_t bytesReceived = 0;
};

class IChatBackend {
public:
    virtual ~IChatBackend() = default;
    // Cancelled -> ErrorCode::Cancelled. Never blocks past the token by more than one read.
    virtual Result<ChatReply> chat(const ChatRequest& request, const CancellationToken* token) = 0;
    // The highest data level a feature may put into a request (v1.3 K2). Local: everything stays
    // on this PC. Cloud: the project's data-sharing level.
    virtual int dataLevel() const { return kLevelRowText; }
    // The model's context in tokens; 0 = large enough for every prompt. A small one (a free tier of
    // 8,000) gets the compact schema card (v1.3 K1b).
    virtual int contextTokens() const { return 0; }
};

// The text from the first '{' to the last '}' (a cloud model may wrap its JSON answer in a code fence);
// the whole text when there is none. The result is still parsed and checked.
inline std::string outerObject(const std::string& text) {
    const auto b = text.find('{'), e = text.rfind('}');
    return b == std::string::npos || e == std::string::npos || e < b ? text : text.substr(b, e - b + 1);
}

}  // namespace eda::assistant
