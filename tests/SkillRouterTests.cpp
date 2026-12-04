// Letting a local model with tool calling pick the skills.
#include "Assistant.hpp"
#include "Ollama.hpp"
#include "SkillRouter.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

std::vector<hc::SkillTool> Tools() {
    return {{.name = "volume", .description = "\"turn it up\", \"set the volume to 30\""},
            {.name = "media", .description = "\"pause\", \"next song\""}};
}

}  // namespace

TEST(SkillRouter, ToolsJsonShape) {
    const json t = hc::SkillRouter::ToolsJson(Tools());
    ASSERT_EQ(t.size(), 2u);
    EXPECT_EQ(t[0]["type"], "function");
    EXPECT_EQ(t[0]["function"]["name"], "volume");
    EXPECT_EQ(t[0]["function"]["parameters"]["required"][0], "request");
    EXPECT_EQ(hc::SkillRouter::ToolName("home assistant!"), "home_assistant_");
}

TEST(SkillRouter, ReturnsTheCallsInOrderAndDropsUnknownSkills) {
    std::string sentTools;
    hc::SkillRouter router{[&](std::string_view, std::string_view heard, const json& tools) {
                               sentTools = tools.dump();
                               EXPECT_EQ(heard, "a touch louder then pause it");
                               return std::expected<hc::SkillRouter::Reply, std::string>{hc::SkillRouter::Reply{
                                   .text = "",
                                   .calls = {{.skill = "volume", .request = "turn it up"},
                                             {.skill = "nonsense", .request = "x"},
                                             {.skill = "media", .request = ""}}}};
                           },
                           Tools()};
    auto calls = router.Route("a touch louder then pause it");
    ASSERT_TRUE(calls);
    ASSERT_EQ(calls->size(), 2u);
    EXPECT_EQ((*calls)[0].skill, "volume");
    EXPECT_EQ((*calls)[0].request, "turn it up");
    EXPECT_EQ((*calls)[1].skill, "media");
    EXPECT_EQ((*calls)[1].request, "a touch louder then pause it");  // no words given: what was heard
    EXPECT_NE(sentTools.find("\"media\""), std::string::npos);
}

TEST(SkillRouter, ModelsWithoutToolsTurnItOff) {
    int asked = 0;
    hc::SkillRouter router{[&](std::string_view, std::string_view, const json&) {
                               ++asked;
                               return std::expected<hc::SkillRouter::Reply, std::string>{
                                   std::unexpect, "Ollama HTTP 400: registry.ollama.ai/library/deepseek-r1:8b does not support tools"};
                           },
                           Tools()};
    EXPECT_EQ(router.Route("louder"), std::nullopt);
    EXPECT_TRUE(router.Disabled());
    EXPECT_EQ(router.Route("louder"), std::nullopt);
    EXPECT_EQ(asked, 1);
}

TEST(SkillRouter, GivesUpAfterRepeatedFailures) {
    hc::SkillRouter router{[](std::string_view, std::string_view, const json&) {
                               return std::expected<hc::SkillRouter::Reply, std::string>{std::unexpect, "connection refused"};
                           },
                           Tools()};
    for (int i = 0; i < 3; ++i) EXPECT_EQ(router.Route("x"), std::nullopt);
    EXPECT_TRUE(router.Disabled());
}

TEST(SkillRouter, ParsesOllamaToolCalls) {
    const json resp = json::parse(R"({"message":{"role":"assistant","content":"",
        "tool_calls":[{"function":{"name":"volume","arguments":{"request":"turn it up"}}},
                      {"function":{"name":"media","arguments":"{\"request\":\"pause\"}"}}]}})");
    auto r = hc::ParseToolReply(resp);
    ASSERT_TRUE(r);
    ASSERT_EQ(r->calls.size(), 2u);
    EXPECT_EQ(r->calls[0].arguments["request"], "turn it up");
    EXPECT_EQ(r->calls[1].arguments["request"], "pause");
    EXPECT_FALSE(hc::ParseToolReply(json::object()));
}

