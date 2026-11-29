#pragma once

#include "Config.hpp"

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace hc {

/// Tidies what whisper heard before it is acted on: a fast local model
/// fixes mishearings, drops "um"s and false starts, and rewrites loose
/// commands into the wording the skills know ("uh can you make it a bit
/// quieter" -> "turn it down"). It runs only when no skill understood the
/// words as heard, so exact commands pay nothing for it; a failure just
/// keeps the original words.
class Refiner {
public:
    /// (system prompt, transcript) -> the model's answer.
    using AskFn = std::function<std::expected<std::string, std::string>(std::string_view system, std::string_view text)>;

    explicit Refiner(AskFn ask) : ask_(std::move(ask)) {}

    /// The tidied request, or nullopt to keep what was heard (unchanged,
    /// unusable answer, or the model is unavailable).
    std::optional<std::string> Refine(std::string_view heard);

    [[nodiscard]] bool Disabled() const { return disabled_; }

    static std::string_view SystemPrompt();
    /// Checks and trims a model answer; nullopt if it isn't a usable rewrite.
    static std::optional<std::string> Accept(std::string_view heard, std::string_view answer);

private:
    AskFn ask_;
    int failures_ = 0;
    bool disabled_ = false;
};

/// The refiner for this config (Ollama at --ollama-url with --refine-model,
/// default the --ollama-model), or nullptr with --no-refine.
std::unique_ptr<Refiner> MakeRefiner(const Config& config);

/// Loads the Ollama models in the background at startup (and keeps them
/// loaded for 30 minutes), so the first question doesn't wait for a cold
/// load. Returns at once.
void WarmUpModels(const Config& config);

}  // namespace hc
