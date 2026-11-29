#include "BargeIn.hpp"

#include "Segmenter.hpp"

#include <spdlog/spdlog.h>

namespace hc {

namespace {
std::size_t Samples(std::chrono::milliseconds ms) {
    return static_cast<std::size_t>(kCaptureRate * ms.count() / 1000);
}
}  // namespace

BargeInListener::BargeInListener(AudioSource& mic, SpeechToText& wake, const WakePhrases& phrases, std::string prompt,
                                 Options options)
    : mic_(mic), wake_(wake), phrases_(phrases), prompt_(std::move(prompt)), options_(options) {}

std::optional<BargeInListener::Heard> BargeInListener::Listen(std::stop_token stop) {
    const std::size_t window = Samples(options_.window);
    const std::size_t step = Samples(options_.step);
    std::vector<float> recent;
    recent.reserve(window + step);
    std::size_t fresh = 0;
    while (!stop.stop_requested()) {
        const auto chunk = mic_.Read(std::chrono::milliseconds{100});
        if (chunk.empty()) {
            if (mic_.Finished()) break;
            continue;
        }
        recent.insert(recent.end(), chunk.begin(), chunk.end());
        if (recent.size() > window) recent.erase(recent.begin(), recent.end() - static_cast<std::ptrdiff_t>(window));
        fresh += chunk.size();
        if (fresh < step) continue;
        const std::span<const float> latest{recent.data() + recent.size() - std::min(fresh, recent.size()),
                                            std::min(fresh, recent.size())};
        fresh = 0;
        if (Segmenter::Rms(latest) < options_.threshold) continue;  // nobody talking

        auto text = wake_.Transcribe(recent, prompt_);
        if (!text) {
            spdlog::warn("barge-in: {}", text.error());
            continue;
        }
        spdlog::debug("barge-in heard: '{}'", *text);
        if (auto m = phrases_.Find(*text)) return Heard{.pcm = recent, .question = m->remainder};
    }
    return std::nullopt;
}

}  // namespace hc
