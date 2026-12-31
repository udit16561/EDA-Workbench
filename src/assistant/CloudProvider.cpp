// v1.3 K1: Anthropic and OpenAI-compatible wire formats (CloudProvider.h).
#include "assistant/CloudProvider.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <map>

#include "assistant/Assistant.h"
#include "assistant/Grounding.h"
#include "core/Stopwatch.h"

namespace eda::assistant {

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string str(const QJsonValue& v) { return v.toString().toStdString(); }

bool isAnthropic(const ProviderSpec& s) { return s.kind == ProviderKind::Anthropic; }

std::string base(const ProviderSpec& s) {
    std::string b = s.baseUrl;
    while (!b.empty() && b.back() == '/') b.pop_back();
    return b;
}

QJsonObject parseObject(const std::string& text) {
    const auto d = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    return d.isObject() ? d.object() : QJsonObject();
}

// Reasoning models spend output tokens on thinking before the answer: room for it (billed only when used).
int outputCeiling(const ChatRequest& r) { return r.maxTokens + 4096; }

std::string systemText(const ProviderSpec& spec, const ChatRequest& r) {
    std::string s = charterText();
    s += (s.empty() ? "" : "\n\n") + r.system;
    if (!r.jsonSchema.empty() && !isAnthropic(spec) && spec.schema != SchemaMode::JsonSchema)
        s += "\n\nAnswer with one JSON object, nothing else, that follows this JSON schema:\n" + r.jsonSchema;
    return s;
}

// ---- Anthropic Messages API ----
QJsonObject anthropicBody(const ProviderSpec& spec, const ChatRequest& r, bool stream) {
    QJsonArray messages{QJsonObject{{"role", "user"}, {"content", qs(r.user)}}};
    QJsonArray pendingResults;
    auto flushResults = [&] {
        if (pendingResults.isEmpty()) return;
        messages.append(QJsonObject{{"role", "user"}, {"content", pendingResults}});
        pendingResults = QJsonArray();
    };
    for (const auto& t : r.history) {
        if (t.role == "tool") {
            pendingResults.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", qs(t.toolCallId)}, {"content", qs(t.text)}});
            continue;
        }
        flushResults();
        QJsonArray content;
        if (!t.text.empty()) content.append(QJsonObject{{"type", "text"}, {"text", qs(t.text)}});
        for (const auto& c : t.calls)
            content.append(QJsonObject{{"type", "tool_use"}, {"id", qs(c.id)}, {"name", qs(c.name)}, {"input", parseObject(c.arguments)}});
        messages.append(QJsonObject{{"role", "assistant"}, {"content", content}});
    }
    flushResults();
    QJsonObject body{{"model", qs(spec.model)},
                     {"max_tokens", outputCeiling(r)},
                     {"system", qs(systemText(spec, r))},
                     {"messages", messages}};
    QJsonObject output{{"effort", "low"}};
    if (!r.jsonSchema.empty()) {
        const QJsonObject schema = parseObject(r.jsonSchema);
        if (!schema.isEmpty()) output["format"] = QJsonObject{{"type", "json_schema"}, {"schema", schema}};
    }
    body["output_config"] = output;
    if (!r.tools.empty()) {
        QJsonArray tools;
        for (const auto& t : r.tools)
            tools.append(QJsonObject{{"name", qs(t.name)}, {"description", qs(t.description)}, {"input_schema", parseObject(t.schema)}});
        body["tools"] = tools;
    }
    if (stream) body["stream"] = true;
    return body;
}

Result<ChatReply> parseAnthropic(const QJsonObject& o) {
    if (o.value("type").toString() == "error" || !o.contains("content"))
        return Status(ErrorCode::Internal, "the provider's answer is not a message");
    ChatReply reply;
    for (const auto& v : o.value("content").toArray()) {
        const QJsonObject b = v.toObject();
        const QString type = b.value("type").toString();
        if (type == "text") reply.text += str(b.value("text"));
        else if (type == "tool_use")
            reply.toolCalls.push_back({str(b.value("id")), str(b.value("name")),
                                       QJsonDocument(b.value("input").toObject()).toJson(QJsonDocument::Compact).toStdString()});
    }
    const QJsonObject u = o.value("usage").toObject();
    reply.promptTokens = u.value("input_tokens").toInt() + u.value("cache_read_input_tokens").toInt() + u.value("cache_creation_input_tokens").toInt();
    reply.predictedTokens = u.value("output_tokens").toInt();
    reply.model = str(o.value("model"));
    if (o.value("stop_reason").toString() == "refusal") return Status(ErrorCode::Internal, "the model declined to answer this request");
    // v1.5 L3: the 5.6 models can stop when the structured output does not match the schema; the reply is not used
    if (o.value("stop_reason").toString() == "schema_enforcement_failed") return Status(ErrorCode::Internal, "the model's answer did not match the requested format");
    return reply;
}

// ---- OpenAI Chat Completions (OpenAI, Gemini, compatible) ----
QJsonObject openAiBody(const ProviderSpec& spec, const ChatRequest& r, bool stream) {
    QJsonArray messages{QJsonObject{{"role", "system"}, {"content", qs(systemText(spec, r))}},
                        QJsonObject{{"role", "user"}, {"content", qs(r.user)}}};
    for (const auto& t : r.history) {
        if (t.role == "tool") {
            messages.append(QJsonObject{{"role", "tool"}, {"tool_call_id", qs(t.toolCallId)}, {"content", qs(t.text)}});
            continue;
        }
        QJsonObject m{{"role", "assistant"}, {"content", t.text.empty() ? QJsonValue() : QJsonValue(qs(t.text))}};
        QJsonArray calls;
        for (const auto& c : t.calls)
            calls.append(QJsonObject{{"id", qs(c.id)}, {"type", "function"}, {"function", QJsonObject{{"name", qs(c.name)}, {"arguments", qs(c.arguments)}}}});
        if (!calls.isEmpty()) m["tool_calls"] = calls;
        messages.append(m);
    }
    QJsonObject body{{"model", qs(spec.model)}, {"messages", messages}};
    // OpenAI's own API wants max_completion_tokens; compatible endpoints take max_tokens.
    body[spec.kind == ProviderKind::OpenAI ? "max_completion_tokens" : "max_tokens"] = outputCeiling(r);
    // Short checked answers need little thinking (as effort "low" for Anthropic). Gemini's OpenAI endpoint
    // takes reasoning_effort on every model family (docs read 2026-12-18); other endpoints may refuse it.
    if (spec.kind == ProviderKind::Gemini) body["reasoning_effort"] = "low";
    if (!r.jsonSchema.empty()) {
        const QJsonObject schema = parseObject(r.jsonSchema);
        if (spec.schema == SchemaMode::JsonSchema && !schema.isEmpty())
            body["response_format"] = QJsonObject{{"type", "json_schema"},
                                                  {"json_schema", QJsonObject{{"name", "answer"}, {"schema", schema}, {"strict", false}}}};
        else if (spec.schema == SchemaMode::JsonObject)
            body["response_format"] = QJsonObject{{"type", "json_object"}};
    }
    if (!r.tools.empty()) {
        QJsonArray tools;
        for (const auto& t : r.tools)
            tools.append(QJsonObject{{"type", "function"},
                                     {"function", QJsonObject{{"name", qs(t.name)}, {"description", qs(t.description)}, {"parameters", parseObject(t.schema)}}}});
        body["tools"] = tools;
    }
    if (stream) {
        body["stream"] = true;
        if (spec.schema != SchemaMode::JsonObject) body["stream_options"] = QJsonObject{{"include_usage", true}};
    }
    return body;
}

Result<ChatReply> parseOpenAi(const QJsonObject& o) {
    const QJsonArray choices = o.value("choices").toArray();
    if (choices.isEmpty()) return Status(ErrorCode::Internal, "the provider's answer has no choices");
    ChatReply reply;
    const QJsonObject m = choices.at(0).toObject().value("message").toObject();
    reply.text = str(m.value("content"));
    for (const auto& v : m.value("tool_calls").toArray()) {
        const QJsonObject c = v.toObject();
        const QJsonObject f = c.value("function").toObject();
        reply.toolCalls.push_back({str(c.value("id")), str(f.value("name")), str(f.value("arguments"))});
    }
    const QJsonObject u = o.value("usage").toObject();
    reply.promptTokens = u.value("prompt_tokens").toInt();
    reply.predictedTokens = u.value("completion_tokens").toInt();
    reply.model = str(o.value("model"));
    return reply;
}

std::string providerMessage(const std::string& body) {
    const QJsonObject o = parseObject(body);
    QJsonValue e = o.value("error");
    if (e.isArray() && !e.toArray().isEmpty()) e = e.toArray().at(0);
    std::string msg = e.isObject() ? str(e.toObject().value("message")) : e.isString() ? str(e) : str(o.value("message"));
    if (msg.size() > 240) msg = msg.substr(0, 240) + "…";
    return msg;
}

}  // namespace

