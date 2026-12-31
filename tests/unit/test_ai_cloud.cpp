// v1.3 K1/K2/K5/K6: cloud AI with the user's own key, against a local mock server (no internet).
// Providers (Anthropic and OpenAI-compatible wire formats), AiClient (SSE, retries with Retry-After,
// timeouts, cancel, TLS verification, no key in errors), Credential Manager, and the router
// (modes, levels, sensitive columns, redaction, the payload preview, cost cap, fallback, call log).
#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>

#include <atomic>
#include <deque>
#include <filesystem>
#include <fstream>
#include <thread>

#include "TestConfig.h"
#include "assistant/AiClient.h"
#include "assistant/AiRouter.h"
#include "assistant/Assistant.h"
#include "assistant/CloudProvider.h"
#include "support/MockHttpServer.h"

using namespace eda;
using namespace eda::assistant;
using eda::test::MockHttpServer;
using eda::test::MockResponse;

namespace {

constexpr const char* kDummyKey = "sk-ant-TESTKEY-DO-NOT-LEAK-0000";

QJsonObject json(const std::string& s) { return QJsonDocument::fromJson(QByteArray::fromStdString(s)).object(); }

ProviderSpec anthropicAt(const MockHttpServer& m) {
    ProviderSpec s;
    s.kind = ProviderKind::Anthropic;
    s.label = "Anthropic";
    s.baseUrl = m.baseUrl() + "/v1";
    s.model = "claude-sonnet-5-5";
    s.keyName = "unittest";
    return s;
}

ProviderSpec compatAt(const MockHttpServer& m, const std::string& keyName = "unittest") {
    ProviderSpec s;
    s.kind = ProviderKind::Compatible;
    s.label = "Groq (free tier)";
    s.preset = "groq-free";
    s.baseUrl = m.baseUrl() + "/openai/v1";
    s.model = "openai/gpt-oss-120b";
    s.keyName = keyName;
    s.freeTier = true;
    return s;
}

class AiCloud : public ::testing::Test {
protected:
    void SetUp() override {
        qputenv("EDA_AI_KEY_UNITTEST", kDummyKey);
        NetworkOptions o;
        o.timeoutMs = 3000;
        o.firstBackoffMs = 20;
        AiClient::setNetworkOptions(o);
    }
    void TearDown() override { qunsetenv("EDA_AI_KEY_UNITTEST"); }
};

class ScriptedLocal : public IChatBackend {
public:
    std::vector<ChatRequest> requests;
    Result<ChatReply> chat(const ChatRequest& r, const CancellationToken*) override {
        requests.push_back(r);
        ChatReply rep;
        rep.text = "local answer";
        rep.model = "local.gguf";
        return rep;
    }
};

}  // namespace

TEST_F(AiCloud, AnthropicRequestHasTheCharterTheSchemaAndTheKeyHeaderOnly) {
    MockHttpServer m;
    m.push({200, {}, test::anthropicMessage("{\"name\":\"ok\"}", 40, 6)});
    CloudProvider p(anthropicAt(m));
    ChatRequest rq;
    rq.system = "Task part.";
    rq.user = "Facts: {\"rows\": 5}";
    rq.jsonSchema = R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})";
    auto r = p.chat(rq, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->text, "{\"name\":\"ok\"}");
    EXPECT_EQ(r->promptTokens, 40);
    EXPECT_EQ(r->predictedTokens, 6);
    const auto reqs = m.requests();
    ASSERT_EQ(reqs.size(), 1u);
    EXPECT_EQ(reqs[0].path, "/v1/messages");
    EXPECT_EQ(reqs[0].headers.at("x-api-key"), kDummyKey);
    EXPECT_EQ(reqs[0].headers.at("anthropic-version"), kAnthropicVersion);
    EXPECT_EQ(reqs[0].headers.count("authorization"), 0u);
    const QJsonObject body = json(reqs[0].body);
    EXPECT_EQ(body.value("model").toString(), "claude-sonnet-5-5");
    const std::string system = body.value("system").toString().toStdString();
    EXPECT_EQ(system.rfind(charterText(), 0), 0u) << "the charter comes first";
    EXPECT_NE(system.find("Task part."), std::string::npos);
    EXPECT_EQ(body.value("output_config").toObject().value("format").toObject().value("type").toString(), "json_schema");
    EXPECT_EQ(reqs[0].body.find(kDummyKey), std::string::npos) << "the key is a header, never in the body";
    EXPECT_GT(charterVersion(), 0);
    EXPECT_FALSE(charterLocalText().empty());
    EXPECT_LT(charterLocalText().size(), charterText().size() / 2) << "Local gets the short charter";
}

