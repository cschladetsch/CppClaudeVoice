#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace hc {

/// Spots "Hey Computer" in a whisper transcript. Small models mishear the name
/// ("hey cloud", "hey clod", "hey, Claud."), so matching is fuzzy on the name
/// and requires a greeting word immediately before it.
class WakeWordMatcher {
public:
    struct Match {
        std::string remainder;  // what followed the wake phrase, original casing/punctuation
    };

    [[nodiscard]] std::optional<Match> Find(std::string_view transcript) const;

    [[nodiscard]] static bool IsGreeting(std::string_view normalizedWord);
    [[nodiscard]] static bool SoundsLikeAnthropic(std::string_view normalizedWord);
};

/// Lower-cases and keeps only ASCII letters.
std::string NormalizeWord(std::string_view word);
std::size_t EditDistance(std::string_view a, std::string_view b);

/// True for "new conversation", "start over", "forget everything", ...
bool IsResetCommand(std::string_view text);

}  // namespace hc
