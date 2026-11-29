#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// "how much battery is left", "what's the CPU usage", "how much memory am I
/// using", "how much disk space is free", "what's my IP address",
/// "system status" (all of them).
class SystemInfoSkill final : public ISkill {
public:
    explicit SystemInfoSkill(std::shared_ptr<Desktop> desktop) : desktop_(std::move(desktop)) {}
    std::string_view Name() const override { return "sysinfo"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::string Battery();
    std::string Cpu();
    std::string Memory();
    std::string Disk();
    std::string Ip();

    std::shared_ptr<Desktop> desktop_;
};

/// 12.3 gigabytes (binary units, as Windows shows them).
std::string SpokenBytes(std::uint64_t bytes);

}  // namespace hc
