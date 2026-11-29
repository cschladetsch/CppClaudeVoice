#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// The bits of the desktop the skills drive: media keys, the clipboard,
/// windows, typing, screenshots, notifications, power and system figures.
/// One interface so skills can be tested with a fake; the real one is
/// Windows (src/DesktopWin.cpp). Elsewhere most calls report that they
/// only work on Windows, and system figures come from /proc and friends.
class Desktop {
public:
    virtual ~Desktop() = default;

    // Media
    enum class MediaKey { PlayPause, Next, Previous, Stop };
    virtual std::expected<void, std::string> PressMediaKey(MediaKey key) = 0;
    struct NowPlaying {
        std::string title;
        std::string artist;
        std::string app;  // "Spotify.exe", "Chrome"
    };
    /// nullopt: nothing is playing (no media session).
    virtual std::expected<std::optional<NowPlaying>, std::string> CurrentMedia() = 0;

    // Power
    virtual std::expected<void, std::string> LockScreen() = 0;
    virtual std::expected<void, std::string> ShutDown(bool restart) = 0;

    // Clipboard and typing
    virtual std::expected<std::string, std::string> ClipboardText() = 0;
    /// Types UTF-8 text into whatever window has the keyboard focus.
    virtual std::expected<void, std::string> TypeText(std::string_view text) = 0;

    // Windows
    virtual std::expected<void, std::string> MinimiseAll() = 0;
    /// Brings the best-matching app window forward; returns its title.
    virtual std::expected<std::string, std::string> SwitchTo(std::string_view app) = 0;
    /// Asks every matching app window to close (as if its X was clicked);
    /// returns how many were asked. Never closes this app.
    virtual std::expected<int, std::string> CloseApp(std::string_view app) = 0;

    // Screen
    virtual std::expected<void, std::string> SaveScreenshot(const std::filesystem::path& png) = 0;

    // Notifications and search
    virtual std::expected<void, std::string> Notify(std::string_view title, std::string_view text) = 0;
    /// Opens a file-name search in Explorer, under `where`.
    virtual std::expected<void, std::string> ShowFileSearch(std::string_view query, const std::filesystem::path& where) = 0;

    // System figures
    struct Battery {
        bool present = false;
        int percent = -1;  // -1 unknown
        bool charging = false;
        bool pluggedIn = false;
    };
    virtual std::expected<Battery, std::string> BatteryStatus() = 0;
    /// Whole-machine CPU use over a short sample, 0..100.
    virtual std::expected<double, std::string> CpuPercent() = 0;
    struct Memory {
        std::uint64_t total = 0;
        std::uint64_t available = 0;
    };
    virtual std::expected<Memory, std::string> MemoryStatus() = 0;
    struct Disk {
        std::filesystem::path root;
        std::uint64_t total = 0;
        std::uint64_t free = 0;
    };
    virtual std::expected<std::vector<Disk>, std::string> Disks() = 0;
    /// This machine's addresses on the local network (IPv4 first).
    virtual std::expected<std::vector<std::string>, std::string> LocalAddresses() = 0;

    // Opening things and reading what's in front
    /// Opens a URI or file with its default handler ("spotify:search:jazz",
    /// "ms-settings:nightlight", a folder).
    virtual std::expected<void, std::string> OpenUri(std::string_view uri) = 0;
    /// Copies the selection in the window in front (Ctrl+C) and returns it;
    /// "" if nothing was selected.
    virtual std::expected<std::string, std::string> SelectedText() = 0;
    /// The address of the page in the browser in front (an error if the
    /// window in front isn't a browser).
    virtual std::expected<std::string, std::string> BrowserUrl() = 0;

    // Display
    /// 0..100, of the first monitor that reports one.
    virtual std::expected<int, std::string> Brightness() = 0;
    /// Every monitor that supports it (DDC/CI, or a laptop panel).
    virtual std::expected<void, std::string> SetBrightness(int percent) = 0;
    virtual std::expected<void, std::string> SetDarkMode(bool dark) = 0;
    enum class Projection { PcScreenOnly, Duplicate, Extend, SecondScreenOnly };
    virtual std::expected<void, std::string> Project(Projection mode) = 0;
    /// Stops (or allows again) pop-up notifications from apps.
    virtual std::expected<void, std::string> SetNotificationsPaused(bool paused) = 0;

    // Network
    struct Wifi {
        bool present = false;  // has a Wi-Fi adapter
        bool on = false;       // radio on
        std::string ssid;      // "" when not connected
        int signal = -1;       // percent, -1 unknown
    };
    virtual std::expected<Wifi, std::string> WifiStatus() = 0;
    virtual std::expected<void, std::string> SetWifi(bool on) = 0;
};

/// The real desktop of this machine (shared by all skills).
std::shared_ptr<Desktop> SystemDesktop();

/// The user's home folder.
std::filesystem::path HomeDir();

}  // namespace hc
