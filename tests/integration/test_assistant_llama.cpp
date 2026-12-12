// Tier 1 assistant against the real pinned llama-server + Qwen3-4B Q4_K_M (label assistant).
// Skips when the runtime or the model is not installed (install_dependencies.ps1 -Stage llama,
// -Stage models). 4 threads, like the low-spec profile.
#include <gtest/gtest.h>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <thread>

#include "assistant/Assistant.h"
#include "assistant/LlamaServer.h"
#include "core/Logger.h"
#include "core/Stopwatch.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::assistant;
using namespace std::chrono_literals;

namespace {

AssistantConfig config(const test::TempDir& dir) {
    auto c = defaultAssistantConfig(test::setting("EDA_TOOLS_ROOT", EDA_TOOLS_ROOT_DEFAULT));
    c.threads = 4;
    c.logDir = dir.path();
    return c;
}

#define REQUIRE_ASSISTANT(cfg)                                                       \
    do {                                                                             \
        const auto a__ = checkAvailability(cfg);                                     \
        if (!a__.available) GTEST_SKIP() << a__.reason;                              \
    } while (0)

data::rules::Suggestion stuckSensor() {
    data::rules::Suggestion s;
    s.kind = "stuck_sensor";
    s.severity = "warning";
    s.column = "nacelle_dir";
    s.entity = "WTG-002";
    s.title = "nacelle_dir is stuck on WTG-002";
    s.evidence = "nacelle_dir stayed at 212.5 for 120 consecutive intervals.";
    s.rowsAffected = 120;
    s.rowsUsed = 43200;
    s.timeFrom = "2024-01-08 00:00";
    s.timeTo = "2024-01-08 19:50";
    return s;
}

}  // namespace