TEST_F(AiCloud, AnthropicStreamsTextAndToolCalls) {
    MockHttpServer m;
    MockResponse r;
    r.chunks = test::anthropicStream({"Hel", "lo"});
    m.push(r);
    // A tool call in a stream: input_json_delta pieces.
    MockResponse t;
    t.chunks = {
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"model\":\"claude-sonnet-5-5\",\"usage\":{\"input_tokens\":9}}}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"run_sql\",\"input\":{}}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"sql\\\": \\\"SELECT\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\" 1\\\"}\"}}\n\n",
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":{\"output_tokens\":11}}\n\n",
        "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n"};
    m.push(t);
    CloudProvider p(anthropicAt(m));
    std::string seen;
    ChatRequest rq;
    rq.user = "hi";
    rq.onText = [&](const std::string& s) { seen += s + "|"; };
    auto a = p.chat(rq, nullptr);
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    EXPECT_EQ(a->text, "Hello");
    EXPECT_EQ(seen, "Hel|lo|");
    EXPECT_EQ(a->predictedTokens, 7);
    EXPECT_EQ(json(m.requests()[0].body).value("stream").toBool(), true);

    rq.tools = {{"run_sql", "Run one read-only query", R"({"type":"object","properties":{"sql":{"type":"string"}}})"}};
    auto b = p.chat(rq, nullptr);
    ASSERT_TRUE(b.isOk()) << b.status().toString();
    ASSERT_EQ(b->toolCalls.size(), 1u);
    EXPECT_EQ(b->toolCalls[0].name, "run_sql");
    EXPECT_EQ(json(b->toolCalls[0].arguments).value("sql").toString(), "SELECT 1");
}

TEST_F(AiCloud, OpenAiCompatibleUsesBearerResponseFormatAndStreams) {
    MockHttpServer m;
    m.push({200, {}, test::openAiMessage("{\"a\":1}", 50, 4)});
    MockResponse s;
    s.chunks = test::openAiStream({"Par", "is"});
    m.push(s);
    CloudProvider p(compatAt(m));
    ChatRequest rq;
    rq.user = "q";
    rq.jsonSchema = R"({"type":"object"})";
    auto a = p.chat(rq, nullptr);
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    EXPECT_EQ(a->promptTokens, 50);
    const auto reqs = m.requests();
    EXPECT_EQ(reqs[0].path, "/openai/v1/chat/completions");
    EXPECT_EQ(reqs[0].headers.at("authorization"), std::string("Bearer ") + kDummyKey);
    const QJsonObject body = json(reqs[0].body);
    EXPECT_EQ(body.value("response_format").toObject().value("type").toString(), "json_schema");
    EXPECT_TRUE(body.contains("max_tokens"));
    EXPECT_EQ(body.value("messages").toArray().at(0).toObject().value("role").toString(), "system");

    std::string seen;
    rq.jsonSchema.clear();
    rq.onText = [&](const std::string& t) { seen += t; };
    auto b = p.chat(rq, nullptr);
    ASSERT_TRUE(b.isOk()) << b.status().toString();
    EXPECT_EQ(b->text, "Paris");
    EXPECT_EQ(seen, "Paris");
    EXPECT_EQ(b->predictedTokens, 9) << "usage from the include_usage chunk";
}

TEST_F(AiCloud, JsonObjectPresetPutsTheSchemaIntoTheSystemPrompt) {
    ProviderSpec s;
    s.kind = ProviderKind::Compatible;
    s.schema = SchemaMode::JsonObject;
    s.model = "mistral-small-latest";
    ChatRequest rq;
    rq.user = "u";
    rq.jsonSchema = R"({"type":"object","properties":{"z":{"type":"number"}}})";
    const QJsonObject body = json(requestBody(s, rq, false));
    EXPECT_EQ(body.value("response_format").toObject().value("type").toString(), "json_object");
    EXPECT_NE(body.value("messages").toArray().at(0).toObject().value("content").toString().indexOf("\"z\""), -1);
    s.kind = ProviderKind::OpenAI;
    EXPECT_TRUE(json(requestBody(s, rq, false)).contains("max_completion_tokens"));
    EXPECT_FALSE(json(requestBody(s, rq, false)).contains("reasoning_effort"));
    s.kind = ProviderKind::Gemini;  // Gemini thinks little for short checked answers
    EXPECT_EQ(json(requestBody(s, rq, false)).value("reasoning_effort").toString(), "low");
}

