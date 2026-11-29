#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"
#include "skills/SleepSkill.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace hc {

/// "lock the computer", "shut down", "restart", "sleep in 30 minutes",
/// "shut down in an hour", "cancel the shutdown". Shutting down and
/// restarting are confirmed out loud first ("Are you sure? Say yes."); a
/// delayed action is announced when it happens and can be cancelled until
/// then. "sleep" on its own is SleepSkill's.
class PowerSkill final : public ISkill {
public:
    enum class Action { Sleep, ShutDown, Restart };

    /// actDelay: time for the announcement to be spoken before acting.
    PowerSkill(std::shared_ptr<Desktop> desktop, SleepSkill::SuspendFn suspend, ClockSource clock,
               std::chrono::milliseconds actDelay);
    ~PowerSkill() override;

    std::string_view Name() const override { return "power"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override;

    /// Waits for an action already under way (tests).
    void Wait();

private:
    struct Pending {
        Action action;
        std::optional<std::chrono::seconds> delay;
        std::chrono::system_clock::time_point asked;
    };
    struct Scheduled {
        Action action;
        std::chrono::system_clock::time_point due;
        bool warned = false;
    };
    std::string Confirmed(const Pending& p);
    void Act(Action action);

    std::shared_ptr<Desktop> desktop_;
    SleepSkill::SuspendFn suspend_;
    ClockSource clock_;
    std::chrono::milliseconds actDelay_;
    std::mutex mutex_;
    std::optional<Pending> pending_;
    std::optional<Scheduled> scheduled_;
    std::jthread acting_;
};

}  // namespace hc