TEST(AssistantLlama, ExplainsRecommendsAndStaysWithinTheMemoryBudget) {
    test::TempDir dir("assistant-llama");
    const auto cfg = config(dir);
    REQUIRE_ASSISTANT(cfg);
    LlamaServer server(cfg);
    Stopwatch sw;
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    std::printf("  start %.1f s\n", sw.elapsedMs() / 1000);
    EXPECT_TRUE(server.running());

    auto e = explainSuggestion(server, stuckSensor(), nullptr);
    ASSERT_TRUE(e.isOk()) << e.status().toString();
    std::printf("  explain (%d attempt(s), %.1f s): %s\n", e->attempts, e->ms / 1000, e->text.c_str());
    EXPECT_TRUE(e->shown) << "rejected: " << (e->rejected.empty() ? "" : e->rejected.front()) << " in: " << e->rejectedText;
    EXPECT_FALSE(e->cited.empty()) << "the answer cites the card's fields";

    data::DatasetInfo info;
    info.name = "Farm";
    info.rowCount = 43200;
    info.columns = {{"ts", "TIMESTAMP"}, {"turbine_name", "VARCHAR"}, {"wind_speed", "DOUBLE"}, {"power_kw", "DOUBLE"},
                    {"nacelle_dir", "DOUBLE"}, {"status_code", "INTEGER"}};
    data::rules::Roles roles;
    roles.time = "ts";
    roles.entity = "turbine_name";
    roles.target = "power_kw";
    auto r = recommendNextSteps(server, datasetFacts(info, roles, {stuckSensor()}), nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    for (const auto& i : r->items) std::printf("  recommend: [%s] %s - %s\n", i.chart.c_str(), i.step.c_str(), i.reason.c_str());
    for (const auto& d : r->dropped) std::printf("  dropped: %s\n", d.c_str());
    EXPECT_GE(r->items.size(), 1u);

    // a general table: no time column, no group, a class target
    data::DatasetInfo table;
    table.name = "Customers";
    table.rowCount = 1200;
    table.columns = {{"customer_id", "BIGINT"}, {"region", "VARCHAR"}, {"income", "DOUBLE"}, {"age", "DOUBLE"}, {"label", "VARCHAR"}};
    data::rules::Suggestion skew;
    skew.kind = "extreme_skew";
    skew.column = "income";
    skew.rowsAffected = skew.rowsUsed = 1200;
    auto t = recommendNextSteps(server, datasetFacts(table, data::rules::detectRoles(table), {skew}), nullptr);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    for (const auto& i : t->items) std::printf("  recommend (table): [%s] %s - %s\n", i.chart.c_str(), i.step.c_str(), i.reason.c_str());
    for (const auto& d : t->dropped) std::printf("  dropped (table): %s\n", d.c_str());
    EXPECT_GE(t->items.size(), 1u);
    for (const auto& i : t->items) EXPECT_NE(i.chart, "time_series") << "there is no time column";

    const auto peak = server.peakMemoryBytes();
    std::printf("  peak commit of the server job: %.2f GB\n", double(peak) / (1ull << 30));
    EXPECT_GT(peak, 0u);
    EXPECT_LT(peak, cfg.commitLimitBytes);
    server.stop();
    EXPECT_FALSE(server.running());
}

// AI week part 5: the real model answers a Help question from the sections the search found, citing them.
// (An off-topic question never reaches the model: the search answers "I don't know" first.)
TEST(AssistantLlama, AnswersAHelpQuestionFromItsSections) {
    test::TempDir dir("assistant-help");
    const auto cfg = config(dir);
    REQUIRE_ASSISTANT(cfg);
    LlamaServer server(cfg);
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    const std::string q = "how do I merge two files?";
    std::vector<const help::Section*> top;
    for (const auto& h : help::keywordSearch(q, help::sections(), 3)) top.push_back(h.section);
    ASSERT_FALSE(top.empty());
    auto e = answerHelp(server, q, top, nullptr);
    ASSERT_TRUE(e.isOk()) << e.status().toString();
    std::printf("  help (%d attempt(s), %.1f s): %s\n", e->attempts, e->ms / 1000, e->text.c_str());
    EXPECT_TRUE(e->shown) << "rejected: " << (e->rejected.empty() ? "" : e->rejected.front()) << " in: " << e->rejectedText;
    EXPECT_FALSE(saysDontKnow(e->text));
    EXPECT_NE(e->text.find("Join"), std::string::npos) << "names the menu item";
    EXPECT_FALSE(e->cited.empty()) << "cites its sections";
    server.stop();
}

// docs/CPU_PORTABILITY.md: llama.cpp loads one ggml-cpu-*.dll that fits the processor. With only the
// plain x86-64 one present, as on a processor without AVX, the assistant must still answer.
TEST(AssistantLlama, AnswersWithThePlainX64BackendOnly) {
    namespace fs = std::filesystem;
    test::TempDir dir("assistant-llama-x64");
    auto cfg = config(dir);
    REQUIRE_ASSISTANT(cfg);
    const fs::path copy = dir.path() / "llama";
    fs::create_directories(copy);
    int variants = 0;
    for (const auto& e : fs::directory_iterator(cfg.llamaDir)) {
        const std::string name = e.path().filename().string();
        const bool variant = name.starts_with("ggml-cpu-");
        variants += variant;
        if (variant && name != "ggml-cpu-x64.dll") continue;
        if (e.path().extension() == ".dll" || name == "llama-server.exe") fs::copy_file(e.path(), copy / name);
    }
    ASSERT_GT(variants, 1) << "the runtime has no separate CPU backends";
    ASSERT_TRUE(fs::exists(copy / "ggml-cpu-x64.dll"));
    cfg.llamaDir = copy;
    LlamaServer server(cfg);
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    ChatRequest req;
    req.system = "You are a helpful assistant.";
    req.user = "Say OK.";
    req.maxTokens = 4;
    const auto r = server.chat(req, nullptr);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_FALSE(r->text.empty());
    std::printf("  plain x64 backend: %.2f tokens/s\n", r->tokensPerSecond);
}

namespace {

// The status line's code of a raw HTTP request from a separate socket; 0 = no connection.
int httpStatus(const std::string& ip, int port, const std::string& path, const std::string& key) {
    WSADATA d{};
    if (WSAStartup(MAKEWORD(2, 2), &d) != 0) return 0;
    int status = 0;
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, ip.c_str(), &a.sin_addr);
    DWORD timeout = 10000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        const std::string body = R"({"messages":[{"role":"user","content":"hi"}],"max_tokens":1})";
        const std::string req = "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\nContent-Type: application/json\r\n" +
                                (key.empty() ? "" : "Authorization: Bearer " + key + "\r\n") + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        send(s, req.data(), int(req.size()), 0);
        char buf[64]{};
        if (recv(s, buf, 63, 0) > 12) status = std::atoi(buf + 9);
    }
    closesocket(s);
    WSACleanup();
    return status;
}

// This PC's other IPv4 addresses.
std::vector<std::string> otherAddresses() {
    WSADATA d{};
    std::vector<std::string> out;
    if (WSAStartup(MAKEWORD(2, 2), &d) != 0) return out;
    char host[256]{};
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_INET;
    if (gethostname(host, sizeof host) == 0 && getaddrinfo(host, nullptr, &hints, &list) == 0) {
        for (auto* p = list; p; p = p->ai_next) {
            char ip[64]{};
            inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr, ip, sizeof ip);
            if (std::string(ip).rfind("127.", 0) != 0) out.push_back(ip);
        }
        freeaddrinfo(list);
    }
    WSACleanup();
    return out;
}

}  // namespace

