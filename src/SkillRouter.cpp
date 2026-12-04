#include "SkillRouter.hpp"

#include "Ollama.hpp"
#include "Skill.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>

namespace hc {

using nlohmann::json;

namespace {

constexpr int kFailuresBeforeGivingUp = 3;

constexpr std::string_view kPrompt =
    R"(You route requests that a speech recogniser heard to a voice assistant's skills.
- If the person is asking the assistant to DO something that the tools can do, call the tools, in the order they asked, each with a short plain command in the tool's own words (for example "set a timer for 10 minutes", "turn it down", "pause").
- Fix obvious mishearings in the command you pass on.
- A question ABOUT something (how do I shut down Linux? what is a timer?), a fact to look up, chat, or anything no tool does: call no tool and reply with the single word none.
- Never answer the question yourself.)";

}  // namespace

std::string_view SkillRouter::SystemPrompt() { return kPrompt; }

std::string SkillRouter::ToolName(std::string_view skill) {
    std::string out;
    for (char c : skill) {
        out.push_back(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' ? c : '_');
    }
    return out.empty() ? std::string{"skill"} : out;
}

json SkillRouter::ToolsJson(const std::vector<SkillTool>& tools) {
    json out = json::array();
    for (const auto& t : tools) {
        out.push_back({{"type", "function"},
                       {"function",
                        {{"name", ToolName(t.name)},
                         {"description", t.description},
                         {"parameters",
                          {{"type", "object"},
                           {"properties",
                            {{"request",
                              {{"type", "string"},
                               {"description", "What to ask this skill, in plain words, like the examples in its description"}}}}},
                           {"required", json::array({"request"})}}}}}});
    }
    return out;
}

SkillRouter::SkillRouter(ChatFn chat, std::vector<SkillTool> tools)
    : chat_(std::move(chat)), tools_(std::move(tools)), toolsJson_(ToolsJson(tools_)) {}

std::optional<std::vector<SkillCall>> SkillRouter::Route(std::string_view heard) {
    if (disabled_ || tools_.empty()) return std::nullopt;
    auto reply = chat_(SystemPrompt(), heard, toolsJson_);
    if (!reply) {
        if (reply.error().find("does not support tools") != std::string::npos) {
            disabled_ = true;
            spdlog::info("the tidy-up model has no tool calling; rewriting requests instead of routing them");
        } else if (++failures_ >= kFailuresBeforeGivingUp) {
            disabled_ = true;
            spdlog::warn("routing requests to skills is off for this session: {}", reply.error());
        } else {
            spdlog::debug("skill router: {}", reply.error());
        }
        return std::nullopt;
    }
    failures_ = 0;
    std::vector<SkillCall> calls;
    for (auto& call : reply->calls) {
        const auto it = std::ranges::find_if(tools_, [&](const SkillTool& t) { return ToolName(t.name) == call.skill; });
        if (it == tools_.end()) {
            spdlog::debug("skill router: no skill '{}'", call.skill);
            continue;
        }
        calls.push_back({.skill = it->name, .request = call.request.empty() ? std::string{heard} : call.request});
    }
    spdlog::debug("skill router: '{}' -> {} call(s)", heard, calls.size());
    return calls;
}

std::unique_ptr<SkillRouter> MakeSkillRouter(const Config& config, const SkillSet& skills) {
    if (!config.refine || !config.skillRouter || !config.skills) return nullptr;
    auto tools = skills.Tools();
    if (tools.empty()) return nullptr;
    OllamaOptions options;
    options.baseUrl = config.ollamaUrl;
    options.model = config.refineModel.empty() ? config.ollamaModel : config.refineModel;
    options.numCtx = 4096;  // the tool list takes room
    options.timeout = std::chrono::seconds{30};
    return std::make_unique<SkillRouter>(
        [options](std::string_view system, std::string_view heard, const json& toolsJson)
            -> std::expected<SkillRouter::Reply, std::string> {
            OllamaOptions o = options;
            o.systemPrompt = std::string{system};
            auto r = OllamaAskWithTools(o, heard, toolsJson);
            if (!r) return std::unexpected(r.error());
            SkillRouter::Reply out{.text = std::move(r->text), .calls = {}};
            for (auto& c : r->calls) {
                std::string request;
                if (c.arguments.is_object()) request = c.arguments.value("request", "");
                out.calls.push_back({.skill = std::move(c.name), .request = std::move(request)});
            }
            return out;
        },
        std::move(tools));
}

}  // namespace hc
