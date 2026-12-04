#pragma once

#include "StateFile.hpp"

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// Things you asked it to remember ("remember that my car is on level 3"),
/// kept across restarts and given to the LLM with every question, so "where
/// did I park?" gets an answer days later. Thread-safe.
class Memory {
public:
    explicit Memory(StateFile file = {}, std::size_t maxFacts = 100);

    /// Adds a fact in the person's own words; repeats are ignored. The
    /// oldest go once there are more than maxFacts.
    void Add(std::string fact);
    /// Forgets the facts that share the meaningful words of `about` ("my
    /// car" forgets "my car is on level 3"). Returns how many went.
    std::size_t Forget(std::string_view about);
    void Clear();
    [[nodiscard]] std::vector<std::string> Facts() const;

    /// The part of the LLM's system prompt that lists the facts; "" when
    /// there are none.
    [[nodiscard]] std::string PromptSection() const;

private:
    void Save() const;  // with mutex_ held

    StateFile file_;
    std::size_t maxFacts_;
    mutable std::mutex mutex_;
    std::vector<std::string> facts_;
};

}  // namespace hc
