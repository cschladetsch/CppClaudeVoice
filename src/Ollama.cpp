#include "Ollama.hpp"

#include "ChatHistory.hpp"

#include "Http.hpp"
#include "StreamText.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <array>
#include <format>

namespace hc {

using nlohmann::json;

OllamaClient::OllamaClient(OllamaOptions options) : options_(std::move(options)) {
    SetModel(options_.model);
    SetSystemPrompt(options_.systemPrompt);
}

std::string OllamaClient::Name() const {
    std::string m = Model();
    std::string lower = m;
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.empty() || lower.find("deepseek") != std::string::npos) return "DeepSeek";
    if (auto slash = m.rfind('/'); slash != std::string::npos) m.erase(0, slash + 1);
    if (auto colon = m.find(':'); colon != std::string::npos) m.erase(colon);
    return m;
}

void OllamaClient::ModelChanged() { sendThink_ = true; }  // ask again whether the new model thinks

void OllamaClient::Reset() { history_ = json::array(); }

void OllamaClient::Remember(std::string_view userText, std::string_view reply) {
    if (userText.empty() || reply.empty()) return;
    history_.push_back({{"role", "user"}, {"content", userText}});
    history_.push_back({{"role", "assistant"}, {"content", reply}});
    TrimHistory(history_, options_.maxTurns);
}

