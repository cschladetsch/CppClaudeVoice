#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"
#include "Volume.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>

namespace hc {

struct FocusOptions {
    int minutes = 25;               // focus.minutes
    int breakMinutes = 5;           // focus.break (0 = no break reminder)
    bool muteOtherApps = true;      // focus.mute
    bool pauseNotifications = true; // focus.pause-notifications
};

/// "focus for 25 minutes", "start a pomodoro": mutes other apps and pauses
/// pop-up notifications, then says when the time is up (and when the break
/// is over). "stop focusing" ends it early; "how long is left" asks.
class FocusSkill final : public ISkill {
public:
    FocusSkill(std::shared_ptr<Desktop> desktop, std::shared_ptr<VolumeControl> volume, ClockSource clock,
               FocusOptions options);
    ~FocusSkill() override;
    std::string_view Name() const override { return "focus"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override;

private:
    void Quiet();
    void Restore();

    std::shared_ptr<Desktop> desktop_;
    std::shared_ptr<VolumeControl> volume_;
    ClockSource clock_;
    FocusOptions options_;
    std::mutex mutex_;
    std::optional<std::chrono::system_clock::time_point> focusEnds_;
    std::optional<std::chrono::system_clock::time_point> breakEnds_;
    bool mutedByUs_ = false;
    bool pausedByUs_ = false;
};

struct FocusRequest {
    enum class Kind { Start, Stop, Status };
    Kind kind = Kind::Start;
    std::optional<int> minutes;
};
std::optional<FocusRequest> ParseFocusRequest(std::string_view request);

}  // namespace hc
