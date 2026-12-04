#include "Audio.hpp"
#include <fstream>

#include <miniaudio.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <numbers>
#include <thread>

namespace hc {
namespace {

std::string MaError(std::string_view what, ma_result r) {
    return std::format("{}: {}", what, ma_result_description(r));
}

struct Context {
    ma_context ctx{};
    bool ok = false;
    Context() { ok = ma_context_init(nullptr, 0, nullptr, &ctx) == MA_SUCCESS; }
    ~Context() {
        if (ok) ma_context_uninit(&ctx);
    }
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
};

}  // namespace

std::expected<std::vector<std::string>, std::string> ListCaptureDevices() {
    Context c;
    if (!c.ok) return std::unexpected("cannot initialise audio context");
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 nPlayback = 0, nCapture = 0;
    if (auto r = ma_context_get_devices(&c.ctx, &playback, &nPlayback, &capture, &nCapture); r != MA_SUCCESS) {
        return std::unexpected(MaError("ma_context_get_devices", r));
    }
    std::vector<std::string> names;
    for (ma_uint32 i = 0; i < nCapture; ++i) {
        names.emplace_back(std::format("{}{}", capture[i].name, capture[i].isDefault ? " (default)" : ""));
    }
    return names;
}

// ---------------------------------------------------------------------------
// Microphone

struct Microphone::Impl {
    Context context;
    ma_device device{};
    bool deviceInit = false;

    std::mutex mutex;
    std::condition_variable ready;
    std::deque<float> queue;
    static constexpr std::size_t kMaxQueued = kCaptureRate * 30;  // 30 s backlog cap

    static void OnData(ma_device* dev, void*, const void* input, ma_uint32 frames) {
        auto* self = static_cast<Impl*>(dev->pUserData);
        const auto* samples = static_cast<const float*>(input);
        {
            std::scoped_lock lock{self->mutex};
            self->queue.insert(self->queue.end(), samples, samples + frames);
            if (self->queue.size() > kMaxQueued) {
                self->queue.erase(self->queue.begin(),
                                  self->queue.begin() + static_cast<std::ptrdiff_t>(self->queue.size() - kMaxQueued));
            }
        }
        self->ready.notify_one();
    }

