#include "skills/ScreenSkill.hpp"

#include "ImageGen.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <format>
#include <fstream>
#include <iterator>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "screen",
                   .description = "\"take a screenshot\", \"what's on my screen\" (local vision model)",
                   .summary = "take a screenshot or describe the screen",
                   .group = "Your computer",
                   .priority = 75,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<ScreenSkill>(SystemDesktop(), c.config.imageDir.value_or(DefaultImageDir()),
                                                            c.clock, OllamaAsk(c.config, c.config.visionModel),
                                                            c.config.visionModel);
                   }});

}  // namespace

bool IsScreenshotRequest(std::string_view n) {
    return OneOf(n, {"screenshot", "take a screenshot", "take screenshot", "grab a screenshot", "capture the screen",
                     "capture my screen", "screen capture", "take a screen capture", "screenshot this",
                     "screenshot the screen", "save the screen", "save a screenshot", "make a screenshot",
                     "take a picture of the screen", "take a picture of my screen", "snap the screen"});
}

bool IsScreenQuestion(std::string_view n) {
    if (OneOf(n, {"what am i looking at", "what do you see", "look at this", "what's this on my screen",
                  "describe what you see"})) {
        return true;
    }
    return AnyPhrase(n, {"my screen", "the screen", "on screen", "this screen", "my monitor", "my display"}) &&
           AnyWord(n, {"what", "what's", "describe", "read", "look", "explain", "see", "tell", "summarise", "summarize",
                       "which", "who", "how", "why", "is", "does"}) &&
           !AnyWord(n, {"brightness", "resolution", "clean", "cleaning", "buy", "size", "dim", "brighter"});
}

ScreenSkill::ScreenSkill(std::shared_ptr<Desktop> desktop, std::filesystem::path folder, ClockSource clock,
                         AskFn askVision, std::string visionModel)
    : desktop_(std::move(desktop)),
      folder_(std::move(folder)),
      clock_(std::move(clock)),
      ask_(std::move(askVision)),
      visionModel_(std::move(visionModel)) {}

std::filesystem::path ScreenSkill::Stamped(std::string_view prefix) const {
    const std::tm t = clock_.local(clock_.now());
    return folder_ / std::format("{}-{:04}-{:02}-{:02}_{:02}{:02}{:02}.png", prefix, t.tm_year + 1900, t.tm_mon + 1,
                                 t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
}

std::optional<std::string> ScreenSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (IsScreenshotRequest(n)) {
        const auto png = Stamped("screenshot");
        if (auto ok = desktop_->SaveScreenshot(png); !ok) {
            spdlog::warn("screenshot: {}", ok.error());
            return "Sorry, I couldn't take a screenshot.";
        }
        spdlog::info("screenshot saved to {}", png.string());
        return "Screenshot saved to your pictures folder.";
    }
    if (!IsScreenQuestion(n)) return std::nullopt;
    if (background_.Busy()) return "I'm still looking at the last one.";

    const auto png = std::filesystem::temp_directory_path() / "hey-computer-screen.png";
    if (auto ok = desktop_->SaveScreenshot(png); !ok) {
        spdlog::warn("screenshot: {}", ok.error());
        return "Sorry, I couldn't see your screen.";
    }
    std::string bytes;
    {
        std::ifstream in(png, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>{in}, {});
    }
    std::error_code ec;
    std::filesystem::remove(png, ec);
    if (bytes.empty()) return "Sorry, I couldn't see your screen.";

    const std::string question{request};
    const std::string prompt = std::format(
        "This is a screenshot of the user's computer screen. The user asked: \"{}\". Answer in two or three short "
        "sentences that will be spoken aloud: plain text, no lists, no markdown. If they only asked what is on the "
        "screen, say which app is in front and what it shows.",
        question);
    background_.Start([ask = ask_, prompt, image = Base64Encode(bytes), model = visionModel_] {
        auto answer = ask(prompt, {image});
        if (!answer) {
            spdlog::error("vision: {}", answer.error());
            if (answer.error().find("not found") != std::string::npos) {
                return std::format("I need a vision model for that. Run ollama pull {}, then ask again.", model);
            }
            return std::string{"Sorry, I couldn't make out your screen."};
        }
        return *answer;
    });
    return "Let me have a look.";
}

}  // namespace hc
