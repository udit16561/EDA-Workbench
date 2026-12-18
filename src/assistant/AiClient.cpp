// v1.3 K1: the one network client for cloud AI (AiClient.h, ADR-017).
#include "assistant/AiClient.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <mutex>
#include <regex>
#include <thread>

#include "core/Logger.h"

#ifdef _WIN32
#include <windows.h>
#include <wincred.h>
#endif

namespace eda::assistant {

namespace {

std::mutex g_optionsMutex;
NetworkOptions g_options;
std::atomic<std::uint64_t> g_requests{0};
thread_local CallFailure t_failure = CallFailure::None;
thread_local int t_retryAfter = 0;

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string envValue(const char* name) {
    const QByteArray v = qgetenv(name);
    return v.toStdString();
}

#ifdef _WIN32
std::wstring credTarget(const std::string& name) { return QString::fromStdString(name).toStdWString(); }

Status credWrite(const std::string& target, const std::string& user, const std::string& secret) {
    std::wstring t = credTarget(target);
    std::wstring u = QString::fromStdString(user).toStdWString();
    CREDENTIALW c{};
    c.Type = CRED_TYPE_GENERIC;
    c.TargetName = t.data();
    c.UserName = u.empty() ? nullptr : u.data();
    c.CredentialBlobSize = static_cast<DWORD>(secret.size());
    c.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(secret.data()));
    c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&c, 0)) return Status(ErrorCode::IoError, "Windows Credential Manager refused to store the key (error " + std::to_string(GetLastError()) + ")");
    return Status::ok();
}

bool credRead(const std::string& target, std::string* user, std::string* secret) {
    PCREDENTIALW c = nullptr;
    if (!CredReadW(credTarget(target).c_str(), CRED_TYPE_GENERIC, 0, &c)) return false;
    if (secret) secret->assign(reinterpret_cast<const char*>(c->CredentialBlob), c->CredentialBlobSize);
    if (user && c->UserName) *user = QString::fromWCharArray(c->UserName).toStdString();
    SecureZeroMemory(c->CredentialBlob, c->CredentialBlobSize);
    CredFree(c);
    return true;
}

Status credDelete(const std::string& target) {
    if (!CredDeleteW(credTarget(target).c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
        return Status(ErrorCode::IoError, "Windows Credential Manager could not remove the key (error " + std::to_string(GetLastError()) + ")");
    return Status::ok();
}
#else
Status credWrite(const std::string&, const std::string&, const std::string&) { return Status(ErrorCode::Internal, "Windows only"); }
bool credRead(const std::string&, std::string*, std::string*) { return false; }
Status credDelete(const std::string&) { return Status::ok(); }
#endif

std::string keyTarget(const std::string& keyName) { return "EDAWorkbench/ai/" + keyName; }
std::string envName(const std::string& keyName) { return "EDA_AI_KEY_" + upper(keyName); }

bool isLoopback(const QString& host) {
    if (host.compare("localhost", Qt::CaseInsensitive) == 0) return true;
    QHostAddress a;
    return a.setAddress(host) && a.isLoopback();
}

// Manual proxy > HTTPS_PROXY > system proxy (WinHTTP settings and PAC); NO_PROXY; this PC direct.
class ProxyFactory final : public QNetworkProxyFactory {
public:
    explicit ProxyFactory(NetworkOptions o) : o_(std::move(o)) {}
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& q) override {
        const QString host = q.peerHostName();
        if (isLoopback(host) || bypass(host)) return {QNetworkProxy(QNetworkProxy::NoProxy)};
        if (!o_.proxyHost.empty() && o_.proxyPort > 0) {
            QNetworkProxy p(QNetworkProxy::HttpProxy, QString::fromStdString(o_.proxyHost), static_cast<quint16>(o_.proxyPort));
            std::string user, pass;
            if (credRead("EDAWorkbench/proxy", &user, &pass)) {
                p.setUser(QString::fromStdString(user));
                p.setPassword(QString::fromStdString(pass));
            }
            return {p};
        }
        std::string env = envValue("HTTPS_PROXY");
        if (env.empty()) env = envValue("https_proxy");
        if (!env.empty()) {
            const QUrl u = QUrl::fromUserInput(QString::fromStdString(env));
            if (u.isValid() && !u.host().isEmpty()) {
                QNetworkProxy p(QNetworkProxy::HttpProxy, u.host(), static_cast<quint16>(u.port(8080)), u.userName(QUrl::FullyDecoded),
                                u.password(QUrl::FullyDecoded));
                return {p};
            }
        }
        return systemProxyForQuery(q);
    }

private:
    bool bypass(const QString& host) const {
        std::string list = o_.noProxy;
        if (list.empty()) list = envValue("NO_PROXY");
        if (list.empty()) list = envValue("no_proxy");
        const QString h = host.toLower();
        for (QString item : QString::fromStdString(list).split(',', Qt::SkipEmptyParts)) {
            item = item.trimmed().toLower();
            if (item == "*") return true;
            if (item.startsWith("*.")) item = item.mid(1);
            if (item.isEmpty()) continue;
            if (h == item || (item.startsWith('.') ? h.endsWith(item) : h.endsWith("." + item))) return true;
        }
        return false;
    }
    NetworkOptions o_;
};

bool ensureSchannel(std::string* why) {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] {
        const QStringList b = QSslSocket::availableBackends();
        if (b.contains("schannel")) ok = QSslSocket::setActiveBackend("schannel") || QSslSocket::activeBackend() == "schannel";
        logInfo("ai", "TLS backend", {field("backends", b.join(',').toStdString()), field("active", QSslSocket::activeBackend().toStdString())});
    });
    if (!ok && why) *why = "Secure connections need Windows Schannel, which this build of Qt does not offer (plugins/tls/qschannelbackend.dll is missing).";
    return ok;
}

