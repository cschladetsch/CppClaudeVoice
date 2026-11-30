#include "WakeWord.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <ranges>
#include <utility>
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

namespace {

constexpr std::array<std::string_view, 10> kGreetings{"hey", "hi",   "hay", "heya",  "hei",
                                                      "ok",  "okay", "yo",  "hello", "hej"};

/// Known whisper mishearings, beyond what edit distance catches. Multi-word
/// ones are stored run together ("come pewter" -> "comepewter").
struct KnownName {
    std::string_view name;
    std::initializer_list<std::string_view> aliases;
};
const std::array<KnownName, 1> kKnownNames{{
    {"computer", {"computers", "compuer", "komputer", "compooter", "computa", "computah", "computor", "commuter",
                  "comepewter", "compewter", "comeputer", "computeher", "calmputer"}},
}};

std::vector<std::string> SplitWords(std::string_view text) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == ',') {
            if (!cur.empty()) out.push_back(std::exchange(cur, {}));
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string TitleCase(std::string_view word) {
    std::string out{word};
    if (!out.empty()) out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

bool SameSound(char a, char b) {
    if (a == b) return true;
    return (a == 'c' && b == 'k') || (a == 'k' && b == 'c');
}

}  // namespace

std::string ValidateWakeWord(std::string_view phrase) {
    const auto words = SplitWords(phrase);
    if (words.empty() || words.size() > 3) return "the wake word must be one to three words";
    for (const auto& w : words) {
        if (NormalizeWord(w).size() != w.size()) return std::format("'{}' must contain only letters", w);
    }
    std::string name;
    for (std::size_t i = words.size() == 1 ? 0 : 1; i < words.size(); ++i) name += NormalizeWord(words[i]);
    if (name.size() < 4) return "the name part of the wake word needs at least four letters";
    return {};
}

WakeWordMatcher::WakeWordMatcher(std::string_view phrase) {
    auto words = SplitWords(phrase);
    if (words.empty()) words = SplitWords(kDefaultWakeWord);
    std::size_t first = 0;
    if (words.size() > 1) {
        greeting_ = NormalizeWord(words[0]);
        first = 1;
    }
    for (std::size_t i = first; i < words.size(); ++i) {
        name_ += NormalizeWord(words[i]);
        displayName_ += (displayName_.empty() ? "" : " ") + TitleCase(NormalizeWord(words[i]));
    }
    display_ = greeting_.empty() ? displayName_ : TitleCase(greeting_) + " " + displayName_;
    nameKey_ = SoundKey(name_);
    for (const auto& known : kKnownNames) {
        if (known.name == name_) aliases_.assign(known.aliases.begin(), known.aliases.end());
    }
}

namespace {

/// What may come just before a one-word wake phrase without it being
/// ordinary speech ("um, computer", "so computer"). Greetings count too.
constexpr std::array<std::string_view, 12> kFillers{"um", "umm", "uh", "er", "erm", "so", "oh", "right",
                                                    "alright", "well", "and", "now"};

bool EndsSentence(std::string_view rawWord) {
    while (!rawWord.empty() && (rawWord.back() == '"' || rawWord.back() == '\'' || rawWord.back() == ')')) {
        rawWord.remove_suffix(1);
    }
    return !rawWord.empty() && (rawWord.back() == '.' || rawWord.back() == '!' || rawWord.back() == '?');
}

}  // namespace

bool WakeWordMatcher::IsGreeting(std::string_view w) const {
    // No bare "a": "a computer" is ordinary speech.
    if (std::ranges::contains(kGreetings, w)) return true;
    return !greeting_.empty() && w.size() >= 2 && EditDistance(w, greeting_) <= (greeting_.size() > 4 ? 1u : 0u);
}

bool WakeWordMatcher::SoundsLikeName(std::string_view w) const {
    if (w == name_ || std::ranges::contains(aliases_, w)) return true;
    if (w.size() < 4 || !SameSound(w.front(), name_.front())) return false;
    // Long names tolerate two slips ("computeher"), short ones one ("clause").
    const std::size_t tolerance = name_.size() >= 7 ? 2 : 1;
    if (EditDistance(w, name_) <= tolerance) return true;
    // Sound-alike: same consonant skeleton give or take one sound.
    const std::string key = SoundKey(w);
    return nameKey_.size() >= 4 && key.size() + 1 >= nameKey_.size() && key.size() <= nameKey_.size() + 1 &&
           EditDistance(key, nameKey_) <= 1;
}

std::string SoundKey(std::string_view w) {
    std::string out;
    for (std::size_t i = 0; i < w.size(); ++i) {
        char c = w[i];
        const char next = i + 1 < w.size() ? w[i + 1] : '\0';
        if (c == 'p' && next == 'h') {
            c = 'f';
            ++i;
        } else if (c == 'c' && next == 'k') {
            c = 'k';
            ++i;
        } else if (c == 'c' || c == 'q') {
            c = 'k';
        } else if (c == 'v') {
            c = 'f';
        } else if (c == 'z') {
            c = 's';
        } else if (c == 'w' || c == 'h' || c == 'y') {
            if (i == 0) out.push_back(c);
            continue;  // semi-vowels and h carry little
        }
        const bool vowel = c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
        if (vowel && i > 0) continue;
        if (!out.empty() && out.back() == c) continue;
        out.push_back(c);
    }
    return out;
}

WakePhrases::WakePhrases(const std::vector<std::string>& phrases) {
    for (const auto& p : phrases) matchers_.emplace_back(p);
    if (matchers_.empty()) matchers_.emplace_back(kDefaultWakeWord);
}

std::optional<WakeWordMatcher::Match> WakePhrases::Find(std::string_view transcript) const {
    std::optional<std::pair<std::size_t, WakeWordMatcher::Match>> best;
    for (const auto& m : matchers_) {
        auto hit = m.FindAt(transcript);
        if (hit && (!best || hit->first < best->first)) best = std::move(hit);
    }
    if (!best) return std::nullopt;
    return std::move(best->second);
}

std::string WakePhrases::Prompt() const {
    std::string out;
    for (const auto& m : matchers_) out += (out.empty() ? "" : " ") + m.Display() + ".";
    return out;
}

std::optional<WakeWordMatcher::Match> WakeWordMatcher::Find(std::string_view transcript) const {
    auto hit = FindAt(transcript);
    if (!hit) return std::nullopt;
    return std::move(hit->second);
}

std::optional<std::pair<std::size_t, WakeWordMatcher::Match>> WakeWordMatcher::FindAt(std::string_view transcript) const {
    // Words as views into the transcript; commas separate too ("Hey,Computer").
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

    auto remainderAfter = [&](std::size_t firstWord, std::size_t last) {
        const auto end = static_cast<std::size_t>(words[last].data() + words[last].size() - transcript.data());
        std::string_view rest = transcript.substr(end);
        const auto first = rest.find_first_not_of(" \t\r\n,.!?;:-");
        rest = first == std::string_view::npos ? std::string_view{} : rest.substr(first);
        const auto at = static_cast<std::size_t>(words[firstWord].data() - transcript.data());
        return std::pair{at, Match{.remainder = std::string{rest}}};
    };

    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string w = NormalizeWord(words[i]);
        if (w.empty()) continue;
        const bool needGreeting = !greeting_.empty();
        bool greeted = false;
        if (needGreeting) {
            greeted = i > 0 && IsGreeting(NormalizeWord(words[i - 1]));
        } else {
            // A lone name must open the utterance (or a sentence), not sit
            // inside one: "Computer, lights" yes, "my computer is slow" no.
            const std::string prev = i > 0 ? NormalizeWord(words[i - 1]) : std::string{};
            greeted = i == 0 || EndsSentence(words[i - 1]) || IsGreeting(prev) || std::ranges::contains(kFillers, prev);
        }

        if (greeted) {
            // The name may be split by the recogniser: "compute her", "come pewter".
            std::string joined;
            std::optional<std::size_t> best;
            std::size_t bestScore = 0;
            for (std::size_t k = i; k < std::min(words.size(), i + 3); ++k) {
                joined += NormalizeWord(words[k]);
                if (joined.size() > name_.size() + 3) break;
                if (!SoundsLikeName(joined)) continue;
                // "Computers are nice" is talk about computers, not to one.
                if (!needGreeting && !(i > 0 && IsGreeting(NormalizeWord(words[i - 1]))) && joined == name_ + "s") {
                    continue;
                }
                // Exact or known mishearing beats a fuzzy one; ties keep the shorter.
                const bool known = joined == name_ || std::ranges::contains(aliases_, joined);
                const std::size_t score = known ? 0 : EditDistance(joined, name_);
                if (!best || score < bestScore) {
                    best = k;
                    bestScore = score;
                }
            }
            if (best) return remainderAfter(i > 0 && needGreeting ? i - 1 : i, *best);
        }
        // Run-together forms: "heycomputer", "okcomputer".
        {  // also for a one-word phrase: "heycomputer" is "hey computer"
            for (std::string_view g : {std::string_view{greeting_}, std::string_view{"hey"}, std::string_view{"hi"},
                                       std::string_view{"hay"}, std::string_view{"ok"}, std::string_view{"okay"}}) {
                if (!g.empty() && w.size() > g.size() + 3 && w.starts_with(g) && SoundsLikeName(std::string_view{w}.substr(g.size()))) {
                    return remainderAfter(i, i);
                }
            }
        }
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

namespace hc {

namespace {

/// Lower-case words only, without polite lead-ins and trailers.
std::string CommandWords(std::string_view text) {
    std::string norm;
    for (char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalpha(u) || c == ' ' || c == '\'') norm.push_back(static_cast<char>(std::tolower(u)));
    }
    std::string words;  // collapse spaces
    for (const auto& w : norm | std::views::split(' ')) {
        if (w.empty()) continue;
        if (!words.empty()) words += ' ';
        words.append(w.begin(), w.end());
    }
    for (std::string_view lead : {"okay ", "ok ", "please ", "just ", "oh "}) {
        if (words.starts_with(lead)) words.erase(0, lead.size());
    }
    for (std::string_view tail : {" please", " now", " thanks", " thank you", " for now", " for a while"}) {
        if (words.ends_with(tail)) words.erase(words.size() - tail.size());
    }
    return words;
}

}  // namespace

bool IsStopCommand(std::string_view text) {
    const std::string words = CommandWords(text);
    static constexpr std::array<std::string_view, 15> kPhrases{
        "stop",        "stop it",     "stop talking", "cancel",     "never mind", "nevermind", "shut up", "be quiet",
        "quiet",       "enough",      "that's enough", "that's all", "forget it",  "nothing",   "hush"};
    return std::ranges::find(kPhrases, words) != kPhrases.end();
}

bool IsDismissal(std::string_view text) {
    std::string words = CommandWords(text);
    if (words.ends_with(" computer")) words.erase(words.size() - 9);
    static constexpr std::array<std::string_view, 17> kPhrases{
        "thanks", "thank you", "thank you very much", "thanks a lot", "cheers", "no thanks", "no thank you",
        "that's it", "that's great", "great", "perfect", "lovely", "bye", "goodbye", "see you", "you", "ta"};
    return std::ranges::find(kPhrases, words) != kPhrases.end();
}

bool IsSilenceHallucination(std::string_view text) {
    const std::string words = CommandWords(text);
    if (words.empty()) return true;
    static constexpr std::array<std::string_view, 21> kPhrases{
        "you", "the", "a", "i", "it", "so", "oh", "uh", "um", "hmm", "mm", "ah", "huh", "blank audio",
        "blankaudio", "silence", "music", "applause", "thanks for watching", "thank you for watching",
        "please subscribe"};
    return std::ranges::find(kPhrases, words) != kPhrases.end();
}

bool LooksLikeFollowUp(std::string_view text) {
    const std::string words = CommandWords(text);
    static constexpr std::array<std::string_view, 12> kLeads{
        "and ", "what about ", "how about ", "but ", "so ", "then ", "why ", "what else", "tell me more",
        "go on", "are you sure", "what do you mean"};
    for (std::string_view whole : {"and", "why", "how", "more", "really", "why not", "how come"}) {
        if (words == whole) return true;
    }
    return std::ranges::any_of(kLeads, [&](std::string_view l) { return words.starts_with(l); });
}

}  // namespace hc
