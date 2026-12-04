#pragma once

#include "ChatBackend.hpp"

#include <atomic>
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

/// A model's reply that may call tools instead of (or as well as) talking.
struct OllamaToolReply {
    struct Call {
        std::string name;
        nlohmann::json arguments;  // an object (Ollama parses the JSON for us)
    };
    std::string text;
    std::vector<Call> calls;
};
/// One question with no history, offering tools (Ollama's /api/chat "tools").
/// Models without tool calling fail with Ollama's "does not support tools".
std::expected<OllamaToolReply, std::string> OllamaAskWithTools(const OllamaOptions& options, std::string_view prompt,
                                                               const nlohmann::json& tools);
/// The tool calls and text in an /api/chat response. Exposed for tests.
std::expected<OllamaToolReply, std::string> ParseToolReply(const nlohmann::json& response);

/// Local DeepSeek (or any Ollama model) over Ollama's /api/chat, the same
/// server CppLocalLlmCodeAssist uses. Keeps the conversation client-side.
class OllamaClient final : public ChatBackend {
public:
    explicit OllamaClient(OllamaOptions options);

    std::expected<ChatReply, std::string> Ask(std::string_view userText) override;
    std::expected<ChatReply, std::string> AskStreaming(std::string_view userText, const TextSink& onText) override;
    void Remember(std::string_view userText, std::string_view reply) override;
    void Reset() override;
    [[nodiscard]] std::size_t Turns() const override { return history_.size() / 2; }
    /// "DeepSeek" for deepseek models, else the model's own name ("dolphin3").
    [[nodiscard]] std::string Name() const override;

    /// Names of the models Ollama has pulled (GET /api/tags).
    std::expected<std::vector<std::string>, std::string> ListModels() const;

    // Exposed for tests.
    [[nodiscard]] nlohmann::json BuildRequest(bool stream = false) const;
    static std::expected<ChatReply, std::string> ParseResponse(const nlohmann::json& response);
    /// One NDJSON line of a streamed /api/chat answer.
    struct StreamPiece {
        std::string text;  // the next few words (may hold <think> markup)
        bool done = false;
        std::string model;
        std::string doneReason;
        std::string error;
    };
    static StreamPiece ParseStreamLine(std::string_view line);
    /// Removes <think>...</think> reasoning that some model templates inline.
    static std::string StripThinking(std::string_view text);
    /// "deepseek-r1" matches "deepseek-r1:latest", as Ollama itself does.
    static bool HasModel(const std::vector<std::string>& pulled, std::string_view wanted);

protected:
    void ModelChanged() override;

private:
    /// The 400 "does not support thinking" retry, shared by Ask and AskStreaming.
    bool DropThinkIfRejected(int status, std::string_view body);
    std::expected<ChatReply, std::string> Finish(ChatReply reply);
    std::string Unreachable(std::string_view error) const;
    static std::string HttpError(int status, std::string_view body);

    OllamaOptions options_;
    std::atomic<bool> sendThink_ = true;  // cleared if the model rejects the "think" field
    nlohmann::json history_ = nlohmann::json::array();
};

}  // namespace hc
