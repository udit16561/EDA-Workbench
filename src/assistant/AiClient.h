#pragma once
// v1.3 K1: the one class that talks to cloud AI providers (ADR-017). Nothing else in the app sends
// a request to a model over the network, and nothing else constructs a QNetworkAccessManager
// (a test checks the sources).
//  * Qt Network with Windows Schannel (no OpenSSL shipped); certificate verification always on;
//    TLS 1.2 or later; plain http only to this PC (127.0.0.1 / localhost: Ollama, LM Studio, tests).
//  * Server-sent events, a transfer timeout, cancellation through the token.
//  * At most 3 retries on 429 / 5xx, honouring Retry-After; a wait longer than maxRetryWaitSeconds
//    is not waited for: the call fails with "limit reached, resets at …" (never a retry loop).
//  * Proxy: manual host/port when set, else HTTPS_PROXY from the environment, else the system proxy
//    (including PAC); NO_PROXY honoured; this PC is always direct. Proxy credentials come from
//    Windows Credential Manager (EDAWorkbench/proxy) or the proxy URL in the environment.
//  * Keys: Windows Credential Manager (EDAWorkbench/ai/<name>), else EDA_AI_KEY_<NAME>. Only this
//    class reads a key back, and it never puts one into a log, an error message or a result.
// Synchronous: call from a job thread (runs its own event loop), never from the GUI thread.

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::assistant {

enum class KeyAuth { None, Bearer, XApiKey };

struct HttpCall {
    std::string method = "POST";  // POST or GET
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    bool stream = false;  // a 200 answer is read as server-sent events
    KeyAuth auth = KeyAuth::None;
    std::string keyName;  // which key (EDAWorkbench/ai/<keyName>)
};

struct HttpResult {
    int status = 0;
    std::string body;                           // the whole body (also for streams)
    std::map<std::string, std::string> headers;  // lower-case names
    int attempts = 0;
    std::uint64_t bytesSent = 0;
    std::uint64_t bytesReceived = 0;
};

// Why the last call on this thread failed (the router's fallback chain and messages).
enum class CallFailure { None, NoKey, Offline, Tls, Timeout, Unauthorized, RateLimited, Server, BadRequest, Cancelled, Proxy };

struct NetworkOptions {
    std::string proxyHost;  // manual proxy (fallback when the system proxy does not work)
    int proxyPort = 0;
    std::string noProxy;  // comma-separated host suffixes; "" = NO_PROXY from the environment
    int timeoutMs = 120000;
    int maxRetries = 3;
    int maxRetryWaitSeconds = 30;
    int firstBackoffMs = 1000;
};

class AiClient {
public:
    using SseHandler = std::function<void(const std::string& event, const std::string& data)>;

    // Sends one call (with retries). An HTTP error answer is a result (status >= 400), with
    // lastFailure() set; a network failure is an error Status.
    static Result<HttpResult> send(const HttpCall& call, const SseHandler& onEvent, const CancellationToken* token);

    static void setNetworkOptions(const NetworkOptions& o);
    static NetworkOptions networkOptions();
    static CallFailure lastFailure();  // of the last send() on this thread
    // Seconds until a rate limit resets (from Retry-After or x-ratelimit-reset-*), 0 = unknown.
    static int lastRetryAfterSeconds();

    // Keys (Settings > AI). store/remove write Credential Manager only.
    static Status storeKey(const std::string& keyName, const std::string& key);
    static Status removeKey(const std::string& keyName);
    // "Windows Credential Manager", "environment variable EDA_AI_KEY_…" or "" (no key).
    static std::string keySource(const std::string& keyName);
    static Status storeProxyCredentials(const std::string& user, const std::string& password);

    // Test hook (v1.3 K6): requests sent since the start (every attempt counts).
    static std::uint64_t requestCount();
    // Error text without any part of a key: removes `key` and anything shaped like one.
    static std::string scrubSecrets(std::string text, const std::string& key = {});

private:
    static std::string readKey(const std::string& keyName);
};

}  // namespace eda::assistant
