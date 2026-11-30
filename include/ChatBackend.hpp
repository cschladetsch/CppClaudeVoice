#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace hc {

struct ChatReply {
    std::string text;
    std::string stopReason;
    std::string model;  // the model that actually answered
};

/// A multi-turn conversation with some LLM. Implementations keep their own
/// history, bounded to the most recent exchanges; a failed Ask() leaves it
/// unchanged.
class ChatBackend {
public:
    virtual ~ChatBackend() = default;
    virtual std::expected<ChatReply, std::string> Ask(std::string_view userText) = 0;
    /// Adds an exchange that was answered without the LLM (a skill: the
    /// weather, a timer), so a later question can refer to it ("will I need
    /// an umbrella?").
    virtual void Remember(std::string_view userText, std::string_view reply) = 0;
    virtual void Reset() = 0;
    [[nodiscard]] virtual std::size_t Turns() const = 0;
    /// Human-readable name used in console output ("DeepSeek", "Anthropic").
    [[nodiscard]] virtual std::string Name() const = 0;
};

}  // namespace hc
