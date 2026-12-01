#include "skills/SleepSkill.hpp"

#include "Process.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <format>

#if defined(_WIN32)
#include <windows.h>
#include <powrprof.h>
#endif

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "sleep",
                   .description = "puts the computer to sleep: \"sleep\", \"put the computer to sleep\"",
                   .summary = "put the computer to sleep",
                   .group = "Your computer",
                   .priority = 55,
                   .make = [](const SkillContext&) {
                       return std::make_unique<SleepSkill>(SuspendComputer, std::chrono::milliseconds{3000});
                   }});

}  // namespace

bool IsSleepRequest(std::string_view n) {
    return OneOf(n, {"sleep", "go to sleep", "sleep now", "computer sleep", "put the computer to sleep",
                     "put my computer to sleep", "put the pc to sleep", "put my pc to sleep", "send the computer to sleep",
                     "make the computer sleep", "sleep the computer", "sleep the pc", "suspend", "suspend the computer",
                     "suspend the pc", "computer go to sleep", "go to sleep computer", "put it to sleep"});
}

std::expected<void, std::string> SuspendComputer() {
#if defined(_WIN32)
    // Sleep (S3 / modern standby), not hibernate; wake events stay enabled.
    if (SetSuspendState(FALSE, FALSE, FALSE) == FALSE) {
        return std::unexpected(std::format("SetSuspendState failed (error {})", GetLastError()));
    }
    return {};
#else
#if defined(__APPLE__)
    const std::array<std::string, 2> argv{"pmset", "sleepnow"};
#else
    const std::array<std::string, 2> argv{"systemctl", "suspend"};
#endif
    auto rc = RunProcess(argv);
    if (!rc) return std::unexpected(rc.error());
    if (*rc != 0) return std::unexpected(std::format("{} exited with {}", argv[0], *rc));
    return {};
#endif
}

SleepSkill::SleepSkill(SuspendFn suspend, std::chrono::milliseconds delay)
    : suspend_(std::move(suspend)), delay_(delay) {}

SleepSkill::~SleepSkill() = default;  // a pending sleep is cancelled (stop token) on exit

std::optional<std::string> SleepSkill::Handle(std::string_view request) {
    if (!IsSleepRequest(NormalizeRequest(request))) return std::nullopt;
    if (pending_.joinable()) pending_.join();
    pending_ = std::jthread{[suspend = suspend_, delay = delay_](std::stop_token stop) {
        // Let the reply be spoken first.
        for (auto end = std::chrono::steady_clock::now() + delay; std::chrono::steady_clock::now() < end;) {
            if (stop.stop_requested()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }
        spdlog::info("putting the computer to sleep");
        if (auto ok = suspend(); !ok) spdlog::error("sleep: {}", ok.error());
    }};
    return "Okay, going to sleep. Good night.";
}

void SleepSkill::Wait() {
    if (pending_.joinable()) pending_.join();
}

}  // namespace hc
