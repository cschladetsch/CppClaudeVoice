#include "Acknowledger.hpp"

namespace hc {

Acknowledger::Acknowledger(std::vector<std::string> phrases, std::uint32_t seed)
    : phrases_(std::move(phrases)), rng_(seed) {}

std::string Acknowledger::Next() {
    if (phrases_.empty()) return {};
    if (phrases_.size() == 1) return phrases_.front();
    // Draw from the others: uniform over n-1 choices, skipping the last one.
    std::uniform_int_distribution<std::size_t> pick(0, phrases_.size() - (last_ < phrases_.size() ? 2 : 1));
    std::size_t i = pick(rng_);
    if (last_ < phrases_.size() && i >= last_) ++i;
    last_ = i;
    return phrases_[i];
}

}  // namespace hc
