#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hc {

inline constexpr std::string_view kDefaultWakeWord = "computer";

/// Spots the wake phrase ("Computer" by default) in a whisper transcript.
/// Small models mishear names ("compuer", "compute her", "commuter"), so the
/// name is matched fuzzily, across up to three words. A two- or three-word
/// phrase ("hey computer") needs its greeting ("hey", "hi", "ok", ...). A
/// one-word phrase must start what was said, or follow a greeting, a filler
/// ("um", "so") or the end of a sentence: "Computer, lights" and "hey
/// computer" wake it, "my computer is slow" doesn't.
class WakeWordMatcher {
public:
    struct Match {
        std::string remainder;  // what followed the wake phrase, original casing/punctuation
    };

    /// phrase: one to three words, e.g. "hey computer", "ok jarvis",
    /// "computer". See ValidateWakeWord.
    explicit WakeWordMatcher(std::string_view phrase = kDefaultWakeWord);

    [[nodiscard]] std::optional<Match> Find(std::string_view transcript) const;
    /// Like Find, plus where in the transcript the phrase starts.
    [[nodiscard]] std::optional<std::pair<std::size_t, Match>> FindAt(std::string_view transcript) const;

    /// True if a (normalized, possibly run-together) word sounds like the name.
    [[nodiscard]] bool SoundsLikeName(std::string_view normalizedWord) const;
    [[nodiscard]] bool IsGreeting(std::string_view normalizedWord) const;

    /// "Computer" / "Hey Computer" - for prompts and messages.
    [[nodiscard]] const std::string& Display() const { return display_; }
    /// "Computer" - how the assistant introduces its own replies.
    [[nodiscard]] const std::string& Name() const { return displayName_; }

private:
    std::string greeting_;  // normalized; empty for a one-word phrase
    std::string name_;      // normalized, words joined: "computer"
    std::vector<std::string> aliases_;
    std::string nameKey_;
    std::string display_;
    std::string displayName_;
};

/// Several wake phrases at once ("hey computer", "ok jarvis"). The earliest
/// one in the transcript wins.
class WakePhrases {
public:
    explicit WakePhrases(const std::vector<std::string>& phrases);
    [[nodiscard]] std::optional<WakeWordMatcher::Match> Find(std::string_view transcript) const;
    /// The first phrase, for messages and the reply label.
    [[nodiscard]] const WakeWordMatcher& Primary() const { return matchers_.front(); }
    /// "Hey Computer. Ok Jarvis." - the whisper initial prompt.
    [[nodiscard]] std::string Prompt() const;

private:
    std::vector<WakeWordMatcher> matchers_;
};

/// A rough phonetic key: c/k/q/ck -> k, ph/v -> f, z -> s, vowels after the
/// first letter dropped, doubles collapsed. "computer", "compuer" and
/// "come pewter" all give "kmptr"-like keys, so any wake phrase gets
/// sound-alike matching, not only those with hand-made alias lists.
std::string SoundKey(std::string_view normalizedWord);

/// Empty if usable, else why not.
std::string ValidateWakeWord(std::string_view phrase);

/// Lower-cases and keeps only ASCII letters.
std::string NormalizeWord(std::string_view word);
std::size_t EditDistance(std::string_view a, std::string_view b);

/// True for "new conversation", "start over", "forget everything", ...
bool IsResetCommand(std::string_view text);

/// "stop", "cancel", "never mind", "shut up", "be quiet", ...: drop it and
/// go back to sleep without a reply.
bool IsStopCommand(std::string_view text);

/// "thanks", "cheers", "that's it", "bye": said into the follow-up window
/// after a reply, it means they are done, not a new question. Also the
/// lone "you" whisper hears in near-silence.
bool IsDismissal(std::string_view text);

/// What whisper "hears" in silence or steady noise: "you", "the", "uh",
/// "[BLANK_AUDIO]", "thanks for watching". Not a question; keep waiting.
bool IsSilenceHallucination(std::string_view text);

/// Reads as carrying on from the last answer ("and tomorrow?", "why?",
/// "what about Paris?", "tell me more"), so it should keep its own words
/// rather than be tidied up out of context.
bool LooksLikeFollowUp(std::string_view text);

}  // namespace hc
