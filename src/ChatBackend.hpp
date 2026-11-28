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
/// history; a failed Ask() leaves it unchanged.
class ChatBackend {
public:
    virtual ~ChatBackend() = default;
    virtual std::expected<ChatReply, std::string> Ask(std::string_view userText) = 0;
    virtual void Reset() = 0;
    [[nodiscard]] virtual std::size_t Turns() const = 0;
    /// Human-readable name used in console output ("DeepSeek", "Anthropic").
    [[nodiscard]] virtual std::string Name() const = 0;
};

}  // namespace hc
