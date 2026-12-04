// The web page's API, over real HTTP on a free loopback port, with a fake
// LLM, a silent voice and one test skill.
#include "Assistant.hpp"
#include "WebServer.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <format>
#include <mutex>
#include <thread>

namespace {

using nlohmann::json;

class FakeLlm final : public hc::ChatBackend {
public:
    std::expected<hc::ChatReply, std::string> Ask(std::string_view text) override {
        std::scoped_lock lock{mutex_};
        asked.emplace_back(text);
        return hc::ChatReply{.text = "The answer is **42**.", .stopReason = "end", .model = "fake"};
    }
    void Remember(std::string_view, std::string_view) override {}
    void Reset() override { ++resets; }
    [[nodiscard]] std::size_t Turns() const override { return asked.size(); }
    [[nodiscard]] std::string Name() const override { return "Fake"; }
    std::vector<std::string> asked;
    int resets = 0;

private:
    std::mutex mutex_;
};

/// Records what it would say; plays nothing.
class SilentSpeech final : public hc::Speech {
public:
    std::vector<std::string> Said() {
        std::scoped_lock lock{mutex_};
        return said_;
    }

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const std::filesystem::path&) override {
        std::scoped_lock lock{mutex_};
        said_.push_back(sentence);
        return {};
    }

private:
    std::mutex mutex_;
    std::vector<std::string> said_;
};

class TimeSkill final : public hc::ISkill {
public:
    std::string_view Name() const override { return "test-time"; }
    std::optional<std::string> Handle(std::string_view request) override {
        if (request.find("time") != std::string_view::npos) return std::string{"It's 2 PM."};
        return std::nullopt;
    }
};

struct Rig {
    FakeLlm llm;
    SilentSpeech speech;
    hc::SkillSet skills;
    hc::Config config = [] {
        hc::Config c;
        c.webPort = 0;  // any free port
        c.chime = false;
        c.refine = false;
        return c;
    }();
    std::unique_ptr<hc::Assistant> assistant;
    std::unique_ptr<hc::WebServer> server;

    std::shared_ptr<hc::ModelPicker> models;

    explicit Rig(hc::ModelPicker::Options pickerOptions = {}, bool withModels = false) {
        skills.Add(std::make_unique<TimeSkill>(), 10);
        if (withModels) models = std::make_shared<hc::ModelPicker>(llm, std::move(pickerOptions));
        assistant = std::make_unique<hc::Assistant>(config, llm, skills, speech, std::nullopt);
        server = std::make_unique<hc::WebServer>(
            *assistant, config,
            hc::WebServer::Info{.mode = "web",
                                .skills = {{.priority = 10, .name = "test-time", .description = "what time is it",
                                            .origin = "built-in", .enabled = true}},
                                .models = models});
        auto ok = server->Start();
        EXPECT_TRUE(ok.has_value()) << (ok ? "" : ok.error());
    }
    ~Rig() { server->Stop(); }

    httplib::Client Client() const {
        httplib::Client c{"127.0.0.1", server->Port()};
        c.set_read_timeout(5, 0);
        return c;
    }
    json Post(const std::string& path, const json& body) const {
        auto res = Client().Post(path, body.dump(), "application/json");
        EXPECT_TRUE(res) << path;
        if (!res) return {};
        EXPECT_EQ(res->status, 200) << res->body;
        return json::parse(res->body);
    }
    json Get(const std::string& path) const {
        auto res = Client().Get(path);
        EXPECT_TRUE(res) << path;
        if (!res) return {};
        EXPECT_EQ(res->status, 200) << res->body;
        return json::parse(res->body);
    }
};

}  // namespace

TEST(WebServer, Status) {
    Rig r;
    ASSERT_GT(r.server->Port(), 0);
    const auto status = r.Get("/api/status");
    EXPECT_EQ(status["mode"], "web");
    EXPECT_EQ(status["llm"], "Ollama");
    EXPECT_EQ(status["name"], "computer");
    EXPECT_EQ(status["skills"], 1);
    const auto skills = r.Get("/api/skills");
    ASSERT_EQ(skills.size(), 1u);
    EXPECT_EQ(skills[0]["name"], "test-time");
}

