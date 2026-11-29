#include "Paths.hpp"

#include "Config.hpp"

#include <spdlog/spdlog.h>

#include <mutex>
#include <set>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace hc {
namespace fs = std::filesystem;

fs::path ExecutableDir() {
#if defined(_WIN32)
    std::wstring buf(MAX_PATH, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return fs::current_path();
    buf.resize(n);
    return fs::path{buf}.parent_path();
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) != 0) return fs::current_path();
    return fs::path{buf}.parent_path();
#else
    std::error_code ec;
    const auto exe = fs::read_symlink("/proc/self/exe", ec);
    if (ec) return fs::current_path();
    return exe.parent_path();
#endif
}

fs::path AppRoot() {
    const fs::path exe = ExecutableDir();
    return exe.filename() == "bin" ? exe.parent_path() : exe;
}

fs::path PickSettingsFile(const fs::path& root, const fs::path& home, std::string_view name) {
    std::error_code ec;
    const fs::path inRoot = root / name;
    if (fs::exists(inRoot, ec)) return inRoot;
    const fs::path inHome = home / name;
    if (!home.empty() && fs::exists(inHome, ec)) return inHome;
    return inRoot;
}

fs::path SettingsFile(std::string_view name) {
#if defined(_WIN32)
    const auto home = GetEnv("USERPROFILE");
#else
    const auto home = GetEnv("HOME");
#endif
    const fs::path root = AppRoot();
    fs::path file = PickSettingsFile(root, home ? fs::path{*home} : fs::path{}, name);
    if (file.parent_path() != root) {
        static std::mutex mutex;
        static std::set<std::string, std::less<>> warned;
        std::scoped_lock lock{mutex};
        if (warned.insert(std::string{name}).second) {
            spdlog::warn("using {}; settings now live in {}, so move it there", file.string(), root.string());
        }
    }
    return file;
}

}  // namespace hc