// "Retry-After: 12" or an HTTP date; x-ratelimit-reset-*: "2m59.56s", "7.66s", "1s".
int retryAfterSeconds(const std::map<std::string, std::string>& h) {
    if (auto it = h.find("retry-after"); it != h.end()) {
        bool ok = false;
        const double s = QString::fromStdString(it->second).trimmed().toDouble(&ok);
        if (ok) return std::max(0, static_cast<int>(std::ceil(s)));
        const QDateTime t = QDateTime::fromString(QString::fromStdString(it->second), Qt::RFC2822Date);
        if (t.isValid()) return std::max<qint64>(0, QDateTime::currentDateTimeUtc().secsTo(t));
    }
    for (const char* name : {"x-ratelimit-reset-requests", "x-ratelimit-reset-tokens"}) {
        auto it = h.find(name);
        if (it == h.end()) continue;
        std::smatch m;
        double total = 0;
        std::string v = it->second;
        static const std::regex part(R"((\d+(?:\.\d+)?)(ms|h|m|s))");
        bool any = false;
        for (auto i = std::sregex_iterator(v.begin(), v.end(), part); i != std::sregex_iterator(); ++i) {
            const double n = std::stod((*i)[1].str());
            const std::string u = (*i)[2].str();
            total += u == "h" ? n * 3600 : u == "m" ? n * 60 : u == "ms" ? n / 1000 : n;
            any = true;
        }
        if (any) return static_cast<int>(std::ceil(total));
    }
    return 0;
}

// Waits `ms`, returning false when the token is cancelled first.
bool waitCancellable(int ms, const CancellationToken* token) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (token && token->isCancelled()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !(token && token->isCancelled());
}

}  // namespace

std::string AiClient::scrubSecrets(std::string text, const std::string& key) {
    if (key.size() >= 8)
        for (std::size_t p; (p = text.find(key)) != std::string::npos;) text.replace(p, key.size(), "[key removed]");
    static const std::regex shapes(
        R"((sk-ant-[A-Za-z0-9_\-]+|sk-proj-[A-Za-z0-9_\-]+|sk-[A-Za-z0-9]{20,}|AIza[0-9A-Za-z_\-]{30,}|gsk_[A-Za-z0-9]{20,}|csk-[A-Za-z0-9]{20,}|Bearer\s+[A-Za-z0-9._\-]{20,}))");
    return std::regex_replace(text, shapes, "[key removed]");
}

void AiClient::setNetworkOptions(const NetworkOptions& o) {
    std::lock_guard<std::mutex> lock(g_optionsMutex);
    g_options = o;
}

NetworkOptions AiClient::networkOptions() {
    std::lock_guard<std::mutex> lock(g_optionsMutex);
    return g_options;
}

CallFailure AiClient::lastFailure() { return t_failure; }
int AiClient::lastRetryAfterSeconds() { return t_retryAfter; }
std::uint64_t AiClient::requestCount() { return g_requests.load(); }

