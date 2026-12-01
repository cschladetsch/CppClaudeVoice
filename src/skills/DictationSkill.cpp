#include "skills/DictationSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cctype>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "dictation",
                   .description = "\"type this: ...\" into the focused window, \"press enter\"",
                   .summary = "type what you say",
                   .group = "Your computer",
                   .priority = 12,
                   .make = [](const SkillContext&) { return std::make_unique<DictationSkill>(SystemDesktop()); }});

constexpr std::array<std::string_view, 9> kLeads{"type this out", "type this", "type out", "type in", "dictate this",
                                                 "dictate",       "write this out", "write out", "type"};

bool IsSpace(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

}  // namespace

std::optional<std::string> ParseDictation(std::string_view request) {
    std::string_view s = request;
    while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
    std::string lower;
    for (char c : s) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    for (std::string_view polite : {"please ", "can you ", "could you "}) {
        if (lower.starts_with(polite)) {
            s.remove_prefix(polite.size());
            lower.erase(0, polite.size());
        }
    }
    for (auto lead : kLeads) {
        if (!lower.starts_with(lead)) continue;
        const std::size_t n = lead.size();
        // Whole word only: "typewriter", "types of cheese" aren't dictation.
        if (n < lower.size() && std::isalpha(static_cast<unsigned char>(lower[n]))) continue;
        std::string_view rest = s.substr(n);
        if (lower.starts_with("type of ")) return std::nullopt;  // "type of dog that ..."
        while (!rest.empty() && (IsSpace(rest.front()) || rest.front() == ':' || rest.front() == ',' || rest.front() == '-')) {
            rest.remove_prefix(1);
        }
        while (!rest.empty() && IsSpace(rest.back())) rest.remove_suffix(1);
        return std::string{rest};
    }
    return std::nullopt;
}

std::optional<std::string> DictationSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (OneOf(n, {"press enter", "hit enter", "press return", "hit return", "new line", "enter"})) {
        if (auto ok = desktop_->TypeText("\n"); !ok) return "Sorry, I couldn't press enter.";
        return "Done.";
    }
    auto text = ParseDictation(request);
    if (!text) return std::nullopt;
    if (text->empty()) return "What should I type? Say type, then the words.";
    if (auto ok = desktop_->TypeText(*text); !ok) {
        spdlog::warn("typing: {}", ok.error());
        return "Sorry, I couldn't type that.";
    }
    return "Typed.";
}

}  // namespace hc
