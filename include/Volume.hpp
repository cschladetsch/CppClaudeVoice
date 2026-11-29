#pragma once

#include <expected>
#include <memory>
#include <string>

namespace hc {

/// The default playback device's master volume. Windows uses Core Audio
/// (IAudioEndpointVolume); macOS uses osascript and Linux pactl, where
/// reading the current level is not supported.
class VolumeControl {
public:
    virtual ~VolumeControl() = default;
    /// 0.0 .. 1.0
    [[nodiscard]] virtual std::expected<float, std::string> Get() = 0;
    [[nodiscard]] virtual std::expected<void, std::string> Set(float level) = 0;
    [[nodiscard]] virtual std::expected<bool, std::string> Muted() = 0;
    /// Windows: mutes every other program (and ones that start later) but not
    /// this one, so the assistant can still talk; unmuting restores them.
    /// Elsewhere: the master mute.
    [[nodiscard]] virtual std::expected<void, std::string> SetMuted(bool muted) = 0;
};

std::unique_ptr<VolumeControl> MakeSystemVolume();

}  // namespace hc