    ~Impl() {
        if (deviceInit) ma_device_uninit(&device);
    }
};

Microphone::Microphone(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Microphone::~Microphone() = default;

std::expected<std::unique_ptr<Microphone>, std::string> Microphone::Open(int deviceIndex) {
    auto impl = std::make_unique<Impl>();
    if (!impl->context.ok) return std::unexpected("cannot initialise audio context");

    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    cfg.capture.format = ma_format_f32;
    cfg.capture.channels = 1;
    cfg.sampleRate = kCaptureRate;
    cfg.dataCallback = &Impl::OnData;
    cfg.pUserData = impl.get();

    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 nPlayback = 0, nCapture = 0;
    if (deviceIndex >= 0) {
        if (auto r = ma_context_get_devices(&impl->context.ctx, &playback, &nPlayback, &capture, &nCapture);
            r != MA_SUCCESS) {
            return std::unexpected(MaError("ma_context_get_devices", r));
        }
        if (static_cast<ma_uint32>(deviceIndex) >= nCapture) {
            return std::unexpected(std::format("capture device {} does not exist ({} found)", deviceIndex, nCapture));
        }
        cfg.capture.pDeviceID = &capture[deviceIndex].id;
    }

    if (auto r = ma_device_init(&impl->context.ctx, &cfg, &impl->device); r != MA_SUCCESS) {
        return std::unexpected(MaError("opening microphone", r));
    }
    impl->deviceInit = true;
    if (auto r = ma_device_start(&impl->device); r != MA_SUCCESS) {
        return std::unexpected(MaError("starting microphone", r));
    }
    spdlog::info("microphone: {}", impl->device.capture.name);
    return std::unique_ptr<Microphone>{new Microphone(std::move(impl))};
}

std::vector<float> Microphone::Read(std::chrono::milliseconds timeout) {
    std::unique_lock lock{impl_->mutex};
    impl_->ready.wait_for(lock, timeout, [this] { return !impl_->queue.empty(); });
    std::vector<float> out(impl_->queue.begin(), impl_->queue.end());
    impl_->queue.clear();
    return out;
}

void Microphone::Flush() {
    std::scoped_lock lock{impl_->mutex};
    impl_->queue.clear();
}

// ---------------------------------------------------------------------------
// Silent keep-alive output

struct SilentStream::Impl {
    ma_device device{};
    bool deviceInit = false;
    static void OnData(ma_device*, void* output, const void*, ma_uint32 frames) {
        std::fill_n(static_cast<float*>(output), frames, 0.0f);
    }
    ~Impl() {
        if (deviceInit) ma_device_uninit(&device);
    }
};

SilentStream::SilentStream(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SilentStream::~SilentStream() = default;

std::expected<std::unique_ptr<SilentStream>, std::string> SilentStream::Open() {
    auto impl = std::make_unique<Impl>();
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 1;
    cfg.sampleRate = 48000;
    cfg.dataCallback = &Impl::OnData;
    if (auto r = ma_device_init(nullptr, &cfg, &impl->device); r != MA_SUCCESS) {
        return std::unexpected(MaError("opening speaker", r));
    }
    impl->deviceInit = true;
    if (auto r = ma_device_start(&impl->device); r != MA_SUCCESS) return std::unexpected(MaError("starting speaker", r));
    return std::unique_ptr<SilentStream>{new SilentStream(std::move(impl))};
}

// ---------------------------------------------------------------------------
// Recorded input

std::vector<float> Resample(std::span<const float> pcm, std::uint32_t from, std::uint32_t to) {
    if (from == to || pcm.empty()) return {pcm.begin(), pcm.end()};
    const auto n = static_cast<std::size_t>(static_cast<double>(pcm.size()) * to / from);
    std::vector<float> out(n);
    const double step = static_cast<double>(from) / to;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = static_cast<double>(i) * step;
        const auto j = static_cast<std::size_t>(x);
        const auto frac = static_cast<float>(x - static_cast<double>(j));
        const float a = pcm[std::min(j, pcm.size() - 1)];
        const float b = pcm[std::min(j + 1, pcm.size() - 1)];
        out[i] = a + (b - a) * frac;
    }
    return out;
}

AudioFile::AudioFile(std::vector<float> pcm16k, bool realTime) : realTime_(realTime) {
    // The segmenter takes its first half second as room noise, so lead in
    // with silence (recordings often start talking at once); trailing silence
    // ends the last utterance.
    pcm_.assign(kLeadIn, 0.0f);
    pcm_.insert(pcm_.end(), pcm16k.begin(), pcm16k.end());
    pcm_.resize(pcm_.size() + kCaptureRate * 4, 0.0f);
}

std::expected<std::unique_ptr<AudioFile>, std::string> AudioFile::Load(const std::filesystem::path& file) {
    std::uint32_t rate = 0;
    auto pcm = speaker::LoadMono(file, rate);
    if (!pcm) return std::unexpected(pcm.error());
    if (rate == 0) return std::unexpected(std::format("{}: unknown sample rate", file.string()));
    spdlog::info("listening to {} ({:.1f} s at {} Hz)", file.string(), static_cast<double>(pcm->size()) / rate, rate);
    return std::make_unique<AudioFile>(Resample(*pcm, rate, kCaptureRate), true);
}

std::vector<float> AudioFile::Read(std::chrono::milliseconds timeout) {
    if (realTime_) std::this_thread::sleep_for(timeout);
    const auto n = std::min(pcm_.size() - pos_, static_cast<std::size_t>(kCaptureRate * timeout.count() / 1000));
    std::vector<float> out(pcm_.begin() + static_cast<std::ptrdiff_t>(pos_),
                           pcm_.begin() + static_cast<std::ptrdiff_t>(pos_ + n));
    pos_ += n;
    return out;
}

// ---------------------------------------------------------------------------
// Playback

namespace speaker {

namespace {
struct PlaybackState {
    std::span<const float> samples;
    std::atomic<std::size_t> cursor{0};
    std::atomic<bool> done{false};
    std::mutex mutex;
    std::condition_variable finished;

    static void OnData(ma_device* dev, void* output, const void*, ma_uint32 frames) {
        auto* self = static_cast<PlaybackState*>(dev->pUserData);
        auto* out = static_cast<float*>(output);
        const std::size_t pos = self->cursor.load(std::memory_order_relaxed);
        const std::size_t n = std::min<std::size_t>(frames, self->samples.size() - pos);
        std::copy_n(self->samples.begin() + static_cast<std::ptrdiff_t>(pos), n, out);
        std::fill(out + n, out + frames, 0.0f);
        self->cursor.store(pos + n, std::memory_order_relaxed);
        if (pos + n >= self->samples.size() && !self->done.exchange(true)) {
            std::scoped_lock lock{self->mutex};
            self->finished.notify_one();
        }
    }
};
}  // namespace

std::expected<void, std::string> Play(std::span<const float> mono, std::uint32_t sampleRate,
                                      const std::atomic<bool>* cancel) {
    if (mono.empty()) return {};
    PlaybackState state;
    state.samples = mono;

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 1;
    cfg.sampleRate = sampleRate;
    cfg.dataCallback = &PlaybackState::OnData;
    cfg.pUserData = &state;

    ma_device device;
    if (auto r = ma_device_init(nullptr, &cfg, &device); r != MA_SUCCESS) {
        return std::unexpected(MaError("opening speaker", r));
    }
    if (auto r = ma_device_start(&device); r != MA_SUCCESS) {
        ma_device_uninit(&device);
        return std::unexpected(MaError("starting speaker", r));
    }
    bool cancelled = false;
    {
        std::unique_lock lock{state.mutex};
        while (!state.finished.wait_for(lock, std::chrono::milliseconds{20}, [&] { return state.done.load(); })) {
            if (cancel != nullptr && cancel->load()) {
                cancelled = true;
                break;
            }
        }
    }
    // Let the last device period drain before tearing the device down.
    if (!cancelled) std::this_thread::sleep_for(std::chrono::milliseconds{120});
    ma_device_uninit(&device);
    return {};
}

std::expected<std::vector<float>, std::string> LoadMono(const std::filesystem::path& file, std::uint32_t& sampleRate) {
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, 0);
    ma_decoder decoder;
#if defined(_WIN32)
    auto r = ma_decoder_init_file_w(file.wstring().c_str(), &cfg, &decoder);
#else
    auto r = ma_decoder_init_file(file.string().c_str(), &cfg, &decoder);
#endif
    if (r != MA_SUCCESS) return std::unexpected(MaError(std::format("decoding {}", file.string()), r));

    ma_format format{};
    ma_uint32 channels = 0;
    ma_decoder_get_data_format(&decoder, &format, &channels, &sampleRate, nullptr, 0);

    std::vector<float> pcm;
    std::array<float, 4096> chunk{};
    for (;;) {
        ma_uint64 read = 0;
        r = ma_decoder_read_pcm_frames(&decoder, chunk.data(), chunk.size(), &read);
        pcm.insert(pcm.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(read));
        if (r != MA_SUCCESS || read < chunk.size()) break;
    }
    ma_decoder_uninit(&decoder);
    return pcm;
}

std::expected<void, std::string> PlayFile(const std::filesystem::path& wav, const std::atomic<bool>* cancel) {
    std::uint32_t rate = 0;
    auto pcm = LoadMono(wav, rate);
    if (!pcm) return std::unexpected(pcm.error());
    return Play(*pcm, rate, cancel);
}

std::vector<float> Chime(std::initializer_list<float> hz, std::chrono::milliseconds each, std::uint32_t sampleRate) {
    const auto n = static_cast<std::size_t>(sampleRate * each.count() / 1000);
    std::vector<float> out;
    out.reserve(n * hz.size());
    for (float f : hz) {
        for (std::size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / sampleRate;
            const double env = std::sin(std::numbers::pi * static_cast<double>(i) / static_cast<double>(n));  // fade in/out
            out.push_back(static_cast<float>(0.25 * env * std::sin(2.0 * std::numbers::pi * f * t)));
        }
    }
    return out;
}

}  // namespace speaker
std::expected<void, std::string> SaveWav16k(const std::filesystem::path& file, std::span<const float> pcm) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return std::unexpected(std::format("cannot write {}", file.string()));
    auto put32 = [&](std::uint32_t v) {
        const char b[4] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff),
                           static_cast<char>((v >> 16) & 0xff), static_cast<char>((v >> 24) & 0xff)};
        out.write(b, 4);
    };
    auto put16 = [&](std::uint16_t v) {
        const char b[2] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff)};
        out.write(b, 2);
    };
    const auto bytes = static_cast<std::uint32_t>(pcm.size() * 2);
    out.write("RIFF", 4);
    put32(36 + bytes);
    out.write("WAVEfmt ", 8);
    put32(16);
    put16(1);  // PCM
    put16(1);  // mono
    put32(kCaptureRate);
    put32(kCaptureRate * 2);
    put16(2);
    put16(16);
    out.write("data", 4);
    put32(bytes);
    for (float f : pcm) {
        const auto s = static_cast<std::int16_t>(std::lround(std::clamp(f, -1.0f, 1.0f) * 32767.0f));
        put16(static_cast<std::uint16_t>(s));
    }
    if (!out) return std::unexpected(std::format("write to {} failed", file.string()));
    return {};
}

}  // namespace hc
