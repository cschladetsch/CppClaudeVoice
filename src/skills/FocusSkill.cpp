#include "skills/FocusSkill.hpp"

#include "Config.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "focus",
                   .description = "\"focus for 25 minutes\", \"start a pomodoro\": mutes other apps and notifications",
                   .summary = "run a focus session",
                   .group = "Everyday",
                   .priority = 28,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<FocusSkill>(
                           SystemDesktop(), std::shared_ptr<VolumeControl>{MakeSystemVolume()}, c.clock,
                           FocusOptions{.minutes = SettingInt(c.config, "focus.minutes", 25),
                                        .breakMinutes = SettingInt(c.config, "focus.break", 5),
                                        .muteOtherApps = SettingFlag(c.config, "focus.mute", true),
                                        .pauseNotifications = SettingFlag(c.config, "focus.pause-notifications", true)});
                   }});

std::string Minutes(long m) { return m == 1 ? "1 minute" : std::format("{} minutes", m); }

}  // namespace

std::optional<FocusRequest> ParseFocusRequest(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    const bool focusWord = AnyWord(n, {"focus", "focusing", "pomodoro", "concentrate", "concentrating"}) ||
                           HasPhrase(n, "deep work") || HasPhrase(n, "do not disturb");
    if (!focusWord || AnyWord(n, {"switch", "window", "camera", "lens"}) || HasPhrase(n, "focus to")) return std::nullopt;
    if (AnyPhrase(n, {"how long", "how much", "time left", "time is left", "minutes left", "until my break",
                      "till my break", "when is my break", "when's my break"})) {
        return FocusRequest{FocusRequest::Kind::Status, std::nullopt};
    }
    if (AnyWord(n, {"stop", "end", "cancel", "finish", "quit", "off", "done", "disable", "exit"}) ||
        HasPhrase(n, "turn off")) {
        return FocusRequest{FocusRequest::Kind::Stop, std::nullopt};
    }
    // "what is a pomodoro", "help me focus on my essay" are questions, not commands.
    if (AnyWord(n, {"what", "what's", "why", "explain", "how", "tips"}) || HasPhrase(n, "focus on")) return std::nullopt;
    FocusRequest r;
    const auto w = SplitWords(n);
    for (std::size_t i = 0; i < w.size(); ++i) {
        auto num = ParseNumberAt(w, i);
        if (!num || num->next >= w.size()) continue;
        const std::string& unit = w[num->next];
        if (OneOf(unit, {"minute", "minutes", "min", "mins"})) r.minutes = static_cast<int>(std::lround(num->value));
        else if (OneOf(unit, {"hour", "hours"})) r.minutes = static_cast<int>(std::lround(num->value * 60));
        if (r.minutes) break;
    }
    if (r.minutes && (*r.minutes <= 0 || *r.minutes > 8 * 60)) return std::nullopt;
    return r;
}

FocusSkill::FocusSkill(std::shared_ptr<Desktop> desktop, std::shared_ptr<VolumeControl> volume, ClockSource clock,
                       FocusOptions options)
    : desktop_(std::move(desktop)), volume_(std::move(volume)), clock_(std::move(clock)), options_(options) {}

FocusSkill::~FocusSkill() {
    std::scoped_lock lock{mutex_};
    Restore();  // never leave the PC muted because the app quit
}

void FocusSkill::Quiet() {
    if (options_.muteOtherApps && volume_ && !mutedByUs_) {
        auto muted = volume_->Muted();
        if (muted && !*muted) {
            if (auto ok = volume_->SetMuted(true); ok) mutedByUs_ = true;
            else spdlog::warn("focus: mute: {}", ok.error());
        }
    }
    if (options_.pauseNotifications && !pausedByUs_) {
        if (auto ok = desktop_->SetNotificationsPaused(true); ok) pausedByUs_ = true;
        else spdlog::warn("focus: notifications: {}", ok.error());
    }
}

void FocusSkill::Restore() {
    if (mutedByUs_ && volume_) {
        if (auto ok = volume_->SetMuted(false); !ok) spdlog::warn("focus: unmute: {}", ok.error());
    }
    if (pausedByUs_) {
        if (auto ok = desktop_->SetNotificationsPaused(false); !ok) spdlog::warn("focus: notifications: {}", ok.error());
    }
    mutedByUs_ = pausedByUs_ = false;
}

std::optional<std::string> FocusSkill::Handle(std::string_view request) {
    const auto r = ParseFocusRequest(request);
    if (!r) return std::nullopt;
    std::scoped_lock lock{mutex_};
    const auto now = clock_.now();
    switch (r->kind) {
        case FocusRequest::Kind::Status: {
            if (focusEnds_) {
                const auto left = std::chrono::ceil<std::chrono::minutes>(*focusEnds_ - now).count();
                return std::format("{} of focus left.", Minutes(std::max<long>(1, static_cast<long>(left))));
            }
            if (breakEnds_) {
                const auto left = std::chrono::ceil<std::chrono::minutes>(*breakEnds_ - now).count();
                return std::format("You're on a break for {} more.", Minutes(std::max<long>(1, static_cast<long>(left))));
            }
            return "You're not in a focus session. Say focus for 25 minutes to start one.";
        }
        case FocusRequest::Kind::Stop:
            if (!focusEnds_ && !breakEnds_) return "You're not in a focus session.";
            focusEnds_.reset();
            breakEnds_.reset();
            {
                const bool restored = mutedByUs_ || pausedByUs_;
                Restore();
                return restored ? "Focus session ended. Sound and notifications are back." : "Focus session ended.";
            }
        case FocusRequest::Kind::Start: {
            const int minutes = r->minutes.value_or(options_.minutes);
            const bool already = focusEnds_.has_value();
            focusEnds_ = now + std::chrono::minutes{minutes};
            breakEnds_.reset();
            Quiet();
            std::string what;
            if (mutedByUs_ && pausedByUs_) what = " Other apps are muted and notifications are paused.";
            else if (mutedByUs_) what = " Other apps are muted.";
            else if (pausedByUs_) what = " Notifications are paused.";
            return std::format("{} {}.{}", already ? "Restarting focus for" : "Focusing for", Minutes(minutes), what);
        }
    }
    return std::nullopt;
}

std::vector<std::string> FocusSkill::Poll() {
    std::scoped_lock lock{mutex_};
    const auto now = clock_.now();
    if (focusEnds_ && now >= *focusEnds_) {
        focusEnds_.reset();
        Restore();
        if (options_.breakMinutes > 0) {
            breakEnds_ = now + std::chrono::minutes{options_.breakMinutes};
            return {std::format("Focus time's up. Take a {} minute break.", options_.breakMinutes)};
        }
        return {"Focus time's up."};
    }
    if (breakEnds_ && now >= *breakEnds_) {
        breakEnds_.reset();
        return {"Break's over. Say focus to start another session."};
    }
    return {};
}

}  // namespace hc
