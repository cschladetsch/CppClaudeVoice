#include "Anthropic.hpp"

#include "ChatHistory.hpp"

#include "Http.hpp"
#include "StreamText.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <format>
#include <thread>
#include <vector>

namespace hc {

using nlohmann::json;

AnthropicClient::AnthropicClient(AnthropicOptions options) : options_(std::move(options)) {
    SetModel(options_.model);
    SetSystemPrompt(options_.systemPrompt);
}

void AnthropicClient::Reset() { history_ = json::array(); }

void AnthropicClient::Remember(std::string_view userText, std::string_view reply) {
    if (userText.empty() || reply.empty()) return;
    history_.push_back({{"role", "user"}, {"content", userText}});
    history_.push_back({{"role", "assistant"}, {"content", reply}});
    TrimHistory(history_, options_.maxTurns);
}

json AnthropicClient::BuildRequest(bool stream) const {
    json body{
        {"model", Model()},
        {"max_tokens", options_.maxTokens},
        {"messages", history_},
        {"output_config", {{"effort", options_.effort}}},
    };
    if (const std::string system = WithMemory(SystemPrompt()); !system.empty()) body["system"] = system;
    if (stream) body["stream"] = true;
    if (options_.serverFallbacks) body["fallbacks"] = "default";  // only models that support it accept this
    return body;
}

std::expected<AnthropicReply, std::string> AnthropicClient::ParseResponse(const json& response) {
    if (!response.is_object() || !response.contains("content")) {
        return std::unexpected("malformed response: no content");
    }
    AnthropicReply reply;
    reply.stopReason = response.value("stop_reason", "");
    reply.model = response.value("model", "");
    for (const auto& block : response["content"]) {
        if (block.value("type", "") == "text") {
            if (!reply.text.empty()) reply.text += ' ';
            reply.text += block.value("text", "");
        }
    }
    return reply;
}

namespace {

bool Retryable(int status) { return status == 408 || status == 409 || status == 429 || status >= 500; }

std::string DescribeError(int status, std::string_view body) {
    auto parsed = json::parse(body, nullptr, false);
    if (!parsed.is_discarded() && parsed.contains("error")) {
        return std::format("Anthropic API error {} ({}): {}", status, parsed["error"].value("type", "?"),
                           parsed["error"].value("message", ""));
    }
    return std::format("Anthropic API HTTP {}: {}", status, body.substr(0, 300));
}

}  // namespace

std::vector<Header> AnthropicClient::Headers() const {
    std::vector<Header> headers{
        {"x-api-key", options_.apiKey},
        {"anthropic-version", std::string{kApiVersion}},
        {"content-type", "application/json"},
    };
    if (options_.serverFallbacks) headers.push_back({"anthropic-beta", std::string{kFallbackBeta}});
    return headers;
}

std::expected<AnthropicReply, std::string> AnthropicClient::Finish(const json& message) {
    auto reply = ParseResponse(message);
    if (!reply) {
        history_.erase(history_.end() - 1);
        return std::unexpected(reply.error());
    }
    if (reply->stopReason == "refusal") {
        // Declined even after fallbacks: drop the exchange so the next turn starts clean.
        history_.erase(history_.end() - 1);
        reply->text = "Sorry, I can't help with that one.";
        return reply;
    }
    // Echo the content back verbatim: thinking and fallback blocks must be preserved.
    history_.push_back({{"role", "assistant"}, {"content", message["content"]}});
    TrimHistory(history_, options_.maxTurns);
    if (reply->text.empty()) reply->text = "I don't have anything to add.";
    spdlog::debug("Anthropic ({}, stop={}): {}", reply->model, reply->stopReason, reply->text);
    return reply;
}

std::expected<AnthropicReply, std::string> AnthropicClient::Ask(std::string_view userText) {
    history_.push_back({{"role", "user"}, {"content", userText}});
    auto rollback = [this](std::string error) {
        history_.erase(history_.end() - 1);
        return std::unexpected(std::move(error));
    };

    const std::string body = BuildRequest().dump();
    const auto headers = Headers();
    std::expected<HttpResponse, std::string> response;
    for (int attempt = 0;; ++attempt) {
        response = HttpPost(options_.baseUrl + "/v1/messages", headers, body, options_.timeout);
        const bool transient = !response || Retryable(response->status);
        if (!transient || attempt >= options_.maxRetries) break;
        const auto delay = std::chrono::milliseconds{500} * (1 << attempt);
        spdlog::warn("Anthropic request failed ({}), retrying in {} ms",
                     response ? std::format("HTTP {}", response->status) : response.error(), delay.count());
        std::this_thread::sleep_for(delay);
    }
    if (!response) return rollback(response.error());
    if (response->status != 200) return rollback(DescribeError(response->status, response->body));

    auto parsed = json::parse(response->body, nullptr, false);
    if (parsed.is_discarded()) return rollback("Anthropic API returned invalid JSON");
    return Finish(parsed);
}

bool AnthropicClient::StreamAssembler::OnEvent(const json& event, const TextSink& onText) {
    const std::string type = event.value("type", "");
    if (type == "message_start" && event.contains("message")) {
        message_ = event["message"];
    } else if (type == "content_block_start" && event.contains("content_block")) {
        content_.push_back(event["content_block"]);
    } else if (type == "content_block_delta" && event.contains("delta") && !content_.empty()) {
        const auto index = event.value("index", content_.size() - 1);
        if (index >= content_.size()) return true;
        json& block = content_[index];
        const json& delta = event["delta"];
        const std::string kind = delta.value("type", "");
        auto append = [&](const char* field, const std::string& more) {
            block[field] = block.value(field, std::string{}) + more;
        };
        if (kind == "text_delta") {
            const std::string text = delta.value("text", "");
            append("text", text);
            if (!text.empty()) {
                sentText_ = true;
                if (onText && !onText(text)) return false;
            }
        } else if (kind == "thinking_delta") {
            append("thinking", delta.value("thinking", ""));
        } else if (kind == "signature_delta") {
            append("signature", delta.value("signature", ""));
        } else if (kind == "input_json_delta") {
            append("partial_json", delta.value("partial_json", ""));
        }
    } else if (type == "message_delta" && event.contains("delta")) {
        const json& delta = event["delta"];
        if (delta.contains("stop_reason") && !delta["stop_reason"].is_null()) message_["stop_reason"] = delta["stop_reason"];
    } else if (type == "error") {
        const json err = event.value("error", json::object());
        error_ = std::format("Anthropic API error ({}): {}", err.value("type", "?"), err.value("message", ""));
        return false;
    }
    return true;
}

json AnthropicClient::StreamAssembler::Message() const {
    json message = message_.is_object() ? message_ : json::object();
    message["content"] = content_;
    return message;
}

std::expected<AnthropicReply, std::string> AnthropicClient::AskStreaming(std::string_view userText,
                                                                         const TextSink& onText) {
    history_.push_back({{"role", "user"}, {"content", userText}});
    auto rollback = [this](std::string error) {
        history_.erase(history_.end() - 1);
        return std::unexpected(std::move(error));
    };

    const std::string body = BuildRequest(true).dump();
    const auto headers = Headers();
    for (int attempt = 0;; ++attempt) {
        StreamAssembler assembler;
        LineSplitter lines;
        bool stopped = false;
        auto onLine = [&](std::string_view line) {
            if (!line.starts_with("data:")) return true;  // "event:" names repeat the payload's type
            line.remove_prefix(5);
            while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
            auto event = json::parse(line, nullptr, false);
            if (event.is_discarded()) return true;
            if (assembler.OnEvent(event, onText)) return true;
            stopped = assembler.Error().empty();
            return false;
        };
        auto response = HttpPostStream(
            options_.baseUrl + "/v1/messages", headers, body,
            [&](std::span<const char> chunk) { return lines.Feed(chunk, onLine); }, options_.timeout);

        // Retry only while nothing has been said: a half-spoken reply can't be taken back.
        const bool transient = (!response || Retryable(response->status)) && !assembler.SentText();
        if (transient && attempt < options_.maxRetries) {
            const auto delay = std::chrono::milliseconds{500} * (1 << attempt);
            spdlog::warn("Anthropic request failed ({}), retrying in {} ms",
                         response ? std::format("HTTP {}", response->status) : response.error(), delay.count());
            std::this_thread::sleep_for(delay);
            continue;
        }
        if (!response) return rollback(response.error());
        if (response->status != 200) return rollback(DescribeError(response->status, response->body));
        if (!assembler.Error().empty()) return rollback(assembler.Error());
        json message = assembler.Message();
        if (stopped) {
            // Cut off mid-reply: keep only the text, since a half-received
            // thinking block (no signature yet) would be refused next turn.
            json text = json::array();
            for (const auto& block : message["content"]) {
                if (block.value("type", "") == "text") text.push_back(block);
            }
            message["content"] = std::move(text);
            message["stop_reason"] = "interrupted";
        }
        return Finish(message);
    }
}

}  // namespace hc
