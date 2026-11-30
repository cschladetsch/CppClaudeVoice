#pragma once

#include <cstddef>

#include <nlohmann/json.hpp>

namespace hc {

/// Drops the oldest user/assistant pairs from a chat history (an array of
/// {"role", "content"} messages) until at most maxTurns pairs remain, so a
/// long conversation neither outgrows the context window nor slows every
/// reply. maxTurns 0 keeps everything.
inline void TrimHistory(nlohmann::json& history, std::size_t maxTurns) {
    if (maxTurns == 0 || !history.is_array()) return;
    while (history.size() > 2 * maxTurns) history.erase(history.begin(), history.begin() + 2);
}

}  // namespace hc
