#pragma once

#include "Skill.hpp"
#include "Volume.hpp"

#include <memory>

namespace hc {

/// "set the volume to 3" (out of 10), "volume 40 percent", "louder",
/// "turn it down a lot", "mute", "unmute", "what's the volume".
class VolumeSkill final : public ISkill {
public:
    explicit VolumeSkill(std::unique_ptr<VolumeControl> volume) : volume_(std::move(volume)) {}
    std::string_view Name() const override { return "volume"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::unique_ptr<VolumeControl> volume_;
};

/// What a volume request asks for (exposed for tests).
struct VolumeRequest {
    enum class Kind { Set, Change, Mute, Unmute, Query };
    Kind kind = Kind::Query;
    float level = 0;  // Set: 0..1; Change: signed delta
    bool percent = false;  // the user spoke in percent, so answer in percent
};
std::optional<VolumeRequest> ParseVolumeRequest(std::string_view request);

}  // namespace hc
