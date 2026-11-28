#include "Volume.hpp"

#include "Process.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#endif

namespace hc {
namespace {

#if defined(_WIN32)

// Spelled out so no uuid library or __uuidof support is needed.
constexpr GUID kClsidMMDeviceEnumerator{0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
constexpr GUID kIidIMMDeviceEnumerator{0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
constexpr GUID kIidIAudioEndpointVolume{0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};

struct Releaser {
    void operator()(IUnknown* p) const {
        if (p != nullptr) p->Release();
    }
};
template <class T>
using Com = std::unique_ptr<T, Releaser>;

std::string HrError(const char* what, HRESULT hr) {
    return std::format("{} failed (0x{:08X})", what, static_cast<unsigned>(hr));
}

class WindowsVolume final : public VolumeControl {
public:
    std::expected<float, std::string> Get() override {
        auto ep = Endpoint();
        if (!ep) return std::unexpected(ep.error());
        float level = 0;
        if (HRESULT hr = (*ep)->GetMasterVolumeLevelScalar(&level); FAILED(hr)) {
            return std::unexpected(HrError("GetMasterVolumeLevelScalar", hr));
        }
        return level;
    }
    std::expected<void, std::string> Set(float level) override {
        auto ep = Endpoint();
        if (!ep) return std::unexpected(ep.error());
        if (HRESULT hr = (*ep)->SetMasterVolumeLevelScalar(std::clamp(level, 0.0f, 1.0f), nullptr); FAILED(hr)) {
            return std::unexpected(HrError("SetMasterVolumeLevelScalar", hr));
        }
        return {};
    }
    std::expected<bool, std::string> Muted() override {
        auto ep = Endpoint();
        if (!ep) return std::unexpected(ep.error());
        BOOL muted = FALSE;
        if (HRESULT hr = (*ep)->GetMute(&muted); FAILED(hr)) return std::unexpected(HrError("GetMute", hr));
        return muted != FALSE;
    }
    std::expected<void, std::string> SetMuted(bool muted) override {
        auto ep = Endpoint();
        if (!ep) return std::unexpected(ep.error());
        if (HRESULT hr = (*ep)->SetMute(muted ? TRUE : FALSE, nullptr); FAILED(hr)) {
            return std::unexpected(HrError("SetMute", hr));
        }
        return {};
    }

private:
    /// Fresh each call so a changed default device (headphones plugged in) is honoured.
    static std::expected<Com<IAudioEndpointVolume>, std::string> Endpoint() {
        // Any apartment will do; RPC_E_CHANGED_MODE means COM is already up on this thread.
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(init) && init != RPC_E_CHANGED_MODE) return std::unexpected(HrError("CoInitializeEx", init));

        IMMDeviceEnumerator* rawEnum = nullptr;
        if (HRESULT hr = CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL, kIidIMMDeviceEnumerator,
                                          reinterpret_cast<void**>(&rawEnum));
            FAILED(hr)) {
            return std::unexpected(HrError("CoCreateInstance(MMDeviceEnumerator)", hr));
        }
        Com<IMMDeviceEnumerator> enumerator{rawEnum};
        IMMDevice* rawDevice = nullptr;
        if (HRESULT hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &rawDevice); FAILED(hr)) {
            return std::unexpected(HrError("GetDefaultAudioEndpoint", hr));
        }
        Com<IMMDevice> device{rawDevice};
        IAudioEndpointVolume* rawVolume = nullptr;
        if (HRESULT hr = device->Activate(kIidIAudioEndpointVolume, CLSCTX_ALL, nullptr,
                                          reinterpret_cast<void**>(&rawVolume));
            FAILED(hr)) {
            return std::unexpected(HrError("Activate(IAudioEndpointVolume)", hr));
        }
        return Com<IAudioEndpointVolume>{rawVolume};
    }
};

#else

std::expected<void, std::string> Run(std::vector<std::string> argv) {
    auto rc = RunProcess(argv);
    if (!rc) return std::unexpected(rc.error());
    if (*rc != 0) return std::unexpected(std::format("{} exited with {}", argv[0], *rc));
    return {};
}

class CommandVolume final : public VolumeControl {
public:
    std::expected<float, std::string> Get() override {
        return std::unexpected("reading the volume is only supported on Windows");
    }
    std::expected<bool, std::string> Muted() override {
        return std::unexpected("reading the mute state is only supported on Windows");
    }
    std::expected<void, std::string> Set(float level) override {
        const int pct = static_cast<int>(std::lround(std::clamp(level, 0.0f, 1.0f) * 100.0f));
#if defined(__APPLE__)
        return Run({"osascript", "-e", std::format("set volume output volume {}", pct)});
#else
        return Run({"pactl", "set-sink-volume", "@DEFAULT_SINK@", std::format("{}%", pct)});
#endif
    }
    std::expected<void, std::string> SetMuted(bool muted) override {
#if defined(__APPLE__)
        return Run({"osascript", "-e", std::format("set volume output muted {}", muted ? "true" : "false")});
#else
        return Run({"pactl", "set-sink-mute", "@DEFAULT_SINK@", muted ? "1" : "0"});
#endif
    }
};

#endif

}  // namespace

std::unique_ptr<VolumeControl> MakeSystemVolume() {
#if defined(_WIN32)
    return std::make_unique<WindowsVolume>();
#else
    return std::make_unique<CommandVolume>();
#endif
}

}  // namespace hc
