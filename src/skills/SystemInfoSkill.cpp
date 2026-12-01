#include "skills/SystemInfoSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "sysinfo",
                   .description = "battery, CPU, memory, disk space, IP address: \"how much battery is left\"",
                   .summary = "check the battery, memory and disk space",
                   .group = "Your computer",
                   .priority = 45,
                   .make = [](const SkillContext&) { return std::make_unique<SystemInfoSkill>(SystemDesktop()); }});

std::string OneDecimal(double v) {
    const double r = std::round(v * 10) / 10;
    if (r == std::floor(r)) return std::format("{}", static_cast<long long>(r));
    return std::format("{:.1f}", r);
}

std::string DriveName(const std::filesystem::path& root) {
    const std::string s = root.string();
    if (s.size() >= 2 && s[1] == ':') return std::format("The {} drive", static_cast<char>(std::toupper(static_cast<unsigned char>(s[0]))));
    if (s == "/") return "The main disk";
    return std::format("{}", s);
}

}  // namespace

std::string SpokenBytes(std::uint64_t bytes) {
    constexpr double kKi = 1024.0;
    const double b = static_cast<double>(bytes);
    if (b >= kKi * kKi * kKi * kKi) return std::format("{} terabytes", OneDecimal(b / (kKi * kKi * kKi * kKi)));
    if (b >= kKi * kKi * kKi) return std::format("{} gigabytes", OneDecimal(b / (kKi * kKi * kKi)));
    if (b >= kKi * kKi) return std::format("{} megabytes", OneDecimal(b / (kKi * kKi)));
    return std::format("{} kilobytes", OneDecimal(b / kKi));
}

std::string SystemInfoSkill::Battery() {
    auto b = desktop_->BatteryStatus();
    if (!b) return "I couldn't read the battery.";
    if (!b->present) return "This computer doesn't have a battery; it's on mains power.";
    std::string state = b->charging ? "and charging" : b->pluggedIn ? "and plugged in" : "on battery power";
    if (b->percent < 0) return std::format("The battery level is unknown, {}.", state);
    return std::format("The battery is at {} percent, {}.", b->percent, state);
}

std::string SystemInfoSkill::Cpu() {
    auto c = desktop_->CpuPercent();
    if (!c) return "I couldn't read the CPU usage.";
    return std::format("The CPU is at {} percent.", static_cast<int>(std::lround(*c)));
}

std::string SystemInfoSkill::Memory() {
    auto m = desktop_->MemoryStatus();
    if (!m || m->total == 0) return "I couldn't read the memory usage.";
    const std::uint64_t used = m->total - std::min(m->available, m->total);
    const auto pct = static_cast<int>(std::lround(100.0 * static_cast<double>(used) / static_cast<double>(m->total)));
    return std::format("You're using {} of {} of memory, {} percent.", SpokenBytes(used), SpokenBytes(m->total), pct);
}

std::string SystemInfoSkill::Disk() {
    auto d = desktop_->Disks();
    if (!d || d->empty()) return "I couldn't read the disk space.";
    std::string out;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> seen;  // subst/mapped letters show one volume twice
    for (const auto& disk : *d) {
        const std::pair key{disk.total, disk.free};
        if (std::ranges::find(seen, key) != seen.end()) continue;
        seen.push_back(key);
        if (!out.empty()) out += ' ';
        out += std::format("{} has {} free of {}.", DriveName(disk.root), SpokenBytes(disk.free), SpokenBytes(disk.total));
    }
    return out;
}

std::string SystemInfoSkill::Ip() {
    auto a = desktop_->LocalAddresses();
    if (!a || a->empty()) return "I couldn't find a network address; are you connected?";
    return std::format("Your local IP address is {}.", a->front());
}

std::optional<std::string> SystemInfoSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (OneOf(n, {"system status", "system info", "system information", "how's the computer", "how is the computer",
                  "how's the computer doing", "how is the computer doing", "computer status", "status report"})) {
        return std::format("{} {} {}", Cpu(), Memory(), Disk());
    }
    if (HasWord(n, "battery") && !AnyWord(n, {"buy", "order", "replace", "aa", "aaa", "car"})) return Battery();
    if (AnyWord(n, {"cpu", "processor"}) &&
        AnyWord(n, {"usage", "use", "load", "busy", "using", "percent", "at", "doing", "utilisation", "utilization"})) {
        return Cpu();
    }
    if (AnyWord(n, {"memory", "ram"}) &&
        AnyWord(n, {"usage", "use", "free", "left", "available", "using", "much", "used"}) &&
        !AnyWord(n, {"buy", "remember", "game"})) {
        return Memory();
    }
    if (AnyPhrase(n, {"disk space", "disc space", "drive space", "free space", "storage space", "hard drive space",
                      "space left", "space on my", "space on the"}) ||
        (AnyWord(n, {"disk", "disc", "drive", "ssd", "storage"}) && AnyWord(n, {"free", "space", "left", "full"}))) {
        return Disk();
    }
    if ((HasWord(n, "ip") || HasPhrase(n, "ip address")) && AnyWord(n, {"what", "what's", "my", "address", "tell"})) {
        return Ip();
    }
    return std::nullopt;
}

}  // namespace hc
