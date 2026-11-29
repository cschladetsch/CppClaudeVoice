#include "ImageGen.hpp"

#include "Config.hpp"
#include "Http.hpp"
#include "Models.hpp"
#include "Process.hpp"

#include <ModelStore.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <fstream>

namespace hc {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr std::string_view kSdReleaseApi = "https://api.github.com/repos/leejet/stable-diffusion.cpp/releases/latest";

constexpr std::string_view kPlatform =
#if defined(_WIN32)
    "windows";
#elif defined(__APPLE__) && defined(__aarch64__)
    "macos";
#elif defined(__APPLE__)
    "macos-x64";
#elif defined(__aarch64__)
    "linux-arm64";
#else
    "linux";
#endif

constexpr std::string_view kExeSuffix =
#if defined(_WIN32)
    ".exe";
#else
    "";
#endif

std::string Lower(std::string_view s) {
    std::string out{s};
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool Contains(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

/// sd-cli (newer releases) or sd (older ones), anywhere under dir.
std::optional<fs::path> FindSdExe(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return std::nullopt;
    std::optional<fs::path> sd;
    for (auto it = fs::recursive_directory_iterator{dir, ec}; !ec && it != fs::recursive_directory_iterator{};
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = it->path().filename().string();
        if (name == std::format("sd-cli{}", kExeSuffix)) return it->path();
        if (name == std::format("sd{}", kExeSuffix)) sd = it->path();
    }
    return sd;
}

std::expected<void, std::string> Unzip(const fs::path& archive, const fs::path& dir) {
    // bsdtar ships with Windows 10+ and reads .zip as well as .tar.gz.
    const std::array<std::string, 5> tar{"tar", "-xf", archive.string(), "-C", dir.string()};
    auto rc = RunProcess(tar);
    if (!rc) return std::unexpected(rc.error());
    if (*rc != 0) return std::unexpected(std::format("unpacking {} failed (tar exit {})", archive.string(), *rc));
    std::error_code ec;
    fs::remove(archive, ec);
    return {};
}

/// <model home>/stable-diffusion.cpp/<build>/.../sd-cli, fetched from the
/// latest GitHub release the first time.
std::expected<fs::path, std::string> EnsureSdExecutable(const std::string& build, const NotifyFn& notify) {
    std::string error;
    auto store = deepseek::ModelStore::EnsureModelDir("stable-diffusion.cpp", &error);
    if (!store) return std::unexpected(error);
    const fs::path dir = fs::path{*store} / (build.empty() ? std::string{"cpu"} : build);
    if (auto exe = FindSdExe(dir)) return *exe;

    auto release = HttpGetText(kSdReleaseApi, std::chrono::seconds{20}, std::size_t{8} << 20);
    if (!release) return std::unexpected(std::format("looking up stable-diffusion.cpp releases: {}", release.error()));
    const auto j = json::parse(*release, nullptr, false);
    if (j.is_discarded() || !j.contains("assets")) return std::unexpected("unexpected GitHub release JSON");
    std::vector<std::string> names;
    std::vector<std::string> urls;
    for (const auto& a : j["assets"]) {
        names.push_back(a.value("name", ""));
        urls.push_back(a.value("browser_download_url", ""));
    }
    auto pick = PickSdAsset(names, kPlatform, build);
    if (!pick) {
        return std::unexpected(std::format("no stable-diffusion.cpp download for {} {}", kPlatform,
                                           build.empty() ? "cpu" : build));
    }
    std::vector<std::string> wanted{*pick};
    if (Contains(build, "cuda")) {  // the CUDA build needs the CUDA runtime DLLs next to it
        for (const auto& n : names) {
            if (Lower(n).starts_with("cudart") && Contains(Lower(n), "cu12")) wanted.push_back(n);
        }
    }

    if (notify) notify("Setting up the image generator first. This only happens once.");
    fs::create_directories(dir);
    for (const auto& name : wanted) {
        const auto at = std::ranges::find(names, name) - names.begin();
        const fs::path zip = dir / name;
        spdlog::info("downloading {}", urls[static_cast<std::size_t>(at)]);
        if (auto ok = HttpDownload(urls[static_cast<std::size_t>(at)], zip); !ok) return std::unexpected(ok.error());
        if (auto ok = Unzip(zip, dir); !ok) return std::unexpected(ok.error());
    }
    auto exe = FindSdExe(dir);
    if (!exe) return std::unexpected(std::format("{} has no sd executable", *pick));
#if !defined(_WIN32)
    std::error_code ec;
    fs::permissions(*exe, fs::perms::owner_exec | fs::perms::group_exec, fs::perm_options::add, ec);
#endif
    return *exe;
}

/// --image-model: an existing file, or an https URL fetched into the model store.
std::expected<fs::path, std::string> EnsureSdModel(const Config& config, const NotifyFn& notify) {
    const std::string& m = config.imageModel;
    std::error_code ec;
    if (!m.starts_with("https://")) {
        if (fs::exists(m, ec)) return fs::path{m};
        return std::unexpected(std::format("image model '{}' not found", m));
    }
    std::string file = m.substr(m.rfind('/') + 1);
    if (auto q = file.find('?'); q != std::string::npos) file.erase(q);
    if (file.empty()) return std::unexpected(std::format("can't tell the file name in '{}'", m));

    ModelManager models{config.modelHome};
    const fs::path expected = models.Home() / "sd-models" / file;
    if (!fs::exists(expected, ec) && notify) {
        notify("Downloading the image model first. It's a couple of gigabytes, so this will take a few minutes.");
    }
    return models.EnsureFile("sd-models", file, m);
}

ImageGenerator SdCppGenerator(const Config& config) {
    return [config](const ImageJob& job, const NotifyFn& notify) -> std::expected<void, std::string> {
        auto model = EnsureSdModel(config, notify);
        if (!model) return std::unexpected(model.error());
        std::string lastError = "no build to try";
        for (const auto& build : SdBuildsToTry(kPlatform, config.imageBuild)) {
            auto exe = EnsureSdExecutable(build, notify);
            if (!exe) {
                lastError = exe.error();
                spdlog::warn("stable-diffusion.cpp {}: {}", build, lastError);
                continue;
            }
            const auto argv = SdCommand(*exe, *model, job, config.imageSteps, config.imageSize);
            spdlog::debug("running {}", exe->string());
            auto rc = RunProcess(argv, ProcessOptions{.stdinFile = std::nullopt, .quiet = !config.verbose});
            std::error_code ec;
            if (rc && *rc == 0 && fs::exists(job.output, ec)) return {};
            lastError = rc ? std::format("sd exited with code {}", *rc) : rc.error();
            spdlog::warn("stable-diffusion.cpp {}: {}", build.empty() ? "cpu" : build, lastError);
        }
        return std::unexpected(lastError);
    };
}

std::expected<void, std::string> WriteFile(const fs::path& path, std::string_view bytes) {
    std::ofstream out{path, std::ios::binary};
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) return std::unexpected(std::format("can't write {}", path.string()));
    return {};
}

std::expected<void, std::string> A1111Generate(const Config& config, const ImageJob& job) {
    const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
    auto response = HttpPost(config.imageUrl + "/sdapi/v1/txt2img", headers, A1111Request(job, config.imageSize),
                             std::chrono::seconds{600});
    if (!response) return std::unexpected(std::format("image server at {}: {}", config.imageUrl, response.error()));
    if (response->status != 200) {
        return std::unexpected(std::format("image server HTTP {}: {}", response->status, response->body.substr(0, 200)));
    }
    auto png = A1111Image(response->body);
    if (!png) return std::unexpected(png.error());
    return WriteFile(job.output, *png);
}

bool A1111Running(const Config& config) {
    return HttpGetText(config.imageUrl + "/sdapi/v1/sd-models", std::chrono::seconds{2}, std::size_t{4} << 20)
        .has_value();
}

}  // namespace

fs::path DefaultImageDir() {
#if defined(_WIN32)
    auto home = GetEnv("USERPROFILE");
#else
    auto home = GetEnv("HOME");
#endif
    return fs::path{home.value_or(".")} / "Pictures" / "HeyComputer";
}

ImageGenerator MakeImageGenerator(const Config& config) {
    if (config.imageBackend == "a1111") {
        return [config](const ImageJob& job, const NotifyFn&) { return A1111Generate(config, job); };
    }
    auto sd = SdCppGenerator(config);
    if (config.imageBackend == "sdcpp") return sd;
    return [config, sd](const ImageJob& job, const NotifyFn& notify) -> std::expected<void, std::string> {
        if (A1111Running(config)) {
            spdlog::debug("using the image server at {}", config.imageUrl);
            return A1111Generate(config, job);
        }
        return sd(job, notify);
    };
}

std::optional<std::string> PickSdAsset(std::span<const std::string> assetNames, std::string_view platform,
                                       std::string_view build) {
    static constexpr std::array<std::string_view, 7> kGpu{"vulkan", "cuda", "rocm", "hip", "sycl", "musa", "opencl"};
    const std::string b = Lower(build);
    for (const auto& name : assetNames) {
        const std::string n = Lower(name);
        if (!n.ends_with(".zip") || !Contains(n, "bin") || n.starts_with("cudart")) continue;
        const bool gpu = std::ranges::any_of(kGpu, [&](std::string_view g) { return Contains(n, g); });
        if (platform == "windows") {
            if (Contains(n, std::format("win-{}-x64", b.empty() ? "avx2" : b))) return name;
        } else if (platform.starts_with("linux")) {
            if (!Contains(n, "linux")) continue;
            const bool arm = Contains(n, "arm64") || Contains(n, "aarch64");
            if (arm != (platform == "linux-arm64")) continue;
            if (b.empty() ? !gpu : Contains(n, b)) return name;
        } else if (platform.starts_with("macos")) {
            if (!Contains(n, "darwin") && !Contains(n, "macos")) continue;
            const bool arm = Contains(n, "arm64") || Contains(n, "aarch64");
            if (arm != (platform == "macos")) continue;
            if (b.empty() || Contains(n, b)) return name;
        }
    }
    return std::nullopt;
}

std::vector<std::string> SdBuildsToTry(std::string_view platform, std::string_view build) {
    if (!build.empty() && build != "auto") return {std::string{build}};
    // Vulkan runs on NVIDIA, AMD and Intel GPUs without extra runtimes; the
    // AVX2 CPU build is the fallback for when there's no usable GPU.
    if (platform == "windows") return {"vulkan", "avx2"};
    return {""};
}

std::vector<std::string> SdCommand(const fs::path& exe, const fs::path& model, const ImageJob& job, int steps,
                                   int size) {
    // Turbo models want 1-4 steps without classifier-free guidance; ordinary
    // checkpoints need guidance.
    const std::string cfg = steps <= 4 ? "1.0" : "7.0";
    return {exe.string(), "-m",          model.string(),   "-p", job.prompt,           "-o",
            job.output.string(), "--steps", std::to_string(steps), "--cfg-scale", cfg, "-W", std::to_string(size),
            "-H", std::to_string(size), "-s", "-1"};
}

std::string A1111Request(const ImageJob& job, int size) {
    return json{{"prompt", job.prompt}, {"width", size}, {"height", size}, {"n_iter", 1}, {"batch_size", 1}}.dump();
}

std::expected<std::string, std::string> A1111Image(std::string_view responseJson) {
    const auto j = json::parse(responseJson, nullptr, false);
    if (j.is_discarded() || !j.contains("images") || !j["images"].is_array() || j["images"].empty() ||
        !j["images"][0].is_string()) {
        return std::unexpected("image server sent no image");
    }
    std::string b64 = j["images"][0].get<std::string>();
    if (auto comma = b64.find(','); b64.starts_with("data:") && comma != std::string::npos) b64.erase(0, comma + 1);
    return Base64Decode(b64);
}

std::expected<std::string, std::string> Base64Decode(std::string_view text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string out;
    out.reserve(text.size() * 3 / 4);
    unsigned buffer = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=') break;
        if (c == '\n' || c == '\r' || c == ' ') continue;
        const int v = value(c);
        if (v < 0) return std::unexpected("invalid base64");
        buffer = (buffer << 6) | static_cast<unsigned>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFFu));
        }
    }
    return out;
}

std::string Base64Encode(std::string_view bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const unsigned v = static_cast<unsigned char>(bytes[i]) << 16 | static_cast<unsigned char>(bytes[i + 1]) << 8 |
                           static_cast<unsigned char>(bytes[i + 2]);
        for (int s = 18; s >= 0; s -= 6) out.push_back(kAlphabet[(v >> s) & 63u]);
    }
    if (const std::size_t rest = bytes.size() - i; rest > 0) {
        unsigned v = static_cast<unsigned char>(bytes[i]) << 16;
        if (rest == 2) v |= static_cast<unsigned char>(bytes[i + 1]) << 8;
        out.push_back(kAlphabet[(v >> 18) & 63u]);
        out.push_back(kAlphabet[(v >> 12) & 63u]);
        out.push_back(rest == 2 ? kAlphabet[(v >> 6) & 63u] : '=');
        out.push_back('=');
    }
    return out;
}

}  // namespace hc
