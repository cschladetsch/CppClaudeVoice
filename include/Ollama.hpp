#pragma once

#include "ChatBackend.hpp"

#include <chrono>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace hc {

struct OllamaOptions {
    std::string baseUrl = "http://127.0.0.1:11434";
    std::string model = "deepseek-r1:8b";
    std::string systemPrompt;
    int numCtx = 8192;
    /// Ask Ollama not to produce a reasoning trace: a voice reply should
    /// start quickly, and deepseek-r1 otherwise thinks for a long time.
    bool think = false;
    std::size_t maxTurns = 20;  // exchanges kept in the conversation (0 = all)
    std::chrono::seconds timeout{300};  // first request also loads the model
};

/// One question with no history, optionally about images (base64 PNG/JPEG,
/// for vision models such as qwen2.5vl or llava). Returns the answer text.
std::expected<std::string, std::string> OllamaAskOnce(const OllamaOptions& options, std::string_view prompt,
                                                      const std::vector<std::string>& imagesBase64 = {});

/// Local DeepSeek (or any Ollama model) over Ollama's /api/chat, the same
/// server CppLocalLlmCodeAssist uses. Keeps the conversation client-side.
class OllamaClient final : public ChatBackend {
public:
    explicit OllamaClient(OllamaOptions options);

    std::expected<ChatReply, std::string> Ask(std::string_view userText) override;
    void Remember(std::string_view userText, std::string_view reply) override;
    void Reset() override;
    [[nodiscard]] std::size_t Turns() const override { return history_.size() / 2; }
    [[nodiscard]] std::string Name() const override { return "DeepSeek"; }

    /// Names of the models Ollama has pulled (GET /api/tags).
    std::expected<std::vector<std::string>, std::string> ListModels() const;

    // Exposed for tests.
    [[nodiscard]] nlohmann::json BuildRequest() const;
    static std::expected<ChatReply, std::string> ParseResponse(const nlohmann::json& response);
    /// Removes <think>...</think> reasoning that some model templates inline.
    static std::string StripThinking(std::string_view text);
    /// "deepseek-r1" matches "deepseek-r1:latest", as Ollama itself does.
    static bool HasModel(const std::vector<std::string>& pulled, std::string_view wanted);

private:
    OllamaOptions options_;
    bool sendThink_ = true;  // cleared if the model rejects the "think" field
    nlohmann::json history_ = nlohmann::json::array();
};

}  // namespace hc