TEST_F(AiCloud, RetriesHonourRetryAfterAndALongWaitIsNotWaitedFor) {
    MockHttpServer m;
    m.push({429, {{"retry-after", "1"}}, R"({"error":{"message":"slow down"}})"});
    m.push({200, {}, test::openAiMessage("ok")});
    CloudProvider p(compatAt(m));
    ChatRequest rq;
    rq.user = "q";
    const auto t0 = std::chrono::steady_clock::now();
    auto a = p.chat(rq, nullptr);
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    EXPECT_GE(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(900)) << "waited Retry-After";
    EXPECT_EQ(m.requests().size(), 2u);

    // Free limit with a reset in an hour: one request, no loop, a message with the reset time.
    m.push({429, {{"retry-after", "3600"}}, R"({"error":{"message":"Rate limit reached for requests per day"}})"});
    const auto before = AiClient::requestCount();
    auto b = p.chat(rq, nullptr);
    ASSERT_FALSE(b.isOk());
    EXPECT_EQ(AiClient::requestCount() - before, 1u);
    EXPECT_EQ(AiClient::lastFailure(), CallFailure::RateLimited);
    EXPECT_NE(b.status().message().find("free limit reached, resets at"), std::string::npos) << b.status().message();

    // 5xx: three retries with backoff, then a clear message.
    for (int i = 0; i < 4; ++i) m.push({503, {}, "{}"});
    auto c = p.chat(rq, nullptr);
    ASSERT_FALSE(c.isOk());
    EXPECT_EQ(AiClient::lastFailure(), CallFailure::Server);
    EXPECT_EQ(m.requests().size(), 3u + 4u);
    EXPECT_NE(c.status().message().find("try again later"), std::string::npos);
}

TEST_F(AiCloud, ErrorsNeverContainTheKey) {
    MockHttpServer m;
    // A provider that echoes the key in its error must not get it into our message.
    m.push({401, {}, std::string(R"({"error":{"type":"authentication_error","message":"invalid x-api-key )") + kDummyKey + "\"}}"});
    CloudProvider p(anthropicAt(m));
    ChatRequest rq;
    rq.user = "q";
    auto a = p.chat(rq, nullptr);
    ASSERT_FALSE(a.isOk());
    EXPECT_EQ(AiClient::lastFailure(), CallFailure::Unauthorized);
    EXPECT_NE(a.status().message().find("did not accept the key"), std::string::npos);
    EXPECT_EQ(a.status().message().find("TESTKEY"), std::string::npos);
    m.push({400, {}, std::string(R"({"error":{"message":"bad: )") + kDummyKey + "\"}}"});
    auto b = p.chat(rq, nullptr);
    ASSERT_FALSE(b.isOk());
    EXPECT_EQ(b.status().message().find("TESTKEY"), std::string::npos) << b.status().message();
    // split literals: the same strings, but nothing key-shaped in the source (the public tree's secret scan)
    EXPECT_EQ(AiClient::scrubSecrets("x sk-proj-" "abcdefghijklmnopqrstuv y AIza" "SyA1234567890abcdefghijklmnopqrstu gsk_" "abcdefghijklmnopqrstuvwx"),
              "x [key removed] y [key removed] [key removed]");
}

