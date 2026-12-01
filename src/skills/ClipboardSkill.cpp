#include "skills/ClipboardSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "clipboard",
                   .description = "\"read my clipboard\", \"summarise the clipboard\"",
                   .summary = "read or summarise the clipboard",
                   .group = "Your computer",
                   .priority = 64,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<ClipboardSkill>(SystemDesktop(), OllamaAsk(c.config, c.config.ollamaModel));
                   }});

/// Cuts at a sentence or word boundary near `limit`.
std::string Cut(const std::string& text, std::size_t limit) {
    if (text.size() <= limit) return text;
    std::size_t at = text.find_last_of(".!?", limit);
    if (at == std::string::npos || at < limit / 2) at = text.find_last_of(' ', limit);
    if (at == std::string::npos) at = limit;
    return text.substr(0, at + 1);
}

std::string Clean(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '\r') continue;
        out.push_back(c == '\t' ? ' ' : c);
    }
    const auto b = out.find_first_not_of(" \n");
    if (b == std::string::npos) return {};
    const auto e = out.find_last_not_of(" \n");
    return out.substr(b, e - b + 1);
}

}  // namespace

ClipboardSkill::ClipboardSkill(std::shared_ptr<Desktop> desktop, AskFn ask)
    : desktop_(std::move(desktop)), ask_(std::move(ask)) {}

std::optional<std::string> ClipboardSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (!HasWord(n, "clipboard")) return std::nullopt;
    const bool summarise = AnyWord(n, {"summarise", "summarize", "summary", "sum", "tldr", "gist", "explain"});
    const bool read = AnyWord(n, {"read", "what's", "what", "say", "tell", "show"});
    if (!summarise && !read) return std::nullopt;

    auto text = desktop_->ClipboardText();
    if (!text) {
        spdlog::warn("clipboard: {}", text.error());
        return "Sorry, I couldn't read the clipboard.";
    }
    const std::string clip = Clean(*text);
    if (clip.empty()) return "The clipboard is empty, or it holds something that isn't text.";

    if (summarise) {
        if (clip.size() < 200) return std::format("It's short, so here it is: {}", clip);
        const std::string prompt = std::format(
            "Summarise the following text in two or three short spoken sentences. Plain text only, no lists or "
            "markdown.\n\n{}",
            clip.substr(0, 24000));
        const bool started = background_.Start([ask = ask_, prompt] {
            auto summary = ask(prompt, {});
            if (!summary) {
                spdlog::error("clipboard summary: {}", summary.error());
                return std::string{"Sorry, I couldn't summarise the clipboard."};
            }
            return std::format("Here's the gist of your clipboard. {}", *summary);
        });
        return started ? "Reading it now." : "I'm still working on the last one.";
    }

    if (clip.size() <= kClipboardReadLimit) return std::format("Your clipboard says: {}", clip);
    return std::format("Your clipboard is long, so here's the start: {} Say summarise my clipboard for the gist.",
                       Cut(clip, kClipboardReadLimit));
}

}  // namespace hc