std::string requestBody(const ProviderSpec& spec, const ChatRequest& request, bool stream) {
    const QJsonObject b = isAnthropic(spec) ? anthropicBody(spec, request, stream) : openAiBody(spec, request, stream);
    return QJsonDocument(b).toJson(QJsonDocument::Compact).toStdString();
}

HttpCall buildCall(const ProviderSpec& spec, const ChatRequest& request, bool stream) {
    HttpCall c;
    c.keyName = spec.keyName;
    c.stream = stream;
    c.body = requestBody(spec, request, stream);
    c.headers.push_back({"Content-Type", "application/json"});
    if (isAnthropic(spec)) {
        c.url = base(spec) + "/messages";
        c.auth = KeyAuth::XApiKey;
        c.headers.push_back({"anthropic-version", kAnthropicVersion});
    } else {
        c.url = base(spec) + "/chat/completions";
        c.auth = KeyAuth::Bearer;
        if (spec.preset == "openrouter-free") c.headers.push_back({"X-OpenRouter-Title", "EDA Workbench"});
    }
    return c;
}

Result<ChatReply> parseAnswer(const ProviderSpec& spec, const std::string& body) {
    const QJsonObject o = parseObject(body);
    if (o.isEmpty()) return Status(ErrorCode::Internal, "the provider's answer is not JSON");
    return isAnthropic(spec) ? parseAnthropic(o) : parseOpenAi(o);
}

