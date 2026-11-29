#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// Media keys for whatever is playing (Spotify, a browser, ...): "play",
/// "pause", "next song", "previous track", and "what's playing".
class MediaSkill final : public ISkill {
public:
    explicit MediaSkill(std::shared_ptr<Desktop> desktop) : desktop_(std::move(desktop)) {}
    std::string_view Name() const override { return "media"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::shared_ptr<Desktop> desktop_;
};

/// A media title fit to be spoken: no #hashtags, emoji or symbols.
std::string SpeakableMediaText(std::string_view text);

}  // namespace hc
