#include "WakeWord.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <ranges>
#include <vector>

namespace hc {

std::string NormalizeWord(std::string_view word) {
    std::string out;
    for (char c : word) {
        if (std::isalpha(static_cast<unsigned char>(c))) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::size_t EditDistance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diag = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t up = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diag = up;
        }
    }
    return row[b.size()];
}

bool WakeWordMatcher::IsGreeting(std::string_view w) {
    // No bare "a": "a cloud" is ordinary speech.
    static constexpr std::array<std::string_view, 10> kGreetings{"hey", "hi",   "hay", "heya",  "hei",
                                                                 "ok",  "okay", "yo",  "hello", "hej"};
    return std::ranges::contains(kGreetings, w);
}

bool WakeWordMatcher::SoundsLikeAnthropic(std::string_view w) {
    static constexpr std::array<std::string_view, 12> kAliases{"anthropic", "claud", "clod",  "cloud",  "clawed", "clawd",
                                                               "klaud",  "klod",  "anthropics", "clowd", "clode", "claudy"};
    if (std::ranges::contains(kAliases, w)) return true;
    return w.size() >= 4 && w.starts_with("cl") && EditDistance(w, "anthropic") <= 1;
}

std::optional<WakeWordMatcher::Match> WakeWordMatcher::Find(std::string_view transcript) const {
    // Split on whitespace, but treat commas and periods as separators too so
    // "Hey,Anthropic" still yields two words.
    std::vector<std::string_view> words;
    std::size_t start = std::string_view::npos;
    auto isSep = [](char c) { return std::isspace(static_cast<unsigned char>(c)) || c == ','; };
    for (std::size_t i = 0; i <= transcript.size(); ++i) {
        const bool sep = i == transcript.size() || isSep(transcript[i]);
        if (!sep && start == std::string_view::npos) start = i;
        if (sep && start != std::string_view::npos) {
            words.push_back(transcript.substr(start, i - start));
            start = std::string_view::npos;
        }
    }

    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string w = NormalizeWord(words[i]);
        bool hit = false;
        if (i > 0 && SoundsLikeAnthropic(w) && IsGreeting(NormalizeWord(words[i - 1]))) hit = true;
        // Run-together forms: "heyanthropic", "hiclaud".
        for (std::string_view g : {"hey", "hi", "hay"}) {
            if (w.size() > g.size() && w.starts_with(g) && SoundsLikeAnthropic(std::string_view{w}.substr(g.size()))) hit = true;
        }
        if (!hit) continue;

        // Remainder: everything in the original text after this word.
        const auto end = static_cast<std::size_t>(words[i].data() + words[i].size() - transcript.data());
        std::string_view rest = transcript.substr(end);
        const auto first = rest.find_first_not_of(" \t\r\n,.!?;:-");
        rest = first == std::string_view::npos ? std::string_view{} : rest.substr(first);
        return Match{.remainder = std::string{rest}};
    }
    return std::nullopt;
}

bool IsResetCommand(std::string_view text) {
    std::string norm;
    for (char c : text) {
        if (std::isalpha(static_cast<unsigned char>(c)) || c == ' ') norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    static constexpr std::array<std::string_view, 6> kPhrases{"new conversation", "start over", "start a new chat",
                                                              "forget everything", "reset the conversation",
                                                              "clear the conversation"};
    return std::ranges::any_of(kPhrases, [&](std::string_view p) { return norm.find(p) != std::string::npos; });
}

}  // namespace hc