TEST(WebServer, ModelsCanBeListedAndSwitched) {
    hc::ModelPicker::Options o;
    o.listChat = [] { return std::expected<std::vector<std::string>, std::string>{std::vector<std::string>{"deepseek-r1:8b", "dolphin3:8b"}}; };
    o.listImage = [] { return std::expected<std::vector<std::string>, std::string>{std::vector<std::string>{"sd_turbo.gguf", "juggernautXL.safetensors"}}; };
    o.image = "sd_turbo.gguf";
    Rig r{std::move(o), true};
    r.llm.SetModel("deepseek-r1:8b");

    auto models = r.Get("/api/models");
    EXPECT_EQ(models["chat"]["current"], "deepseek-r1:8b");
    EXPECT_EQ(models["chat"]["options"].size(), 2u);
    EXPECT_EQ(models["image"]["current"], "sd_turbo.gguf");
    EXPECT_EQ(models["persona"]["current"], "default");

    auto after = r.Post("/api/models", {{"chat", "dolphin3:8b"}, {"image", "juggernautXL.safetensors"}, {"persona", "adult"}});
    EXPECT_EQ(after["chat"]["current"], "dolphin3:8b");
    EXPECT_EQ(after["image"]["current"], "juggernautXL.safetensors");
    EXPECT_EQ(after["persona"]["current"], "adult");
    EXPECT_EQ(r.llm.Model(), "dolphin3:8b");
    EXPECT_EQ(r.llm.SystemPrompt(), hc::kAdultSystemPrompt);
    EXPECT_EQ(r.Get("/api/status")["model"], "dolphin3:8b");

    auto res = r.Client().Post("/api/models", json{{"chat", "no-such-model"}}.dump(), "application/json");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 400);
    EXPECT_EQ(r.llm.Model(), "dolphin3:8b");
}

TEST(WebServer, ModelsAreOffWithoutAPicker) {
    Rig r;
    auto res = r.Client().Get("/api/models");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 404);
}

TEST(WebServer, AskGoesToASkillOrTheLlm) {
    Rig r;
    auto skill = r.Post("/api/ask", {{"text", "Computer, what time is it?"}});
    EXPECT_EQ(skill["kind"], "skill");
    EXPECT_EQ(skill["text"], "It's 2 PM.");
    EXPECT_TRUE(r.llm.asked.empty());

    auto llm = r.Post("/api/ask", {{"text", "what is the meaning of life"}});
    EXPECT_EQ(llm["kind"], "llm");
    EXPECT_EQ(llm["who"], "Fake");
    EXPECT_EQ(r.llm.asked, std::vector<std::string>{"what is the meaning of life"});
    EXPECT_TRUE(r.speech.Said().empty());  // not asked to speak
}

TEST(WebServer, AskCanSpeakOnThePc) {
    Rig r;
    r.Post("/api/ask", {{"text", "what time is it"}, {"speak", true}});
    for (int i = 0; i < 200 && r.speech.Said().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds{10});
    EXPECT_EQ(r.speech.Said(), std::vector<std::string>{"It's 2 PM."});
}

TEST(WebServer, HistoryRecordsTheExchange) {
    Rig r;
    r.Post("/api/ask", {{"text", "what time is it"}});
    const auto history = r.Get("/api/history");
    std::vector<std::string> types;
    for (const auto& e : history) types.push_back(e["type"].get<std::string>() + ":" + e["text"].get<std::string>());
    EXPECT_NE(std::ranges::find(types, "you:what time is it"), types.end());
    EXPECT_NE(std::ranges::find(types, "reply:It's 2 PM."), types.end());
    for (std::size_t i = 1; i < history.size(); ++i) EXPECT_GT(history[i]["id"], history[i - 1]["id"]);
}

TEST(WebServer, EventsStreamResumesAfterAnId) {
    Rig r;
    r.Post("/api/ask", {{"text", "what time is it"}});
    std::string got;
    auto c = r.Client();
    c.Get("/api/events?after=0", [&](const char* data, std::size_t n) {
        got.append(data, n);
        return got.find("It's 2 PM.") == std::string::npos;  // stop reading once the reply arrived
    });
    EXPECT_NE(got.find("id: 1\n"), std::string::npos);
    EXPECT_NE(got.find("\"type\":\"you\""), std::string::npos);
}

TEST(WebServer, ResetStartsANewConversation) {
    Rig r;
    r.Post("/api/reset", json::object());
    EXPECT_GE(r.llm.resets, 1);
}

