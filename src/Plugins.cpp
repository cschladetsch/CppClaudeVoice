#include "Plugins.hpp"

#include "Config.hpp"
#include "HeyPlugin.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <format>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace hc {
namespace {

/// Owns the loaded library; unloads it last.
class Library {
public:
    static std::expected<std::shared_ptr<Library>, std::string> Open(const std::filesystem::path& file) {
#if defined(_WIN32)
        HMODULE h = LoadLibraryW(file.wstring().c_str());
        if (h == nullptr) return std::unexpected(std::format("LoadLibrary failed (error {})", GetLastError()));
#else
        void* h = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (h == nullptr) return std::unexpected(std::format("dlopen failed: {}", dlerror()));
#endif
        return std::shared_ptr<Library>(new Library(h));
    }
    ~Library() {
#if defined(_WIN32)
        FreeLibrary(static_cast<HMODULE>(handle_));
#else
        dlclose(handle_);
#endif
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    /// void(*)() is the one function-pointer type casts to and from are always fine.
    using AnyFn = void (*)();
    AnyFn Symbol(const char* name) const {
#if defined(_WIN32)
        return reinterpret_cast<AnyFn>(GetProcAddress(static_cast<HMODULE>(handle_), name));
#else
        return reinterpret_cast<AnyFn>(dlsym(handle_, name));
#endif
    }

private:
    explicit Library(void* h) : handle_(h) {}
    void* handle_;
};

void HostLog(void* ctx, int level, const char* msg) {
    const auto* name = static_cast<const std::string*>(ctx);
    const char* text = msg != nullptr ? msg : "";
    switch (level) {
        case HEY_LOG_DEBUG: spdlog::debug("[{}] {}", *name, text); break;
        case HEY_LOG_INFO: spdlog::info("[{}] {}", *name, text); break;
        case HEY_LOG_WARN: spdlog::warn("[{}] {}", *name, text); break;
        default: spdlog::error("[{}] {}", *name, text); break;
    }
}

void EmitToString(void* ctx, const char* utf8) {
    if (utf8 != nullptr) *static_cast<std::string*>(ctx) = utf8;
}

void EmitToVector(void* ctx, const char* utf8) {
    if (utf8 != nullptr && *utf8 != '\0') static_cast<std::vector<std::string>*>(ctx)->emplace_back(utf8);
}

class PluginSkill final : public ISkill {
public:
    PluginSkill(std::shared_ptr<Library> lib, const HeyPlugin* api, std::string name, std::string configJson)
        : lib_(std::move(lib)), api_(api), name_(std::move(name)), configJson_(std::move(configJson)) {
        host_ = HeyHost{.abi_version = HEY_PLUGIN_ABI_VERSION, .host_ctx = &name_, .log = &HostLog,
                        .config_json = configJson_.c_str()};
    }
    ~PluginSkill() override {
        if (instance_ != nullptr && api_->destroy != nullptr) api_->destroy(instance_);
    }
    PluginSkill(const PluginSkill&) = delete;
    PluginSkill& operator=(const PluginSkill&) = delete;

    bool Create() {
        instance_ = api_->create != nullptr ? api_->create(&host_) : nullptr;
        return instance_ != nullptr;
    }

    std::string_view Name() const override { return name_; }

    std::optional<std::string> Handle(std::string_view request) override {
        const std::string req{request};
        std::string reply;
        if (api_->handle(instance_, req.c_str(), &EmitToString, &reply) == 0) return std::nullopt;
        return reply;
    }

    std::vector<std::string> Poll() override {
        std::vector<std::string> out;
        if (api_->poll != nullptr) api_->poll(instance_, &EmitToVector, &out);
        return out;
    }

private:
    std::shared_ptr<Library> lib_;  // declared first: destroyed last
    const HeyPlugin* api_;
    std::string name_;
    std::string configJson_;
    HeyHost host_{};
    void* instance_ = nullptr;
};

std::string PluginConfigJson(const Config& config) {
    const char* units = config.units == Units::Metric ? "metric" : config.units == Units::Imperial ? "imperial" : "auto";
    return nlohmann::json{{"wake_word", config.wakeWords.empty() ? std::string{} : config.wakeWords.front()},
                          {"location", config.location},
                          {"units", units}}
        .dump();
}

bool IsPluginFile(const std::filesystem::path& p) {
    const auto ext = p.extension().string();
#if defined(_WIN32)
    return ext == ".dll" || ext == ".DLL";
#elif defined(__APPLE__)
    return ext == ".dylib" || ext == ".so";
#else
    return ext == ".so";
#endif
}

}  // namespace

std::filesystem::path DefaultPluginDir() {
#if defined(_WIN32)
    std::wstring buf(MAX_PATH, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return "plugins";
    buf.resize(n);
    return std::filesystem::path{buf}.parent_path() / "plugins";
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) != 0) return "plugins";
    return std::filesystem::path{buf}.parent_path() / "plugins";
#else
    std::error_code ec;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) return "plugins";
    return exe.parent_path() / "plugins";
#endif
}

std::expected<LoadedPlugin, std::string> LoadPlugin(const std::filesystem::path& file, const Config& config) {
    auto lib = Library::Open(file);
    if (!lib) return std::unexpected(lib.error());
    const auto entry = reinterpret_cast<HeyPluginEntryFn>((*lib)->Symbol("hey_plugin_entry"));
    if (entry == nullptr) return std::unexpected("no hey_plugin_entry export");
    const HeyPlugin* api = entry();
    if (api == nullptr) return std::unexpected("hey_plugin_entry returned NULL");
    if (api->abi_version < 1 || api->abi_version > HEY_PLUGIN_ABI_VERSION) {
        return std::unexpected(std::format("ABI version {} not supported (host speaks 1..{})", api->abi_version,
                                           HEY_PLUGIN_ABI_VERSION));
    }
    if (api->name == nullptr || *api->name == '\0' || api->handle == nullptr || api->create == nullptr) {
        return std::unexpected("plugin is missing name, create or handle");
    }
    auto skill = std::make_unique<PluginSkill>(*lib, api, api->name, PluginConfigJson(config));
    if (!skill->Create()) return std::unexpected("create() declined to load");
    return LoadedPlugin{.name = api->name,
                        .description = api->description != nullptr ? api->description : "",
                        .priority = api->priority,
                        .file = file,
                        .skill = std::move(skill)};
}

std::vector<LoadedPlugin> LoadPlugins(const std::filesystem::path& dir, const Config& config) {
    std::vector<LoadedPlugin> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return out;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.is_regular_file(ec) && IsPluginFile(e.path())) files.push_back(e.path());
    }
    std::ranges::sort(files);
    for (const auto& f : files) {
        auto p = LoadPlugin(f, config);
        if (!p) {
            spdlog::warn("plugin {}: {}", f.filename().string(), p.error());
            continue;
        }
        out.push_back(std::move(*p));
    }
    return out;
}

}  // namespace hc
