// The Windows desktop: media keys, the clipboard, windows, typing, screen
// capture, toasts, power and system figures, for the skills in src/skills.
#include "Desktop.hpp"

#include "Actions.hpp"
#include "ImageGen.hpp"
#include "Process.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <format>
#include <thread>

#include <windows.h>
#include <shellapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

// GDI+ uses min/max unqualified, which NOMINMAX hides.
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <objidl.h>
#include <gdiplus.h>

namespace hc {
namespace {

namespace fs = std::filesystem;

std::wstring Widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string Narrow(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string Lower(std::string_view s) {
    std::string out;
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::string LastError(std::string_view what) { return std::format("{} failed (error {})", what, GetLastError()); }

std::expected<void, std::string> Send(std::vector<INPUT>& inputs) {
    if (inputs.empty()) return {};
    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    if (sent != inputs.size()) return std::unexpected(LastError("SendInput"));
    return {};
}

INPUT Key(WORD vk, bool up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    return in;
}

/// A PowerShell 5.1 script run hidden. -EncodedCommand (UTF-16LE base64)
/// means nothing in the script is ever parsed by a command line.
std::vector<std::string> PowerShell(std::string_view script) {
    const std::wstring w = Widen(script);
    const std::string utf16(reinterpret_cast<const char*>(w.data()), w.size() * sizeof(wchar_t));
    return {"powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-WindowStyle", "Hidden",
            "-EncodedCommand", Base64Encode(utf16)};
}

/// A string for a PowerShell script, passed as base64 so it can't break out.
std::string PsString(std::string_view utf8) {
    return std::format("([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('{}')))", Base64Encode(utf8));
}

// --- windows ----------------------------------------------------------------

struct AppWindow {
    HWND hwnd;
    std::string title;
    std::string exe;  // lower-case file stem: "chrome", "winword"
};

std::string ExeStem(DWORD pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t path[MAX_PATH];
    DWORD size = MAX_PATH;
    std::string stem;
    if (QueryFullProcessImageNameW(p, 0, path, &size)) stem = Lower(fs::path{std::wstring{path, size}}.stem().string());
    CloseHandle(p);
    return stem;
}

std::vector<AppWindow> AppWindows() {
    std::vector<AppWindow> out;
    EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto& list = *reinterpret_cast<std::vector<AppWindow>*>(param);
            if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
            if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
            wchar_t cls[64];
            GetClassNameW(hwnd, cls, 64);
            const std::wstring_view c{cls};
            if (c == L"Progman" || c == L"Shell_TrayWnd" || c == L"WorkerW" || c == L"Shell_SecondaryTrayWnd") return TRUE;
            wchar_t title[512];
            const int n = GetWindowTextW(hwnd, title, 512);
            if (n <= 0) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == GetCurrentProcessId()) return TRUE;
            list.push_back({hwnd, Narrow(std::wstring_view{title, static_cast<std::size_t>(n)}), ExeStem(pid)});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    // Our own console window belongs to conhost/Windows Terminal, not to us.
    const HWND console = GetConsoleWindow();
    std::erase_if(out, [console](const AppWindow& w) { return w.hwnd == console; });
    return out;
}

/// Spoken app names to process names.
std::string ExeFor(const std::string& app) {
    static const std::array<std::pair<std::string_view, std::string_view>, 26> kAliases{{
        {"chrome", "chrome"},          {"google chrome", "chrome"},  {"edge", "msedge"},
        {"microsoft edge", "msedge"},  {"firefox", "firefox"},       {"word", "winword"},
        {"microsoft word", "winword"}, {"excel", "excel"},           {"powerpoint", "powerpnt"},
        {"outlook", "outlook"},        {"explorer", "explorer"},     {"file explorer", "explorer"},
        {"files", "explorer"},         {"vs code", "code"},          {"visual studio code", "code"},
        {"vscode", "code"},            {"visual studio", "devenv"},  {"terminal", "windowsterminal"},
        {"windows terminal", "windowsterminal"}, {"teams", "ms-teams"}, {"notepad", "notepad"},
        {"spotify", "spotify"},        {"discord", "discord"},       {"steam", "steamwebhelper"},
        {"task manager", "taskmgr"},   {"settings", "systemsettings"},
    }};
    for (const auto& [name, exe] : kAliases) {
        if (app == name) return std::string{exe};
    }
    std::string compact;
    for (char c : app) {
        if (c != ' ') compact.push_back(c);
    }
    return compact;
}

/// Windows for an app: by process name first, then by title.
std::vector<AppWindow> Matching(std::string_view appName) {
    const std::string app = Lower(appName);
    const std::string exe = ExeFor(app);
    auto windows = AppWindows();
    std::vector<AppWindow> byExe, byTitle;
    for (auto& w : windows) {
        if (w.exe == exe || (exe.size() >= 4 && w.exe.starts_with(exe))) byExe.push_back(w);
        else if (app.size() >= 3 && Lower(w.title).find(app) != std::string::npos) byTitle.push_back(w);
    }
    return byExe.empty() ? byTitle : byExe;
}

// --- desktop ----------------------------------------------------------------

class WindowsDesktop final : public Desktop {
public:
    WindowsDesktop() {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&gdiplus_, &input, nullptr) != Gdiplus::Ok) gdiplus_ = 0;
    }
    ~WindowsDesktop() override {
        if (gdiplus_) Gdiplus::GdiplusShutdown(gdiplus_);
    }

