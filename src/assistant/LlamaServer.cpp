#include "assistant/LlamaServer.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <atomic>
#include <thread>

#include "assistant/Assistant.h"
#include "assistant/Grounding.h"
#include "core/Logger.h"
#include "core/Stopwatch.h"
#include "workers/ResourceBudget.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#endif

namespace fs = std::filesystem;

namespace eda::assistant {

AssistantConfig defaultAssistantConfig(const fs::path& toolsRoot) {
    AssistantConfig c;
    c.llamaDir = toolsRoot / (std::string("llama.cpp-") + kLlamaBuild);
    c.model = toolsRoot / "models" / "Qwen__Qwen3-4B-GGUF" / kModelRevision / kModelFile;
    c.modelBytes = kModelBytes;
    return c;
}

AssistantAvailability checkAvailability(const AssistantConfig& config) {
    std::error_code ec;
    if (config.llamaDir.empty() || !fs::exists(config.llamaDir / "llama-server.exe", ec))
        return {false, "The Assistant is not installed (llama.cpp " + std::string(kLlamaBuild) + " is missing)."};
    if (config.model.empty() || !fs::exists(config.model, ec))
        return {false, "The Assistant model is not installed (Qwen3-4B, 2.5 GB)."};
    if (config.modelBytes) {
        const auto size = fs::file_size(config.model, ec);
        if (ec || size != config.modelBytes) return {false, "The Assistant model file is incomplete or a different version."};
    }
    return {true, "Qwen3-4B Q4_K_M on llama.cpp " + std::string(kLlamaBuild) + ", " + std::to_string(config.threads) + " threads, on this PC"};
}

#ifdef _WIN32
namespace {

int freeLoopbackPort() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    int port = 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        int len = sizeof(a);
        if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0)
            port = ntohs(a.sin_port);
        closesocket(s);
    }
    WSACleanup();
    return port;
}

std::string randomKey() {
    unsigned char bytes[16]{};
    BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static const char* hex = "0123456789abcdef";
    std::string k;
    for (unsigned char b : bytes) {
        k += hex[b >> 4];
        k += hex[b & 15];
    }
    return k;
}

std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }  // ASCII only (headers)

// One HTTP exchange with the local server. A watcher closes the request handle when the token is
// cancelled, which aborts a blocking WinHTTP call at once.
class Exchange {
public:
    Exchange(int port, const wchar_t* verb, const wchar_t* path, int receiveTimeoutMs) {
        session_ = WinHttpOpen(L"EDAWorkbench-assistant", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (session_) connect_ = WinHttpConnect(session_, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0);
        if (connect_) request_ = WinHttpOpenRequest(connect_, verb, path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (request_) WinHttpSetTimeouts(request_, 2000, 2000, 10000, receiveTimeoutMs);
    }
    ~Exchange() {
        stopWatcher();
        closeRequest();
        if (connect_) WinHttpCloseHandle(connect_);
        if (session_) WinHttpCloseHandle(session_);
    }
    bool ok() const { return request_ != nullptr; }
    void watch(const CancellationToken* token) {
        if (!token) return;
        watcher_ = std::thread([this, token] {
            while (!done_) {
                if (token->isCancelled()) {
                    cancelled_ = true;
                    closeRequest();
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
    }
    bool cancelled() const { return cancelled_; }
    // Sends the body; returns the HTTP status (0 = transport error).
    DWORD send(const std::wstring& headers, const QByteArray& body) {
        HINTERNET r = handle();
        if (!r) return 0;
        if (!WinHttpSendRequest(r, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), static_cast<DWORD>(-1L),
                                const_cast<char*>(body.constData()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0))
            return 0;
        if (!WinHttpReceiveResponse(r, nullptr)) return 0;
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                            WINHTTP_NO_HEADER_INDEX);
        return status;
    }
    // Reads the next chunk of the body; false at the end or on error.
    bool read(std::string& out) {
        out.clear();
        HINTERNET r = handle();
        if (cancelled_ || !r) return false;
        char buf[8192];
        DWORD got = 0;
        if (!WinHttpReadData(r, buf, sizeof(buf), &got) || got == 0) return false;
        out.assign(buf, got);
        return true;
    }

private:
    // Closing the handle from the watcher is WinHTTP's way to abort a blocking call on it.
    HINTERNET handle() {
        std::lock_guard<std::mutex> lock(close_);
        return request_;
    }
    void closeRequest() {
        std::lock_guard<std::mutex> lock(close_);
        if (request_) {
            WinHttpCloseHandle(request_);
            request_ = nullptr;
        }
    }
    void stopWatcher() {
        done_ = true;
        if (watcher_.joinable()) watcher_.join();
    }

    HINTERNET session_ = nullptr, connect_ = nullptr;
    HINTERNET request_ = nullptr;
    std::mutex close_;
    std::thread watcher_;
    std::atomic<bool> done_{false}, cancelled_{false};
};

bool healthOk(int port) {
    Exchange ex(port, L"GET", L"/health", 2000);
    if (!ex.ok() || ex.send(L"", QByteArray()) != 200) return false;
    std::string body, chunk;
    while (ex.read(chunk)) body += chunk;
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(body));
    return doc.object().value("status").toString() == "ok";
}

}  // namespace

LlamaServer::LlamaServer(AssistantConfig config) : config_(std::move(config)) {
    const auto tick = std::clamp(config_.idleStop / 4, std::chrono::seconds(1), std::chrono::seconds(15));
    idleWatcher_ = std::thread([this, tick] {
        std::unique_lock<std::mutex> lock(idleMutex_);
        while (!idleCv_.wait_for(lock, tick, [this] { return shuttingDown_; })) {
            lock.unlock();
            stopIfIdle();
            lock.lock();
        }
    });
}

LlamaServer::~LlamaServer() {
    {
        std::lock_guard<std::mutex> lock(idleMutex_);
        shuttingDown_ = true;
    }
    idleCv_.notify_all();
    if (idleWatcher_.joinable()) idleWatcher_.join();
    stop();
}

bool LlamaServer::running() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return process_.running();
}

std::uint64_t LlamaServer::peakMemoryBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return process_.peakJobMemoryBytes();
}

void LlamaServer::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (process_.running()) logInfo("assistant", "Stopping the Assistant", {field("peak_commit", process_.peakJobMemoryBytes())});
    process_.stop();
    port_ = 0;
}

