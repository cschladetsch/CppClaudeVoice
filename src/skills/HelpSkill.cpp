#include "skills/HelpSkill.hpp"

#include "Utterance.hpp"

namespace hc {

HC_REGISTER_SKILL({.name = "help",
                   .description = "\"what can you do\"",
                   .priority = 20,
                   .make = [](const SkillContext&) { return std::make_unique<HelpSkill>(); }});

std::optional<std::string> HelpSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (!OneOf(n, {"help", "help me", "what can you do", "what can you do for me", "what are your skills",
                   "what skills do you have", "what commands do you know", "what can i ask you", "what can i say",
                   "what do you do"})) {
        return std::nullopt;
    }
    return "I can tell you the time and date and the weather here or in another city, set timers and reminders, "
           "change the volume or mute everything else, put the computer to sleep, draw pictures, "
           " open apps, folders and websites, and search the web. For anything else, just ask me "
           "a question.";
}

}  // namespace hc
