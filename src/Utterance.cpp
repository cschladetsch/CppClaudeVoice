#include "Utterance.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <ranges>

namespace hc {
namespace {

constexpr std::array<std::string_view, 15> kLeadIns{
    "please ",      "can you ",     "could you ",       "would you ", "will you ",
    "i want you to ", "i'd like you to ", "go ahead and ", "ok ",        "okay ",
    "just ",        "um ",          "uh ",              "so ",        "and "};
constexpr std::array<std::string_view, 6> kTrailers{" for me please", " for me now", " right now", " for me",
                                                    " please", " now"};


std::optional<int> SmallNumber(std::string_view w) {
    static constexpr std::array<std::string_view, 20> kOnes{
        "zero",    "one",     "two",       "three",    "four",     "five",    "six",
        "seven",   "eight",   "nine",      "ten",      "eleven",   "twelve",  "thirteen",
        "fourteen", "fifteen", "sixteen",  "seventeen", "eighteen", "nineteen"};
    for (std::size_t i = 0; i < kOnes.size(); ++i) {
        if (kOnes[i] == w) return static_cast<int>(i);
    }
    return std::nullopt;
}

std::optional<int> Tens(std::string_view w) {
    static constexpr std::array<std::string_view, 8> kTens{"twenty", "thirty",  "forty",  "fifty",
                                                           "sixty",  "seventy", "eighty", "ninety"};
    for (std::size_t i = 0; i < kTens.size(); ++i) {
        if (kTens[i] == w) return static_cast<int>(20 + 10 * i);
    }
    return std::nullopt;
}

bool At(const std::vector<std::string>& t, std::size_t i, std::string_view w) { return i < t.size() && t[i] == w; }

}  // namespace

std::string NormalizeText(std::string_view text) {
    std::string out;
    bool space = false;
    for (char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c) || raw == '.' || raw == '-' || raw == '\'' || raw == '+' || raw == '#' || raw == '%') {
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

std::vector<std::string> SplitWords(std::string_view s) {
    std::vector<std::string> out;
    for (auto w : s | std::views::split(' ')) {
        if (!std::ranges::empty(w)) out.emplace_back(w.begin(), w.end());
    }
    return out;
}

bool AnyWord(std::string_view s, std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(words, [&](std::string_view w) { return HasWord(s, w); });
}

bool AnyPhrase(std::string_view s, std::initializer_list<std::string_view> phrases) {
    return std::ranges::any_of(phrases, [&](std::string_view p) { return HasPhrase(s, p); });
}

bool OneOf(std::string_view s, std::initializer_list<std::string_view> options) {
    return std::ranges::contains(options, s);
}


std::optional<SpokenNumber> ParseNumberAt(const std::vector<std::string>& t, std::size_t i) {
    if (i >= t.size()) return std::nullopt;
    const std::string& w = t[i];
    if (w == "half" && (At(t, i + 1, "a") || At(t, i + 1, "an"))) return SpokenNumber{0.5, i + 2};
    if ((w == "a" || w == "an") && At(t, i + 1, "couple") && At(t, i + 2, "of")) return SpokenNumber{2, i + 3};
    if (w == "couple" && At(t, i + 1, "of")) return SpokenNumber{2, i + 2};
    if (w == "a" || w == "an") {
        if (At(t, i + 1, "hundred")) return SpokenNumber{100, i + 2};
        return SpokenNumber{1, i + 1};
    }
    if (!w.empty() && std::isdigit(static_cast<unsigned char>(w.front()))) {
        double v = 0;
        auto [p, ec] = std::from_chars(w.data(), w.data() + w.size(), v);
        if (ec != std::errc{} || p != w.data() + w.size()) return std::nullopt;
        return SpokenNumber{v, i + 1};
    }
    double v = 0;
    std::size_t next = i;
    if (auto tens = Tens(w)) {
        v = *tens;
        next = i + 1;
        if (next < t.size()) {
            if (auto ones = SmallNumber(t[next]); ones && *ones > 0 && *ones < 10) {
                v += *ones;
                ++next;
            }
        }
    } else if (auto small = SmallNumber(w)) {
        v = *small;
        next = i + 1;
    } else {
        return std::nullopt;
    }
    if (At(t, next, "hundred")) {
        v *= 100;
        ++next;
    }
    return SpokenNumber{v, next};
}


}  // namespace hc