Status AiClient::storeKey(const std::string& keyName, const std::string& key) {
    if (key.empty()) return Status(ErrorCode::InvalidArgument, "the key is empty");
    return credWrite(keyTarget(keyName), "EDA Workbench", key);
}

Status AiClient::removeKey(const std::string& keyName) { return credDelete(keyTarget(keyName)); }

Status AiClient::storeProxyCredentials(const std::string& user, const std::string& password) {
    if (user.empty()) return credDelete("EDAWorkbench/proxy");
    return credWrite("EDAWorkbench/proxy", user, password);
}

std::string AiClient::keySource(const std::string& keyName) {
    std::string secret;
    if (credRead(keyTarget(keyName), nullptr, &secret) && !secret.empty()) return "Windows Credential Manager";
    if (!envValue(envName(keyName).c_str()).empty()) return "environment variable " + envName(keyName);
    return {};
}

std::string AiClient::readKey(const std::string& keyName) {
    std::string secret;
    if (credRead(keyTarget(keyName), nullptr, &secret) && !secret.empty()) return secret;
    return envValue(envName(keyName).c_str());
}

Result<HttpResult> AiClient::send(const HttpCall& call, const SseHandler& onEvent, const CancellationToken* token) {
    t_failure = CallFailure::None;
    t_retryAfter = 0;
    const QUrl url(QString::fromStdString(call.url));
    if (!url.isValid() || url.host().isEmpty()) {
        t_failure = CallFailure::BadRequest;
        return Status(ErrorCode::InvalidArgument, "the provider address is not a valid URL");
    }
    const bool local = isLoopback(url.host());
    if (url.scheme() != "https" && !(url.scheme() == "http" && local)) {
        t_failure = CallFailure::Tls;
        return Status(ErrorCode::InvalidArgument, "only https:// addresses are allowed (http:// only for this PC)");
    }
    std::string why;
    if (url.scheme() == "https" && !ensureSchannel(&why)) {
        t_failure = CallFailure::Tls;
        return Status(ErrorCode::Internal, why);
    }
    std::string key;
    if (call.auth != KeyAuth::None) {
        key = readKey(call.keyName);
        if (key.empty()) {
            t_failure = CallFailure::NoKey;
            return Status(ErrorCode::NotFound, "no key for this provider: add it in Settings > AI");
        }
    }
    const NetworkOptions opt = networkOptions();
    HttpResult out;
    for (int attempt = 0;; ++attempt) {
        if (token && token->isCancelled()) {
            t_failure = CallFailure::Cancelled;
            return Status(ErrorCode::Cancelled, "cancelled");
        }
        out = HttpResult{};
        out.attempts = attempt + 1;
        QNetworkAccessManager nam;
        nam.setProxyFactory(new ProxyFactory(opt));
        nam.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
        QNetworkRequest rq(url);
        rq.setTransferTimeout(opt.timeoutMs);
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
        ssl.setProtocol(QSsl::TlsV1_2OrLater);
        rq.setSslConfiguration(ssl);
        rq.setHeader(QNetworkRequest::UserAgentHeader, "EDAWorkbench");
        for (const auto& [k, v] : call.headers) rq.setRawHeader(QByteArray::fromStdString(k), QByteArray::fromStdString(v));
        if (call.auth == KeyAuth::Bearer) rq.setRawHeader("Authorization", QByteArray("Bearer ") + QByteArray::fromStdString(key));
        if (call.auth == KeyAuth::XApiKey) rq.setRawHeader("x-api-key", QByteArray::fromStdString(key));
        if (call.stream) rq.setRawHeader("Accept", "text/event-stream");

        ++g_requests;
        const QByteArray body = QByteArray::fromStdString(call.body);
        out.bytesSent = static_cast<std::uint64_t>(body.size());
        QNetworkReply* reply = call.method == "GET" ? nam.get(rq) : nam.post(rq, body);
        QEventLoop loop;
        bool cancelled = false;
        std::string pending;
        int status = 0;
        auto flushEvents = [&](bool all) {
            // Events end with a blank line; "event:" and "data:" lines (several data lines join with \n).
            for (;;) {
                std::size_t end = pending.find("\n\n");
                std::size_t cut = 2;
                if (const std::size_t crlf = pending.find("\r\n\r\n"); crlf != std::string::npos && (end == std::string::npos || crlf < end)) {
                    end = crlf;
                    cut = 4;
                }
                if (end == std::string::npos) {
                    if (!all || pending.find_first_not_of("\r\n ") == std::string::npos) return;
                    end = pending.size();
                    cut = 0;
                }
                const std::string block = pending.substr(0, end);
                pending.erase(0, end + cut);
                std::string event, data;
                std::size_t pos = 0;
                while (pos <= block.size()) {
                    std::size_t nl = block.find('\n', pos);
                    std::string line = block.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.rfind("event:", 0) == 0) event = QString::fromStdString(line.substr(6)).trimmed().toStdString();
                    else if (line.rfind("data:", 0) == 0) data += (data.empty() ? "" : "\n") + line.substr(line.size() > 5 && line[5] == ' ' ? 6 : 5);
                    if (nl == std::string::npos) break;
                    pos = nl + 1;
                }
                if ((!data.empty() || !event.empty()) && onEvent) onEvent(event, data);
            }
        };
        QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
            const QByteArray chunk = reply->readAll();
            out.bytesReceived += static_cast<std::uint64_t>(chunk.size());
            out.body.append(chunk.constData(), static_cast<std::size_t>(chunk.size()));
            if (!status) status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (call.stream && status == 200) {
                pending.append(chunk.constData(), static_cast<std::size_t>(chunk.size()));
                flushEvents(false);
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            if (token && token->isCancelled() && !cancelled) {
                cancelled = true;
                reply->abort();
            }
        });
        poll.start(50);
        if (!reply->isFinished()) loop.exec();
        poll.stop();
        const QByteArray rest = reply->readAll();
        out.bytesReceived += static_cast<std::uint64_t>(rest.size());
        out.body.append(rest.constData(), static_cast<std::size_t>(rest.size()));
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        out.status = status;
        for (const auto& [k, v] : reply->rawHeaderPairs()) out.headers[k.toLower().toStdString()] = v.toStdString();
        if (call.stream && status == 200) {
            pending.append(rest.constData(), static_cast<std::size_t>(rest.size()));
            flushEvents(true);
        }
        const QNetworkReply::NetworkError err = reply->error();
        const QString errText = reply->errorString();
        reply->deleteLater();

        if (cancelled || (token && token->isCancelled())) {
            t_failure = CallFailure::Cancelled;
            return Status(ErrorCode::Cancelled, "cancelled");
        }
        if (status == 0) {  // no HTTP answer at all
            std::string msg;
            if (err == QNetworkReply::SslHandshakeFailedError) {
                t_failure = CallFailure::Tls;
                msg = "the secure connection was refused: the server's certificate could not be verified";
            } else if (err == QNetworkReply::OperationCanceledError || err == QNetworkReply::TimeoutError) {
                t_failure = CallFailure::Timeout;
                msg = "the provider did not answer within " + std::to_string(opt.timeoutMs / 1000) + " s";
            } else if (err >= QNetworkReply::ProxyConnectionRefusedError && err <= QNetworkReply::UnknownProxyError) {
                t_failure = CallFailure::Proxy;
                msg = "the proxy refused the connection (check Settings > AI > Network)";
            } else {
                t_failure = CallFailure::Offline;
                msg = "cannot reach the provider (offline?): " + errText.toStdString();
            }
            logWarn("ai", "Call failed", {field("host", url.host().toStdString()), field("error", static_cast<int>(err))});
            return Status(ErrorCode::IoError, scrubSecrets(msg, key));
        }
        if (status == 429 || status >= 500) {
            const int wait = retryAfterSeconds(out.headers);
            t_retryAfter = wait;
            const bool canWait = wait <= opt.maxRetryWaitSeconds;
            if (attempt < opt.maxRetries && canWait) {
                const int ms = wait > 0 ? wait * 1000 : opt.firstBackoffMs << attempt;
                logInfo("ai", "Retrying", {field("status", status), field("wait_ms", ms), field("attempt", attempt + 1)});
                if (!waitCancellable(ms, token)) {
                    t_failure = CallFailure::Cancelled;
                    return Status(ErrorCode::Cancelled, "cancelled");
                }
                continue;
            }
            t_failure = status == 429 ? CallFailure::RateLimited : CallFailure::Server;
        } else if (status == 401 || status == 403) {
            t_failure = CallFailure::Unauthorized;
        } else if (status >= 400) {
            t_failure = CallFailure::BadRequest;
        }
        out.body = status >= 400 ? scrubSecrets(out.body, key) : out.body;
        return out;
    }
}

}  // namespace eda::assistant
