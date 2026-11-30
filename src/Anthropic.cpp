#include "Anthropic.hpp"

#include "ChatHistory.hpp"

#include "Http.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <format>
#include <thread>
#include <vector>

namespace hc {

using nlohmann::json;

AnthropicClient::AnthropicClient(AnthropicOptions options) : options_(std::move(options)) {}

void AnthropicClient::Reset() { history_ = json::array(); }

void AnthropicClient::Remember(std::string_view userText, std::string_view reply) {
    if (userText.empty() || reply.empty()) return;
    history_.push_back({{"role", "user"}, {"content", userText}});
    history_.push_back({{"role", "assistant"}, {"content", reply}});
    TrimHistory(history_, options_.maxTurns);
}

bool AnthropicClient::SupportsServerFallbacks(std::string_view model) {
    static constexpr std::array<std::string_view, 5> kModels{"anthropic-opus-5-5", "anthropic-opus-5", "anthropic-sonnet-5-5",
                                                             "anthropic-fable-5-2", "anthropic-fable-5-1"};
    return std::ranges::contains(kModels, model);
}

json AnthropicClient::BuildRequest() const {
    json body{
        {"model", options_.model},
        {"max_tokens", options_.maxTokens},
        {"messages", history_},
        {"output_config", {{"effort", options_.effort}}},
    };
    if (!options_.systemPrompt.empty()) body["system"] = options_.systemPrompt;
    if (options_.serverFallbacks && SupportsServerFallbacks(options_.model)) body["fallbacks"] = "default";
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

std::expected<AnthropicReply, std::string> AnthropicClient::Ask(std::string_view userText) {
    history_.push_back({{"role", "user"}, {"content", userText}});
    auto rollback = [this](std::string error) {
        history_.erase(history_.end() - 1);
        return std::unexpected(std::move(error));
    };

    const std::string body = BuildRequest().dump();
    std::vector<Header> headers{
        {"x-api-key", options_.apiKey},
        {"anthropic-version", std::string{kApiVersion}},
        {"content-type", "application/json"},
    };
    if (options_.serverFallbacks && SupportsServerFallbacks(options_.model)) {
        headers.push_back({"anthropic-beta", std::string{kFallbackBeta}});
    }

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

    auto reply = ParseResponse(parsed);
    if (!reply) return rollback(reply.error());

    if (reply->stopReason == "refusal") {
        // Declined even after fallbacks: drop the exchange so the next turn starts clean.
        history_.erase(history_.end() - 1);
        reply->text = "Sorry, I can't help with that one.";
        return reply;
    }

    // Echo the content back verbatim: thinking and fallback blocks must be preserved.
    history_.push_back({{"role", "assistant"}, {"content", parsed["content"]}});
    TrimHistory(history_, options_.maxTurns);
    if (reply->text.empty()) reply->text = "I don't have anything to add.";
    spdlog::debug("Anthropic ({}, stop={}): {}", reply->model, reply->stopReason, reply->text);
    return reply;
}

}  // namespace hc