TEST(WebServer, RefusesOtherSites) {
    Rig r;
    auto c = r.Client();
    // A form post or no-cors fetch can't send JSON.
    auto plain = c.Post("/api/ask", R"({"text":"hi"})", "text/plain");
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->status, 415);
    // Another site's page.
    auto evil = c.Post("/api/ask", httplib::Headers{{"Origin", "https://evil.example"}}, R"({"text":"hi"})",
                       "application/json");
    ASSERT_TRUE(evil);
    EXPECT_EQ(evil->status, 403);
    // DNS rebinding: a site pointing its own name at 127.0.0.1.
    auto rebound = c.Get("/api/history", httplib::Headers{{"Host", "evil.example"}});
    ASSERT_TRUE(rebound);
    EXPECT_EQ(rebound->status, 403);
    // Bad bodies.
    auto notJson = c.Post("/api/ask", "nope", "application/json");
    ASSERT_TRUE(notJson);
    EXPECT_EQ(notJson->status, 400);
    auto empty = c.Post("/api/ask", R"({"text":"  "})", "application/json");
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->status, 400);
    EXPECT_TRUE(r.llm.asked.empty());
}

TEST(WebServer, OriginAndHostRules) {
    EXPECT_TRUE(hc::AllowedOrigin("", 8766));
    EXPECT_TRUE(hc::AllowedOrigin("http://127.0.0.1:8766", 8766));
    EXPECT_TRUE(hc::AllowedOrigin("http://localhost:5173", 8766));
    EXPECT_FALSE(hc::AllowedOrigin("http://localhost:9999", 8766));
    EXPECT_FALSE(hc::AllowedOrigin("http://127.0.0.1.evil.example:8766", 8766));
    EXPECT_FALSE(hc::AllowedOrigin("null", 8766));
    EXPECT_TRUE(hc::AllowedHost("127.0.0.1:8766", 8766));
    EXPECT_TRUE(hc::AllowedHost("localhost", 8766));
    EXPECT_FALSE(hc::AllowedHost("localhost:5173", 8766));
    EXPECT_FALSE(hc::AllowedHost("evil.example:8766", 8766));
}

TEST(WebServer, PageFallbackWhenNotBuilt) {
    Rig r;
    // AppRoot()/web/dist doesn't exist in the build tree's test run... unless it does; either way "/" answers.
    auto res = r.Client().Get("/");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 200);
}

TEST(WebServer, HealthShowsOllamaAndTimings) {
    Rig r;
    r.config.ollamaUrl = "http://127.0.0.1:1";  // nothing listens there
    r.assistant->Ask("what time is it", /*speak=*/true);
    const auto h = r.Get("/api/health");
    EXPECT_EQ(h["mode"], "web");
    EXPECT_EQ(h["listening"], false);
    EXPECT_EQ(h["ollama"]["reachable"], false);
    ASSERT_EQ(h["recent"].size(), 1u);
    EXPECT_EQ(h["recent"][0]["route"], "skill");
    EXPECT_EQ(h["recent"][0]["request"], "what time is it");
    EXPECT_EQ(h["recent"][0]["heardMs"], -1);  // typed, not heard
    EXPECT_GE(h["recent"][0]["answerMs"].get<int>(), 0);
    EXPECT_GE(h["recent"][0]["totalMs"].get<int>(), h["recent"][0]["answerMs"].get<int>());
}

TEST(WebServer, MuteFromThePage) {
    Rig r;
    bool told = false;
    r.server->OnMuted([&](bool m) { told = m; });
    EXPECT_EQ(r.Post("/api/mute", {{"muted", true}})["muted"], true);
    EXPECT_TRUE(r.assistant->Muted());
    EXPECT_TRUE(told);
    EXPECT_EQ(r.Get("/api/status")["muted"], true);
    r.Post("/api/mute", {{"muted", false}});
    EXPECT_FALSE(r.assistant->Muted());
}

TEST(WebServer, RemoteHelpers) {
    EXPECT_TRUE(hc::IsLoopbackAddress("127.0.0.1"));
    EXPECT_TRUE(hc::IsLoopbackAddress("::1"));
    EXPECT_TRUE(hc::IsLoopbackAddress("::ffff:127.0.0.1"));
    EXPECT_FALSE(hc::IsLoopbackAddress("192.168.1.20"));
    EXPECT_FALSE(hc::IsLoopbackAddress("1270.0.0.1x"));
    EXPECT_EQ(hc::RequestToken("a=1; hc_token=abc; b=2", "", ""), "abc");
    EXPECT_EQ(hc::RequestToken("", "Bearer xyz", "q"), "xyz");
    EXPECT_EQ(hc::RequestToken("other=1", "", "q"), "q");
    EXPECT_EQ(hc::RequestToken("", "", ""), "");
    EXPECT_TRUE(hc::SameSecret("abcdef", "abcdef"));
    EXPECT_FALSE(hc::SameSecret("abcdef", "abcdeg"));
    EXPECT_FALSE(hc::SameSecret("abc", "abcdef"));
    EXPECT_FALSE(hc::SameSecret("", ""));  // no token never matches
}

