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
};

/// The real desktop of this machine (shared by all skills).
std::shared_ptr<Desktop> SystemDesktop();

/// The user's home folder.
std::filesystem::path HomeDir();

}  // namespace hc
