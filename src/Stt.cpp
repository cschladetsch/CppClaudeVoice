#include "Stt.hpp"

#include "Audio.hpp"

#include <spdlog/spdlog.h>
#include <whisper.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <thread>
#include <vector>

namespace hc {

void Transcriber::QuietLogging() {
    whisper_log_set(
        [](ggml_log_level level, const char* text, void*) {
            std::string_view msg{text};
            while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.remove_suffix(1);
            if (msg.empty()) return;
            if (level == GGML_LOG_LEVEL_ERROR) spdlog::error("whisper: {}", msg);
            else spdlog::debug("whisper: {}", msg);
        },
        nullptr);
}

std::expected<std::unique_ptr<Transcriber>, std::string> Transcriber::Load(const std::filesystem::path& model,
                                                                           int threads) {
    whisper_context_params params = whisper_context_default_params();
    whisper_context* ctx = whisper_init_from_file_with_params(model.string().c_str(), params);
    if (ctx == nullptr) return std::unexpected(std::format("cannot load whisper model {}", model.string()));
    if (threads <= 0) {
        threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    }
    return std::unique_ptr<Transcriber>{new Transcriber(ctx, threads)};
}

Transcriber::~Transcriber() { whisper_free(ctx_); }

std::expected<std::string, std::string> Transcriber::Transcribe(std::span<const float> pcm, std::string_view prompt) {
    // whisper rejects inputs shorter than one second; pad with silence.
    constexpr std::size_t kMinSamples = kCaptureRate + kCaptureRate / 10;
    std::vector<float> padded;
    if (pcm.size() < kMinSamples) {
        padded.assign(pcm.begin(), pcm.end());
        padded.resize(kMinSamples, 0.0f);
        pcm = padded;
    }

    const std::string promptZ{prompt};
    whisper_full_params p = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    p.n_threads = threads_;
    p.language = "en";
    p.translate = false;
    p.no_timestamps = true;
    p.no_context = true;
    p.print_progress = false;
    p.print_realtime = false;
    p.print_special = false;
    p.print_timestamps = false;
    p.suppress_blank = true;
    p.suppress_nst = true;
    if (!promptZ.empty()) p.initial_prompt = promptZ.c_str();

    if (whisper_full(ctx_, p, pcm.data(), static_cast<int>(pcm.size())) != 0) {
        return std::unexpected("whisper_full failed");
    }
    std::string text;
    const int n = whisper_full_n_segments(ctx_);
    for (int i = 0; i < n; ++i) text += whisper_full_get_segment_text(ctx_, i);
    return CleanTranscript(text);
}

bool EnoughSpeech(std::span<const float> probs, float threshold, std::size_t minFrames) {
    const auto voiced = std::ranges::count_if(probs, [threshold](float p) { return p >= threshold; });
    return static_cast<std::size_t>(voiced) >= minFrames;
}

float VoiceScore(std::span<const float> probs, std::size_t minFrames) {
    if (minFrames == 0 || probs.size() < minFrames) return 0.0f;
    std::vector<float> sorted(probs.begin(), probs.end());
    std::ranges::nth_element(sorted, sorted.begin() + static_cast<std::ptrdiff_t>(minFrames - 1), std::greater<>{});
    return sorted[minFrames - 1];
}

std::expected<std::unique_ptr<SileroVad>, std::string> SileroVad::Load(const std::filesystem::path& model,
                                                                       float threshold) {
    whisper_vad_context_params params = whisper_vad_default_context_params();
    params.n_threads = 1;  // tiny model: more threads only add overhead
    params.use_gpu = false;
    whisper_vad_context* ctx = whisper_vad_init_from_file_with_params(model.string().c_str(), params);
    if (ctx == nullptr) return std::unexpected(std::format("cannot load the voice detector {}", model.string()));
    return std::unique_ptr<SileroVad>{new SileroVad(ctx, threshold)};
}

SileroVad::~SileroVad() { whisper_vad_free(ctx_); }

std::expected<bool, std::string> SileroVad::HasSpeech(std::span<const float> pcm) {
    lastScore_.reset();
    if (pcm.empty()) return false;
    if (!whisper_vad_detect_speech(ctx_, pcm.data(), static_cast<int>(pcm.size()))) {
        return std::unexpected("whisper_vad_detect_speech failed");
    }
    const int n = whisper_vad_n_probs(ctx_);
    const float* probs = whisper_vad_probs(ctx_);
    if (n <= 0 || probs == nullptr) return false;
    // About 160 ms of voice: "Computer" alone is longer than that, a door or a cough's voiced part rarely is.
    const std::span<const float> all{probs, static_cast<std::size_t>(n)};
    lastScore_ = VoiceScore(all, 5);
    return EnoughSpeech(all, threshold_, 5);
}

std::string CleanTranscript(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    char closer = 0;
    for (char c : raw) {
        if (closer) {
            if (c == closer) closer = 0;
            continue;
        }
        if (c == '[') closer = ']';
        else if (c == '(') closer = ')';
        else if (c == '*') closer = '*';
        else out.push_back(c);
    }
    // Collapse whitespace and trim.
    std::string result;
    bool space = false;
    for (char c : out) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            space = !result.empty();
            continue;
        }
        if (space) result.push_back(' ');
        space = false;
        result.push_back(c);
    }
    return result;
}

}  // namespace hc