std::string errorMessage(const ProviderSpec& spec, const HttpResult& r, CallFailure failure, int retryAfterSeconds) {
    const std::string who = spec.label.empty() ? std::string(toString(spec.kind)) : spec.label;
    const std::string detail = providerMessage(r.body);
    switch (failure) {
        case CallFailure::Unauthorized:
            return who + " did not accept the key (HTTP " + std::to_string(r.status) + "). Check it in Settings > AI.";
        case CallFailure::RateLimited: {
            std::string m = spec.freeTier ? who + ": free limit reached" : who + ": rate or spending limit reached";
            if (retryAfterSeconds > 0)
                m += ", resets at " + QDateTime::currentDateTime().addSecs(retryAfterSeconds).toString("HH:mm").toStdString();
            return m + (detail.empty() ? "." : " (" + detail + ").");
        }
        case CallFailure::Server:
            return who + " has a problem (HTTP " + std::to_string(r.status) + "); try again later.";
        default:
            return who + " refused the request (HTTP " + std::to_string(r.status) + ")" + (detail.empty() ? "." : ": " + detail);
    }
}

Result<ChatReply> CloudProvider::chat(const ChatRequest& request, const CancellationToken* token) {
    Stopwatch sw;
    const bool stream = static_cast<bool>(request.onText);
    const HttpCall call = buildCall(spec_, request, stream);
    // Streams: text as it arrives; tool calls and usage collected from the events.
    ChatReply streamed;
    std::map<int, ToolCall> calls;  // by block / tool index
    bool streamError = false;
    std::string streamErrorText;
    auto onEvent = [&](const std::string& event, const std::string& data) {
        if (data == "[DONE]") return;
        const QJsonObject o = parseObject(data);
        if (isAnthropic(spec_)) {
            const QString type = o.value("type").toString();
            if (type == "message_start") {
                const QJsonObject m = o.value("message").toObject();
                streamed.model = str(m.value("model"));
                const QJsonObject u = m.value("usage").toObject();
                streamed.promptTokens = u.value("input_tokens").toInt() + u.value("cache_read_input_tokens").toInt() +
                                        u.value("cache_creation_input_tokens").toInt();
            } else if (type == "content_block_start") {
                const QJsonObject b = o.value("content_block").toObject();
                if (b.value("type").toString() == "tool_use") calls[o.value("index").toInt()] = {str(b.value("id")), str(b.value("name")), ""};
            } else if (type == "content_block_delta") {
                const QJsonObject d = o.value("delta").toObject();
                if (d.value("type").toString() == "text_delta") {
                    const std::string piece = str(d.value("text"));
                    streamed.text += piece;
                    if (!piece.empty()) request.onText(piece);
                } else if (d.value("type").toString() == "input_json_delta") {
                    calls[o.value("index").toInt()].arguments += str(d.value("partial_json"));
                }
            } else if (type == "message_delta") {
                streamed.predictedTokens = o.value("usage").toObject().value("output_tokens").toInt();
                if (o.value("delta").toObject().value("stop_reason").toString() == "refusal") {
                    streamError = true;
                    streamErrorText = "the model declined to answer this request";
                }
            } else if (type == "error" || event == "error") {
                streamError = true;
                streamErrorText = providerMessage(data);
            }
            return;
        }
        if (o.contains("error")) {
            streamError = true;
            streamErrorText = providerMessage(data);
            return;
        }
        if (o.contains("model") && streamed.model.empty()) streamed.model = str(o.value("model"));
        const QJsonObject u = o.value("usage").toObject();
        if (!u.isEmpty()) {
            streamed.promptTokens = u.value("prompt_tokens").toInt();
            streamed.predictedTokens = u.value("completion_tokens").toInt();
        }
        const QJsonArray choices = o.value("choices").toArray();
        if (choices.isEmpty()) return;
        const QJsonObject d = choices.at(0).toObject().value("delta").toObject();
        const std::string piece = str(d.value("content"));
        if (!piece.empty()) {
            streamed.text += piece;
            request.onText(piece);
        }
        for (const auto& v : d.value("tool_calls").toArray()) {
            const QJsonObject c = v.toObject();
            ToolCall& t = calls[c.value("index").toInt()];
            if (c.contains("id")) t.id = str(c.value("id"));
            const QJsonObject f = c.value("function").toObject();
            if (f.contains("name")) t.name += str(f.value("name"));
            t.arguments += str(f.value("arguments"));
        }
    };
    EDA_ASSIGN_OR_RETURN(HttpResult r, AiClient::send(call, onEvent, token));
    if (r.status >= 400) return Status(ErrorCode::IoError, errorMessage(spec_, r, AiClient::lastFailure(), AiClient::lastRetryAfterSeconds()));
    ChatReply reply;
    if (stream) {
        if (streamError) return Status(ErrorCode::IoError, spec_.label + ": " + streamErrorText);
        reply = std::move(streamed);
        for (auto& [i, c] : calls) reply.toolCalls.push_back(std::move(c));
    } else {
        EDA_ASSIGN_OR_RETURN(reply, parseAnswer(spec_, r.body));
    }
    reply.text = stripThinking(reply.text);  // <think>…</think> from open models on compatible endpoints
    reply.provider = spec_.label;
    if (reply.model.empty()) reply.model = spec_.model;
    reply.bytesSent = r.bytesSent;
    reply.bytesReceived = r.bytesReceived;
    reply.ms = sw.elapsedMs();
    if (reply.ms > 0) reply.tokensPerSecond = reply.predictedTokens / (reply.ms / 1000.0);
    return reply;
}

Result<std::vector<std::string>> CloudProvider::listModels(const CancellationToken* token) const {
    HttpCall c;
    c.method = "GET";
    c.keyName = spec_.keyName;
    c.url = base(spec_) + "/models";
    if (isAnthropic(spec_)) {
        c.url += "?limit=100";
        c.auth = KeyAuth::XApiKey;
        c.headers.push_back({"anthropic-version", kAnthropicVersion});
    } else {
        c.auth = KeyAuth::Bearer;
    }
    EDA_ASSIGN_OR_RETURN(HttpResult r, AiClient::send(c, {}, token));
    if (r.status >= 400) return Status(ErrorCode::IoError, errorMessage(spec_, r, AiClient::lastFailure(), AiClient::lastRetryAfterSeconds()));
    const QJsonObject o = parseObject(r.body);
    std::vector<std::string> ids;
    for (const auto& v : o.value("data").toArray()) {
        std::string id = str(v.toObject().value("id"));
        if (id.rfind("models/", 0) == 0) id = id.substr(7);  // Gemini names models "models/…"
        if (!id.empty()) ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

}  // namespace eda::assistant
