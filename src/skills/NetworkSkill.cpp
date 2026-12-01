#include "skills/NetworkSkill.hpp"

#include "Http.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "network",
                   .description = "\"am I online\", \"turn Wi-Fi off\", \"run a speed test\", \"what's my public IP\"",
                   .summary = "check the network and Wi-Fi",
                   .group = "Your computer",
                   .priority = 44,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<NetworkSkill>(SystemDesktop(), c.fetch, MeasureDownloadSpeed);
                   }});

bool AboutWifi(std::string_view n) {
    return AnyWord(n, {"wifi", "wi-fi", "wireless", "wlan"}) || HasPhrase(n, "wi fi");
}

}  // namespace

std::expected<NetworkSkill::Speed, std::string> MeasureDownloadSpeed() {
    using Clock = std::chrono::steady_clock;
    NetworkSkill::Speed s;
    // Latency: a tiny download, twice (the first also opens the connection).
    for (int i = 0; i < 2; ++i) {
        const auto t0 = Clock::now();
        auto r = HttpGetText("https://speed.cloudflare.com/__down?bytes=0", std::chrono::seconds{10});
        if (!r) return std::unexpected(r.error());
        s.latency = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0);
    }
    std::uint64_t bytes = 0;
    const auto t0 = Clock::now();
    auto status = HttpGet(
        "https://speed.cloudflare.com/__down?bytes=25000000",
        [&](std::span<const char> chunk) {
            bytes += chunk.size();
            return Clock::now() - t0 < std::chrono::seconds{15};  // slow links: measure what arrived
        },
        {}, std::chrono::seconds{30});
    const double seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    if (bytes == 0) return std::unexpected(status ? std::format("HTTP {}", *status) : status.error());
    s.megabitsPerSecond = static_cast<double>(bytes) * 8 / 1e6 / std::max(seconds, 0.001);
    return s;
}

NetworkSkill::NetworkSkill(std::shared_ptr<Desktop> desktop, FetchFn fetch, SpeedFn speed)
    : desktop_(std::move(desktop)), fetch_(std::move(fetch)), speed_(std::move(speed)) {}

std::string NetworkSkill::Online() {
    const auto t0 = std::chrono::steady_clock::now();
    auto r = fetch_("http://www.msftconnecttest.com/connecttest.txt");
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (r) return std::format("Yes, you're online. The internet answered in {} milliseconds.", ms);
    spdlog::info("online check: {}", r.error());
    auto w = desktop_->WifiStatus();
    if (w && w->present && !w->on) return "No, I can't reach the internet. Wi-Fi is turned off.";
    if (w && w->present && w->ssid.empty()) return "No, I can't reach the internet, and Wi-Fi isn't connected.";
    return "No, I can't reach the internet right now.";
}

std::optional<std::string> NetworkSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);

    if (OneOf(n, {"am i online", "are we online", "am i connected", "are we connected", "is the internet working",
                  "is the internet down", "is the internet up", "is my internet working", "is my internet down",
                  "do i have internet", "do we have internet", "check my internet", "check the internet",
                  "check my connection", "check the connection", "am i connected to the internet",
                  "is the internet on", "internet status", "are we on the internet", "is the wifi working",
                  "is my wifi working"})) {
        return Online();
    }

    if (AnyPhrase(n, {"speed test", "speedtest", "internet speed", "connection speed", "how fast is my internet",
                      "how fast is the internet", "how fast is my connection", "test my internet",
                      "test the internet", "bandwidth"})) {
        if (!background_.Start([speed = speed_] {
                auto s = speed();
                if (!s) {
                    spdlog::warn("speed test: {}", s.error());
                    return std::string{"Sorry, the speed test didn't work. Are you online?"};
                }
                const double mbps = s->megabitsPerSecond;
                const std::string rate = mbps >= 10 ? std::format("{}", std::lround(mbps)) : std::format("{:.1f}", mbps);
                return std::format("Your download speed is about {} megabits per second, with {} milliseconds of latency.",
                                   rate, s->latency.count());
            })) {
            return "The speed test is still running.";
        }
        return "Running a speed test. This takes about fifteen seconds.";
    }

    if ((HasWord(n, "ip") || HasPhrase(n, "ip address")) &&
        AnyWord(n, {"public", "external", "internet", "outside", "wan", "real"})) {
        auto r = fetch_("https://api.ipify.org");
        if (!r) return "Sorry, I couldn't find your public IP address.";
        std::string ip = *r;
        while (!ip.empty() && (ip.back() == '\n' || ip.back() == '\r' || ip.back() == ' ')) ip.pop_back();
        return std::format("Your public IP address is {}.", ip);
    }

    if (AboutWifi(n)) {
        const bool on = AnyPhrase(n, {"turn on", "switch on", "enable", "on"}) && !AnyWord(n, {"off", "am", "what"});
        const bool off = AnyPhrase(n, {"turn off", "switch off", "disable", "off"}) && !HasWord(n, "what");
        if (on != off && AnyWord(n, {"turn", "switch", "enable", "disable", "wifi", "wi-fi"}) &&
            !AnyWord(n, {"is", "which", "what", "what's"})) {
            if (auto ok = desktop_->SetWifi(on); !ok) {
                spdlog::warn("wifi: {}", ok.error());
                return std::format("Sorry, I couldn't turn Wi-Fi {}: {}.", on ? "on" : "off", ok.error());
            }
            return on ? "Wi-Fi is on." : "Wi-Fi is off. Say turn Wi-Fi on to reconnect.";
        }
        if (AnyWord(n, {"what", "what's", "which", "status", "signal", "connected", "name", "network", "strong", "is"})) {
            auto w = desktop_->WifiStatus();
            if (!w) {
                spdlog::warn("wifi: {}", w.error());
                return "Sorry, I couldn't check the Wi-Fi.";
            }
            if (!w->present) return "This computer has no Wi-Fi adapter. It's probably on a cable.";
            if (!w->on) return "Wi-Fi is turned off.";
            if (w->ssid.empty()) return "Wi-Fi is on but not connected to a network.";
            if (w->signal >= 0) return std::format("You're on {}, with a {} percent signal.", w->ssid, w->signal);
            return std::format("You're on {}.", w->ssid);
        }
    }
    return std::nullopt;
}

}  // namespace hc
