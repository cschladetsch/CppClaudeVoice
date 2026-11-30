#include "EchoCancel.hpp"

#include "Segmenter.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <format>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <dmo.h>         // IMediaObject, IMediaBuffer, MoInitMediaType (msdmo.lib)
#include <uuids.h>       // MEDIATYPE_Audio, MEDIASUBTYPE_PCM, FORMAT_WaveFormatEx (strmiids.lib)
#include <propsys.h>     // IPropertyStore
#include <wmcodecdsp.h>  // CLSID_CWMAudioAEC, MFPKEY_WMAAECMA_* (wmcodecdspuuid.lib)
#endif

namespace hc {

namespace {
constexpr std::size_t kMaxQueued = kCaptureRate * 30;  // 30 s backlog cap, like Microphone
}  // namespace

struct EchoCancelledMicrophone::Impl {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<float> queue;
    std::unique_ptr<SilentStream> keepAlive;
    std::jthread worker;

    void Push(std::span<const float> samples) {
        {
            std::scoped_lock lock{mutex};
            queue.insert(queue.end(), samples.begin(), samples.end());
            if (queue.size() > kMaxQueued) {
                queue.erase(queue.begin(), queue.begin() + static_cast<std::ptrdiff_t>(queue.size() - kMaxQueued));
            }
        }
        ready.notify_one();
    }
};

EchoCancelledMicrophone::EchoCancelledMicrophone(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
EchoCancelledMicrophone::~EchoCancelledMicrophone() = default;  // the jthread stops the DSP loop

std::vector<float> EchoCancelledMicrophone::Read(std::chrono::milliseconds timeout) {
    std::unique_lock lock{impl_->mutex};
    impl_->ready.wait_for(lock, timeout, [this] { return !impl_->queue.empty(); });
    std::vector<float> out(impl_->queue.begin(), impl_->queue.end());
    impl_->queue.clear();
    return out;
}

void EchoCancelledMicrophone::Flush() {
    std::scoped_lock lock{impl_->mutex};
    impl_->queue.clear();
}

#if defined(_WIN32)

namespace {

// MFPKEY_WMAAECMA_SYSTEM_MODE and SINGLE_CHANNEL_AEC from the Windows SDK's
// wmcodecdsp.h, spelled out because MinGW's copy of that header lacks them.
constexpr PROPERTYKEY kAecSystemMode{{0x6f52c567, 0x0360, 0x4bd2, {0x96, 0x17, 0xcc, 0xbf, 0x14, 0x21, 0xc9, 0x39}},
                                     PID_FIRST_USABLE + 0};
constexpr LONG kSingleChannelAec = 0;

std::string HrText(const char* what, HRESULT hr) {
    return std::format("{} failed (HRESULT 0x{:08X})", what, static_cast<unsigned long>(hr));
}

/// The minimal IMediaBuffer the DSP writes its output into.
class Buffer final : public IMediaBuffer {
public:
    explicit Buffer(DWORD capacity) : data_(capacity) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IMediaBuffer) {
            *out = static_cast<IMediaBuffer*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG n = InterlockedDecrement(&refs_);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }
    STDMETHODIMP SetLength(DWORD length) override {
        if (length > data_.size()) return E_INVALIDARG;
        length_ = length;
        return S_OK;
    }
    STDMETHODIMP GetMaxLength(DWORD* max) override {
        if (max == nullptr) return E_POINTER;
        *max = static_cast<DWORD>(data_.size());
        return S_OK;
    }
    STDMETHODIMP GetBufferAndLength(BYTE** buffer, DWORD* length) override {
        if (buffer != nullptr) *buffer = data_.data();
        if (length != nullptr) *length = length_;
        return S_OK;
    }

private:
    ~Buffer() = default;
    std::vector<BYTE> data_;
    DWORD length_ = 0;
    LONG refs_ = 1;
};

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() {
        if (p != nullptr) p->Release();
    }
    T* operator->() const { return p; }
    void Reset() {
        if (p != nullptr) p->Release();
        p = nullptr;
    }
};

/// Sets up the DSP in single-channel AEC mode (default microphone, default
/// speaker), 16 kHz mono 16-bit output.
HRESULT CreateDsp(ComPtr<IMediaObject>& dmo, std::string& error) {
    HRESULT hr = CoCreateInstance(CLSID_CWMAudioAEC, nullptr, CLSCTX_INPROC_SERVER, IID_IMediaObject,
                                  reinterpret_cast<void**>(&dmo.p));
    if (FAILED(hr)) {
        error = HrText("creating the Windows Voice Capture DSP", hr);
        return hr;
    }
    ComPtr<IPropertyStore> props;
    hr = dmo->QueryInterface(IID_IPropertyStore, reinterpret_cast<void**>(&props.p));
    if (FAILED(hr)) {
        error = HrText("IPropertyStore", hr);
        return hr;
    }
    PROPVARIANT mode;
    PropVariantInit(&mode);
    mode.vt = VT_I4;
    mode.lVal = kSingleChannelAec;
    // If this fails the DSP's own default mode may still work; starting it below decides.
    if (hr = props->SetValue(kAecSystemMode, mode); FAILED(hr)) spdlog::warn("{}", HrText("setting AEC mode", hr));

    DMO_MEDIA_TYPE mt{};
    hr = MoInitMediaType(&mt, sizeof(WAVEFORMATEX));
    if (FAILED(hr)) {
        error = HrText("MoInitMediaType", hr);
        return hr;
    }
    mt.majortype = MEDIATYPE_Audio;
    mt.subtype = MEDIASUBTYPE_PCM;
    mt.lSampleSize = 0;
    mt.bFixedSizeSamples = TRUE;
    mt.bTemporalCompression = FALSE;
    mt.formattype = FORMAT_WaveFormatEx;
    auto* wf = reinterpret_cast<WAVEFORMATEX*>(mt.pbFormat);
    wf->wFormatTag = WAVE_FORMAT_PCM;
    wf->nChannels = 1;
    wf->nSamplesPerSec = kCaptureRate;
    wf->nAvgBytesPerSec = kCaptureRate * 2;
    wf->nBlockAlign = 2;
    wf->wBitsPerSample = 16;
    wf->cbSize = 0;
    hr = dmo->SetOutputType(0, &mt, 0);
    MoFreeMediaType(&mt);
    if (FAILED(hr)) {
        error = HrText("setting the DSP output format", hr);
        return hr;
    }
    hr = dmo->AllocateStreamingResources();
    if (FAILED(hr)) error = HrText("starting the DSP", hr);
    return hr;
}

// Pulls cancelled audio from the DSP until it fails (or we are asked to stop).
// Returns the failure, or S_OK on stop.
HRESULT Pump(std::stop_token stop, IMediaObject& dmo, EchoCancelledMicrophone::Impl& impl) {
    auto* buffer = new Buffer(kCaptureRate * 2);  // 1 s of 16-bit samples
    std::vector<float> samples;
    HRESULT result = S_OK;
    while (!stop.stop_requested() && SUCCEEDED(result)) {
        DMO_OUTPUT_DATA_BUFFER out{};
        out.pBuffer = buffer;
        do {
            buffer->SetLength(0);
            out.dwStatus = 0;
            DWORD status = 0;
            if (const HRESULT hr = dmo.ProcessOutput(0, 1, &out, &status); FAILED(hr)) {
                result = hr;
                break;
            }
            BYTE* data = nullptr;
            DWORD length = 0;
            buffer->GetBufferAndLength(&data, &length);
            const auto* pcm = reinterpret_cast<const std::int16_t*>(data);
            samples.resize(length / 2);
            for (std::size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<float>(pcm[i]) / 32768.0f;
            if (!samples.empty()) impl.Push(samples);
        } while ((out.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE) != 0);
        if (SUCCEEDED(result)) std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    buffer->Release();
    return result;
}

void RunDsp(std::stop_token stop, EchoCancelledMicrophone::Impl& impl, std::promise<std::string>& started) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        ComPtr<IMediaObject> dmo;
        std::string error;
        if (FAILED(CreateDsp(dmo, error))) {
            started.set_value(error);
            if (SUCCEEDED(com)) CoUninitialize();
            return;
        }
        started.set_value({});

        // The DSP dies for good when its devices go away (AUDCLNT_E_DEVICE_INVALIDATED:
        // a headset plugged in, the default device changed, sleep and resume).
        // Without this the microphone went silent with only a single warning.
        for (int attempt = 0; !stop.stop_requested();) {
            const HRESULT hr = Pump(stop, *dmo.p, impl);
            if (stop.stop_requested()) break;
            if (attempt == 0) spdlog::warn("echo cancellation: {}; restarting the microphone", HrText("ProcessOutput", hr));
            dmo->FreeStreamingResources();
            dmo.Reset();
            // Back off 0.5 s, 1 s, 2 s ... capped at 5 s, so a missing mic doesn't spin.
            const auto wait = std::chrono::milliseconds{std::min(500 << std::min(attempt, 4), 5000)};
            for (auto until = std::chrono::steady_clock::now() + wait;
                 !stop.stop_requested() && std::chrono::steady_clock::now() < until;) {
                std::this_thread::sleep_for(std::chrono::milliseconds{50});
            }
            if (stop.stop_requested()) break;
            // The DSP needs a live render stream on the (possibly new) default speaker.
            impl.keepAlive.reset();
            if (auto keepAlive = SilentStream::Open()) impl.keepAlive = std::move(*keepAlive);
            if (FAILED(CreateDsp(dmo, error))) {
                if (attempt == 0) spdlog::warn("echo cancellation: {}; will keep trying", error);
                dmo.Reset();
                ++attempt;
                continue;
            }
            spdlog::info("echo cancellation: microphone restarted");
            attempt = 0;
        }
        if (dmo.p != nullptr) dmo->FreeStreamingResources();
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

}  // namespace

std::expected<std::unique_ptr<EchoCancelledMicrophone>, std::string> EchoCancelledMicrophone::Open() {
    auto impl = std::make_unique<Impl>();
    // The DSP fails with "no active render stream" while nothing plays.
    auto keepAlive = SilentStream::Open();
    if (!keepAlive) return std::unexpected(keepAlive.error());
    impl->keepAlive = std::move(*keepAlive);

    std::promise<std::string> started;
    auto ready = started.get_future();
    Impl& ref = *impl;
    impl->worker = std::jthread{[&ref, &started](std::stop_token stop) { RunDsp(stop, ref, started); }};
    if (auto error = ready.get(); !error.empty()) return std::unexpected(error);  // the worker has exited
    spdlog::info("microphone: default device, with echo cancellation");
    return std::unique_ptr<EchoCancelledMicrophone>{new EchoCancelledMicrophone(std::move(impl))};
}

#else

std::expected<std::unique_ptr<EchoCancelledMicrophone>, std::string> EchoCancelledMicrophone::Open() {
    return std::unexpected("echo cancellation is only available on Windows");
}

#endif

namespace {

struct Measured {
    float room = 0.0f;     // RMS before the tones
    float speaker = 0.0f;  // RMS while they play
};

Measured Measure(AudioSource& source) {
    using namespace std::chrono_literals;
    const auto tones = speaker::Chime({440.0f, 554.0f, 659.0f, 880.0f, 659.0f, 554.0f, 440.0f, 330.0f}, 350ms, 24000);
    source.Flush();
    std::vector<float> before, during;
    for (auto end = std::chrono::steady_clock::now() + 600ms; std::chrono::steady_clock::now() < end;) {
        auto chunk = source.Read(100ms);
        before.insert(before.end(), chunk.begin(), chunk.end());
    }
    std::jthread play{[&] {
        if (auto ok = speaker::Play(tones, 24000); !ok) spdlog::error("{}", ok.error());
    }};
    for (auto end = std::chrono::steady_clock::now() + 2800ms; std::chrono::steady_clock::now() < end;) {
        auto chunk = source.Read(100ms);
        during.insert(during.end(), chunk.begin(), chunk.end());
    }
    return {.room = Segmenter::Rms(before), .speaker = Segmenter::Rms(during)};
}

double Db(float a, float b) { return 20.0 * std::log10(std::max(a, 1e-6f) / std::max(b, 1e-6f)); }

}  // namespace

int RunEchoTest(int captureDevice) {
    std::cout << "Echo test: playing tones through the speaker and recording them. Keep the room quiet.\n";
    auto plainMic = Microphone::Open(captureDevice);
    if (!plainMic) {
        std::cerr << plainMic.error() << '\n';
        return 1;
    }
    const Measured plain = Measure(**plainMic);
    plainMic->reset();
    std::cout << std::format("  plain microphone:   room {:.4f}, with the speaker {:.4f} ({:+.1f} dB)\n", plain.room,
                             plain.speaker, Db(plain.speaker, plain.room));

    auto aec = EchoCancelledMicrophone::Open();
    if (!aec) {
        std::cout << "  echo cancellation: unavailable (" << aec.error() << ")\n";
        return 1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{500});  // let the canceller converge on silence
    const Measured cancelled = Measure(**aec);
    std::cout << std::format("  echo cancelled:     room {:.4f}, with the speaker {:.4f} ({:+.1f} dB)\n",
                             cancelled.room, cancelled.speaker, Db(cancelled.speaker, cancelled.room));
    std::cout << std::format("  the speaker is {:.1f} dB quieter with echo cancellation\n",
                             Db(plain.speaker, cancelled.speaker));
    return 0;
}

}  // namespace hc