    std::expected<void, std::string> PressMediaKey(MediaKey key) override {
        WORD vk = VK_MEDIA_PLAY_PAUSE;
        switch (key) {
            case MediaKey::PlayPause: vk = VK_MEDIA_PLAY_PAUSE; break;
            case MediaKey::Next: vk = VK_MEDIA_NEXT_TRACK; break;
            case MediaKey::Previous: vk = VK_MEDIA_PREV_TRACK; break;
            case MediaKey::Stop: vk = VK_MEDIA_STOP; break;
        }
        std::vector<INPUT> in{Key(vk, false), Key(vk, true)};
        return Send(in);
    }

    std::expected<std::optional<NowPlaying>, std::string> CurrentMedia() override {
        // Global System Media Transport Controls, through PowerShell's WinRT
        // projection (Windows PowerShell 5.1, not pwsh).
        constexpr std::string_view kScript = R"PS(
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
    $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Await($op, $type) {
    $task = $asTask.MakeGenericMethod($type).Invoke($null, @($op))
    $task.Wait(-1) | Out-Null
    $task.Result
}
[Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager, Windows.Media.Control, ContentType = WindowsRuntime] | Out-Null
$manager = Await ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager]::RequestAsync()) ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager])
$session = $manager.GetCurrentSession()
if ($session -eq $null) { exit 0 }
$props = Await ($session.TryGetMediaPropertiesAsync()) ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionMediaProperties])
$out = "$($props.Title)`t$($props.Artist)`t$($session.SourceAppUserModelId)"
[Console]::OutputEncoding = [Text.Encoding]::UTF8
[Console]::Out.Write($out)
)PS";
        auto r = RunProcessOutput(PowerShell(kScript), std::chrono::seconds{15});
        if (!r) return std::unexpected(r.error());
        if (r->exitCode != 0) return std::unexpected(std::format("media query exited with {}", r->exitCode));
        std::string out = r->out;
        if (out.starts_with("\xEF\xBB\xBF")) out.erase(0, 3);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        if (out.empty()) return std::optional<NowPlaying>{};
        NowPlaying np;
        const auto a = out.find('\t');
        const auto b = a == std::string::npos ? std::string::npos : out.find('\t', a + 1);
        np.title = out.substr(0, a);
        if (a != std::string::npos) np.artist = out.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
        if (b != std::string::npos) np.app = out.substr(b + 1);
        if (np.title.empty() && np.artist.empty()) return std::optional<NowPlaying>{};
        return std::optional<NowPlaying>{std::move(np)};
    }

    std::expected<void, std::string> LockScreen() override {
        if (!LockWorkStation()) return std::unexpected(LastError("LockWorkStation"));
        return {};
    }

    std::expected<void, std::string> ShutDown(bool restart) override {
        const std::array<std::string, 4> argv{"shutdown.exe", restart ? "/r" : "/s", "/t", "0"};
        auto rc = RunProcess(argv);
        if (!rc) return std::unexpected(rc.error());
        if (*rc != 0) return std::unexpected(std::format("shutdown exited with {}", *rc));
        return {};
    }

    std::expected<std::string, std::string> ClipboardText() override {
        bool open = false;
        for (int i = 0; i < 10 && !open; ++i) {  // another app may hold it for a moment
            open = OpenClipboard(nullptr) != FALSE;
            if (!open) std::this_thread::sleep_for(std::chrono::milliseconds{30});
        }
        if (!open) return std::unexpected(LastError("OpenClipboard"));
        std::string text;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
                text = Narrow(w);
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
        return text;
    }

    std::expected<void, std::string> TypeText(std::string_view text) override {
        std::vector<INPUT> inputs;
        for (wchar_t c : Widen(text)) {
            if (c == L'\r') continue;
            if (c == L'\n') {
                inputs.push_back(Key(VK_RETURN, false));
                inputs.push_back(Key(VK_RETURN, true));
                continue;
            }
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wScan = static_cast<WORD>(c);
            in.ki.dwFlags = KEYEVENTF_UNICODE;
            inputs.push_back(in);
            in.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            inputs.push_back(in);
        }
        return Send(inputs);
    }

    std::expected<void, std::string> MinimiseAll() override {
        // The taskbar's own "minimise all" command (what Win+M does).
        if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) {
            constexpr WPARAM kMinimizeAll = 419;
            if (PostMessageW(tray, WM_COMMAND, kMinimizeAll, 0)) return {};
        }
        std::vector<INPUT> in{Key(VK_LWIN, false), Key('M', false), Key('M', true), Key(VK_LWIN, true)};
        return Send(in);
    }

    std::expected<std::string, std::string> SwitchTo(std::string_view app) override {
        auto windows = Matching(app);
        if (windows.empty()) return std::unexpected(std::format("no window for {}", app));
        const HWND hwnd = windows.front().hwnd;  // EnumWindows lists the most recently active first
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        // Windows only lets the foreground app hand over the foreground; a
        // synthetic Alt press counts as user input and lifts that lock.
        std::vector<INPUT> alt{Key(VK_MENU, false), Key(VK_MENU, true)};
        (void)Send(alt);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        return windows.front().title;
    }

    std::expected<int, std::string> CloseApp(std::string_view app) override {
        auto windows = Matching(app);
        int asked = 0;
        for (const auto& w : windows) {
            if (PostMessageW(w.hwnd, WM_CLOSE, 0, 0)) ++asked;
        }
        return asked;
    }

    std::expected<void, std::string> SaveScreenshot(const fs::path& png) override {
        if (!gdiplus_) return std::unexpected("GDI+ is not available");
        // Capture in physical pixels even if this process isn't DPI aware.
        using SetCtx = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto setCtx = reinterpret_cast<SetCtx>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext")));
        DPI_AWARENESS_CONTEXT previous = nullptr;
        if (setCtx) previous = setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

        const int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
        HGDIOBJ old = SelectObject(mem, bmp);
        const BOOL copied = BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT);
        SelectObject(mem, old);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        if (setCtx && previous) setCtx(previous);

        std::expected<void, std::string> result;
        if (!copied) {
            result = std::unexpected(LastError("BitBlt"));
        } else {
            std::error_code ec;
            fs::create_directories(png.parent_path(), ec);
            Gdiplus::Bitmap image(bmp, nullptr);
            // The PNG encoder's fixed CLSID.
            const CLSID kPng{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
            if (image.Save(png.wstring().c_str(), &kPng, nullptr) != Gdiplus::Ok) {
                result = std::unexpected(std::format("cannot save {}", png.string()));
            }
        }
        DeleteObject(bmp);
        return result;
    }

    std::expected<void, std::string> Notify(std::string_view title, std::string_view text) override {
        // A toast under Windows PowerShell's app id, which needs no
        // registration (plain Win32 apps can't toast without one).
        const std::string script = std::format(R"PS(
[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] | Out-Null
$xml = [Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent([Windows.UI.Notifications.ToastTemplateType]::ToastText02)
$lines = $xml.GetElementsByTagName('text')
$lines.Item(0).AppendChild($xml.CreateTextNode({})) | Out-Null
$lines.Item(1).AppendChild($xml.CreateTextNode({})) | Out-Null
$toast = [Windows.UI.Notifications.ToastNotification]::new($xml)
$id = '{{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}}\WindowsPowerShell\v1.0\powershell.exe'
[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($id).Show($toast)
)PS",
                                               PsString(title), PsString(text));
        auto rc = RunProcess(PowerShell(script), {.stdinFile = std::nullopt, .quiet = true, .wait = false, .newConsole = false});
        if (!rc) return std::unexpected(rc.error());
        return {};
    }

    std::expected<void, std::string> ShowFileSearch(std::string_view query, const fs::path& where) override {
        const std::string uri = std::format("search-ms:displayname={}&crumb=filename:{}&crumb=location:{}",
                                            UrlEncode(std::format("Files named {}", query)), UrlEncode(query),
                                            UrlEncode(where.string()));
        const auto result = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", Widen(uri).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32) return std::unexpected(std::format("ShellExecute failed ({})", result));
        return {};
    }

    std::expected<Battery, std::string> BatteryStatus() override {
        SYSTEM_POWER_STATUS s{};
        if (!GetSystemPowerStatus(&s)) return std::unexpected(LastError("GetSystemPowerStatus"));
        Battery b;
        b.present = (s.BatteryFlag & 128) == 0 && s.BatteryFlag != 255;
        b.percent = s.BatteryLifePercent == 255 ? -1 : s.BatteryLifePercent;
        b.charging = (s.BatteryFlag & 8) != 0;
        b.pluggedIn = s.ACLineStatus == 1;
        return b;
    }

    std::expected<double, std::string> CpuPercent() override {
        auto ticks = [](const FILETIME& f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
        FILETIME i1, k1, u1, i2, k2, u2;
        if (!GetSystemTimes(&i1, &k1, &u1)) return std::unexpected(LastError("GetSystemTimes"));
        std::this_thread::sleep_for(std::chrono::milliseconds{250});
        if (!GetSystemTimes(&i2, &k2, &u2)) return std::unexpected(LastError("GetSystemTimes"));
        const double idle = static_cast<double>(ticks(i2) - ticks(i1));
        const double total = static_cast<double>((ticks(k2) - ticks(k1)) + (ticks(u2) - ticks(u1)));  // kernel includes idle
        if (total <= 0) return 0.0;
        return std::clamp(100.0 * (1.0 - idle / total), 0.0, 100.0);
    }

    std::expected<Memory, std::string> MemoryStatus() override {
        MEMORYSTATUSEX m{};
        m.dwLength = sizeof m;
        if (!GlobalMemoryStatusEx(&m)) return std::unexpected(LastError("GlobalMemoryStatusEx"));
        return Memory{.total = m.ullTotalPhys, .available = m.ullAvailPhys};
    }

    std::expected<std::vector<Disk>, std::string> Disks() override {
        std::vector<Disk> disks;
        const DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (!(drives & (1u << i))) continue;
            const std::wstring root = std::wstring(1, static_cast<wchar_t>(L'A' + i)) + L":\\";
            if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) continue;
            ULARGE_INTEGER freeToUs{}, total{}, freeAll{};
            if (!GetDiskFreeSpaceExW(root.c_str(), &freeToUs, &total, &freeAll)) continue;
            disks.push_back({.root = fs::path{root}, .total = total.QuadPart, .free = freeToUs.QuadPart});
        }
        if (disks.empty()) return std::unexpected("no fixed drives found");
        return disks;
    }

    std::expected<std::vector<std::string>, std::string> LocalAddresses() override {
        ULONG size = 16 * 1024;
        std::vector<unsigned char> buffer(size);
        auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        constexpr ULONG kFlags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                 GAA_FLAG_SKIP_DNS_SERVER;
        ULONG rc = GetAdaptersAddresses(AF_UNSPEC, kFlags, nullptr, list, &size);
        if (rc == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(size);
            list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
            rc = GetAdaptersAddresses(AF_UNSPEC, kFlags, nullptr, list, &size);
        }
        if (rc != NO_ERROR) return std::unexpected(std::format("GetAdaptersAddresses failed ({})", rc));
        std::vector<std::string> v4, v6;
        for (auto* a = list; a; a = a->Next) {
            // Only adapters that are up and route somewhere: skips Hyper-V,
            // WSL and VPN stubs that have no gateway.
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || !a->FirstGatewayAddress) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                char text[INET6_ADDRSTRLEN] = {};
                const sockaddr* sa = u->Address.lpSockaddr;
                if (sa->sa_family == AF_INET) {
                    inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(sa)->sin_addr, text, sizeof text);
                    v4.emplace_back(text);
                } else if (sa->sa_family == AF_INET6) {
                    const auto* in6 = reinterpret_cast<const sockaddr_in6*>(sa);
                    if (IN6_IS_ADDR_LINKLOCAL(&in6->sin6_addr)) continue;
                    inet_ntop(AF_INET6, &in6->sin6_addr, text, sizeof text);
                    v6.emplace_back(text);
                }
            }
        }
        v4.insert(v4.end(), v6.begin(), v6.end());
        return v4;
    }

private:
    ULONG_PTR gdiplus_ = 0;
};

}  // namespace

std::shared_ptr<Desktop> SystemDesktop() {
    static const auto desktop = std::make_shared<WindowsDesktop>();
    return desktop;
}

}  // namespace hc