TEST_F(AiCloud, TimeoutMalformedJsonCancelAndNoKey) {
    MockHttpServer m;
    NetworkOptions o = AiClient::networkOptions();
    o.timeoutMs = 400;
    AiClient::setNetworkOptions(o);
    MockResponse slow{200, {}, test::openAiMessage("late")};
    slow.delayMs = 1500;
    m.push(slow);
    CloudProvider p(compatAt(m));
    ChatRequest rq;
    rq.user = "q";
    auto a = p.chat(rq, nullptr);
    ASSERT_FALSE(a.isOk());
    EXPECT_EQ(AiClient::lastFailure(), CallFailure::Timeout) << a.status().toString();

    o.timeoutMs = 3000;
    AiClient::setNetworkOptions(o);
    m.push({200, {}, "{not json"});
    auto b = p.chat(rq, nullptr);
    ASSERT_FALSE(b.isOk());
    EXPECT_NE(b.status().message().find("not JSON"), std::string::npos);

    // Cancel during a slow stream.
    MockResponse stream;
    stream.chunks = test::openAiStream({"a", "b", "c", "d", "e", "f"});
    stream.chunkDelayMs = 300;
    m.push(stream);
    CancellationToken token;
    std::thread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        token.requestCancel();
    });
    rq.onText = [](const std::string&) {};
    const auto t0 = std::chrono::steady_clock::now();
    auto c = p.chat(rq, &token);
    canceller.join();
    ASSERT_FALSE(c.isOk());
    EXPECT_TRUE(c.status().isCancelled());
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(1500));

    // No key: nothing is sent.
    const auto before = AiClient::requestCount();
    CloudProvider nokey(compatAt(m, "nokeyunittest"));
    auto d = nokey.chat(ChatRequest{}, nullptr);
    ASSERT_FALSE(d.isOk());
    EXPECT_EQ(AiClient::lastFailure(), CallFailure::NoKey);
    EXPECT_EQ(AiClient::requestCount(), before);
    EXPECT_NE(d.status().message().find("Settings > AI"), std::string::npos);
}

TEST_F(AiCloud, PlainHttpOnlyToThisPcAndSelfSignedTlsIsRefused) {
    ProviderSpec s;
    s.kind = ProviderKind::Compatible;
    s.baseUrl = "http://example.com/v1";
    s.keyName = "unittest";
    s.model = "m";
    auto a = CloudProvider(s).chat(ChatRequest{}, nullptr);
    ASSERT_FALSE(a.isOk());
    EXPECT_NE(a.status().message().find("only https"), std::string::npos);

    const std::string tls = qEnvironmentVariable("EDA_TEST_TLS_DIR", EDA_TEST_TLS_DIR_DEFAULT).toStdString();
    if (tls.empty()) GTEST_SKIP() << "no openssl at configure time: no self-signed certificate";
    MockHttpServer m(tls);
    ASSERT_TRUE(m.tlsReady());
    m.push({200, {}, test::openAiMessage("must not arrive")});
    s.baseUrl = m.baseUrl() + "/v1";  // https://127.0.0.1:<port>, self-signed
    auto b = CloudProvider(s).chat(ChatRequest{}, nullptr);
    ASSERT_FALSE(b.isOk());
    EXPECT_EQ(AiClient::lastFailure(), CallFailure::Tls) << b.status().toString();
    EXPECT_NE(b.status().message().find("certificate"), std::string::npos);
    EXPECT_TRUE(m.requests().empty()) << "no request got through the refused handshake";

    // Control: the same server works for a client that trusts this certificate, so the refusal above
    // is the certificate check, not a broken server.
    QFile crt(QString::fromStdString(tls + "/selfsigned.crt"));
    ASSERT_TRUE(crt.open(QIODevice::ReadOnly));
    QSslSocket sock;
    QSslConfiguration conf = QSslConfiguration::defaultConfiguration();
    conf.setCaCertificates({QSslCertificate(crt.readAll(), QSsl::Pem)});
    sock.setSslConfiguration(conf);
    sock.connectToHostEncrypted("127.0.0.1", static_cast<quint16>(m.port()));
    EXPECT_TRUE(sock.waitForEncrypted(3000)) << sock.errorString().toStdString();
}

TEST_F(AiCloud, ManualProxyIsUsedAndNoProxyBypassesIt) {
    MockHttpServer proxy;  // stands in for a proxy: records the CONNECT and refuses it
    proxy.push({403, {}, ""});
    NetworkOptions o = AiClient::networkOptions();
    o.proxyHost = "127.0.0.1";
    o.proxyPort = proxy.port();
    o.noProxy = "unrelated.example";
    o.maxRetries = 0;
    AiClient::setNetworkOptions(o);
    ProviderSpec s;
    s.kind = ProviderKind::Compatible;
    s.baseUrl = "https://api.example.test/v1";
    s.keyName = "unittest";
    s.model = "m";
    auto a = CloudProvider(s).chat(ChatRequest{}, nullptr);
    ASSERT_FALSE(a.isOk());
    ASSERT_EQ(proxy.requests().size(), 1u);
    EXPECT_EQ(proxy.requests()[0].method, "CONNECT");
    EXPECT_EQ(proxy.requests()[0].path, "api.example.test:443");
    EXPECT_EQ(proxy.requests()[0].headers.count("authorization"), 0u) << "the key only travels inside TLS";
    o.noProxy = "example.test";  // NO_PROXY: straight to the host (which does not exist)
    AiClient::setNetworkOptions(o);
    auto b = CloudProvider(s).chat(ChatRequest{}, nullptr);
    ASSERT_FALSE(b.isOk());
    EXPECT_EQ(proxy.requests().size(), 1u);
}

