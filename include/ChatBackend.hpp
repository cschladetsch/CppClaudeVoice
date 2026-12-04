#pragma once

#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace hc {

class Memory;

/// Receives a reply as it is written, a few words at a time. Return false to
/// stop the model early (the reply was interrupted); what came so far stands.
using TextSink = std::function<bool(std::string_view delta)>;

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
    /// Like Ask, but hands the reply to onText as it is written, so speech can
    /// start on the first sentence. The returned reply holds the whole text.
    /// Backends that can't stream give it all at once.
    virtual std::expected<ChatReply, std::string> AskStreaming(std::string_view userText, const TextSink& onText) {
        auto reply = Ask(userText);
        if (reply && onText) onText(reply->text);
        return reply;
    }
    /// Adds an exchange that was answered without the LLM (a skill: the
    /// weather, a timer), so a later question can refer to it ("will I need
    /// an umbrella?").
    virtual void Remember(std::string_view userText, std::string_view reply) = 0;
    virtual void Reset() = 0;
    [[nodiscard]] virtual std::size_t Turns() const = 0;
    /// Human-readable name used in console output ("DeepSeek", "Anthropic").
    [[nodiscard]] virtual std::string Name() const = 0;

    /// Facts the person asked to be remembered, added to the system prompt
    /// of every request from now on.
    void SetMemory(std::shared_ptr<const Memory> memory) { memory_ = std::move(memory); }

    /// The model that answers ("deepseek-r1:8b"). Switchable while the app
    /// runs (the page's model list, "switch model to ..."): the next question
    /// goes to the new one, and the conversation so far carries over.
    /// Thread-safe.
    [[nodiscard]] std::string Model() const;
    void SetModel(std::string model);
    /// Replaces the system prompt from the next question on (the page's
    /// persona list). Thread-safe.
    void SetSystemPrompt(std::string prompt);
    [[nodiscard]] std::string SystemPrompt() const;

protected:
    /// Called after SetModel (the new model may support different options).
    virtual void ModelChanged() {}

    /// systemPrompt plus the remembered facts, if any.
    [[nodiscard]] std::string WithMemory(const std::string& systemPrompt) const;

private:
    std::shared_ptr<const Memory> memory_;
    mutable std::mutex settingsMutex_;
    std::string model_;
    std::string systemPrompt_;
};

}  // namespace hc
