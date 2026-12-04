#pragma once

#include "Config.hpp"

#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace hc {

/// The input model: a second LLM that every request passes through before
/// the chat model sees it (unless a skill understood the exact words). It
/// fixes mishearings, drops "um"s and false starts, and rewrites loose
/// commands into the wording the skills know ("uh can you make it a bit
/// quieter" -> "turn it down"); a question keeps its meaning and goes on to
/// the chat model in its tidied form. Exact commands pay nothing for it; a
/// failure just keeps the original words.
///
/// Its model can be switched, and it can be turned off and on, while the
/// app runs (the page's Input list, "switch the input model to qwen").
class Refiner {
public:
    /// (system prompt, transcript) -> the model's answer.
    using AskFn = std::function<std::expected<std::string, std::string>(std::string_view system, std::string_view text)>;
    /// The same, told which model to ask.
    using AskModelFn = std::function<std::expected<std::string, std::string>(
        const std::string& model, std::string_view system, std::string_view text)>;

    explicit Refiner(AskFn ask)
        : ask_([f = std::move(ask)](const std::string&, std::string_view system, std::string_view text) {
              return f(system, text);
          }) {}
    Refiner(AskModelFn ask, std::string model, bool enabled = true)
        : ask_(std::move(ask)), model_(std::move(model)), enabled_(enabled) {}

    /// The tidied request, or nullopt to keep what was heard (unchanged,
    /// unusable answer, turned off, or the model is unavailable). Thread-safe.
    std::optional<std::string> Refine(std::string_view heard);

    /// Gave up after repeated failures (until the model changes or it's turned on again).
    [[nodiscard]] bool Disabled() const;
    [[nodiscard]] std::string Model() const;
    void SetModel(std::string model);
    [[nodiscard]] bool Enabled() const;
    void SetEnabled(bool on);

    static std::string_view SystemPrompt();
    /// Checks and trims a model answer; nullopt if it isn't a usable rewrite.
    static std::optional<std::string> Accept(std::string_view heard, std::string_view answer);

private:
    AskModelFn ask_;
    mutable std::mutex mutex_;
    std::string model_;
    bool enabled_ = true;
    int failures_ = 0;
    bool disabled_ = false;
};

/// The input model for this config: Ollama at --ollama-url with
/// --refine-model (default the --ollama-model). --no-refine starts it
/// turned off; it can be turned on later.
std::unique_ptr<Refiner> MakeRefiner(const Config& config);

/// Loads the Ollama models in the background at startup (and keeps them
/// loaded for 30 minutes), so the first question doesn't wait for a cold
/// load. Returns at once.
void WarmUpModels(const Config& config);

}  // namespace hc