namespace {

/// A server started with --remote and a known token. Requests carry a LAN
/// Host header, so the server treats them as coming from the phone.
struct RemoteRig {
    static constexpr const char* kToken = "0123456789abcdef0123456789abcdef";
    FakeLlm llm;
    SilentSpeech speech;
    hc::SkillSet skills;
    hc::Config config = [] {
        hc::Config c;
        c.webPort = 0;
        c.chime = false;
        c.refine = false;
        c.remote = true;
        c.remoteToken = kToken;
        return c;
    }();
    std::unique_ptr<hc::Assistant> assistant;
    std::unique_ptr<hc::WebServer> server;

    RemoteRig() {
        assistant = std::make_unique<hc::Assistant>(config, llm, skills, speech, std::nullopt);
        server = std::make_unique<hc::WebServer>(*assistant, config,
                                                 hc::WebServer::Info{.mode = "web", .skills = {},
                                                                     .addresses = {"192.168.1.20", "fe80::1"}});
        auto ok = server->Start();
        EXPECT_TRUE(ok.has_value()) << (ok ? "" : ok.error());
    }
    ~RemoteRig() { server->Stop(); }

    httplib::Client Client() const {
        httplib::Client c{"127.0.0.1", server->Port()};
        c.set_read_timeout(5, 0);
        return c;
    }
    std::string Lan() const { return std::format("192.168.1.20:{}", server->Port()); }
};

}  // namespace

TEST(WebServer, RemoteNeedsTheToken) {
    RemoteRig r;
    auto c = r.Client();
    const httplib::Headers lan{{"Host", r.Lan()}};
    auto api = c.Get("/api/status", lan);
    ASSERT_TRUE(api);
    EXPECT_EQ(api->status, 401);
    auto page = c.Get("/", lan);
    ASSERT_TRUE(page);
    EXPECT_EQ(page->status, 401);
    EXPECT_NE(page->body.find("Open the link"), std::string::npos);
    auto wrong = c.Get("/api/status", httplib::Headers{{"Host", r.Lan()}, {"Cookie", "hc_token=nope"}});
    ASSERT_TRUE(wrong);
    EXPECT_EQ(wrong->status, 401);
    EXPECT_TRUE(r.llm.asked.empty());
}

TEST(WebServer, RemoteLinkSetsACookie) {
    RemoteRig r;
    auto c = r.Client();
    auto first = c.Get(std::string{"/?token="} + RemoteRig::kToken, httplib::Headers{{"Host", r.Lan()}});
    ASSERT_TRUE(first);
    EXPECT_EQ(first->status, 200);
    const auto cookie = first->get_header_value("Set-Cookie");
    EXPECT_NE(cookie.find(std::string{"hc_token="} + RemoteRig::kToken), std::string::npos);
    EXPECT_NE(cookie.find("HttpOnly"), std::string::npos);
    EXPECT_NE(cookie.find("SameSite=Strict"), std::string::npos);

    // The page's own requests then carry the cookie, from its own address.
    const std::string withCookie = std::string{"hc_token="} + RemoteRig::kToken;
    auto ask = c.Post("/api/ask",
                      httplib::Headers{{"Host", r.Lan()}, {"Cookie", withCookie}, {"Origin", "http://" + r.Lan()}},
                      R"({"text":"hello"})", "application/json");
    ASSERT_TRUE(ask);
    EXPECT_EQ(ask->status, 200) << ask->body;
    EXPECT_EQ(r.llm.asked.size(), 1u);

    // Even with the cookie, another site's page can't call in.
    auto evil = c.Post("/api/ask",
                       httplib::Headers{{"Host", r.Lan()}, {"Cookie", withCookie}, {"Origin", "https://evil.example"}},
                       R"({"text":"hello"})", "application/json");
    ASSERT_TRUE(evil);
    EXPECT_EQ(evil->status, 403);
    EXPECT_EQ(r.llm.asked.size(), 1u);
}

