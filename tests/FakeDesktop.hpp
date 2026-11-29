#pragma once

#include "Desktop.hpp"

#include <format>
#include <mutex>
#include <string>
#include <vector>

namespace hc::test {

/// Records what skills asked the desktop to do and answers from fields.
class FakeDesktop final : public Desktop {
public:
    std::vector<std::string> calls;  // "media:next", "type:hello", ...
    std::optional<NowPlaying> playing;
    std::string clipboard;
    std::vector<std::string> windows;  // app names that "have windows"
    Battery battery{.present = true, .percent = 76, .charging = true, .pluggedIn = true};
    double cpu = 12.4;
    Memory memory{.total = 32ull << 30, .available = 22ull << 30};
    std::vector<Disk> disks{{.root = "C:\\", .total = 931ull << 30, .free = 120ull << 30}};
    std::vector<std::string> addresses{"192.168.1.20", "fd00::20"};
    std::string selection;   // what SelectedText copies
    std::string browserUrl;  // "" = no browser in front
    int brightness = 70;
    Wifi wifi{.present = true, .on = true, .ssid = "HomeNet", .signal = 88};
    bool fail = false;  // every action fails

    std::expected<void, std::string> PressMediaKey(MediaKey key) override {
        constexpr const char* kNames[] = {"playpause", "next", "previous", "stop"};
        return Record(std::format("media:{}", kNames[static_cast<int>(key)]));
    }
    std::expected<std::optional<NowPlaying>, std::string> CurrentMedia() override {
        if (fail) return std::unexpected("failed");
        return playing;
    }
    std::expected<void, std::string> LockScreen() override { return Record("lock"); }
    std::expected<void, std::string> ShutDown(bool restart) override { return Record(restart ? "restart" : "shutdown"); }
    std::expected<std::string, std::string> ClipboardText() override {
        if (fail) return std::unexpected("failed");
        return clipboard;
    }
    std::expected<void, std::string> TypeText(std::string_view text) override {
        return Record(std::format("type:{}", text));
    }
    std::expected<void, std::string> MinimiseAll() override { return Record("minimise"); }
    std::expected<std::string, std::string> SwitchTo(std::string_view app) override {
        std::scoped_lock lock{mutex_};
        calls.push_back(std::format("switch:{}", app));
        for (const auto& w : windows) {
            if (w == app) return std::format("{} window", w);
        }
        return std::unexpected("no window");
    }
    std::expected<int, std::string> CloseApp(std::string_view app) override {
        std::scoped_lock lock{mutex_};
        calls.push_back(std::format("close:{}", app));
        int n = 0;
        for (const auto& w : windows) n += w == app;
        return n;
    }
    std::expected<void, std::string> SaveScreenshot(const std::filesystem::path& png) override {
        return Record(std::format("screenshot:{}", png.filename().string()));
    }
    std::expected<void, std::string> Notify(std::string_view title, std::string_view text) override {
        return Record(std::format("notify:{}|{}", title, text));
    }
    std::expected<void, std::string> ShowFileSearch(std::string_view query, const std::filesystem::path&) override {
        return Record(std::format("find:{}", query));
    }
    std::expected<Battery, std::string> BatteryStatus() override { return battery; }
    std::expected<double, std::string> CpuPercent() override { return cpu; }
    std::expected<Memory, std::string> MemoryStatus() override { return memory; }
    std::expected<std::vector<Disk>, std::string> Disks() override { return disks; }
    std::expected<std::vector<std::string>, std::string> LocalAddresses() override { return addresses; }

    std::expected<void, std::string> OpenUri(std::string_view uri) override { return Record(std::format("open:{}", uri)); }
    std::expected<std::string, std::string> SelectedText() override {
        if (fail) return std::unexpected("failed");
        return selection;
    }
    std::expected<std::string, std::string> BrowserUrl() override {
        if (browserUrl.empty()) return std::unexpected("no browser in front");
        return browserUrl;
    }
    std::expected<int, std::string> Brightness() override {
        if (fail) return std::unexpected("failed");
        return brightness;
    }
    std::expected<void, std::string> SetBrightness(int percent) override {
        if (!fail) brightness = percent;
        return Record(std::format("brightness:{}", percent));
    }
    std::expected<void, std::string> SetDarkMode(bool dark) override { return Record(dark ? "dark" : "light"); }
    std::expected<void, std::string> Project(Projection mode) override {
        constexpr const char* kNames[] = {"pc", "duplicate", "extend", "second"};
        return Record(std::format("project:{}", kNames[static_cast<int>(mode)]));
    }
    std::expected<void, std::string> SetNotificationsPaused(bool paused) override {
        return Record(paused ? "notifications:off" : "notifications:on");
    }
    std::expected<Wifi, std::string> WifiStatus() override {
        if (fail) return std::unexpected("failed");
        return wifi;
    }
    std::expected<void, std::string> SetWifi(bool on) override {
        if (!fail) wifi.on = on;
        return Record(on ? "wifi:on" : "wifi:off");
    }

    std::vector<std::string> Calls() {
        std::scoped_lock lock{mutex_};
        return calls;
    }

private:
    std::expected<void, std::string> Record(std::string call) {
        std::scoped_lock lock{mutex_};
        calls.push_back(std::move(call));
        if (fail) return std::unexpected("failed");
        return {};
    }
    std::mutex mutex_;
};

}  // namespace hc::test
