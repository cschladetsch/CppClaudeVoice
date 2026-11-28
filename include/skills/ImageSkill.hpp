#pragma once

#include "ImageGen.hpp"
#include "Skill.hpp"

#include <filesystem>
#include <mutex>
#include <thread>

namespace hc {

/// "draw a cat on a skateboard", "make me a picture of a lighthouse at
/// night", "generate an image of ...". Pictures are made on a worker thread
/// (a few seconds to a minute), saved as PNGs, opened, and announced through
/// Poll: "Here's your picture of a cat on a skateboard."
class ImageSkill final : public ISkill {
public:
    using OpenFn = std::function<void(const std::filesystem::path&)>;

    ImageSkill(ImageGenerator generate, std::filesystem::path outputDir, ClockSource clock, OpenFn open);
    ~ImageSkill() override;

    std::string_view Name() const override { return "image"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override;

    /// Blocks until the current picture is done (tests).
    void Wait();

private:
    void Work(std::string subject, ImageJob job);

    ImageGenerator generate_;
    std::filesystem::path outputDir_;
    ClockSource clock_;
    OpenFn open_;

    std::mutex mutex_;
    bool busy_ = false;
    std::string subject_;
    std::vector<std::string> announcements_;
    std::jthread worker_;
};

/// What to draw, or nullopt if this isn't a picture request. "" means a
/// picture request without a subject ("draw something" still has one).
std::optional<std::string> ParseImageRequest(std::string_view normalizedRequest);

/// "2026-11-28_181502-a-cat-on-a-skateboard.png"
std::string ImageFileName(std::string_view subject, const std::tm& when);

}  // namespace hc
