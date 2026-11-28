#pragma once

#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// Lower-cases, keeps letters, digits, '.', '-', '+', '#', '%' and apostrophes, collapses
/// everything else to single spaces and drops a sentence-final period.
/// "Hey, what's the WEATHER?" -> "hey what's the weather"
std::string NormalizeText(std::string_view text);

/// NormalizeText, then strips polite lead-ins ("please", "can you", ...)
/// and trailers ("for me", "please", "now") so skills see the bare request.
std::string NormalizeRequest(std::string_view text);

bool StripPrefix(std::string& s, std::string_view prefix);
bool StripSuffix(std::string& s, std::string_view suffix);
/// Strips any of the prefixes repeatedly until none applies.
void StripAllPrefixes(std::string& s, std::span<const std::string_view> prefixes);

/// True if `word` appears in s as a whole space-separated word.
bool HasWord(std::string_view s, std::string_view word);
/// True if `phrase` appears in s on word boundaries.
bool HasPhrase(std::string_view s, std::string_view phrase);

bool AnyWord(std::string_view s, std::initializer_list<std::string_view> words);
bool AnyPhrase(std::string_view s, std::initializer_list<std::string_view> phrases);
bool OneOf(std::string_view s, std::initializer_list<std::string_view> options);

/// Space-separated words.
std::vector<std::string> SplitWords(std::string_view s);

/// A number spoken at words[i]: "5", "1.5", "twenty five", "a", "an",
/// "half a(n)", "a couple of", "one hundred". next is the first word after it.
struct SpokenNumber {
    double value;
    std::size_t next;
};
std::optional<SpokenNumber> ParseNumberAt(const std::vector<std::string>& words, std::size_t i);

}  // namespace hc
