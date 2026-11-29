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
    return "I can tell you the time, the date and the weather, set timers, alarms and reminders, do sums and "
           "unit conversions, take notes and read them back, play, pause and skip music, change the volume or mute "
           "everything else, read or summarise your clipboard, type what you say, take a screenshot or tell you "
           "what's on your screen, switch between or close apps, find files, check the battery, memory and disk "
           "space, lock the computer, put it to sleep or shut it down, draw pictures, open apps and websites, and "
           "search the web. For anything else, just ask me a question.";
}

}  // namespace hc
