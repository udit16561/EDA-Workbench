#pragma once
// v1.3 K5/K6: a local mock HTTP(S) server for the cloud AI tests. Runs on its own thread, listens on
// 127.0.0.1, answers each request with the next scripted response (recorded responses of the
// providers: JSON, server-sent events, 429 with Retry-After, 401, a delay past the timeout,
// malformed JSON), and records what it received. Tests never reach the internet.
#include <QByteArray>
#include <QList>
#include <QString>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class QThread;

namespace eda::test {

struct MockResponse {
    int status = 200;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;                 // sent at once
    std::vector<std::string> chunks;  // sent one by one (server-sent events), after `body`
    int delayMs = 0;                  // before the answer
    int chunkDelayMs = 0;
};

struct MockRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string> headers;  // lower-case names
    std::string body;
};

class MockHttpServer {
public:
    // tlsDir: a folder with selfsigned.crt / selfsigned.key to serve https (empty = http).
    explicit MockHttpServer(const std::string& tlsDir = {});
    ~MockHttpServer();
    int port() const { return port_; }
    std::string baseUrl() const;  // http(s)://127.0.0.1:<port>
    void push(MockResponse r);
    // Answers every request the script does not (runs on the server thread).
    void setResponder(std::function<MockResponse(const MockRequest&)> f);
    std::vector<MockRequest> requests() const;
    bool tlsReady() const { return tls_; }

    // Shared with the server thread.
    struct State {
        std::mutex mutex;
        std::deque<MockResponse> script;
        std::vector<MockRequest> received;
        std::function<MockResponse(const MockRequest&)> responder;  // when the script is empty
    };

private:
    std::shared_ptr<State> state_;
    QThread* thread_ = nullptr;
    int port_ = 0;
    bool tls_ = false;
    bool https_ = false;
};

// A recorded answer in each wire format.
std::string anthropicMessage(const std::string& text, int in = 12, int out = 5);
std::vector<std::string> anthropicStream(const std::vector<std::string>& pieces);
std::string openAiMessage(const std::string& text, int in = 12, int out = 5);
std::vector<std::string> openAiStream(const std::vector<std::string>& pieces);

}  // namespace eda::test
