#include "skills/PowerSkill.hpp"

#include "Utterance.hpp"
#include "skills/TimerSkill.hpp"

#include <spdlog/spdlog.h>

#include <format>

namespace hc {
namespace {

using namespace std::chrono_literals;

HC_REGISTER_SKILL({.name = "power",
                   .description = "lock, shut down, restart (confirmed first), \"sleep in 30 minutes\"",
                   .summary = "lock, restart or shut down the computer",
                   .group = "Your computer",
                   .priority = 54,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<PowerSkill>(SystemDesktop(), SuspendComputer, c.clock, 3000ms);
                   }});

constexpr auto kConfirmWindow = 30s;

std::string_view Verb(PowerSkill::Action a) {
    switch (a) {
        case PowerSkill::Action::Sleep: return "put the computer to sleep";
        case PowerSkill::Action::ShutDown: return "shut down the computer";
        case PowerSkill::Action::Restart: return "restart the computer";
    }
    return "";
}

std::string_view Noun(PowerSkill::Action a) {
    switch (a) {
        case PowerSkill::Action::Sleep: return "sleep";
        case PowerSkill::Action::ShutDown: return "shutdown";
        case PowerSkill::Action::Restart: return "restart";
    }
    return "";
}

bool IsLock(std::string_view n) {
    return OneOf(n, {"lock", "lock it", "lock the computer", "lock my computer", "lock the pc", "lock my pc",
                     "lock the screen", "lock my screen", "lock screen", "lock up", "lock the workstation",
                     "lock windows", "lock the desktop"});
}

bool IsShutDown(std::string_view n) {
    return OneOf(n, {"shut down", "shutdown", "shut down the computer", "shut down my computer", "shut down the pc",
                     "shut down my pc", "shut the computer down", "shut the pc down", "turn off the computer",
                     "turn off my computer", "turn the computer off", "turn off the pc", "turn the pc off",
                     "power off", "power down", "power off the computer", "switch off the computer",
                     "shut everything down", "shut it down", "computer shut down"});
}

bool IsRestart(std::string_view n) {
    return OneOf(n, {"restart", "reboot", "restart the computer", "restart my computer", "restart the pc",
                     "restart my pc", "reboot the computer", "reboot my computer", "reboot the pc", "reboot my pc",
                     "restart windows", "reboot windows", "computer restart"});
}

bool IsYes(std::string_view n) {
    return OneOf(n, {"yes", "yeah", "yep", "yes please", "yes do it", "do it", "confirm", "confirmed", "go ahead",
                     "yes go ahead", "sure", "i'm sure", "yes i'm sure", "affirmative", "ok", "okay", "yes it is"});
}

bool IsNo(std::string_view n) {
    return OneOf(n, {"no", "nope", "no thanks", "don't", "cancel", "never mind", "no don't", "stop", "abort",
                     "forget it", "no way", "not now", "negative"});
}

/// "sleep in 30 minutes", "shut down in an hour", "restart in 5 minutes".
std::optional<std::pair<PowerSkill::Action, std::chrono::seconds>> Delayed(std::string_view n) {
    if (AnyWord(n, {"timer", "timers", "remind", "alarm", "how", "why", "should"})) return std::nullopt;
    if (!HasWord(n, "in") && !HasWord(n, "after")) return std::nullopt;
    auto d = ParseDuration(n);
    if (!d || d->count() <= 0) return std::nullopt;
    if (AnyPhrase(n, {"shut down", "shutdown", "turn off the computer", "turn the computer off", "power off",
                      "turn off the pc"})) {
        return std::pair{PowerSkill::Action::ShutDown, *d};
    }
    if (AnyWord(n, {"restart", "reboot"})) return std::pair{PowerSkill::Action::Restart, *d};
    if (AnyWord(n, {"sleep", "suspend"}) &&
        AnyPhrase(n, {"go to sleep", "sleep in", "sleep after", "to sleep in", "to sleep after", "suspend in",
                      "suspend after", "sleep the computer", "sleep the pc"})) {
        return std::pair{PowerSkill::Action::Sleep, *d};
    }
    return std::nullopt;
}

std::optional<std::optional<PowerSkill::Action>> CancelRequest(std::string_view n) {
    if (!AnyWord(n, {"cancel", "abort", "don't", "stop", "never"})) return std::nullopt;
    if (AnyPhrase(n, {"shut down", "shutdown"})) return std::optional{PowerSkill::Action::ShutDown};
    if (AnyWord(n, {"restart", "reboot"})) return std::optional{PowerSkill::Action::Restart};
    if (AnyWord(n, {"sleep", "suspend"}) && !AnyWord(n, {"timer"})) return std::optional{PowerSkill::Action::Sleep};
    return std::nullopt;
}

}  // namespace

