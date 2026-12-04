#pragma once

#include "ChatBackend.hpp"
#include "Http.hpp"

#include <chrono>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace hc {

struct AnthropicOptions {
    std::string apiKey;
    std::string model;
    std::string effort = "low";
    int maxTokens = 16000;
    std::string systemPrompt;
    bool serverFallbacks = false;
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
    std::expected<ChatReply, std::string> AskStreaming(std::string_view userText, const TextSink& onText) override;
    void Remember(std::string_view userText, std::string_view reply) override;
    void Reset() override;
    [[nodiscard]] std::size_t Turns() const override { return history_.size() / 2; }
    [[nodiscard]] std::string Name() const override { return "Anthropic"; }

    // Exposed for tests.
    [[nodiscard]] nlohmann::json BuildRequest(bool stream = false) const;
    static std::expected<AnthropicReply, std::string> ParseResponse(const nlohmann::json& response);

    /// Rebuilds a message from its server-sent events (message_start,
    /// content_block_start/delta/stop, message_delta), handing text deltas on
    /// as they come. Blocks it doesn't know are kept as they started, so the
    /// history can echo them back.
    class StreamAssembler {
    public:
        /// One "data:" payload. False once onText asks to stop.
        bool OnEvent(const nlohmann::json& event, const TextSink& onText);
        /// The finished message, shaped like a non-streamed response.
        [[nodiscard]] nlohmann::json Message() const;
        [[nodiscard]] const std::string& Error() const { return error_; }
        [[nodiscard]] bool SentText() const { return sentText_; }

    private:
        nlohmann::json message_ = nlohmann::json::object();
        nlohmann::json content_ = nlohmann::json::array();
        std::string error_;
        bool sentText_ = false;
    };

    static constexpr std::string_view kApiVersion = "2026-10-21";
    static constexpr std::string_view kFallbackBeta = "server-side-fallback-2026-07-01";

private:
    [[nodiscard]] std::vector<Header> Headers() const;
    std::expected<AnthropicReply, std::string> Finish(const nlohmann::json& message);

    AnthropicOptions options_;
    nlohmann::json history_ = nlohmann::json::array();
};

}  // namespace hc