// docs/TEST_PLAN.md S7 and S8: the server answers only this PC, only with the key of this start, and the key is
// neither in its command line (other programs can read that) nor in a log.
TEST(AssistantLlama, OnlyThisPcWithTheKeyOfThisStart) {
    test::TempDir dir("assistant-llama-key");
    const auto cfg = config(dir);
    REQUIRE_ASSISTANT(cfg);
    const auto log = dir / "app.jsonl";
    ASSERT_TRUE(Logger::instance().openFile(log));
    LlamaServer server(cfg);
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    const int port = server.port();
    const std::string key = server.apiKey();
    ASSERT_GT(port, 0);
    ASSERT_EQ(key.size(), 32u);
    for (const char* path : {"/v1/chat/completions", "/completion", "/tokenize"}) {
        EXPECT_EQ(httpStatus("127.0.0.1", port, path, ""), 401) << path;
        EXPECT_EQ(httpStatus("127.0.0.1", port, path, std::string(32, '0')), 401) << path;
    }
    EXPECT_EQ(httpStatus("127.0.0.1", port, "/v1/chat/completions", key), 200);
    const auto others = otherAddresses();
    for (const auto& ip : others) EXPECT_EQ(httpStatus(ip, port, "/v1/chat/completions", key), 0) << "reachable at another address";
    std::printf("  other addresses tried: %zu\n", others.size());

    const auto list = dir / "processes.txt";
    const std::string cmd = "powershell -NoProfile -Command \"(Get-CimInstance Win32_Process -Filter \\\"Name='llama-server.exe'\\\").CommandLine\" > \"" + list.string() + "\"";
    ASSERT_EQ(std::system(cmd.c_str()), 0);
    const std::string commands = test::readBinary(list);
    EXPECT_NE(commands.find(std::to_string(port)), std::string::npos) << "the command line was found";
    EXPECT_EQ(commands.find(key), std::string::npos) << "the key is in the command line";

    ChatRequest req;
    req.system = "You are a helpful assistant.";
    req.user = "The customer SECRET-MARKER-4711 called. Say OK.";
    req.maxTokens = 8;
    EXPECT_TRUE(server.chat(req, nullptr).isOk());
    server.stop();
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    EXPECT_NE(server.apiKey(), key) << "a new key for every start";
    server.stop();
    Logger::instance().closeFile();
    for (const auto& e : std::filesystem::directory_iterator(dir.path())) {
        if (e.path() == list || !e.is_regular_file()) continue;
        const std::string text = test::readBinary(e.path());
        EXPECT_EQ(text.find(key), std::string::npos) << "the key is in " << e.path().filename();
        EXPECT_EQ(text.find("SECRET-MARKER"), std::string::npos) << "the question is in " << e.path().filename();
    }
}

TEST(AssistantLlama, CancelAbortsARunningAnswerQuickly) {
    test::TempDir dir("assistant-llama-cancel");
    const auto cfg = config(dir);
    REQUIRE_ASSISTANT(cfg);
    LlamaServer server(cfg);
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    CancellationToken token;
    std::thread canceller([&] {
        std::this_thread::sleep_for(1500ms);
        token.requestCancel();
    });
    ChatRequest req;
    req.system = "You are a helpful assistant.";
    req.user = "Write a long essay about wind turbines.";
    req.maxTokens = 2000;
    Stopwatch sw;
    auto r = server.chat(req, &token);
    const double ms = sw.elapsedMs();
    canceller.join();
    ASSERT_FALSE(r.isOk());
    EXPECT_EQ(r.status().code(), ErrorCode::Cancelled);
    EXPECT_LT(ms, 1500 + 2000) << "returns within 2 s of the cancel";
    // The server is still usable after an aborted request.
    req.user = "Say OK.";
    req.maxTokens = 8;
    auto again = server.chat(req, nullptr);
    EXPECT_TRUE(again.isOk()) << again.status().toString();
}

TEST(AssistantLlama, IdleServerStops) {
    test::TempDir dir("assistant-llama-idle");
    auto cfg = config(dir);
    REQUIRE_ASSISTANT(cfg);
    cfg.idleStop = 1s;
    LlamaServer server(cfg);
    ASSERT_TRUE(server.ensureStarted(nullptr).isOk());
    server.stopIfIdle();
    EXPECT_TRUE(server.running()) << "just used";
    std::this_thread::sleep_for(1200ms);
    server.stopIfIdle();
    EXPECT_FALSE(server.running());
}