namespace {

class Echo final : public hc::ISkill {
public:
    Echo(std::string name, std::string word, std::string reply)
        : name_(std::move(name)), word_(std::move(word)), reply_(std::move(reply)) {}
    std::string_view Name() const override { return name_; }
    std::optional<std::string> Handle(std::string_view request) override {
        if (request.find(word_) == std::string_view::npos) return std::nullopt;
        return reply_;
    }

private:
    std::string name_, word_, reply_;
};

class NoLlm final : public hc::ChatBackend {
public:
    std::expected<hc::ChatReply, std::string> Ask(std::string_view text) override {
        asked.emplace_back(text);
        return hc::ChatReply{.text = "An answer.", .stopReason = "end", .model = "fake"};
    }
    void Remember(std::string_view, std::string_view) override {}
    void Reset() override {}
    [[nodiscard]] std::size_t Turns() const override { return 0; }
    [[nodiscard]] std::string Name() const override { return "Fake"; }
    std::vector<std::string> asked;
};

struct Rig {
    hc::Config config;
    NoLlm llm;
    hc::SkillSet skills;
    hc::SilentSpeech speech;
    hc::Assistant assistant{config, llm, skills, speech, std::nullopt};
    int refined = 0;
    Rig() {
        skills.Add(std::make_unique<Echo>("volume", "turn it up", "Louder."), 10);
        skills.Add(std::make_unique<Echo>("media", "pause", "Paused."), 20);
        assistant.SetRefiner([this](std::string_view) -> std::optional<std::string> {
            ++refined;
            return std::nullopt;
        });
    }
};

}  // namespace

TEST(SkillRouting, SeveralSkillsFromOneRequest) {
    Rig rig;
    rig.assistant.SetRouter([](std::string_view) -> std::optional<std::vector<hc::SkillCall>> {
        return std::vector<hc::SkillCall>{{.skill = "volume", .request = "turn it up"}, {.skill = "media", .request = "pause"}};
    });
    auto r = rig.assistant.Respond("a smidge louder and then hold the music");
    EXPECT_EQ(r.kind, hc::Assistant::Response::Kind::Skill);
    EXPECT_EQ(r.text, "Louder. Paused.");
    EXPECT_EQ(r.understoodAs, "turn it up; pause");
    EXPECT_EQ(rig.refined, 0);
    EXPECT_TRUE(rig.llm.asked.empty());
}

TEST(SkillRouting, NoCallsMeansAQuestionForTheLlm) {
    Rig rig;
    rig.assistant.SetRouter([](std::string_view) { return std::optional<std::vector<hc::SkillCall>>{std::vector<hc::SkillCall>{}}; });
    auto r = rig.assistant.Respond("why is the sky blue");
    EXPECT_EQ(r.kind, hc::Assistant::Response::Kind::Llm);
    EXPECT_EQ(rig.llm.asked, std::vector<std::string>{"why is the sky blue"});
    EXPECT_EQ(rig.refined, 1);  // the input model still sees it before the chat model
}

TEST(SkillRouting, UnavailableFallsBackToTheRefiner) {
    Rig rig;
    rig.assistant.SetRouter([](std::string_view) { return std::optional<std::vector<hc::SkillCall>>{}; });
    auto r = rig.assistant.Respond("why is the sky blue");
    EXPECT_EQ(r.kind, hc::Assistant::Response::Kind::Llm);
    EXPECT_EQ(rig.refined, 1);
}

TEST(SkillRouting, ExactCommandsSkipTheModel) {
    Rig rig;
    int routed = 0;
    rig.assistant.SetRouter([&](std::string_view) {
        ++routed;
        return std::optional<std::vector<hc::SkillCall>>{};
    });
    EXPECT_EQ(rig.assistant.Respond("pause").text, "Paused.");
    EXPECT_EQ(routed, 0);
}

TEST(SkillRouting, SkillSetTools) {
    hc::SkillSet set;
    set.Add(std::make_unique<Echo>("volume", "up", "x"), 10, "\"turn it up\"");
    const auto tools = set.Tools();
    ASSERT_EQ(tools.size(), 1u);
    EXPECT_EQ(tools[0].description, "\"turn it up\"");
    EXPECT_EQ(set.HandleWith("volume", "up"), "x");
    EXPECT_EQ(set.HandleWith("nope", "up"), std::nullopt);
}
