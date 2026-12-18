#include "support/MockHttpServer.h"

#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include <future>

namespace eda::test {

namespace {

void serve(QTcpSocket* sock, const std::shared_ptr<MockHttpServer::State>& state) {
    auto buffer = std::make_shared<QByteArray>();
    auto handled = std::make_shared<bool>(false);
    QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, buffer, handled, state] {
        buffer->append(sock->readAll());
        if (*handled) return;
        const int end = buffer->indexOf("\r\n\r\n");
        if (end < 0) return;
        MockRequest rq;
        const QList<QByteArray> lines = buffer->left(end).split('\n');
        const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
        rq.method = first.value(0).toStdString();
        rq.path = first.value(1).toStdString();
        int length = 0;
        for (int i = 1; i < lines.size(); ++i) {
            const int c = lines[i].indexOf(':');
            if (c < 0) continue;
            const std::string k = lines[i].left(c).trimmed().toLower().toStdString();
            const std::string v = lines[i].mid(c + 1).trimmed().toStdString();
            rq.headers[k] = v;
            if (k == "content-length") length = std::stoi(v);
        }
        if (buffer->size() < end + 4 + length) return;
        rq.body = buffer->mid(end + 4, length).toStdString();
        *handled = true;
        MockResponse r;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->received.push_back(rq);
            if (!state->script.empty()) {
                r = state->script.front();
                state->script.pop_front();
            } else if (state->responder) {
                r = state->responder(rq);
            } else {
                r.status = 500;
                r.body = R"({"error":{"message":"no scripted response"}})";
            }
        }
        auto send = [sock, r] {
            QByteArray head = "HTTP/1.1 " + QByteArray::number(r.status) + " X\r\nConnection: close\r\n";
            bool hasType = false;
            for (const auto& [k, v] : r.headers) {
                head += QByteArray::fromStdString(k) + ": " + QByteArray::fromStdString(v) + "\r\n";
                hasType = hasType || QString::fromStdString(k).compare("content-type", Qt::CaseInsensitive) == 0;
            }
            if (r.chunks.empty()) {
                if (!hasType) head += "Content-Type: application/json\r\n";
                head += "Content-Length: " + QByteArray::number(static_cast<int>(r.body.size())) + "\r\n\r\n";
                sock->write(head + QByteArray::fromStdString(r.body));
                sock->disconnectFromHost();
                return;
            }
            if (!hasType) head += "Content-Type: text/event-stream\r\n";
            sock->write(head + "\r\n" + QByteArray::fromStdString(r.body));
            auto i = std::make_shared<std::size_t>(0);
            auto next = std::make_shared<std::function<void()>>();
            QPointer<QTcpSocket> guard(sock);
            *next = [guard, r, i, next] {
                if (!guard) return;
                if (*i >= r.chunks.size()) {
                    guard->disconnectFromHost();
                    return;
                }
                guard->write(QByteArray::fromStdString(r.chunks[(*i)++]));
                guard->flush();
                QTimer::singleShot(r.chunkDelayMs, guard, *next);
            };
            QTimer::singleShot(r.chunkDelayMs, sock, *next);
        };
        QTimer::singleShot(r.delayMs, sock, send);
    });
    QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
}

class ServerThread : public QThread {
public:
    ServerThread(std::shared_ptr<MockHttpServer::State> s, std::string tlsDir) : state_(std::move(s)), tlsDir_(std::move(tlsDir)) {}
    std::promise<std::pair<int, bool>> ready;

protected:
    void run() override {
        std::unique_ptr<QTcpServer> server;
        bool tls = false;
        if (!tlsDir_.empty()) {
            QFile c(QString::fromStdString(tlsDir_ + "/selfsigned.crt")), k(QString::fromStdString(tlsDir_ + "/selfsigned.key"));
            if (c.open(QIODevice::ReadOnly) && k.open(QIODevice::ReadOnly)) {
                auto ssl = std::make_unique<QSslServer>();
                QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
                conf.setLocalCertificate(QSslCertificate(c.readAll(), QSsl::Pem));
                conf.setPrivateKey(QSslKey(k.readAll(), QSsl::Rsa, QSsl::Pem));
                conf.setPeerVerifyMode(QSslSocket::VerifyNone);
                tls = !conf.localCertificate().isNull() && !conf.privateKey().isNull();
                ssl->setSslConfiguration(conf);
                server = std::move(ssl);
            }
        }
        if (!server) server = std::make_unique<QTcpServer>();
        auto state = state_;
        QObject::connect(server.get(), &QTcpServer::pendingConnectionAvailable, server.get(), [s = server.get(), state] {
            while (QTcpSocket* sock = s->nextPendingConnection()) serve(sock, state);
        });
        const bool ok = server->listen(QHostAddress::LocalHost, 0);
        ready.set_value({ok ? server->serverPort() : 0, tls});
        exec();
        server.reset();
    }

private:
    std::shared_ptr<MockHttpServer::State> state_;
    std::string tlsDir_;
};

}  // namespace

