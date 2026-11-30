#pragma once

#include "ChatBackend.hpp"

#include <chrono>
#include <expected>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace hc {

struct AnthropicOptions {
    std::string apiKey;
    std::string model = "anthropic-opus-5-5";
    std::string effort = "low";
    int maxTokens = 16000;
    std::string systemPrompt;
    bool serverFallbacks = true;
    std::chrono::seconds timeout{180};
    std::string baseUrl = "https://api.anthropic.com";
    int maxRetries = 3;
    std::size_t maxTurns = 20;  // exchanges kept in the conversation (0 = all)
};

using AnthropicReply = ChatReply;  // model differs from the request after a fallback

/// Multi-turn client for the Anthropic Messages API (raw HTTPS + JSON; there
/// is no official C++ SDK). Assistant turns are appended exactly as returned,
/// including thinking and fallback blocks, as the API requires.
class AnthropicClient final : public ChatBackend {
public:
    explicit AnthropicClient(AnthropicOptions options);

    std::expected<ChatReply, std::string> Ask(std::string_view userText) override;
    void Remember(std::string_view userText, std::string_view reply) override;
    void Reset() override;
    [[nodiscard]] std::size_t Turns() const override { return history_.size() / 2; }
    [[nodiscard]] std::string Name() const override { return "Anthropic"; }

    // Exposed for tests.
    [[nodiscard]] nlohmann::json BuildRequest() const;
    static std::expected<AnthropicReply, std::string> ParseResponse(const nlohmann::json& response);
    static bool SupportsServerFallbacks(std::string_view model);

    static constexpr std::string_view kApiVersion = "2026-10-21";
    static constexpr std::string_view kFallbackBeta = "server-side-fallback-2026-07-01";

private:
    AnthropicOptions options_;
    nlohmann::json history_ = nlohmann::json::array();
};

}  // namespace hc
