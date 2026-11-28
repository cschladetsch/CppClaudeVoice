#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

inline constexpr std::string_view kDefaultWakeWord = "hey computer";

/// Spots the wake phrase ("Hey Computer" by default) in a whisper transcript.
/// Small models mishear names ("hey compuer", "hey, compute her", "hey
/// commuter"), so the name is matched fuzzily, across up to three words,
/// and must follow a greeting ("hey", "hi", "ok", ...) unless the phrase is
/// a single word.
class WakeWordMatcher {
public:
    struct Match {
        std::string remainder;  // what followed the wake phrase, original casing/punctuation
    };

    /// phrase: one to three words, e.g. "hey computer", "ok jarvis",
    /// "computer". See ValidateWakeWord.
    explicit WakeWordMatcher(std::string_view phrase = kDefaultWakeWord);

    [[nodiscard]] std::optional<Match> Find(std::string_view transcript) const;

    /// True if a (normalized, possibly run-together) word sounds like the name.
    [[nodiscard]] bool SoundsLikeName(std::string_view normalizedWord) const;
    [[nodiscard]] bool IsGreeting(std::string_view normalizedWord) const;

    /// "Hey Computer" - for prompts and messages.
    [[nodiscard]] const std::string& Display() const { return display_; }
    /// "Computer" - how the assistant introduces its own replies.
    [[nodiscard]] const std::string& Name() const { return displayName_; }

private:
    std::string greeting_;  // normalized; empty for a one-word phrase
    std::string name_;      // normalized, words joined: "computer"
    std::vector<std::string> aliases_;
    std::string display_;
    std::string displayName_;
};

/// Empty if usable, else why not.
std::string ValidateWakeWord(std::string_view phrase);

/// Lower-cases and keeps only ASCII letters.
std::string NormalizeWord(std::string_view word);
std::size_t EditDistance(std::string_view a, std::string_view b);

/// True for "new conversation", "start over", "forget everything", ...
bool IsResetCommand(std::string_view text);

}  // namespace hc