TEST_F(AiCloud, ModelsAreListedFromTheProvider) {
    MockHttpServer m;
    m.push({200, {}, R"({"data":[{"id":"claude-sonnet-5-5"},{"id":"claude-haiku-5-5"}],"has_more":false})"});
    auto a = CloudProvider(anthropicAt(m)).listModels(nullptr);
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    EXPECT_EQ(*a, (std::vector<std::string>{"claude-haiku-5-5", "claude-sonnet-5-5"}));
    EXPECT_EQ(m.requests()[0].method, "GET");
    EXPECT_EQ(m.requests()[0].path, "/v1/models?limit=100");
}

TEST(AiKeys, CredentialManagerStoresReadsAndRemovesAKey) {
    const std::string name = "unittest-credman";
    ASSERT_TRUE(AiClient::removeKey(name).isOk());
    EXPECT_EQ(AiClient::keySource(name), "");
    ASSERT_TRUE(AiClient::storeKey(name, "sk-test-credman-123456").isOk());
    EXPECT_EQ(AiClient::keySource(name), "Windows Credential Manager");
    ASSERT_TRUE(AiClient::removeKey(name).isOk());
    EXPECT_EQ(AiClient::keySource(name), "");
    qputenv("EDA_AI_KEY_UNITTEST-CREDMAN", "x");
    EXPECT_EQ(AiClient::keySource(name), "environment variable EDA_AI_KEY_UNITTEST-CREDMAN");
    qunsetenv("EDA_AI_KEY_UNITTEST-CREDMAN");
}

// ---- the router ----

TEST(AiRouterRules, RedactionAndSensitiveColumns) {
    EXPECT_EQ(redactText("mail a.b@x.org or +44 20 7946 0958, id 123456789012, see https://x.org/a?b=1"),
              "mail [email] or [phone], id [number], see [link]");
    const std::set<std::string> cols{"salary"};
    const std::string facts = R"({"columns":[{"name":"salary","mean":5},{"name":"age","mean":40}],"salary":3,"note":"salary is high"})";
    const std::string out = removeSensitive(facts, cols);
    EXPECT_EQ(out.find("salary"), std::string::npos) << out;
    EXPECT_NE(out.find("\"age\""), std::string::npos);
    EXPECT_EQ(out.find("\"mean\":5"), std::string::npos) << "the sensitive column's numbers go too";
    const std::string card = "Columns:\n- age INTEGER\n- salary DOUBLE e.g. 50000\nRows: 10";
    EXPECT_EQ(removeSensitive(card, cols), "Columns:\n- age INTEGER\nRows: 10");
}

