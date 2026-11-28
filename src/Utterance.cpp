#include "Utterance.hpp"

#include <array>
#include <cctype>

namespace hc {
namespace {

constexpr std::array<std::string_view, 15> kLeadIns{
    "please ",      "can you ",     "could you ",       "would you ", "will you ",
    "i want you to ", "i'd like you to ", "go ahead and ", "ok ",        "okay ",
    "just ",        "um ",          "uh ",              "so ",        "and "};
constexpr std::array<std::string_view, 6> kTrailers{" for me please", " for me now", " right now", " for me",
                                                    " please", " now"};

}  // namespace

std::string NormalizeText(std::string_view text) {
    std::string out;
    bool space = false;
    for (char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c) || raw == '.' || raw == '-' || raw == '\'' || raw == '+' || raw == '#') {
            if (space && !out.empty()) out.push_back(' ');
            space = false;
            out.push_back(static_cast<char>(std::tolower(c)));
        } else {
            space = true;
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == '-')) out.pop_back();
    return out;
}

std::string NormalizeRequest(std::string_view text) {
    std::string s = NormalizeText(text);
    StripAllPrefixes(s, kLeadIns);
    for (bool again = true; again;) {
        again = false;
        for (auto t : kTrailers) again |= StripSuffix(s, t);
    }
    return s;
}

bool StripPrefix(std::string& s, std::string_view prefix) {
    if (!s.starts_with(prefix)) return false;
    s.erase(0, prefix.size());
    return true;
}

bool StripSuffix(std::string& s, std::string_view suffix) {
    if (!s.ends_with(suffix)) return false;
    s.erase(s.size() - suffix.size());
    return true;
}

void StripAllPrefixes(std::string& s, std::span<const std::string_view> prefixes) {
    for (bool again = true; again;) {
        again = false;
        for (auto p : prefixes) again |= StripPrefix(s, p);
    }
}

bool HasPhrase(std::string_view s, std::string_view phrase) {
    if (phrase.empty()) return false;
    for (std::size_t pos = s.find(phrase); pos != std::string_view::npos; pos = s.find(phrase, pos + 1)) {
        const bool startOk = pos == 0 || s[pos - 1] == ' ';
        const std::size_t end = pos + phrase.size();
        const bool endOk = end == s.size() || s[end] == ' ' || s[end] == '\'';
        if (startOk && endOk) return true;
    }
    return false;
}

bool HasWord(std::string_view s, std::string_view word) { return HasPhrase(s, word); }

}  // namespace hc
