#include "Memory.hpp"

#include "ChatBackend.hpp"

#include <algorithm>
#include <cctype>
#include <format>

namespace hc {
namespace {

std::vector<std::string> KeyWords(std::string_view s) {
    static constexpr std::string_view kSkip[] = {"a",  "an",  "the", "is",  "are", "was", "my",   "i",  "me",
                                                 "to", "of",  "in",  "on",  "at",  "it",  "that", "and", "about",
                                                 "do", "for", "be",  "has", "have", "its", "this"};
    std::vector<std::string> out;
    std::string w;
    auto flush = [&] {
        if (!w.empty() && std::ranges::find(kSkip, w) == std::end(kSkip)) out.push_back(w);
        w.clear();
    };
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '\'') {
            w.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else {
            flush();
        }
    }
    flush();
    return out;
}

std::string Lower(std::string_view s) {
    std::string out;
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

}  // namespace

Memory::Memory(StateFile file, std::size_t maxFacts) : file_(std::move(file)), maxFacts_(maxFacts) {
    const auto saved = file_.Load();
    if (!saved.is_array()) return;
    for (const auto& f : saved) {
        if (f.is_string() && !f.get<std::string>().empty()) facts_.push_back(f.get<std::string>());
    }
}

void Memory::Save() const { file_.Save(nlohmann::json(facts_)); }

void Memory::Add(std::string fact) {
    while (!fact.empty() && (std::isspace(static_cast<unsigned char>(fact.back())) || fact.back() == '.')) fact.pop_back();
    if (fact.empty()) return;
    std::scoped_lock lock{mutex_};
    const std::string key = Lower(fact);
    if (std::ranges::any_of(facts_, [&](const std::string& f) { return Lower(f) == key; })) return;
    facts_.push_back(std::move(fact));
    while (facts_.size() > maxFacts_) facts_.erase(facts_.begin());
    Save();
}

std::size_t Memory::Forget(std::string_view about) {
    const auto want = KeyWords(about);
    if (want.empty()) return 0;
    std::scoped_lock lock{mutex_};
    const auto removed = std::erase_if(facts_, [&](const std::string& f) {
        const auto have = KeyWords(f);
        return std::ranges::all_of(want, [&](const std::string& w) { return std::ranges::contains(have, w); });
    });
    if (removed > 0) Save();
    return removed;
}

void Memory::Clear() {
    std::scoped_lock lock{mutex_};
    facts_.clear();
    Save();
}

std::vector<std::string> Memory::Facts() const {
    std::scoped_lock lock{mutex_};
    return facts_;
}

std::string Memory::PromptSection() const {
    std::scoped_lock lock{mutex_};
    if (facts_.empty()) return {};
    std::string out =
        "\n\nThings the user asked you to remember, in their own words (\"I\" and \"my\" mean the user). "
        "Use them when they help; don't recite them unprompted:";
    for (const auto& f : facts_) out += std::format("\n- {}", f);
    return out;
}

std::string ChatBackend::Model() const {
    std::scoped_lock lock{settingsMutex_};
    return model_;
}

void ChatBackend::SetModel(std::string model) {
    {
        std::scoped_lock lock{settingsMutex_};
        model_ = std::move(model);
    }
    ModelChanged();
}

void ChatBackend::SetSystemPrompt(std::string prompt) {
    std::scoped_lock lock{settingsMutex_};
    systemPrompt_ = std::move(prompt);
}

std::string ChatBackend::SystemPrompt() const {
    std::scoped_lock lock{settingsMutex_};
    return systemPrompt_;
}

std::string ChatBackend::WithMemory(const std::string& systemPrompt) const {
    if (!memory_) return systemPrompt;
    return systemPrompt + memory_->PromptSection();
}

}  // namespace hc
