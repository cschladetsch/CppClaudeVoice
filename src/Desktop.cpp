#include "Desktop.hpp"

#include "Config.hpp"
#include "Process.hpp"

#include <array>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>
#endif

namespace hc {

std::filesystem::path HomeDir() {
#if defined(_WIN32)
    auto home = GetEnv("USERPROFILE");
#else
    auto home = GetEnv("HOME");
#endif
    return std::filesystem::path{home.value_or(".")};
}

#if !defined(_WIN32)

namespace {

std::unexpected<std::string> WindowsOnly() { return std::unexpected<std::string>("that only works on Windows"); }

/// Linux and macOS: system figures where they're easy to get, the rest
/// reports that it only works on Windows.
class PosixDesktop final : public Desktop {
public:
    std::expected<void, std::string> PressMediaKey(MediaKey) override { return WindowsOnly(); }
    std::expected<std::optional<NowPlaying>, std::string> CurrentMedia() override { return WindowsOnly(); }
    std::expected<void, std::string> LockScreen() override { return WindowsOnly(); }
    std::expected<void, std::string> ShutDown(bool) override { return WindowsOnly(); }
    std::expected<std::string, std::string> ClipboardText() override { return WindowsOnly(); }
    std::expected<void, std::string> TypeText(std::string_view) override { return WindowsOnly(); }
    std::expected<void, std::string> MinimiseAll() override { return WindowsOnly(); }
    std::expected<std::string, std::string> SwitchTo(std::string_view) override { return WindowsOnly(); }
    std::expected<int, std::string> CloseApp(std::string_view) override { return WindowsOnly(); }
    std::expected<void, std::string> SaveScreenshot(const std::filesystem::path&) override { return WindowsOnly(); }
    std::expected<void, std::string> Notify(std::string_view, std::string_view) override { return WindowsOnly(); }
    std::expected<void, std::string> ShowFileSearch(std::string_view, const std::filesystem::path&) override {
        return WindowsOnly();
    }

    std::expected<void, std::string> OpenUri(std::string_view uri) override {
#if defined(__APPLE__)
        const std::array<std::string, 2> argv{"open", std::string{uri}};
#else
        const std::array<std::string, 2> argv{"xdg-open", std::string{uri}};
#endif
        auto rc = RunProcess(argv, {.stdinFile = std::nullopt, .quiet = true, .wait = false, .newConsole = false});
        if (!rc) return std::unexpected(rc.error());
        return {};
    }
    std::expected<std::string, std::string> SelectedText() override { return WindowsOnly(); }
    std::expected<std::string, std::string> BrowserUrl() override { return WindowsOnly(); }
    std::expected<int, std::string> Brightness() override { return WindowsOnly(); }
    std::expected<void, std::string> SetBrightness(int) override { return WindowsOnly(); }
    std::expected<void, std::string> SetDarkMode(bool) override { return WindowsOnly(); }
    std::expected<void, std::string> Project(Projection) override { return WindowsOnly(); }
    std::expected<void, std::string> SetNotificationsPaused(bool) override { return WindowsOnly(); }
    std::expected<Wifi, std::string> WifiStatus() override { return WindowsOnly(); }
    std::expected<void, std::string> SetWifi(bool) override { return WindowsOnly(); }

    std::expected<Battery, std::string> BatteryStatus() override {
        Battery b;
#if defined(__linux__)
        for (const char* name : {"BAT0", "BAT1"}) {
            const std::filesystem::path dir = std::filesystem::path{"/sys/class/power_supply"} / name;
            std::ifstream cap(dir / "capacity");
            if (!(cap >> b.percent)) continue;
            b.present = true;
            std::string status;
            std::ifstream(dir / "status") >> status;
            b.charging = status == "Charging";
            b.pluggedIn = status != "Discharging";
            break;
        }
#endif
        return b;
    }

    std::expected<double, std::string> CpuPercent() override {
#if defined(__linux__)
        auto sample = []() -> std::optional<std::pair<unsigned long long, unsigned long long>> {
            std::ifstream in("/proc/stat");
            std::string cpu;
            unsigned long long v[8]{};
            if (!(in >> cpu >> v[0] >> v[1] >> v[2] >> v[3] >> v[4] >> v[5] >> v[6] >> v[7]) || cpu != "cpu") {
                return std::nullopt;
            }
            unsigned long long total = 0;
            for (auto x : v) total += x;
            return std::pair{total, v[3] + v[4]};  // idle + iowait
        };
        auto a = sample();
        std::this_thread::sleep_for(std::chrono::milliseconds{250});
        auto b = sample();
        if (!a || !b || b->first <= a->first) return std::unexpected("cannot read /proc/stat");
        const double total = static_cast<double>(b->first - a->first);
        const double idle = static_cast<double>(b->second - a->second);
        return 100.0 * (1.0 - idle / total);
#else
        return WindowsOnly();
#endif
    }

    std::expected<Memory, std::string> MemoryStatus() override {
#if defined(__linux__)
        std::ifstream in("/proc/meminfo");
        Memory m;
        for (std::string key; in >> key;) {
            std::uint64_t kb = 0;
            in >> kb;
            if (key == "MemTotal:") m.total = kb * 1024;
            if (key == "MemAvailable:") m.available = kb * 1024;
            in.ignore(64, '\n');
        }
        if (m.total == 0) return std::unexpected("cannot read /proc/meminfo");
        return m;
#else
        return WindowsOnly();
#endif
    }

    std::expected<std::vector<Disk>, std::string> Disks() override {
        std::vector<Disk> disks;
        std::error_code ec;
        for (const std::filesystem::path& root : {std::filesystem::path{"/"}, HomeDir()}) {
            const auto space = std::filesystem::space(root, ec);
            if (ec) continue;
            if (!disks.empty() && disks.back().total == space.capacity && disks.back().free == space.available) continue;
            disks.push_back({.root = root, .total = space.capacity, .free = space.available});
        }
        if (disks.empty()) return std::unexpected("cannot read disk space");
        return disks;
    }

    std::expected<std::vector<std::string>, std::string> LocalAddresses() override {
        ifaddrs* list = nullptr;
        if (getifaddrs(&list) != 0) return std::unexpected("getifaddrs failed");
        std::vector<std::string> v4, v6;
        for (ifaddrs* a = list; a; a = a->ifa_next) {
            if (!a->ifa_addr || (a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP)) continue;
            char text[INET6_ADDRSTRLEN] = {};
            if (a->ifa_addr->sa_family == AF_INET) {
                inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, text, sizeof text);
                v4.emplace_back(text);
            } else if (a->ifa_addr->sa_family == AF_INET6) {
                const auto* in6 = reinterpret_cast<sockaddr_in6*>(a->ifa_addr);
                if (IN6_IS_ADDR_LINKLOCAL(&in6->sin6_addr)) continue;
                inet_ntop(AF_INET6, &in6->sin6_addr, text, sizeof text);
                v6.emplace_back(text);
            }
        }
        freeifaddrs(list);
        v4.insert(v4.end(), v6.begin(), v6.end());
        return v4;
    }
};

}  // namespace

std::shared_ptr<Desktop> SystemDesktop() {
    static const auto desktop = std::make_shared<PosixDesktop>();
    return desktop;
}

#endif

}  // namespace hc
