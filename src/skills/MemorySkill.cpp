#include "skills/MemorySkill.hpp"

#include "Utterance.hpp"

#include <cctype>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "memory",
                   .description = "facts for the LLM to keep: \"remember that my car is on level 3\", \"what do you "
                                  "remember\", \"forget about my car\"",
                   .summary = "remember things you tell me",
                   .group = "Everyday",
                   .priority = 34,
                   .make = [](const SkillContext& c) -> std::unique_ptr<ISkill> {
                       if (!c.memory) return nullptr;
                       return std::make_unique<MemorySkill>(c.memory);
                   }});

std::string Lower(std::string_view s) {
    std::string out;
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

/// The rest of `raw` after a case-insensitive prefix, keeping its casing.
std::optional<std::string> After(std::string_view raw, std::string_view lowerPrefix) {
    if (!Lower(raw.substr(0, lowerPrefix.size())).starts_with(lowerPrefix)) return std::nullopt;
    std::string rest{raw.substr(lowerPrefix.size())};
    const auto b = rest.find_first_not_of(" ,:");
    return b == std::string::npos ? std::string{} : rest.substr(b);
}

std::string Trimmed(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n.?!");
    return std::string{s.substr(b, e - b + 1)};
}

}  // namespace

std::string SecondPerson(std::string_view text) {
    std::string out;
    for (const auto& w : SplitWords(text)) {
        const std::string l = Lower(w);
        std::string_view r = w;
        if (l == "my") r = "your";
        else if (l == "me" || l == "i") r = "you";
        else if (l == "mine") r = "yours";
        else if (l == "myself") r = "yourself";
        else if (l == "am") r = "are";
        else if (l == "i'm") r = "you're";
        if (!out.empty()) out += ' ';
        out += r;
    }
    return out;
}

std::optional<std::string> MemorySkill::Handle(std::string_view request) {
    std::string raw = Trimmed(request);
    for (std::string_view lead : {"please ", "can you ", "could you "}) {
        if (Lower(raw).starts_with(lead)) raw.erase(0, lead.size());
    }
    const std::string n = NormalizeRequest(raw);

    if (OneOf(n, {"what do you remember", "what have i told you to remember", "what do you know about me",
                  "list what you remember", "what have you remembered", "what are you remembering"})) {
        const auto facts = memory_->Facts();
        if (facts.empty()) return "I'm not remembering anything for you yet. Say, remember that, and then the thing.";
        std::string out = facts.size() == 1 ? "I'm remembering one thing: " : std::format("I'm remembering {} things: ", facts.size());
        for (std::size_t i = 0; i < facts.size(); ++i) {
            if (i > 0) out += i + 1 == facts.size() ? ", and " : ", ";
            out += SecondPerson(facts[i]);
        }
        return out + ".";
    }
    if (OneOf(n, {"forget everything", "forget everything you remember", "forget everything i told you",
                  "clear your memory", "wipe your memory"})) {
        memory_->Clear();
        return "Okay, I've forgotten everything you asked me to remember.";
    }
    for (std::string_view lead : {"forget that ", "forget about ", "forget "}) {
        if (auto what = After(raw, lead)) {
            if (OneOf(Lower(Trimmed(*what)), {"", "it", "that", "this", "about it"})) return std::nullopt;  // "forget it": never mind
            const auto gone = memory_->Forget(*what);
            if (gone == 0) return std::format("I wasn't remembering anything about {}.", SecondPerson(*what));
            return gone == 1 ? std::string{"Okay, forgotten."} : std::format("Okay, I've forgotten {} things.", gone);
        }
    }
    // "remember that ...", "remember ...": not "do you remember ..." or "remember when ...", a question.
    for (std::string_view lead : {"remember that ", "remember this ", "please remember ", "remember "}) {
        if (auto what = After(raw, lead)) {
            const std::string fact = Trimmed(*what);
            if (fact.empty()) return "What should I remember?";
            const std::string first = Lower(fact.substr(0, fact.find(' ')));
            // "remember when we ..." is chat; "remember to ..." a reminder (the timer's or the alarm's).
            if (OneOf(first, {"when", "what", "how", "who", "why", "where", "if", "to"})) return std::nullopt;
            memory_->Add(fact);
            return std::format("Okay, I'll remember that {}.", SecondPerson(fact));
        }
    }
    return std::nullopt;
}

}  // namespace hc
