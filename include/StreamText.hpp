#pragma once

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace hc {

/// Cuts a byte stream into lines (NDJSON from Ollama, server-sent events from
/// the Anthropic API), whatever the chunk boundaries. "\r\n" counts as "\n".
class LineSplitter {
public:
    /// Calls onLine for each complete line in chunk; false from onLine stops
    /// early and Feed returns false.
    bool Feed(std::span<const char> chunk, const std::function<bool(std::string_view line)>& onLine);
    /// The unterminated last line, if any.
    [[nodiscard]] std::string Rest() { return std::exchange(partial_, {}); }

private:
    std::string partial_;
};

/// Drops <think>...</think> reasoning from text that arrives in pieces, even
/// when a tag is split between two pieces.
class ThinkFilter {
public:
    /// The visible part of delta (may be empty while inside a think block or
    /// while a possible tag is held back).
    std::string Feed(std::string_view delta);
    /// Anything held back at the end of the stream.
    std::string Finish();

private:
    std::string held_;
    bool inside_ = false;
};

}  // namespace hc
