#include "skills/OpenSkill.hpp"

#include "Actions.hpp"

namespace hc {

HC_REGISTER_SKILL({.name = "open",
                   .description = "open apps, folders and websites, web search: \"open Explorer\", \"search for ...\"",
                   .summary = "open apps, folders and websites, and search the web",
                   .group = "Your computer",
                   .priority = 90,
                   .make = [](const SkillContext&) { return std::make_unique<OpenSkill>(); }});

std::optional<std::string> OpenSkill::Handle(std::string_view request) {
    auto action = ActionRouter{}.Match(request);
    if (!action) return std::nullopt;
    return Perform(*action);
}

}  // namespace hc