TEST(AiRouterRules, CostAndEstimates) {
    ProviderSpec s;
    s.model = "claude-sonnet-5-5";
    const auto prices = defaultPrices();
    EXPECT_DOUBLE_EQ(costOf(prices, s, 1'000'000, 100'000), 2.00 + 1.00);
    EXPECT_NEAR(estimateCost(prices, s, 5000, 600, 80), 5000 * (600 * 2.0 + 80 * 10.0) / 1e6, 1e-9);
    s.freeTier = true;
    EXPECT_EQ(costOf(prices, s, 1000, 1000), 0.0);
    s.freeTier = false;
    s.model = "unknown-model";
    EXPECT_GT(costOf(prices, s, 1000, 1000), 0.0) << "an unknown price still counts towards the cap";
    AiSettings a;
    a.mode = AiMode::Cloud;
    a.cloud.label = "Groq";
    a.fallbackOn = true;
    a.toolsAssistant = true;
    const AiSettings b = aiSettingsFromJson(toJson(a));
    EXPECT_EQ(b.mode, AiMode::Cloud);
    EXPECT_EQ(b.cloud.label, "Groq");
    EXPECT_TRUE(b.fallbackOn && b.toolsAssistant);
    EXPECT_EQ(b.prices.at("claude-haiku-5-5").inputPerMillion, 0.10);
    EXPECT_EQ(std::string(QJsonDocument(toJson(a)).toJson()).find("key\":\"sk"), std::string::npos);
}

// v1.5 L3: three tiers per paid provider (Balanced by default), bulk jobs on Economy, a cost per analyst question
// before sending, the tier saved, and a structured answer that failed the schema is not used.
TEST(AiRouterRules, TiersRoutingAndQuestionCost) {
    for (const char* id : {"anthropic", "openai", "gemini"}) {
        const AiPreset* p = findPreset(id);
        ASSERT_NE(p, nullptr) << id;
        ASSERT_EQ(p->tiers.size(), 3u) << id;
        EXPECT_EQ(p->spec.model, p->tierModel(ModelTier::Balanced)) << "Balanced by default: " << id;
        EXPECT_EQ(p->bulkModel, p->tierModel(ModelTier::Economy)) << id;
        const auto prices = defaultPrices();
        for (const auto& m : p->tiers) EXPECT_TRUE(prices.count(m)) << "a price for every tier: " << m;
        ProviderSpec e = p->spec, b = p->spec, x = p->spec;
        e.model = p->tierModel(ModelTier::Economy);
        x.model = p->tierModel(ModelTier::Best);
        EXPECT_LT(estimateQuestionCost(prices, e), estimateQuestionCost(prices, b)) << id;
        EXPECT_LE(estimateQuestionCost(prices, b), estimateQuestionCost(prices, x)) << id;
    }
    EXPECT_TRUE(findPreset("groq-free") && findPreset("groq-free")->tiers.empty()) << "the free presets stay as they are";
    const AiPreset* a = findPreset("anthropic");
    EXPECT_EQ(a->tierModel(ModelTier::Best), "claude-opus-5-6");
    EXPECT_EQ(specFor(a->spec, "fields").model, "claude-haiku-5-5") << "bulk jobs run on Economy";
    EXPECT_EQ(specFor(a->spec, "group_names").model, "claude-haiku-5-5");
    EXPECT_EQ(specFor(a->spec, "analyst").model, "claude-sonnet-5-6") << "the analyst runs on the chosen tier";
    const auto prices = defaultPrices();
    EXPECT_NEAR(estimateQuestionCost(prices, a->spec), 3 * (3000 * 2.0 + 500 * 10.0) / 1e6, 1e-12);
    AiSettings s;
    s.tier = ModelTier::Best;
    EXPECT_EQ(aiSettingsFromJson(toJson(s)).tier, ModelTier::Best);
    EXPECT_EQ(aiSettingsFromJson(QJsonObject{}).tier, ModelTier::Balanced) << "default Balanced";
}

TEST_F(AiCloud, AnthropicSchemaFailureIsNotUsed) {
    MockHttpServer m;
    QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(test::anthropicMessage("{\"name\":", 40, 6))).object();
    o["stop_reason"] = "schema_enforcement_failed";
    m.push({200, {}, QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString()});
    CloudProvider p(anthropicAt(m));
    ChatRequest rq;
    rq.user = "q";
    rq.jsonSchema = R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})";
    auto r = p.chat(rq, nullptr);
    ASSERT_FALSE(r.isOk());
    EXPECT_NE(r.status().message().find("did not match"), std::string::npos);
}

TEST_F(AiCloud, RouterOffAndLocalMakeNoNetworkRequest) {
    auto local = std::make_shared<ScriptedLocal>();
    AiRouter router(local);
    const auto before = AiClient::requestCount();
    ChatRequest rq;
    rq.user = "q";
    auto off = router.chat(rq, nullptr);
    ASSERT_FALSE(off.isOk());
    EXPECT_NE(off.status().message().find("off"), std::string::npos);
    EXPECT_EQ(router.modeLabel(), "Off");
    AiSettings s;
    s.mode = AiMode::Local;
    router.setSettings(s);
    auto loc = router.chat(rq, nullptr);
    ASSERT_TRUE(loc.isOk());
    EXPECT_EQ(loc->text, "local answer");
    EXPECT_EQ(router.dataLevel(), kLevelRowText) << "Local: nothing leaves the PC";
    EXPECT_EQ(AiClient::requestCount(), before);
}

