#include "skills/TranslateSkill.hpp"

#include "Config.hpp"
#include "Tts.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "translate",
                   .description = "\"how do you say thank you in Japanese\", \"translate ... into French\"",
                   .summary = "translate words and phrases",
                   .group = "Everyday",
                   .priority = 22,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<TranslateSkill>(OllamaAsk(c.config, c.config.ollamaModel));
                   }});

struct Language {
    std::string_view name;  // spoken, lower case
    std::string_view display;
    std::string_view code;
};

constexpr std::array<Language, 34> kLanguages{{
    {"french", "French", "fr"},         {"german", "German", "de"},         {"spanish", "Spanish", "es"},
    {"italian", "Italian", "it"},       {"portuguese", "Portuguese", "pt"}, {"dutch", "Dutch", "nl"},
    {"russian", "Russian", "ru"},       {"chinese", "Mandarin Chinese", "zh"}, {"mandarin", "Mandarin Chinese", "zh"},
    {"cantonese", "Cantonese", "yue"},  {"japanese", "Japanese", "ja"},     {"korean", "Korean", "ko"},
    {"polish", "Polish", "pl"},         {"swedish", "Swedish", "sv"},       {"turkish", "Turkish", "tr"},
    {"ukrainian", "Ukrainian", "uk"},   {"greek", "Greek", "el"},           {"vietnamese", "Vietnamese", "vi"},
    {"arabic", "Arabic", "ar"},         {"danish", "Danish", "da"},         {"finnish", "Finnish", "fi"},
    {"norwegian", "Norwegian", "no"},   {"czech", "Czech", "cs"},           {"hindi", "Hindi", "hi"},
    {"indonesian", "Indonesian", "id"}, {"thai", "Thai", "th"},             {"hebrew", "Hebrew", "he"},
    {"irish", "Irish", "ga"},           {"latin", "Latin", "la"},           {"maori", "Maori", "mi"},
    {"catalan", "Catalan", "ca"},       {"hungarian", "Hungarian", "hu"},   {"romanian", "Romanian", "ro"},
    {"tagalog", "Tagalog", "tl"},
}};

const Language* FindLanguage(std::string_view word) {
    for (const auto& l : kLanguages) {
        if (l.name == word) return &l;
    }
    return nullptr;
}

std::string Trim(std::string s) {
    const auto b = s.find_first_not_of(" \t\r\n\"'");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n\"'.");
    return s.substr(b, e - b + 1);
}

}  // namespace

std::optional<TranslateRequest> ParseTranslateRequest(std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.')) n.pop_back();
    // The language is the last word: "... in japanese", "... into french", "... to german".
    const auto lastSpace = n.rfind(' ');
    if (lastSpace == std::string::npos) return std::nullopt;
    const Language* lang = FindLanguage(n.substr(lastSpace + 1));
    if (!lang) return std::nullopt;
    std::string head = n.substr(0, lastSpace);
    if (!(StripSuffix(head, " in") || StripSuffix(head, " into") || StripSuffix(head, " to"))) return std::nullopt;

    static constexpr std::array<std::string_view, 14> kLeads{
        "how do you say ", "how do i say ", "how would you say ", "how would i say ", "how to say ", "how does one say ",
        "translate ",      "say ",          "what is ",          "what's ",          "what are ",  "whats ",
        "can you translate ", "tell me how to say "};
    bool matched = false;
    for (auto lead : kLeads) {
        if (StripPrefix(head, lead)) {
            matched = true;
            break;
        }
    }
    if (!matched || head.empty()) return std::nullopt;
    // "what's the time in japan" isn't a translation (and "japan" isn't a language anyway);
    // "what's the weather in french" makes no sense either: only words and phrases.
    if (AnyWord(head, {"weather", "time", "news", "temperature", "forecast", "capital", "population"})) return std::nullopt;
    StripSuffix(head, " please");
    return TranslateRequest{.text = head, .language = std::string{lang->display}, .code = std::string{lang->code}};
}

std::optional<std::string> TranslateSkill::Reply(const TranslateRequest& r, std::string_view answer) {
    std::string native, sounded;
    for (std::size_t pos = 0; pos <= answer.size();) {
        auto nl = answer.find('\n', pos);
        if (nl == std::string_view::npos) nl = answer.size();
        std::string line = Trim(std::string{answer.substr(pos, nl - pos)});
        pos = nl + 1;
        if (line.empty()) continue;
        std::string low;
        for (char c : line) low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        auto after = [&](std::string_view label) {
            return Trim(line.substr(label.size()));
        };
        if (low.starts_with("say:")) sounded = after("say:");
        else if (low.starts_with("pronounced:")) sounded = after("pronounced:");
        else if (low.starts_with("translation:")) native = after("translation:");
        else if (native.empty()) native = line;
        else if (sounded.empty()) sounded = line;
    }
    if (native.empty()) return std::nullopt;
    if (sounded.empty()) sounded = native;
    return std::format("In {}, {} is: {}.", r.language, r.text, VoiceMark(r.code, native, sounded));
}

std::optional<std::string> TranslateSkill::Handle(std::string_view request) {
    const auto r = ParseTranslateRequest(request);
    if (!r) return std::nullopt;
    const std::string prompt = std::format(
        "Translate this into {0}: \"{1}\"\n"
        "Reply with exactly two lines and nothing else.\n"
        "Line 1: the natural {0} translation, written in {0}'s own script.\n"
        "Line 2: \"Say: \" followed by how to pronounce it, spelled with plain English letters "
        "(romanised, no accents or IPA), so an English speaker reading it aloud sounds right.",
        r->language, r->text);
    auto answer = ask_(prompt, {});
    if (!answer) {
        spdlog::error("translate: {}", answer.error());
        return "Sorry, I couldn't translate that right now.";
    }
    spdlog::debug("translate: model said '{}'", *answer);
    auto reply = Reply(*r, *answer);
    if (!reply) return "Sorry, I couldn't translate that.";
    return reply;
}

}  // namespace hc