MockHttpServer::MockHttpServer(const std::string& tlsDir) : state_(std::make_shared<State>()), https_(!tlsDir.empty()) {
    auto* t = new ServerThread(state_, tlsDir);
    auto f = t->ready.get_future();
    t->start();
    const auto [port, tls] = f.get();
    port_ = port;
    tls_ = tls;
    thread_ = t;
}

MockHttpServer::~MockHttpServer() {
    thread_->quit();
    thread_->wait();
    delete thread_;
}

std::string MockHttpServer::baseUrl() const { return std::string(https_ ? "https" : "http") + "://127.0.0.1:" + std::to_string(port_); }

void MockHttpServer::push(MockResponse r) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->script.push_back(std::move(r));
}

void MockHttpServer::setResponder(std::function<MockResponse(const MockRequest&)> f) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->responder = std::move(f);
}

std::vector<MockRequest> MockHttpServer::requests() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->received;
}

std::string anthropicMessage(const std::string& text, int in, int out) {
    QJsonObject o{{"id", "msg_test"},
                  {"type", "message"},
                  {"role", "assistant"},
                  {"model", "claude-sonnet-5-5"},
                  {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", QString::fromStdString(text)}}}},
                  {"stop_reason", "end_turn"},
                  {"usage", QJsonObject{{"input_tokens", in}, {"output_tokens", out}}}};
    return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

std::vector<std::string> anthropicStream(const std::vector<std::string>& pieces) {
    auto ev = [](const char* name, const QJsonObject& o) {
        return std::string("event: ") + name + "\ndata: " + QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString() + "\n\n";
    };
    std::vector<std::string> out;
    out.push_back(ev("message_start", QJsonObject{{"type", "message_start"},
                                                  {"message", QJsonObject{{"model", "claude-sonnet-5-5"},
                                                                          {"usage", QJsonObject{{"input_tokens", 20}, {"output_tokens", 1}}}}}}));
    out.push_back(ev("content_block_start", QJsonObject{{"type", "content_block_start"}, {"index", 0},
                                                        {"content_block", QJsonObject{{"type", "text"}, {"text", ""}}}}));
    for (const auto& p : pieces)
        out.push_back(ev("content_block_delta", QJsonObject{{"type", "content_block_delta"}, {"index", 0},
                                                            {"delta", QJsonObject{{"type", "text_delta"}, {"text", QString::fromStdString(p)}}}}));
    out.push_back(ev("content_block_stop", QJsonObject{{"type", "content_block_stop"}, {"index", 0}}));
    out.push_back(ev("message_delta", QJsonObject{{"type", "message_delta"}, {"delta", QJsonObject{{"stop_reason", "end_turn"}}},
                                                  {"usage", QJsonObject{{"output_tokens", 7}}}}));
    out.push_back(ev("message_stop", QJsonObject{{"type", "message_stop"}}));
    return out;
}

std::string openAiMessage(const std::string& text, int in, int out) {
    QJsonObject o{{"id", "chatcmpl-test"},
                  {"object", "chat.completion"},
                  {"model", "gpt-test"},
                  {"choices", QJsonArray{QJsonObject{{"index", 0},
                                                     {"message", QJsonObject{{"role", "assistant"}, {"content", QString::fromStdString(text)}}},
                                                     {"finish_reason", "stop"}}}},
                  {"usage", QJsonObject{{"prompt_tokens", in}, {"completion_tokens", out}, {"total_tokens", in + out}}}};
    return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

std::vector<std::string> openAiStream(const std::vector<std::string>& pieces) {
    std::vector<std::string> out;
    auto chunk = [](const QJsonObject& o) { return "data: " + QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString() + "\n\n"; };
    for (const auto& p : pieces)
        out.push_back(chunk(QJsonObject{{"object", "chat.completion.chunk"},
                                        {"model", "gpt-test"},
                                        {"choices", QJsonArray{QJsonObject{{"index", 0}, {"delta", QJsonObject{{"content", QString::fromStdString(p)}}}}}}}));
    out.push_back(chunk(QJsonObject{{"object", "chat.completion.chunk"}, {"choices", QJsonArray{}},
                                    {"usage", QJsonObject{{"prompt_tokens", 30}, {"completion_tokens", 9}}}}));
    out.push_back("data: [DONE]\n\n");
    return out;
}

}  // namespace eda::test