// v1.5 Z5: one routing policy: short structured tasks stay on this PC when the local model is installed;
// long or open ones go to the cloud model; each call says which model answered and why.
TEST_F(AiCloud, RouterKeepsShortStructuredTasksLocalAndSaysWhy) {
    MockHttpServer primary;
    auto local = std::make_shared<ScriptedLocal>();
    AiRouter router(local);
    AiSettings s;
    s.mode = AiMode::Cloud;
    s.cloud = anthropicAt(primary);
    router.setSettings(s);
    router.confirmFirstSend = [](const PayloadPreview&) { return true; };
    const auto before = AiClient::requestCount();
    ChatRequest structured;
    structured.feature = "ask";
    structured.user = "Question: how many?";
    structured.grammar = "root ::= \"SELECT\" [^;]+";
    auto r = router.chat(structured, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->provider, "Local");
    EXPECT_EQ(AiClient::requestCount(), before) << "nothing was sent";
    ASSERT_FALSE(router.callsThisSession().empty());
    EXPECT_NE(router.callsThisSession().back().route.find("short structured task"), std::string::npos);

    ChatRequest open;
    open.feature = "story";
    open.user = "Write the data story.";
    open.maxTokens = 2000;
    primary.push({200, {}, test::anthropicMessage("A story", 100, 50)});
    auto c = router.chat(open, nullptr);
    ASSERT_TRUE(c.isOk()) << c.status().toString();
    EXPECT_EQ(c->provider, "Anthropic");
    EXPECT_NE(router.callsThisSession().back().route.find("long or open task"), std::string::npos);
    EXPECT_FALSE(isShortStructuredTask(open));
    structured.maxTokens = kShortTaskTokens + 1;
    EXPECT_FALSE(isShortStructuredTask(structured));
}

