#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"
#include "skills/Background.hpp"

#include <chrono>
#include <functional>
#include <memory>

namespace hc {

/// "am I online", "what Wi-Fi am I on", "turn Wi-Fi off", "run a speed
/// test" (download speed from Cloudflare), "what's my public IP".
class NetworkSkill final : public ISkill {
public:
    struct Speed {
        double megabitsPerSecond = 0;
        std::chrono::milliseconds latency{0};
    };
    using SpeedFn = std::function<std::expected<Speed, std::string>()>;
    /// fetch: for the online check and public IP; speed: the speed test.
    NetworkSkill(std::shared_ptr<Desktop> desktop, FetchFn fetch, SpeedFn speed);
    std::string_view Name() const override { return "network"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override { return background_.Take(); }
    void Wait() { background_.Wait(); }

private:
    std::string Online();
    std::shared_ptr<Desktop> desktop_;
    FetchFn fetch_;
    SpeedFn speed_;
    BackgroundAnswer background_;
};

/// Downloads a test file from speed.cloudflare.com and times it.
std::expected<NetworkSkill::Speed, std::string> MeasureDownloadSpeed();

}  // namespace hc
