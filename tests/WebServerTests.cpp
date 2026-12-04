// The web page's API, over real HTTP on a free loopback port, with a fake
// LLM, a silent voice and one test skill.
#include "Assistant.hpp"
#include "WebServer.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <chrono>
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

    Rig() {
        skills.Add(std::make_unique<TimeSkill>(), 10);
        assistant = std::make_unique<hc::Assistant>(config, llm, skills, speech, std::nullopt);
        server = std::make_unique<hc::WebServer>(
            *assistant, config,
            hc::WebServer::Info{.mode = "web",
                                .skills = {{.priority = 10, .name = "test-time", .description = "what time is it",
                                            .origin = "built-in", .enabled = true}}});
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
    EXPECT_EQ(status["llm"], "DeepSeek");
    EXPECT_EQ(status["name"], "computer");
    EXPECT_EQ(status["skills"], 1);
    const auto skills = r.Get("/api/skills");
    ASSERT_EQ(skills.size(), 1u);
    EXPECT_EQ(skills[0]["name"], "test-time");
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