PowerSkill::PowerSkill(std::shared_ptr<Desktop> desktop, SleepSkill::SuspendFn suspend, ClockSource clock,
                       std::chrono::milliseconds actDelay)
    : desktop_(std::move(desktop)), suspend_(std::move(suspend)), clock_(std::move(clock)), actDelay_(actDelay) {}

PowerSkill::~PowerSkill() = default;  // stop token cancels an action not yet taken

void PowerSkill::Act(Action action) {
    if (acting_.joinable()) acting_.join();
    acting_ = std::jthread{[this, action](std::stop_token stop) {
        for (auto end = std::chrono::steady_clock::now() + actDelay_; std::chrono::steady_clock::now() < end;) {
            if (stop.stop_requested()) return;
            std::this_thread::sleep_for(20ms);
        }
        spdlog::info("power: {}", Verb(action));
        std::expected<void, std::string> ok;
        switch (action) {
            case Action::Sleep: ok = suspend_(); break;
            case Action::ShutDown: ok = desktop_->ShutDown(false); break;
            case Action::Restart: ok = desktop_->ShutDown(true); break;
        }
        if (!ok) spdlog::error("power: {}", ok.error());
    }};
}

std::string PowerSkill::Confirmed(const Pending& p) {
    if (p.delay) {
        scheduled_ = Scheduled{.action = p.action, .due = clock_.now() + *p.delay, .warned = false};
        return std::format("Okay, I'll {} in {}.", Verb(p.action), FormatDuration(*p.delay));
    }
    Act(p.action);
    return p.action == Action::Restart ? "Okay, restarting." : "Okay, shutting down. Goodbye.";
}

std::optional<std::string> PowerSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    std::scoped_lock lock{mutex_};

    if (pending_) {
        const Pending p = *pending_;
        pending_.reset();
        if (clock_.now() - p.asked <= kConfirmWindow) {
            if (IsYes(n)) return Confirmed(p);
            if (IsNo(n)) return std::format("Okay, I won't {}.", Verb(p.action));
        }
        // Anything else: the question lapses and the request is handled normally.
    }

    if (IsLock(n)) {
        if (auto ok = desktop_->LockScreen(); !ok) {
            spdlog::warn("lock: {}", ok.error());
            return "Sorry, I couldn't lock the computer.";
        }
        return "Locked.";
    }

    if (auto cancel = CancelRequest(n)) {
        if (scheduled_ && (!*cancel || scheduled_->action == **cancel)) {
            const Action a = scheduled_->action;
            scheduled_.reset();
            return std::format("Okay, the {} is cancelled.", Noun(a));
        }
        if (scheduled_) return std::nullopt;  // e.g. "cancel sleep" while a shutdown is due
        return std::format("There's no {} scheduled.", Noun(**cancel));
    }

    if (auto delayed = Delayed(n)) {
        const auto [action, delay] = *delayed;
        if (action == Action::Sleep) {
            scheduled_ = Scheduled{.action = action, .due = clock_.now() + delay, .warned = false};
            return std::format("Okay, I'll put the computer to sleep in {}.", FormatDuration(delay));
        }
        pending_ = Pending{.action = action, .delay = delay, .asked = clock_.now()};
        return std::format("Do you want me to {} in {}? Say yes to confirm.", Verb(action), FormatDuration(delay));
    }

    if (IsShutDown(n) || IsRestart(n)) {
        const Action action = IsRestart(n) ? Action::Restart : Action::ShutDown;
        pending_ = Pending{.action = action, .delay = std::nullopt, .asked = clock_.now()};
        return std::format("Are you sure you want me to {}? Say yes to confirm.", Verb(action));
    }
    return std::nullopt;
}

std::vector<std::string> PowerSkill::Poll() {
    std::scoped_lock lock{mutex_};
    if (!scheduled_) return {};
    const auto now = clock_.now();
    if (now >= scheduled_->due) {
        const Action a = scheduled_->action;
        scheduled_.reset();
        Act(a);
        switch (a) {
            case Action::Sleep: return {"Putting the computer to sleep now. Good night."};
            case Action::ShutDown: return {"Shutting down now. Goodbye."};
            case Action::Restart: return {"Restarting now."};
        }
    }
    if (!scheduled_->warned && scheduled_->due - now <= 60s && scheduled_->action != Action::Sleep) {
        scheduled_->warned = true;
        return {std::format("The computer will {} in one minute. Say cancel the {} to stop it.",
                            scheduled_->action == Action::Restart ? "restart" : "shut down", Noun(scheduled_->action))};
    }
    return {};
}

void PowerSkill::Wait() {
    if (acting_.joinable()) acting_.join();
}

}  // namespace hc
