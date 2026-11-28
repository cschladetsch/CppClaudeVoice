#include "Ollama.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {
hc::OllamaOptions Options() {
    return {.baseUrl = "http://127.0.0.1:11434", .model = "deepseek-r1:8b", .systemPrompt = "be brief", .numCtx = 4096};
}
}  // namespace

TEST(OllamaRequest, Shape) {
    const json req = hc::OllamaClient{Options()}.BuildRequest();
    EXPECT_EQ(req["model"], "deepseek-r1:8b");
    EXPECT_EQ(req["stream"], false);
    EXPECT_EQ(req["think"], false);
    EXPECT_EQ(req["options"]["num_ctx"], 4096);
    ASSERT_EQ(req["messages"].size(), 1u);
    EXPECT_EQ(req["messages"][0]["role"], "system");
    EXPECT_EQ(req["messages"][0]["content"], "be brief");
}

TEST(OllamaRequest, NoSystemMessageWhenPromptEmpty) {
    auto o = Options();
    o.systemPrompt.clear();
    EXPECT_TRUE(hc::OllamaClient{o}.BuildRequest()["messages"].empty());
}

TEST(OllamaRequest, ThinkCanBeEnabled) {
    auto o = Options();
    o.think = true;
    EXPECT_EQ(hc::OllamaClient{o}.BuildRequest()["think"], true);
}

TEST(OllamaResponse, ParsesChatReply) {
    const json resp = json::parse(R"({
        "model": "deepseek-r1:8b", "done": true, "done_reason": "stop",
        "message": {"role": "assistant", "content": "Paris.", "thinking": "The user asks..."}})");
    auto reply = hc::OllamaClient::ParseResponse(resp);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->text, "Paris.");
    EXPECT_EQ(reply->stopReason, "stop");
    EXPECT_EQ(reply->model, "deepseek-r1:8b");
}

TEST(OllamaResponse, StripsInlineThinkTags) {
    const json resp = json::parse(R"({"message": {"content": "<think>\nhmm, France...\n</think>\n\nParis."}})");
    auto reply = hc::OllamaClient::ParseResponse(resp);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->text, "Paris.");
}

TEST(OllamaResponse, RejectsMalformed) {
    EXPECT_FALSE(hc::OllamaClient::ParseResponse(json::object()));
    EXPECT_FALSE(hc::OllamaClient::ParseResponse(json::parse(R"({"message": "x"})")));
}

TEST(StripThinking, Variants) {
    using hc::OllamaClient;
    EXPECT_EQ(OllamaClient::StripThinking("plain answer"), "plain answer");
    EXPECT_EQ(OllamaClient::StripThinking("<think>a</think>b<think>c</think> d "), "b d");
    EXPECT_EQ(OllamaClient::StripThinking("reasoning only closed</think>Answer"), "Answer");
    EXPECT_EQ(OllamaClient::StripThinking("Answer<think>never closed"), "Answer");
    EXPECT_EQ(OllamaClient::StripThinking("<think></think>"), "");
}

TEST(OllamaModels, MatchesLatestTag) {
    const std::vector<std::string> pulled{"deepseek-r1:latest", "qwen2.5-coder:7b"};
    EXPECT_TRUE(hc::OllamaClient::HasModel(pulled, "deepseek-r1"));
    EXPECT_TRUE(hc::OllamaClient::HasModel(pulled, "qwen2.5-coder:7b"));
    EXPECT_FALSE(hc::OllamaClient::HasModel(pulled, "deepseek-r1:8b"));
    EXPECT_FALSE(hc::OllamaClient::HasModel({}, "deepseek-r1"));
}

TEST(OllamaClient, UnreachableServerLeavesHistoryUntouched) {
    auto o = Options();
    o.baseUrl = "http://127.0.0.1:1";
    o.timeout = std::chrono::seconds{5};
    hc::OllamaClient client{o};
    auto reply = client.Ask("hello");
    ASSERT_FALSE(reply);
    EXPECT_NE(reply.error().find("ollama serve"), std::string::npos);
    EXPECT_EQ(client.Turns(), 0u);
    EXPECT_FALSE(client.ListModels());
}

TEST(OllamaClient, IsAChatBackend) {
    hc::OllamaClient client{Options()};
    hc::ChatBackend& backend = client;
    EXPECT_EQ(backend.Name(), "DeepSeek");
}
