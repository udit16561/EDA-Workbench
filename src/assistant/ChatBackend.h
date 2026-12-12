#pragma once
// The assistant talks to a chat backend: the local llama-server (LlamaServer.h) in the app, a fake
// in tests. Requests are short and independent (no conversation state).

#include <string>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::assistant {

struct ChatRequest {
    std::string system;
    std::string user;
    int maxTokens = 256;
    // Non-empty: a JSON schema the answer must follow (llama-server turns it into a grammar).
    std::string jsonSchema;
    // Non-empty: a llama.cpp GBNF grammar the answer must follow (Ask: one SELECT/WITH statement).
    std::string grammar;
};

struct ChatReply {
    std::string text;  // thinking already removed
    int promptTokens = 0;
    int predictedTokens = 0;
    double tokensPerSecond = 0;
    double ms = 0;
};

class IChatBackend {
public:
    virtual ~IChatBackend() = default;
    // Cancelled -> ErrorCode::Cancelled. Never blocks past the token by more than one read.
    virtual Result<ChatReply> chat(const ChatRequest& request, const CancellationToken* token) = 0;
};

}  // namespace eda::assistant
