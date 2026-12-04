#pragma once

#include "Config.hpp"

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace hc {

class SkillSet;

/// One skill, as a local model is shown it.
struct SkillTool {
    std::string name;
    std::string description;
};

/// A skill the model chose, with the plain command to give it.
struct SkillCall {
    std::string skill;
    std::string request;
};

/// Lets a local model with tool calling (qwen3, qwen2.5, llama3.x through
/// Ollama) pick the skills for a request no skill understood as heard. Each
/// skill is one tool taking a plain-words command, so "could you make it a
/// touch louder and then pause" becomes volume("turn it up") and
/// media("pause") in one step. Models without tool calling (deepseek-r1)
/// turn it off for the session, and the Refiner's rewrite is used instead.
class SkillRouter {
public:
    struct Reply {
        std::string text;
        std::vector<SkillCall> calls;
    };
    /// (system prompt, what was heard, tools) -> the model's reply.
    using ChatFn = std::function<std::expected<Reply, std::string>(std::string_view system, std::string_view heard,
                                                                   const nlohmann::json& tools)>;

    SkillRouter(ChatFn chat, std::vector<SkillTool> tools);

    /// The skills to run, in order; empty when the model sees no command in
    /// it (a question for the LLM). nullopt when routing isn't available
    /// (no tool calling, Ollama down): fall back to the Refiner.
    std::optional<std::vector<SkillCall>> Route(std::string_view heard);
    [[nodiscard]] bool Disabled() const { return disabled_; }

    static std::string_view SystemPrompt();
    /// Ollama's "tools" array for these skills.
    static nlohmann::json ToolsJson(const std::vector<SkillTool>& tools);
    /// A tool name Ollama accepts for a skill name (letters, digits, _ and -).
    static std::string ToolName(std::string_view skill);

private:
    ChatFn chat_;
    std::vector<SkillTool> tools_;
    nlohmann::json toolsJson_;
    int failures_ = 0;
    bool disabled_ = false;
};

/// The router for this config (Ollama at --ollama-url with --refine-model,
/// default the --ollama-model) over these skills, or nullptr with
/// --no-refine, --no-skill-router or no skills.
std::unique_ptr<SkillRouter> MakeSkillRouter(const Config& config, const SkillSet& skills);

}  // namespace hc
