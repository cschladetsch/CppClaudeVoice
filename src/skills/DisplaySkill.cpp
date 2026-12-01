#include "skills/DisplaySkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "display",
                   .description = "brightness, dark mode, night light, \"extend the displays\"",
                   .summary = "change the brightness and dark mode",
                   .group = "Your computer",
                   .priority = 56,
                   .make = [](const SkillContext&) { return std::make_unique<DisplaySkill>(SystemDesktop()); }});

constexpr int kStep = 20;

bool AboutScreen(std::string_view n) {
    return AnyWord(n, {"screen", "screens", "monitor", "monitors", "display", "displays"});
}

}  // namespace

std::optional<std::string> DisplaySkill::Brightness(const std::string& n) {
    const bool brightnessWord = AnyWord(n, {"brightness", "brighter", "dimmer", "dim", "darker", "brighten"});
    if (!brightnessWord) return std::nullopt;
    // "dim the kitchen lights" is for the smart home, not the monitor.
    if (AnyWord(n, {"light", "lights", "lamp", "lamps", "bulb", "bulbs"})) return std::nullopt;
    if (!AboutScreen(n) && !HasWord(n, "brightness") &&
        !OneOf(n, {"brighter", "dimmer", "dim", "darker", "brighten", "make it brighter", "make it dimmer",
                   "a bit brighter", "a bit dimmer"})) {
        return std::nullopt;
    }
    auto fail = [](const std::string& why) {
        spdlog::warn("brightness: {}", why);
        return std::format("Sorry, I couldn't change the brightness: {}.", why);
    };
    if (AnyPhrase(n, {"what's the brightness", "what is the brightness", "how bright", "brightness level",
                      "current brightness"})) {
        auto b = desktop_->Brightness();
        if (!b) return fail(b.error());
        return std::format("The brightness is {} percent.", *b);
    }
    // An explicit level: "brightness to 40", "40 percent brightness", "max brightness".
    std::optional<int> target;
    if (AnyWord(n, {"max", "maximum", "full"})) target = 100;
    else if (AnyWord(n, {"min", "minimum", "lowest"})) target = 0;
    const auto w = SplitWords(n);
    for (std::size_t i = 0; i < w.size() && !target; ++i) {
        std::string word = w[i];
        if (word.ends_with('%')) word.pop_back();
        std::vector<std::string> one{word};
        auto num = ParseNumberAt(word == w[i] ? w : one, word == w[i] ? i : 0);
        if (!num || w[i] == "a" || w[i] == "an") continue;
        if (num->value < 0 || num->value > 100) return "Brightness goes from 0 to 100 percent.";
        target = static_cast<int>(std::lround(num->value <= 10 && !HasWord(n, "percent") && !w[i].ends_with('%')
                                                  ? num->value * 10
                                                  : num->value));
    }
    if (!target) {
        const bool up = AnyWord(n, {"up", "brighter", "increase", "raise", "brighten", "more"});
        const bool down = AnyWord(n, {"down", "dimmer", "dim", "darker", "decrease", "lower", "less", "reduce"});
        if (up == down) return std::nullopt;
        auto now = desktop_->Brightness();
        if (!now) return fail(now.error());
        target = std::clamp(*now + (up ? kStep : -kStep), 0, 100);
    }
    if (auto ok = desktop_->SetBrightness(*target); !ok) return fail(ok.error());
    return std::format("Brightness set to {} percent.", *target);
}

std::optional<std::string> DisplaySkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (auto b = Brightness(n)) return b;

    if (HasPhrase(n, "dark mode") || HasPhrase(n, "light mode") || HasPhrase(n, "dark theme") ||
        HasPhrase(n, "light theme")) {
        if (AnyWord(n, {"what", "what's", "is", "explain"}) && !AnyWord(n, {"turn", "switch", "set", "enable"})) {
            return std::nullopt;
        }
        const bool lightNamed = HasPhrase(n, "light mode") || HasPhrase(n, "light theme");
        const bool off = AnyWord(n, {"off", "disable", "stop"});
        const bool dark = lightNamed ? off : !off;
        if (auto ok = desktop_->SetDarkMode(dark); !ok) {
            spdlog::warn("dark mode: {}", ok.error());
            return "Sorry, I couldn't change the theme.";
        }
        return dark ? "Dark mode is on." : "Light mode is on.";
    }

    if (HasPhrase(n, "night light") || HasPhrase(n, "nightlight") || HasPhrase(n, "night mode") ||
        HasPhrase(n, "blue light")) {
        if (auto ok = desktop_->OpenUri("ms-settings:nightlight"); !ok) {
            spdlog::warn("night light: {}", ok.error());
            return "Sorry, I couldn't open the Night light settings.";
        }
        return "Windows doesn't let apps switch Night light directly, so I've opened its settings for you.";
    }

    const bool screens = AboutScreen(n) || HasWord(n, "projector");
    if (screens) {
        std::optional<Desktop::Projection> mode;
        if (AnyWord(n, {"extend", "extended"})) mode = Desktop::Projection::Extend;
        else if (AnyWord(n, {"duplicate", "mirror", "clone", "duplicated", "mirrored"})) mode = Desktop::Projection::Duplicate;
        else if (AnyPhrase(n, {"second screen only", "second monitor only", "only the second", "external only",
                               "projector only", "second display only", "other screen only"})) {
            mode = Desktop::Projection::SecondScreenOnly;
        } else if (AnyPhrase(n, {"pc screen only", "main screen only", "first screen only", "only the main",
                                 "only the first", "main monitor only", "laptop screen only", "one screen only",
                                 "single screen"})) {
            mode = Desktop::Projection::PcScreenOnly;
        } else if (AnyPhrase(n, {"switch monitors", "switch displays", "switch screens", "switch the display",
                                 "switch the monitor", "change the display mode", "project my screen"})) {
            return "Say extend the displays, duplicate the screen, PC screen only, or second screen only.";
        }
        if (mode) {
            if (auto ok = desktop_->Project(*mode); !ok) {
                spdlog::warn("display mode: {}", ok.error());
                return "Sorry, I couldn't change the display mode.";
            }
            switch (*mode) {
                case Desktop::Projection::Extend: return "Extending the displays.";
                case Desktop::Projection::Duplicate: return "Duplicating the screen.";
                case Desktop::Projection::SecondScreenOnly: return "Second screen only.";
                case Desktop::Projection::PcScreenOnly: return "Main screen only.";
            }
        }
    }
    return std::nullopt;
}

}  // namespace hc