TEST(WebServer, RemoteLinksOnlyOnThePc) {
    RemoteRig r;
    auto c = r.Client();
    auto local = c.Get("/api/remote");
    ASSERT_TRUE(local);
    ASSERT_EQ(local->status, 200);
    const auto j = json::parse(local->body);
    EXPECT_EQ(j["enabled"], true);
    ASSERT_EQ(j["links"].size(), 1u);  // IPv4 only
    EXPECT_EQ(j["links"][0], std::format("http://192.168.1.20:{}/?token={}", r.server->Port(), RemoteRig::kToken));
    // The PC's own page still works without a token.
    auto status = c.Get("/api/status");
    ASSERT_TRUE(status);
    EXPECT_EQ(status->status, 200);
    // From the phone, even with the token, the links stay on the PC.
    auto phone = c.Get("/api/remote", httplib::Headers{{"Host", r.Lan()}, {"Authorization", std::string{"Bearer "} + RemoteRig::kToken}});
    ASSERT_TRUE(phone);
    EXPECT_EQ(phone->status, 403);
}

TEST(WebServer, RemoteOffShowsNoLinks) {
    Rig r;
    const auto j = r.Get("/api/remote");
    EXPECT_EQ(j["enabled"], false);
    EXPECT_TRUE(j["links"].empty());
}

TEST(WebServer, RecordingsAndTrainingStayOnThePc) {
    RemoteRig r;
    auto c = r.Client();
    const std::string bearer = std::string{"Bearer "} + RemoteRig::kToken;
    // Even the phone, with the token, can't list or play recordings, or train.
    for (const char* path : {"/api/utterances", "/api/train", "/api/utterances/20261204-133334.123-000.wav"}) {
        auto phone = c.Get(path, httplib::Headers{{"Host", r.Lan()}, {"Authorization", bearer}});
        ASSERT_TRUE(phone);
        EXPECT_EQ(phone->status, 403) << path;
    }
    auto train = c.Post("/api/train", httplib::Headers{{"Host", r.Lan()}, {"Authorization", bearer}}, R"({"on":true})",
                        "application/json");
    ASSERT_TRUE(train);
    EXPECT_EQ(train->status, 403);
}

TEST(WebServer, TrainingNeedsTheMicrophone) {
    Rig r;
    const auto u = r.Get("/api/utterances");
    EXPECT_EQ(u["enabled"], false);  // no state dir in tests
    EXPECT_TRUE(u["items"].empty());
    const auto t = r.Get("/api/train");
    EXPECT_EQ(t["available"], false);  // web mode
    EXPECT_GE(t["prompts"].size(), 9u);
    EXPECT_EQ(t["prompts"][0]["expect"], "wake");
    auto res = r.Client().Post("/api/train", R"({"on":true})", "application/json");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 409);
    EXPECT_FALSE(r.assistant->Training());
    // Training can only change the listening settings.
    auto apply = r.Client().Post("/api/train/apply", R"({"changes":{"llm":"anthropic"}})", "application/json");
    ASSERT_TRUE(apply);
    EXPECT_EQ(apply->status, 400);
    auto bad = r.Client().Get("/api/utterances/..%2Fsecret.wav");
    ASSERT_TRUE(bad);
    EXPECT_NE(bad->status, 200);
}

TEST(WebServer, TuneScoresTheSession) {
    Rig r;
    const json clips = {{"clips",
                         {{{"expect", "wake"}, {"text", "Computer"}, {"record", {{"woke", false}, {"voice", false}, {"voiceScore", 0.3}}}},
                          {{"expect", "command"}, {"text", "Computer, what time is it"},
                           {"record", {{"woke", true}, {"question", "what time is it"}, {"voice", true}, {"voiceScore", 0.9}}}}}}};
    const auto t = r.Post("/api/train/tune", clips);
    EXPECT_EQ(t["tuning"]["right"], 1);
    EXPECT_EQ(t["tuning"]["total"], 2);
    EXPECT_TRUE(t["tuning"]["changes"].contains("silero-threshold"));
    EXPECT_EQ(t["results"][0]["right"], false);
    EXPECT_EQ(t["results"][1]["right"], true);
}

TEST(WebServer, StatusSaysWhetherThePageIsOnThePc) {
    RemoteRig r;
    auto c = r.Client();
    auto local = c.Get("/api/status");
    ASSERT_TRUE(local);
    EXPECT_EQ(json::parse(local->body)["onThisPc"], true);
    // A phone (or a proxy on this PC, such as Tailscale Serve, with its own Host).
    auto phone = c.Get("/api/status", httplib::Headers{{"Host", r.Lan()}, {"Authorization", std::string{"Bearer "} + RemoteRig::kToken}});
    ASSERT_TRUE(phone);
    EXPECT_EQ(json::parse(phone->body)["onThisPc"], false);
}
