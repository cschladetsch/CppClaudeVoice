#include "Volume.hpp"

#include "Process.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <audiopolicy.h>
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
constexpr GUID kIidIAudioSessionManager2{0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
constexpr GUID kIidIAudioSessionControl{0xF4B1A599, 0x7266, 0x4319, {0xA8, 0xCA, 0xE7, 0x0A, 0xCB, 0x11, 0xE8, 0xCD}};
constexpr GUID kIidIAudioSessionControl2{0xBFB7FF88, 0x7239, 0x4FC9, {0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D}};
constexpr GUID kIidISimpleAudioVolume{0x87CE5498, 0x68D6, 0x44E5, {0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8}};
constexpr GUID kIidIAudioSessionNotification{0x641DD20B, 0x4D41, 0x49CC, {0xAB, 0xA3, 0x17, 0x4B, 0x94, 0x77, 0xBB, 0x08}};
constexpr GUID kIidIUnknown{0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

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

/// Mutes and restores other programs' audio sessions, leaving ours alone.
class SessionMuter {
public:
    /// Mutes the session unless it is this process's or already muted.
    void MuteIfOther(IAudioSessionControl* session) {
        IAudioSessionControl2* rawControl = nullptr;
        if (FAILED(session->QueryInterface(kIidIAudioSessionControl2, reinterpret_cast<void**>(&rawControl)))) return;
        Com<IAudioSessionControl2> control{rawControl};
        DWORD pid = 0;
        control->GetProcessId(&pid);  // fails for multi-process sessions; pid stays 0 and they get muted
        if (pid == GetCurrentProcessId()) return;
        ISimpleAudioVolume* rawVolume = nullptr;
        if (FAILED(session->QueryInterface(kIidISimpleAudioVolume, reinterpret_cast<void**>(&rawVolume)))) return;
        Com<ISimpleAudioVolume> volume{rawVolume};
        BOOL already = FALSE;
        if (SUCCEEDED(volume->GetMute(&already)) && already) return;  // muted by you: leave it muted later too
        if (FAILED(volume->SetMute(TRUE, nullptr))) return;
        LPWSTR id = nullptr;
        if (SUCCEEDED(control->GetSessionInstanceIdentifier(&id)) && id != nullptr) {
            std::scoped_lock lock{mutex_};
            muted_.insert(id);
            CoTaskMemFree(id);
        }
    }

    /// Unmutes the sessions MuteIfOther muted that are still there.
    void Restore(IAudioSessionEnumerator* sessions) {
        std::scoped_lock lock{mutex_};
        int count = 0;
        if (sessions != nullptr) sessions->GetCount(&count);
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* rawSession = nullptr;
            if (FAILED(sessions->GetSession(i, &rawSession))) continue;
            Com<IAudioSessionControl> session{rawSession};
            IAudioSessionControl2* rawControl = nullptr;
            if (FAILED(session->QueryInterface(kIidIAudioSessionControl2, reinterpret_cast<void**>(&rawControl)))) continue;
            Com<IAudioSessionControl2> control{rawControl};
            LPWSTR id = nullptr;
            if (FAILED(control->GetSessionInstanceIdentifier(&id)) || id == nullptr) continue;
            const bool ours = muted_.contains(id);
            CoTaskMemFree(id);
            if (!ours) continue;
            ISimpleAudioVolume* rawVolume = nullptr;
            if (FAILED(session->QueryInterface(kIidISimpleAudioVolume, reinterpret_cast<void**>(&rawVolume)))) continue;
            Com<ISimpleAudioVolume> volume{rawVolume};
            volume->SetMute(FALSE, nullptr);
        }
        muted_.clear();
    }

private:
    std::mutex mutex_;
    std::set<std::wstring, std::less<>> muted_;
};

/// Mutes programs that start playing while everything else is muted.
class NewSessionMuter final : public IAudioSessionNotification {
public:
    explicit NewSessionMuter(SessionMuter& muter) : muter_(muter) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_POINTER;
        if (riid == kIidIUnknown || riid == kIidIAudioSessionNotification) {
            *out = static_cast<IAudioSessionNotification*>(this);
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
    STDMETHODIMP OnSessionCreated(IAudioSessionControl* session) override {
        if (session != nullptr) muter_.MuteIfOther(session);
        return S_OK;
    }

private:
    ~NewSessionMuter() = default;
    SessionMuter& muter_;
    LONG refs_ = 1;
};

class WindowsVolume final : public VolumeControl {
public:
    ~WindowsVolume() override {
        if (othersMuted_) (void)SetMuted(false);  // don't leave everything silent after we exit
    }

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
        if (othersMuted_) return true;
        auto ep = Endpoint();
        if (!ep) return std::unexpected(ep.error());
        BOOL muted = FALSE;
        if (HRESULT hr = (*ep)->GetMute(&muted); FAILED(hr)) return std::unexpected(HrError("GetMute", hr));
        return muted != FALSE;
    }
    /// Mutes every other program's audio on the default speaker (so we can
    /// still be heard), including ones that start later; unmuting restores
    /// exactly those, and also lifts a master mute.
    std::expected<void, std::string> SetMuted(bool muted) override {
        auto manager = Sessions();
        if (!manager) return std::unexpected(manager.error());
        IAudioSessionEnumerator* rawSessions = nullptr;
        if (HRESULT hr = (*manager)->GetSessionEnumerator(&rawSessions); FAILED(hr)) {
            return std::unexpected(HrError("GetSessionEnumerator", hr));
        }
        Com<IAudioSessionEnumerator> sessions{rawSessions};

        if (!muted) {
            if (watcher_ != nullptr) {
                watchedManager_->UnregisterSessionNotification(watcher_);
                watcher_->Release();
                watcher_ = nullptr;
                watchedManager_.reset();
            }
            muter_.Restore(sessions.get());
            othersMuted_ = false;
            auto ep = Endpoint();
            if (!ep) return std::unexpected(ep.error());
            if (HRESULT hr = (*ep)->SetMute(FALSE, nullptr); FAILED(hr)) return std::unexpected(HrError("SetMute", hr));
            return {};
        }

        int count = 0;
        sessions->GetCount(&count);
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* rawSession = nullptr;
            if (FAILED(sessions->GetSession(i, &rawSession))) continue;
            Com<IAudioSessionControl> session{rawSession};
            muter_.MuteIfOther(session.get());
        }
        if (watcher_ == nullptr) {
            // Session notifications only start after GetSessionEnumerator, as above.
            watcher_ = new NewSessionMuter(muter_);
            if (FAILED((*manager)->RegisterSessionNotification(watcher_))) {
                watcher_->Release();
                watcher_ = nullptr;
            } else {
                watchedManager_ = std::move(*manager);
            }
        }
        othersMuted_ = true;
        return {};
    }

private:
    static std::expected<Com<IMMDevice>, std::string> DefaultDevice() {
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
        return Com<IMMDevice>{rawDevice};
    }

    /// Fresh each call so a changed default device (headphones plugged in) is honoured.
    static std::expected<Com<IAudioEndpointVolume>, std::string> Endpoint() {
        auto device = DefaultDevice();
        if (!device) return std::unexpected(device.error());
        IAudioEndpointVolume* rawVolume = nullptr;
        if (HRESULT hr = (*device)->Activate(kIidIAudioEndpointVolume, CLSCTX_ALL, nullptr,
                                             reinterpret_cast<void**>(&rawVolume));
            FAILED(hr)) {
            return std::unexpected(HrError("Activate(IAudioEndpointVolume)", hr));
        }
        return Com<IAudioEndpointVolume>{rawVolume};
    }

    static std::expected<Com<IAudioSessionManager2>, std::string> Sessions() {
        auto device = DefaultDevice();
        if (!device) return std::unexpected(device.error());
        IAudioSessionManager2* raw = nullptr;
        if (HRESULT hr = (*device)->Activate(kIidIAudioSessionManager2, CLSCTX_ALL, nullptr,
                                             reinterpret_cast<void**>(&raw));
            FAILED(hr)) {
            return std::unexpected(HrError("Activate(IAudioSessionManager2)", hr));
        }
        return Com<IAudioSessionManager2>{raw};
    }

    SessionMuter muter_;
    bool othersMuted_ = false;
    Com<IAudioSessionManager2> watchedManager_;
    NewSessionMuter* watcher_ = nullptr;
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
