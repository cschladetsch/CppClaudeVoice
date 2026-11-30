#include "Ollama.hpp"

#include "ChatHistory.hpp"

#include "Http.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <format>

namespace hc {

using nlohmann::json;

OllamaClient::OllamaClient(OllamaOptions options) : options_(std::move(options)) {}

void OllamaClient::Reset() { history_ = json::array(); }

void OllamaClient::Remember(std::string_view userText, std::string_view reply) {
    if (userText.empty() || reply.empty()) return;
    history_.push_back({{"role", "user"}, {"content", userText}});
    history_.push_back({{"role", "assistant"}, {"content", reply}});
    TrimHistory(history_, options_.maxTurns);
}

json OllamaClient::BuildRequest() const {
    json messages = json::array();
    if (!options_.systemPrompt.empty()) {
        messages.push_back({{"role", "system"}, {"content", options_.systemPrompt}});
    }
    for (const auto& m : history_) messages.push_back(m);

    json body{
        {"model", options_.model},
        {"messages", std::move(messages)},
        {"stream", false},
        {"options", {{"num_ctx", options_.numCtx}}},
        {"keep_alive", "30m"},  // stay loaded between questions: reloading takes seconds
    };
    if (sendThink_) body["think"] = options_.think;
    return body;
}

std::string OllamaClient::StripThinking(std::string_view text) {
    std::string out{text};
    constexpr std::string_view kOpen = "<think>";
    constexpr std::string_view kClose = "</think>";
    for (;;) {
        const auto close = out.find(kClose);
        if (close == std::string::npos) break;
        // Some templates emit the opening tag in the prompt, so only the
        // closing tag reaches us: drop everything before it.
        const auto open = out.rfind(kOpen, close);
        const auto from = open == std::string::npos ? 0 : open;
        out.erase(from, close + kClose.size() - from);
    }
    if (const auto open = out.find(kOpen); open != std::string::npos) out.erase(open);  // unterminated
    const auto first = out.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = out.find_last_not_of(" \t\r\n");
    return out.substr(first, last - first + 1);
}

std::expected<ChatReply, std::string> OllamaClient::ParseResponse(const json& response) {
    if (!response.is_object() || !response.contains("message") || !response["message"].is_object()) {
        return std::unexpected("malformed Ollama response: no message");
    }
    ChatReply reply;
    reply.model = response.value("model", "");
    reply.stopReason = response.value("done_reason", "");
    reply.text = StripThinking(response["message"].value("content", ""));
    return reply;
}

bool OllamaClient::HasModel(const std::vector<std::string>& pulled, std::string_view wanted) {
    const std::string withTag = wanted.find(':') == std::string_view::npos ? std::format("{}:latest", wanted)
                                                                          : std::string{wanted};
    return std::ranges::any_of(pulled, [&](const std::string& name) { return name == wanted || name == withTag; });
}

std::expected<std::vector<std::string>, std::string> OllamaClient::ListModels() const {
    std::string body;
    auto status = HttpGet(
        options_.baseUrl + "/api/tags",
        [&body](std::span<const char> chunk) {
            body.append(chunk.data(), chunk.size());
            return true;
        },
        {});
    if (!status) {
        return std::unexpected(std::format("cannot reach Ollama at {} ({}). Is 'ollama serve' running?",
                                           options_.baseUrl, status.error()));
    }
    if (*status != 200) return std::unexpected(std::format("Ollama /api/tags returned HTTP {}", *status));
    auto parsed = json::parse(body, nullptr, false);
    if (parsed.is_discarded()) return std::unexpected("Ollama /api/tags returned invalid JSON");
    std::vector<std::string> names;
    for (const auto& m : parsed.value("models", json::array())) names.push_back(m.value("name", ""));
    return names;
}

std::expected<ChatReply, std::string> OllamaClient::Ask(std::string_view userText) {
    history_.push_back({{"role", "user"}, {"content", userText}});
    auto rollback = [this](std::string error) {
        history_.erase(history_.end() - 1);
        return std::unexpected(std::move(error));
    };
    const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
    const std::string url = options_.baseUrl + "/api/chat";

    auto response = HttpPost(url, headers, BuildRequest().dump(), options_.timeout);
    if (response && response->status == 400 && sendThink_ && response->body.find("think") != std::string::npos) {
        // Models without a reasoning mode reject the "think" field; drop it for good.
        spdlog::debug("{} does not support 'think'; retrying without it", options_.model);
        sendThink_ = false;
        response = HttpPost(url, headers, BuildRequest().dump(), options_.timeout);
    }
    if (!response) {
        return rollback(std::format("cannot reach Ollama at {} ({}). Is 'ollama serve' running?", options_.baseUrl,
                                    response.error()));
    }
    if (response->status != 200) {
        auto err = json::parse(response->body, nullptr, false);
        const std::string detail =
            !err.is_discarded() && err.contains("error") ? err.value("error", "") : response->body.substr(0, 300);
        return rollback(std::format("Ollama HTTP {}: {}", response->status, detail));
    }

    auto parsed = json::parse(response->body, nullptr, false);
    if (parsed.is_discarded()) return rollback("Ollama returned invalid JSON");
    auto reply = ParseResponse(parsed);
    if (!reply) return rollback(reply.error());

    // Store only the answer: earlier reasoning would just eat context.
    history_.push_back({{"role", "assistant"}, {"content", reply->text}});
    TrimHistory(history_, options_.maxTurns);
    if (reply->text.empty()) reply->text = "I don't have anything to add.";
    spdlog::debug("DeepSeek ({}, {}): {}", reply->model, reply->stopReason, reply->text);
    return reply;
}

std::expected<std::string, std::string> OllamaAskOnce(const OllamaOptions& options, std::string_view prompt,
                                                      const std::vector<std::string>& imagesBase64) {
    json messages = json::array();
    if (!options.systemPrompt.empty()) messages.push_back({{"role", "system"}, {"content", options.systemPrompt}});
    json user{{"role", "user"}, {"content", prompt}};
    if (!imagesBase64.empty()) user["images"] = imagesBase64;
    messages.push_back(std::move(user));
    json body{{"model", options.model},
              {"messages", std::move(messages)},
              {"stream", false},
              {"options", {{"num_ctx", options.numCtx}}},
              {"keep_alive", "30m"},
              {"think", false}};

    const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
    const std::string url = options.baseUrl + "/api/chat";
    auto response = HttpPost(url, headers, body.dump(), options.timeout);
    if (response && response->status == 400 && response->body.find("think") != std::string::npos) {
        body.erase("think");  // not a reasoning model
        response = HttpPost(url, headers, body.dump(), options.timeout);
    }
    if (!response) {
        return std::unexpected(std::format("cannot reach Ollama at {} ({})", options.baseUrl, response.error()));
    }
    if (response->status != 200) {
        auto err = json::parse(response->body, nullptr, false);
        const std::string detail =
            !err.is_discarded() && err.contains("error") ? err.value("error", "") : response->body.substr(0, 300);
        return std::unexpected(std::format("Ollama HTTP {}: {}", response->status, detail));
    }
    auto parsed = json::parse(response->body, nullptr, false);
    if (parsed.is_discarded()) return std::unexpected("Ollama returned invalid JSON");
    auto reply = OllamaClient::ParseResponse(parsed);
    if (!reply) return std::unexpected(reply.error());
    return reply->text;
}

}  // namespace hc
