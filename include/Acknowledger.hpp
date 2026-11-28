#pragma once

#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace hc {

/// Picks the spoken reply to a bare wake word ("Yes?", "Go ahead."): random,
/// but never the same one twice in a row.
class Acknowledger {
public:
    explicit Acknowledger(std::vector<std::string> phrases, std::uint32_t seed = std::random_device{}());
    /// "" when there are no phrases (chime only).
    [[nodiscard]] std::string Next();
    [[nodiscard]] const std::vector<std::string>& Phrases() const { return phrases_; }

private:
    std::vector<std::string> phrases_;
    std::mt19937 rng_;
    std::size_t last_ = static_cast<std::size_t>(-1);
};

}  // namespace hc
