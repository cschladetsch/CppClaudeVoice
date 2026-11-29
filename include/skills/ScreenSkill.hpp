#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"
#include "skills/Background.hpp"

#include <filesystem>
#include <memory>

namespace hc {

/// "take a screenshot" saves a PNG of every screen to the pictures folder;
/// "what's on my screen", "read the error on my screen" shows a screenshot
/// to a local Ollama vision model (--vision-model, default qwen2.5vl:7b)
/// and speaks its answer when it's ready.
class ScreenSkill final : public ISkill {
public:
    ScreenSkill(std::shared_ptr<Desktop> desktop, std::filesystem::path folder, ClockSource clock, AskFn askVision,
                std::string visionModel);
    std::string_view Name() const override { return "screen"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override { return background_.Take(); }
    void Wait() { background_.Wait(); }

private:
    std::filesystem::path Stamped(std::string_view prefix) const;

    std::shared_ptr<Desktop> desktop_;
    std::filesystem::path folder_;
    ClockSource clock_;
    AskFn ask_;
    std::string visionModel_;
    BackgroundAnswer background_;
};

bool IsScreenshotRequest(std::string_view normalizedRequest);
bool IsScreenQuestion(std::string_view normalizedRequest);

}  // namespace hc