void LlamaServer::stopIfIdle() {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !process_.running()) return;  // busy: a request is running
    if (std::chrono::steady_clock::now() - lastUse_ < config_.idleStop) return;
    logInfo("assistant", "Assistant idle: stopping", {field("idle_s", static_cast<std::int64_t>(config_.idleStop.count()))});
    process_.stop();
    port_ = 0;
}

Status LlamaServer::ensureStarted(const CancellationToken* token) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (process_.running() && port_) return {};
    const auto avail = checkAvailability(config_);
    if (!avail.available) return Status(ErrorCode::NotFound, avail.reason);
    const auto mem = workers::querySystemMemory();
    if (mem.availablePhysical && mem.availablePhysical < config_.minFreeBytes)
        return Status(ErrorCode::OutOfMemory, "Not enough free memory for the Assistant (needs about " +
                                                  std::to_string(config_.minFreeBytes >> 20) + " MB, " +
                                                  std::to_string(mem.availablePhysical >> 20) + " MB free). Close other work and try again.");
    for (int attempt = 0; attempt < 3; ++attempt) {
        port_ = freeLoopbackPort();
        key_ = randomKey();
        if (!port_) return Status(ErrorCode::Internal, "no free local port for the assistant");
        workers::ProcessSpec spec;
        spec.executable = config_.llamaDir / "llama-server.exe";
        spec.workingDirectory = config_.llamaDir;
        auto w = [](const std::string& s) { return fs::path(s).wstring(); };
        spec.args = {L"-m", config_.model.wstring(), L"-t", std::to_wstring(config_.threads), L"-tb", std::to_wstring(config_.threads),
                     L"-c", std::to_wstring(config_.contextTokens), L"--parallel", L"1", L"--host", L"127.0.0.1",
                     L"--port", std::to_wstring(port_), L"--jinja", L"-ngl", L"0", L"--cache-ram", L"0",
                     L"--no-repack", L"--no-webui"};
        // The key is not in the command line, which other programs can read.
        spec.environment = {{L"CUDA_VISIBLE_DEVICES", L""}, {L"LLAMA_API_KEY", w(key_)}};
        spec.memoryLimitBytes = config_.commitLimitBytes;
        if (!config_.logDir.empty()) {
            spec.stdoutPath = config_.logDir / "llama-server.out.log";
            spec.stderrPath = config_.logDir / "llama-server.log";
        }
        if (auto st = process_.start(spec); !st.isOk()) return st;
        Stopwatch sw;
        const auto deadline = std::chrono::steady_clock::now() + config_.startTimeout;
        while (process_.running() && std::chrono::steady_clock::now() < deadline) {
            if (token && token->isCancelled()) {
                process_.stop();
                return Status(ErrorCode::Cancelled, "cancelled while the assistant was starting");
            }
            if (healthOk(port_)) {
                lastUse_ = std::chrono::steady_clock::now();
                logInfo("assistant", "Assistant ready",
                        {field("port", port_), field("threads", config_.threads), field("load_ms", sw.elapsedMs())});
                return {};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        const bool timedOut = process_.running();
        process_.stop();
        if (timedOut) return Status(ErrorCode::Internal, "the Assistant did not start within " +
                                                         std::to_string(config_.startTimeout.count()) + " s");
        logWarn("assistant", "llama-server exited during start (port taken?); retrying", {field("attempt", attempt + 1)});
    }
    return Status(ErrorCode::Internal, "the Assistant could not start; see llama-server.log in the session folder");
}

Result<ChatReply> LlamaServer::chat(const ChatRequest& request, const CancellationToken* token) {
    if (auto st = ensureStarted(token); !st.isOk()) return st;
    std::lock_guard<std::mutex> lock(mutex_);  // one request at a time (--parallel 1)
    auto r = post(request, token);
    lastUse_ = std::chrono::steady_clock::now();
    return r;
}

Result<ChatReply> LlamaServer::post(const ChatRequest& request, const CancellationToken* token) {
    // v1.3 K3b: the short charter first (the whole one does not fit the 4,096-token context).
    const std::string& charter = charterLocalText();
    const std::string system = charter.empty() ? request.system : charter + "\n\n" + request.system;
    QJsonObject body{{"messages", QJsonArray{QJsonObject{{"role", "system"}, {"content", QString::fromStdString(system)}},
                                             QJsonObject{{"role", "user"}, {"content", QString::fromStdString(request.user)}}}},
                     {"temperature", 0.0},
                     {"max_tokens", request.maxTokens},
                     {"stream", true},
                     {"chat_template_kwargs", QJsonObject{{"enable_thinking", false}}}};
    if (!request.jsonSchema.empty() && request.grammar.empty()) {  // a grammar is the stricter of the two
        const auto schema = QJsonDocument::fromJson(QByteArray::fromStdString(request.jsonSchema));
        if (!schema.isObject()) return Status(ErrorCode::InvalidArgument, "the answer schema is not a JSON object");
        body["json_schema"] = schema.object();
    }
    if (!request.grammar.empty()) body["grammar"] = QString::fromStdString(request.grammar);
    Stopwatch sw;
    Exchange ex(port_, L"POST", L"/v1/chat/completions", static_cast<int>(std::chrono::milliseconds(config_.requestTimeout).count()));
    if (!ex.ok()) return Status(ErrorCode::Internal, "cannot open a connection to the Assistant");
    ex.watch(token);
    const std::wstring headers = L"Content-Type: application/json\r\nAuthorization: Bearer " + widen(key_) + L"\r\n";
    const DWORD status = ex.send(headers, QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (ex.cancelled()) return Status(ErrorCode::Cancelled, "cancelled");
    if (status != 200) return Status(ErrorCode::Internal, "the Assistant answered HTTP " + std::to_string(status));

    // Server-sent events: "data: {chunk}" lines, "data: [DONE]" at the end; the last chunk has timings.
    ChatReply reply;
    std::string pending, chunk;
    bool finished = false;
    while (!finished && ex.read(chunk)) {
        pending += chunk;
        std::size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("data: ", 0) != 0) continue;
            const std::string data = line.substr(6);
            if (data == "[DONE]") {
                finished = true;
                break;
            }
            const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(data)).object();
            const auto choices = o.value("choices").toArray();
            if (!choices.isEmpty()) {
                const std::string piece = choices.at(0).toObject().value("delta").toObject().value("content").toString().toStdString();
                reply.text += piece;
                if (request.onText && !piece.empty()) request.onText(piece);
            }
            if (o.contains("timings")) {
                const auto t = o.value("timings").toObject();
                reply.promptTokens = t.value("prompt_n").toInt();
                reply.predictedTokens = t.value("predicted_n").toInt();
                reply.tokensPerSecond = t.value("predicted_per_second").toDouble();
            }
        }
    }
    if (ex.cancelled() || (token && token->isCancelled())) return Status(ErrorCode::Cancelled, "cancelled");
    if (!finished && reply.text.empty()) return Status(ErrorCode::Internal, "the Assistant closed the connection without an answer");
    reply.text = stripThinking(reply.text);
    reply.ms = sw.elapsedMs();
    reply.provider = "Local";
    reply.model = kModelFile;
    logInfo("assistant", "Answer", {field("prompt_tokens", reply.promptTokens), field("tokens", reply.predictedTokens),
                                    field("tokens_per_s", reply.tokensPerSecond), field("ms", reply.ms)});
    return reply;
}

#else
LlamaServer::LlamaServer(AssistantConfig config) : config_(std::move(config)) {}
LlamaServer::~LlamaServer() = default;
bool LlamaServer::running() const { return false; }
std::uint64_t LlamaServer::peakMemoryBytes() const { return 0; }
void LlamaServer::stop() {}
void LlamaServer::stopIfIdle() {}
Status LlamaServer::ensureStarted(const CancellationToken*) { return Status(ErrorCode::Internal, "Windows only"); }
Result<ChatReply> LlamaServer::chat(const ChatRequest&, const CancellationToken*) { return Status(ErrorCode::Internal, "Windows only"); }
#endif

}  // namespace eda::assistant
