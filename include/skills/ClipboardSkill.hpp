#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"
#include "skills/Background.hpp"

#include <memory>

namespace hc {

/// "read my clipboard", "what's on the clipboard", and "summarise my
/// clipboard" (by the local DeepSeek, spoken when it's ready).
class ClipboardSkill final : public ISkill {
public:
    ClipboardSkill(std::shared_ptr<Desktop> desktop, AskFn ask);
    std::string_view Name() const override { return "clipboard"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override { return background_.Take(); }
    void Wait() { background_.Wait(); }

private:
    std::shared_ptr<Desktop> desktop_;
    AskFn ask_;
    BackgroundAnswer background_;
};

/// The longest stretch of clipboard text read aloud before we stop and say so.
inline constexpr std::size_t kClipboardReadLimit = 700;

}  // namespace hc
