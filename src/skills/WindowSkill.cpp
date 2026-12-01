#include "skills/WindowSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "windows",
                   .description = "\"minimise everything\", \"switch to Chrome\", \"close Notepad\"",
                   .summary = "switch between, minimise or close windows",
                   .group = "Your computer",
                   .priority = 85,
                   .make = [](const SkillContext&) { return std::make_unique<WindowSkill>(SystemDesktop()); }});

std::string Title(std::string_view app) {
    std::string out{app};
    bool start = true;
    for (char& c : out) {
        if (start && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        start = c == ' ';
    }
    return out;
}

}  // namespace

std::optional<std::string> ParseAppAfter(std::string_view n, std::initializer_list<std::string_view> verbs) {
    for (auto verb : verbs) {
        std::string s{n};
        if (!StripPrefix(s, verb)) continue;
        for (std::string_view lead : {"the ", "my "}) StripPrefix(s, lead);
        for (std::string_view tail : {" window", " windows", " app", " application", " program"}) StripSuffix(s, tail);
        if (s.empty() || s.size() > 40 || SplitWords(s).size() > 4) return std::nullopt;
        return s;
    }
    return std::nullopt;
}

std::optional<std::string> WindowSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (OneOf(n, {"minimise everything", "minimize everything", "minimise all", "minimize all",
                  "minimise all windows", "minimize all windows", "minimise all the windows",
                  "minimize all the windows", "minimise the windows", "minimize the windows", "show the desktop",
                  "show desktop", "show me the desktop", "hide everything", "hide all windows", "clear the screen",
                  "go to the desktop"})) {
        if (auto ok = desktop_->MinimiseAll(); !ok) {
            spdlog::warn("minimise: {}", ok.error());
            return "Sorry, I couldn't minimise the windows.";
        }
        return "Done.";
    }

    if (auto app = ParseAppAfter(n, {"switch to ", "switch over to ", "go to ", "bring up ", "show me ", "focus ",
                                     "focus on ", "jump to ", "change to "})) {
        if (OneOf(*app, {"sleep", "desktop", "bed", "the weather", "weather"})) return std::nullopt;
        auto title = desktop_->SwitchTo(*app);
        if (!title) {
            // "go to youtube.com" and the like are the open skill's.
            if (n.starts_with("go to ") || n.starts_with("show me ")) return std::nullopt;
            return std::format("I can't see a {} window.", Title(*app));
        }
        return std::format("Here's {}.", Title(*app));
    }

    if (auto app = ParseAppAfter(n, {"close ", "quit ", "exit ", "shut down ", "kill "})) {
        if (OneOf(*app, {"computer", "pc", "windows", "everything", "all", "it", "this", "that", "door", "window",
                         "blinds", "curtains", "conversation", "chat", "app", "program"})) {
            return std::nullopt;
        }
        auto closed = desktop_->CloseApp(*app);
        if (!closed) {
            spdlog::warn("close: {}", closed.error());
            return std::format("Sorry, I couldn't close {}.", Title(*app));
        }
        if (*closed == 0) return std::format("{} isn't open.", Title(*app));
        return std::format("Closing {}.", Title(*app));
    }
    return std::nullopt;
}

}  // namespace hc
