#include "Anthropic.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {
hc::AnthropicOptions Options(std::string model = "anthropic-opus-5-5") {
    return {.apiKey = "k", .model = std::move(model), .effort = "low", .maxTokens = 1000, .systemPrompt = "be brief"};
}
}  // namespace

TEST(AnthropicRequest, Shape) {
    hc::AnthropicClient client{Options()};
    const json req = client.BuildRequest();
    EXPECT_EQ(req["model"], "anthropic-opus-5-5");
    EXPECT_EQ(req["max_tokens"], 1000);
    EXPECT_EQ(req["system"], "be brief");
    EXPECT_EQ(req["output_config"]["effort"], "low");
    EXPECT_EQ(req["fallbacks"], "default");
    EXPECT_FALSE(req.contains("thinking"));     // adaptive by default; disabled is a 400 on Opus 5.5
    EXPECT_FALSE(req.contains("temperature"));  // rejected on API version 2026-10-21
    ASSERT_TRUE(req["messages"].is_array());
    EXPECT_TRUE(req["messages"].empty());
}

TEST(AnthropicRequest, OmitsSystemWhenEmpty) {
    auto o = Options();
    o.systemPrompt.clear();
    EXPECT_FALSE(hc::AnthropicClient{o}.BuildRequest().contains("system"));
}

TEST(AnthropicRequest, FallbacksOnlyWhereSupported) {
    EXPECT_FALSE(hc::AnthropicClient{Options("anthropic-haiku-5-5")}.BuildRequest().contains("fallbacks"));
    auto o = Options();
    o.serverFallbacks = false;
    EXPECT_FALSE(hc::AnthropicClient{o}.BuildRequest().contains("fallbacks"));
    EXPECT_TRUE(hc::AnthropicClient::SupportsServerFallbacks("anthropic-sonnet-5-5"));
    EXPECT_FALSE(hc::AnthropicClient::SupportsServerFallbacks("anthropic-opus-4-8"));
}

TEST(AnthropicResponse, JoinsTextBlocksSkippingThinking) {
    const json resp = json::parse(R"({
        "model": "anthropic-opus-5-5", "stop_reason": "end_turn",
        "content": [
            {"type": "thinking", "thinking": "", "signature": "abc"},
            {"type": "text", "text": "Paris."},
            {"type": "text", "text": "It's lovely."}
        ]})");
    auto reply = hc::AnthropicClient::ParseResponse(resp);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->text, "Paris. It's lovely.");
    EXPECT_EQ(reply->stopReason, "end_turn");
    EXPECT_EQ(reply->model, "anthropic-opus-5-5");
}

TEST(AnthropicResponse, IgnoresFallbackBlocks) {
    const json resp = json::parse(R"({
        "model": "anthropic-opus-4-8", "stop_reason": "end_turn",
        "content": [
            {"type": "fallback", "from": {"model": "anthropic-opus-5-5"}, "to": {"model": "anthropic-opus-4-8"}},
            {"type": "text", "text": "Answer."}
        ]})");
    auto reply = hc::AnthropicClient::ParseResponse(resp);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->text, "Answer.");
    EXPECT_EQ(reply->model, "anthropic-opus-4-8");
}

TEST(AnthropicResponse, RejectsMalformed) {
    EXPECT_FALSE(hc::AnthropicClient::ParseResponse(json::object()));
    EXPECT_FALSE(hc::AnthropicClient::ParseResponse(json::array()));
}

TEST(AnthropicClient, FailedRequestLeavesHistoryUntouched) {
    auto o = Options();
    o.baseUrl = "http://127.0.0.1:1";  // nothing listens on port 1
    o.maxRetries = 0;
    o.timeout = std::chrono::seconds{5};
    hc::AnthropicClient client{o};
    auto reply = client.Ask("hello");
    EXPECT_FALSE(reply);
    EXPECT_EQ(client.Turns(), 0u);
    EXPECT_TRUE(client.BuildRequest()["messages"].empty());
}