json OllamaClient::BuildRequest(bool stream) const {
    json messages = json::array();
    if (const std::string system = WithMemory(SystemPrompt()); !system.empty()) {
        messages.push_back({{"role", "system"}, {"content", system}});
    }
    for (const auto& m : history_) messages.push_back(m);

    json body{
        {"model", Model()},
        {"messages", std::move(messages)},
        {"stream", stream},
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

bool OllamaClient::DropThinkIfRejected(int status, std::string_view body) {
    if (status != 400 || !sendThink_ || body.find("think") == std::string_view::npos) return false;
    // Models without a reasoning mode reject the "think" field; drop it for good.
    spdlog::debug("{} does not support 'think'; retrying without it", Model());
    sendThink_ = false;
    return true;
}

std::string OllamaClient::Unreachable(std::string_view error) const {
    return std::format("cannot reach Ollama at {} ({}). Is 'ollama serve' running?", options_.baseUrl, error);
}

std::string OllamaClient::HttpError(int status, std::string_view body) {
    auto err = json::parse(body, nullptr, false);
    const std::string detail =
        !err.is_discarded() && err.contains("error") ? err.value("error", "") : std::string{body.substr(0, 300)};
    return std::format("Ollama HTTP {}: {}", status, detail);
}

std::expected<ChatReply, std::string> OllamaClient::Finish(ChatReply reply) {
    // Store only the answer: earlier reasoning would just eat context.
    history_.push_back({{"role", "assistant"}, {"content", reply.text}});
    TrimHistory(history_, options_.maxTurns);
    if (reply.text.empty()) reply.text = "I don't have anything to add.";
    spdlog::debug("DeepSeek ({}, {}): {}", reply.model, reply.stopReason, reply.text);
    return reply;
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
    if (response && DropThinkIfRejected(response->status, response->body)) {
        response = HttpPost(url, headers, BuildRequest().dump(), options_.timeout);
    }
    if (!response) return rollback(Unreachable(response.error()));
    if (response->status != 200) return rollback(HttpError(response->status, response->body));

    auto parsed = json::parse(response->body, nullptr, false);
    if (parsed.is_discarded()) return rollback("Ollama returned invalid JSON");
    auto reply = ParseResponse(parsed);
    if (!reply) return rollback(reply.error());
    return Finish(std::move(*reply));
}

OllamaClient::StreamPiece OllamaClient::ParseStreamLine(std::string_view line) {
    StreamPiece piece;
    auto parsed = json::parse(line, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        piece.error = "Ollama sent a line that isn't JSON";
        return piece;
    }
    if (parsed.contains("error")) {
        piece.error = parsed["error"].is_string() ? parsed["error"].get<std::string>() : parsed["error"].dump();
        return piece;
    }
    if (parsed.contains("message") && parsed["message"].is_object()) {
        piece.text = parsed["message"].value("content", "");
    }
    piece.done = parsed.value("done", false);
    piece.model = parsed.value("model", "");
    piece.doneReason = parsed.value("done_reason", "");
    return piece;
}

std::expected<ChatReply, std::string> OllamaClient::AskStreaming(std::string_view userText, const TextSink& onText) {
    history_.push_back({{"role", "user"}, {"content", userText}});
    auto rollback = [this](std::string error) {
        history_.erase(history_.end() - 1);
        return std::unexpected(std::move(error));
    };
    const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
    const std::string url = options_.baseUrl + "/api/chat";

    ChatReply reply;
    std::string raw;  // everything received, <think> included, for the history
    std::string streamError;
    bool stopped = false;
    auto post = [&] {
        LineSplitter lines;
        ThinkFilter visible;
        raw.clear();
        auto deliver = [&](std::string_view line) {
            if (line.empty()) return true;
            auto piece = ParseStreamLine(line);
            if (!piece.error.empty()) {
                streamError = piece.error;
                return false;
            }
            raw += piece.text;
            if (piece.done) {
                reply.model = piece.model;
                reply.stopReason = piece.doneReason;
            }
            if (auto shown = visible.Feed(piece.text); !shown.empty() && onText && !onText(shown)) {
                stopped = true;
                return false;
            }
            return true;
        };
        auto response = HttpPostStream(
            url, headers, BuildRequest(true).dump(),
            [&](std::span<const char> chunk) { return lines.Feed(chunk, deliver); }, options_.timeout);
        if (response && response->status == 200 && streamError.empty() && !stopped) {
            const std::string last = lines.Rest();
            deliver(last);
            if (auto tail = visible.Finish(); !tail.empty() && onText) onText(tail);
        }
        return response;
    };

    auto response = post();
    if (response && DropThinkIfRejected(response->status, response->body)) response = post();
    if (!response) return rollback(Unreachable(response.error()));
    if (response->status != 200) return rollback(HttpError(response->status, response->body));
    if (!streamError.empty()) return rollback(std::format("Ollama: {}", streamError));
    if (stopped) reply.stopReason = "interrupted";
    reply.text = StripThinking(raw);
    return Finish(std::move(reply));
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

std::expected<OllamaToolReply, std::string> ParseToolReply(const json& response) {
    if (!response.is_object() || !response.contains("message") || !response["message"].is_object()) {
        return std::unexpected("malformed Ollama response: no message");
    }
    const json& message = response["message"];
    OllamaToolReply out;
    out.text = OllamaClient::StripThinking(message.value("content", ""));
    for (const auto& call : message.value("tool_calls", json::array())) {
        if (!call.contains("function") || !call["function"].is_object()) continue;
        const json& fn = call["function"];
        json args = fn.value("arguments", json::object());
        if (args.is_string()) {  // some servers send the arguments as JSON text
            auto parsed = json::parse(args.get<std::string>(), nullptr, false);
            args = parsed.is_discarded() ? json::object() : parsed;
        }
        out.calls.push_back({.name = fn.value("name", ""), .arguments = std::move(args)});
    }
    return out;
}

std::expected<OllamaToolReply, std::string> OllamaAskWithTools(const OllamaOptions& options, std::string_view prompt,
                                                               const json& tools) {
    json messages = json::array();
    if (!options.systemPrompt.empty()) messages.push_back({{"role", "system"}, {"content", options.systemPrompt}});
    messages.push_back({{"role", "user"}, {"content", prompt}});
    json body{{"model", options.model},
              {"messages", std::move(messages)},
              {"tools", tools},
              {"stream", false},
              {"options", {{"num_ctx", options.numCtx}, {"temperature", 0}}},
              {"keep_alive", "30m"},
              {"think", false}};
    const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
    const std::string url = options.baseUrl + "/api/chat";
    auto response = HttpPost(url, headers, body.dump(), options.timeout);
    if (response && response->status == 400 && response->body.find("think") != std::string::npos &&
        response->body.find("tools") == std::string::npos) {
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
    return ParseToolReply(parsed);
}

}  // namespace hc
