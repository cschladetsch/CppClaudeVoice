#include "skills/HelpSkill.hpp"

#include "Utterance.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>

namespace hc {

HC_REGISTER_SKILL({.name = "help",
                   .description = "\"what can you do\", \"help with timers\", \"what can I say about music\"",
                   .priority = 20,
                   .make = [](const SkillContext& c) { return std::make_unique<HelpSkill>(c.catalog); }});

namespace {

/// The order "help" speaks the groups in; any other group (plugins) comes last.
constexpr std::array<std::string_view, 5> kGroups{"Everyday", "Music and sound", "Your computer",
                                                  "News and pictures", "Smart home"};

constexpr std::array<std::string_view, 16> kStopWords{"the", "a",  "an",    "my",   "your", "to",   "and",  "of",
                                                      "with", "on", "about", "for", "using", "use", "skill", "skills"};

/// "a", "a and b", "a, b and c" (or with " or "). Summaries contain "and"
/// themselves, so a list of three or more ends ", and ".
std::string JoinSpoken(const std::vector<std::string>& items, std::string_view word = "and") {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0 && i + 1 < items.size()) {
            out += ", ";
        } else if (i > 0) {
            out += std::format("{} {} ", items.size() > 2 ? "," : "", word);
        }
        out += items[i];
    }
    return out;
}

/// "timers" -> "timer", "notes" -> "note"; leaves "ss" endings and short words.
std::string Singular(std::string w) {
    if (w.size() > 3 && w.ends_with('s') && !w.ends_with("ss")) w.pop_back();
    return w;
}

std::vector<std::string> SingularWords(std::string_view text) {
    auto words = SplitWords(NormalizeText(text));
    for (auto& w : words) w = Singular(std::move(w));
    return words;
}

std::string Lower(std::string_view s) { return NormalizeText(s); }

/// Does one topic word name this skill?
bool WordCovers(const SkillListing& s, const std::string& w) {
    if (w == s.name || w == Singular(s.name)) return true;
    // "calculator" for calc, "dictate" for dictation.
    if (w.size() >= 4 && s.name.size() >= 4 && (w.starts_with(s.name) || s.name.starts_with(w))) return true;
    for (const auto& text : {s.summary, s.description}) {
        if (std::ranges::contains(SingularWords(text), w)) return true;
    }
    return false;
}

/// The words of a topic that matter: "the timers" -> {"timer"}.
std::vector<std::string> TopicWords(std::string_view topic) {
    std::vector<std::string> out;
    for (auto& w : SingularWords(topic)) {
        if (!std::ranges::contains(kStopWords, std::string_view{w})) out.push_back(std::move(w));
    }
    return out;
}

/// "help with timers" -> "timers"; nullopt if the request isn't asking for help on a topic.
std::optional<std::string> HelpTopic(const std::string& n) {
    static constexpr std::array<std::string_view, 14> kPrefixes{
        "help me with ",       "help with ",          "help on ",          "help for ",
        "help about ",         "what can i say about ", "what can i say to ", "what can you do with ",
        "what can you do about ", "how do i use the ",  "how do i use ",     "examples of ",
        "examples for ",       "help "};
    for (auto p : kPrefixes) {
        std::string rest = n;
        if (!StripPrefix(rest, p)) continue;
        if (p == "help " && (rest.starts_with("me ") || rest == "me")) return std::nullopt;  // "help me write a poem"
        if (rest.empty()) return std::nullopt;
        return rest;
    }
    return std::nullopt;
}

}  // namespace

std::vector<std::string> ExamplePhrases(std::string_view description) {
    std::vector<std::string> out;
    for (std::size_t open = description.find('"'); open != std::string_view::npos;) {
        const std::size_t close = description.find('"', open + 1);
        if (close == std::string_view::npos) break;
        const auto phrase = description.substr(open + 1, close - open - 1);
        if (!phrase.empty() && phrase.find("...") == std::string_view::npos) out.emplace_back(phrase);
        open = description.find('"', close + 1);
    }
    return out;
}