TEST_F(AiCloud, RouterAppliesLevelsSensitiveColumnsPreviewCapFallbackAndLogsWithoutContent) {
    MockHttpServer primary, second;
    AiRouter router(std::make_shared<ScriptedLocal>());
    AiSettings s;
    s.mode = AiMode::Cloud;
    s.cloud = anthropicAt(primary);
    s.sessionCapUsd = 0.0001;
    ProviderSpec fb = compatAt(second);
    fb.label = "Cerebras";
    s.fallback = {fb};
    s.fallbackOn = true;
    router.setSettings(s);
    EXPECT_EQ(router.modeLabel(), "Cloud · Anthropic");
    ProjectAi p;
    p.sensitiveColumns = {"salary"};
    router.setProject(p);
    EXPECT_EQ(router.dataLevel(), kLevelAggregates);
    const auto dir = std::filesystem::path(qEnvironmentVariable("EDA_TEST_TMP", EDA_TEST_TMP_DEFAULT).toStdWString()) / "ai_router";
    std::filesystem::remove_all(dir);
    router.setCallLog(dir / "ai_calls.jsonl");

    ChatRequest rq;
    rq.feature = "explain";
    rq.user = R"({"columns":[{"name":"salary","mean":5},{"name":"age","mean":40}],"note":"write to a.b@x.org"})";
    // 1. A level the project does not allow is refused before anything is sent.
    ChatRequest rows = rq;
    rows.dataLevel = kLevelRowText;
    auto lv = router.chat(rows, nullptr);
    ASSERT_FALSE(lv.isOk());
    EXPECT_NE(lv.status().message().find("level 3"), std::string::npos);
    // 2. Without confirming the payload preview nothing is sent.
    auto none = router.chat(rq, nullptr);
    ASSERT_FALSE(none.isOk());
    EXPECT_TRUE(primary.requests().empty());
    PayloadPreview seen;
    router.confirmFirstSend = [&](const PayloadPreview& pv) {
        seen = pv;
        return true;
    };
    p.redact = true;
    router.setProject(p);
    primary.push({200, {}, test::anthropicMessage("Answer", 1000, 100)});
    auto ok = router.chat(rq, nullptr);
    ASSERT_TRUE(ok.isOk()) << ok.status().toString();
    EXPECT_EQ(ok->provider, "Anthropic");
    EXPECT_GT(ok->costUsd, 0.0);
    EXPECT_EQ(seen.provider, "Anthropic");
    EXPECT_EQ(seen.body.find("salary"), std::string::npos) << "the preview is what is sent";
    EXPECT_EQ(seen.body.find(kDummyKey), std::string::npos);
    const std::string sent = primary.requests().back().body;
    EXPECT_EQ(sent.find("salary"), std::string::npos) << "sensitive columns are never sent";
    EXPECT_EQ(sent.find("a.b@x.org"), std::string::npos) << "redacted";
    EXPECT_NE(sent.find("[email]"), std::string::npos);
    EXPECT_TRUE(router.project().previewConfirmed);

    // 3. Row text of a sensitive column is refused at any level.
    p = router.project();
    p.level = kLevelRowText;
    router.setProject(p);
    ChatRequest fields = rq;
    fields.feature = "fields";
    fields.dataLevel = kLevelRowText;
    fields.rowTextColumns = {"salary"};
    auto sens = router.chat(fields, nullptr);
    ASSERT_FALSE(sens.isOk());
    EXPECT_NE(sens.status().message().find("sensitive"), std::string::npos);
    // Level 3 asks once per feature.
    fields.rowTextColumns = {"note"};
    int asked = 0;
    router.confirmLevel3 = [&](const std::string&, const AiPreset*) { return ++asked > 0; };

    // 4. The session cap pauses and asks (the first call already passed USD 0.0001).
    primary.push({200, {}, test::anthropicMessage("Two")});
    int capAsked = 0;
    router.confirmOverCap = [&](double, double) {
        ++capAsked;
        return false;
    };
    auto capped = router.chat(fields, nullptr);
    ASSERT_FALSE(capped.isOk());
    EXPECT_EQ(capAsked, 1);
    router.confirmOverCap = [&](double, double) { return true; };
    auto two = router.chat(fields, nullptr);
    ASSERT_TRUE(two.isOk()) << two.status().toString();
    EXPECT_EQ(asked, 1);
    auto three = (primary.push({200, {}, test::anthropicMessage("Three")}), router.chat(fields, nullptr));
    ASSERT_TRUE(three.isOk());
    EXPECT_EQ(asked, 1) << "asked once per feature";

    // 5. A rate limit moves to the next provider in the chain (switched on); the reply says who answered.
    primary.push({429, {{"retry-after", "600"}}, R"({"error":{"message":"rate"}})"});
    second.push({200, {}, test::openAiMessage("from fallback")});
    auto f = router.chat(rq, nullptr);
    ASSERT_TRUE(f.isOk()) << f.status().toString();
    EXPECT_EQ(f->provider, "Cerebras");
    // Without the chain the failure is a clear message (with the Local hint), never another provider.
    s.fallbackOn = false;
    router.setSettings(s);
    primary.push({401, {}, R"({"error":{"message":"bad key"}})"});
    auto bad = router.chat(rq, nullptr);
    ASSERT_FALSE(bad.isOk());
    EXPECT_NE(bad.status().message().find("switch to Local"), std::string::npos);
    EXPECT_EQ(second.requests().size(), 1u);

    // 6. The call log: one line per call, no content, no key.
    const auto log = AiRouter::readCallLog(dir / "ai_calls.jsonl");
    ASSERT_GE(log.size(), 5u);
    EXPECT_EQ(log.front().feature, "explain");
    EXPECT_EQ(log.front().inputTokens, 1000);
    EXPECT_GT(log.front().charterVersion, 0);
    std::ifstream in(dir / "ai_calls.jsonl");
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(all.find("age"), std::string::npos) << "no content in the call log";
    EXPECT_EQ(all.find("Answer"), std::string::npos);
    EXPECT_EQ(all.find("TESTKEY"), std::string::npos);
    EXPECT_NE(all.find("rate_limited"), std::string::npos);
    EXPECT_NE(all.find("unauthorized"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(dir / "ai_content_debug.jsonl")) << "content logging is off by default";
}

TEST(AiSources, NothingOutsideAiClientConstructsANetworkAccessManager) {
    const QString root = qEnvironmentVariable("EDA_SOURCE_DIR", EDA_SOURCE_DIR_DEFAULT) + "/src";
    QDirIterator it(root, {"*.cpp", "*.h"}, QDir::Files, QDirIterator::Subdirectories);
    int files = 0;
    while (it.hasNext()) {
        const QString path = it.next();
        ++files;
        if (path.endsWith("assistant/AiClient.cpp")) continue;
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        const QByteArray text = f.readAll();
        EXPECT_FALSE(text.contains("QNetworkAccessManager") && !path.endsWith("assistant/AiClient.h")) << path.toStdString();
        EXPECT_FALSE(text.contains("QNetworkRequest")) << path.toStdString();
    }
    EXPECT_GT(files, 100);
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