HelpSkill::HelpSkill(std::shared_ptr<const std::vector<SkillListing>> catalog) : catalog_(std::move(catalog)) {
    if (!catalog_) {
        auto all = std::make_shared<std::vector<SkillListing>>();
        for (const SkillInfo* info : SkillRegistry::All()) all->push_back(BuiltInListing(*info, true));
        catalog_ = std::move(all);
    }
}

const std::vector<SkillListing>& HelpSkill::Catalog() const { return *catalog_; }

std::string HelpSkill::Overview() const {
    std::string out = "Here's what I can do.";
    auto inGroup = [&](std::string_view group) {
        std::vector<std::string> items;
        for (const auto& s : Catalog()) {
            if (s.group == group && !s.summary.empty()) items.push_back(s.summary);
        }
        return items;
    };
    for (auto group : kGroups) {
        const auto items = inGroup(group);
        if (!items.empty()) out += std::format(" {}: {}.", group, JoinSpoken(items));
    }
    std::vector<std::string> plugins;
    for (const auto& s : Catalog()) {
        if (!std::ranges::contains(kGroups, std::string_view{s.group}) && s.name != "help") {
            plugins.push_back(s.summary.empty() ? s.name : s.summary);
        }
    }
    if (!plugins.empty()) out += std::format(" Plugins: {}.", JoinSpoken(plugins));
    out += " Say help with a topic, like help with timers, to hear what to say. For anything else, just ask me.";
    return out;
}

std::optional<std::string> HelpSkill::AboutTopic(std::string_view topic) const {
    const auto words = TopicWords(topic);
    if (words.empty()) return std::nullopt;

    // A group: "help with music", "help with your computer".
    if (words.size() <= 2) {
        for (auto group : kGroups) {
            const auto groupWords = TopicWords(group);
            if (!std::ranges::all_of(words, [&](const auto& w) { return std::ranges::contains(groupWords, w); })) {
                continue;
            }
            // Unless it names one skill exactly ("help with news").
            if (std::ranges::any_of(Catalog(), [&](const auto& s) { return words.size() == 1 && s.name == words[0]; })) {
                break;
            }
            std::vector<std::string> items;
            for (const auto& s : Catalog()) {
                if (s.group == group && !s.summary.empty()) items.push_back(s.summary);
            }
            if (items.empty()) return std::nullopt;
            return std::format("For {}, I can {}. Say help with one of those to hear what to say.", Lower(group),
                               JoinSpoken(items));
        }
    }

    // Skills that cover every word of the topic.
    std::vector<std::string> sentences;
    for (const auto& s : Catalog()) {
        if (s.name == "help") continue;
        if (!std::ranges::all_of(words, [&](const auto& w) { return WordCovers(s, w); })) continue;
        const auto examples = ExamplePhrases(s.description);
        const std::string what = s.summary.empty() ? std::string{"use " + s.name} : s.summary;
        if (examples.empty()) {
            sentences.push_back(std::format("I can {}.", what));
        } else {
            std::vector<std::string> some(examples.begin(), examples.begin() + std::min<std::size_t>(3, examples.size()));
            sentences.push_back(std::format("To {}, say {}.", what, JoinSpoken(some, "or")));
        }
        if (sentences.size() == 3) break;
    }
    if (sentences.empty()) return std::nullopt;
    std::string out;
    for (const auto& s : sentences) out += (out.empty() ? "" : " ") + s;
    return out;
}

std::optional<std::string> HelpSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (OneOf(n, {"help", "help me", "what can you do", "what can you do for me", "what are your skills",
                  "what skills do you have", "what commands do you know", "what can i ask you", "what can i say",
                  "what do you do", "what are your commands", "list your skills", "what can i ask"})) {
        return Overview();
    }
    if (auto topic = HelpTopic(n)) return AboutTopic(*topic);
    return std::nullopt;
}

}  // namespace hc
