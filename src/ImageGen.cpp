#include "ImageGen.hpp"

#include "Config.hpp"
#include "Http.hpp"
#include "ModelPicker.hpp"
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
#include <memory>
#include <set>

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
        std::string have;
        for (const auto& n : names) {
            if (!Lower(n).ends_with(".zip")) continue;
            if (!have.empty()) have += ", ";
            have += n;
        }
        return std::unexpected(std::format("no stable-diffusion.cpp {} download for {} in {} (it has: {})",
                                           build.empty() ? "cpu" : build, kPlatform, j.value("tag_name", "?"),
                                           have.empty() ? "nothing" : have));
    }
    spdlog::info("stable-diffusion.cpp {}: installing {} from {}", build.empty() ? "cpu" : build, *pick,
                 j.value("tag_name", "?"));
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
        // A bare file name, as the page's list gives it: <model home>/sd-models/NAME.
        const fs::path inStore = ModelManager{config.modelHome}.Home() / "sd-models" / m;
        if (fs::exists(inStore, ec)) return inStore;
        return std::unexpected(std::format("image model '{}' not found (looked in {} too)", m, inStore.parent_path().string()));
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

/// The last few lines of sd's output, for the log.
std::string Tail(const fs::path& file, std::size_t lines) {
    std::ifstream in{file, std::ios::binary};
    std::vector<std::string> all;
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        // sd redraws its progress bar with \r: keep only the last frame.
        if (auto cr = line.rfind('\r'); cr != std::string::npos) line.erase(0, cr + 1);
        if (!line.empty()) all.push_back(std::move(line));
    }
    std::string out;
    for (std::size_t i = all.size() > lines ? all.size() - lines : 0; i < all.size(); ++i) {
        out += "\n    ";
        out += all[i];
    }
    return out;
}

using SdFn = std::function<std::expected<void, std::string>(const Config&, const ImageJob&, const NotifyFn&)>;

SdFn SdCppGenerator() {
    // A build that crashed once (a GPU driver it doesn't get on with, say)
    // isn't tried again until the next start, so later pictures go straight
    // to the build that works.
    auto broken = std::make_shared<std::set<std::string>>();
    return [broken](const Config& config, const ImageJob& job, const NotifyFn& notify) -> std::expected<void, std::string> {
        auto model = EnsureSdModel(config, notify);
        if (!model) return std::unexpected(model.error());
        std::vector<std::string> errors;
        for (const auto& build : SdBuildsToTry(kPlatform, config.imageBuild)) {
            const std::string name = build.empty() ? "cpu" : build;
            if (broken->contains(build)) {
                spdlog::debug("stable-diffusion.cpp {}: skipped, it failed earlier", name);
                continue;
            }
            auto exe = EnsureSdExecutable(build, notify);
            if (!exe) {
                spdlog::warn("stable-diffusion.cpp {}: {}", name, exe.error());
                errors.push_back(std::format("{}: {}", name, exe.error()));
                continue;
            }
            const auto argv = SdCommand(*exe, *model, job, config.imageSteps, config.imageSize);
            const fs::path log = exe->parent_path() / "last-run.log";
            spdlog::debug("running {} (output in {})", exe->string(), log.string());
            std::error_code ec;
            fs::remove(job.output, ec);
            auto rc = RunProcess(argv, ProcessOptions{.stdinFile = std::nullopt,
                                                      .quiet = true,
                                                      .wait = true,
                                                      .newConsole = false,
                                                      .outputFile = log});
            if (rc && *rc == 0 && fs::exists(job.output, ec)) return {};
            const std::string why = !rc        ? rc.error()
                                    : *rc != 0 ? SdExitText(*rc)
                                               : std::string{"sd finished but wrote no picture"};
            spdlog::warn("stable-diffusion.cpp {}: {}. Its last output ({}):{}", name, why, log.string(), Tail(log, 15));
            errors.push_back(std::format("{}: {}", name, why));
            broken->insert(build);
        }
        if (errors.empty()) return std::unexpected("no stable-diffusion.cpp build left to try");
        std::string all;
        for (const auto& e : errors) all += (all.empty() ? "" : "; ") + e;
        return std::unexpected(all);
    };
}

std::expected<void, std::string> WriteFile(const fs::path& path, std::string_view bytes) {
    std::ofstream out{path, std::ios::binary};
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) return std::unexpected(std::format("can't write {}", path.string()));
    return {};
}

/// A checkpoint picked by name (the page's list) is asked for by name; the
/// default sd.cpp model (a URL or a path) means "whatever the server has loaded".
std::string A1111Checkpoint(std::string_view model) {
    if (model.empty() || model.starts_with("https://") || model.find('/') != std::string_view::npos ||
        model.find('\\') != std::string_view::npos) {
        return {};
    }
    return std::string{model};
}

std::expected<void, std::string> A1111Generate(const Config& config, const ImageJob& job) {
    const std::array<Header, 1> headers{{{"content-type", "application/json"}}};
    const std::string body = A1111Request(job, config.imageSize, A1111Checkpoint(config.imageModel));
    auto response = HttpPost(config.imageUrl + "/sdapi/v1/txt2img", headers, body, std::chrono::seconds{600});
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

ImageGenerator MakeImageGenerator(const Config& config, std::function<std::string()> currentModel) {
    // A model picked on the page or by voice applies from the next picture;
    // its steps and size follow it (a Turbo model needs 1, SDXL 1024 pixels).
    auto now = [config, currentModel] {
        Config c = config;
        if (currentModel) {
            if (std::string m = currentModel(); !m.empty()) c.imageModel = std::move(m);
        }
        c.imageSteps = StepsForModel(c.imageModel, c.imageSteps);
        c.imageSize = SizeForModel(c.imageModel, c.imageSize);
        return c;
    };
    if (config.imageBackend == "a1111") {
        return [now](const ImageJob& job, const NotifyFn&) { return A1111Generate(now(), job); };
    }
    auto sd = SdCppGenerator();
    if (config.imageBackend == "sdcpp") {
        return [now, sd](const ImageJob& job, const NotifyFn& notify) { return sd(now(), job, notify); };
    }
    return [now, sd](const ImageJob& job, const NotifyFn& notify) -> std::expected<void, std::string> {
        const Config c = now();
        if (A1111Running(c)) {
            spdlog::debug("using the image server at {}", c.imageUrl);
            return A1111Generate(c, job);
        }
        return sd(c, job, notify);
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
            // "rocm" also finds "win-rocm-10.1.0-x64".
            if (Contains(n, std::format("win-{}-x64", b.empty() ? "cpu" : b)) ||
                (!b.empty() && Contains(n, std::format("win-{}-", b)) && n.ends_with("-x64.zip"))) {
                return name;
            }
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
    // Older releases shipped win-avx/avx2/avx512/noavx CPU builds; current ones
    // ship one win-cpu build that picks its instruction set at run time.
    if (platform == "windows" && IsSdCpuBuild(b)) {
        for (const auto& name : assetNames) {
            const std::string n = Lower(name);
            if (n.ends_with(".zip") && !n.starts_with("cudart") && Contains(n, "bin-win-cpu-x64")) return name;
        }
        for (const auto& name : assetNames) {
            if (Lower(name).ends_with(".zip") && Contains(Lower(name), "bin-win-avx2-x64")) return name;
        }
    }
    return std::nullopt;
}

bool IsSdCpuBuild(std::string_view build) {
    const std::string b = Lower(build);
    return b.empty() || b == "cpu" || b == "avx" || b == "avx2" || b == "avx512" || b == "noavx";
}

std::string SdExitText(int code) {
    switch (static_cast<unsigned>(code)) {
    case 0xC0000409u:
        return "sd crashed (0xC0000409: it aborted, usually a failed check inside ggml or the GPU driver)";
    case 0xC0000005u:
        return "sd crashed (0xC0000005: access violation)";
    case 0xC0000135u:
        return "sd couldn't start (0xC0000135: a DLL it needs is missing)";
    case 0xC000001Du:
        return "sd crashed (0xC000001D: illegal instruction, this CPU lacks an instruction set the build needs)";
    case 0xC0000017u:
    case 0xC00000FDu:
        return std::format("sd ran out of memory (0x{:08X})", static_cast<unsigned>(code));
    default:
        if (code < 0 || code > 255) return std::format("sd exited with code 0x{:08X}", static_cast<unsigned>(code));
        return std::format("sd exited with code {}", code);
    }
}

std::vector<std::string> SdBuildsToTry(std::string_view platform, std::string_view build) {
    if (!build.empty() && build != "auto") return {std::string{build}};
    // Vulkan runs on NVIDIA, AMD and Intel GPUs without extra runtimes; the
    // AVX2 CPU build is the fallback for when there's no usable GPU.
    if (platform == "windows") return {"vulkan", "cpu"};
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

std::string A1111Request(const ImageJob& job, int size, std::string_view checkpoint) {
    // No negative prompt and no extra filtering: the picture is what the
    // prompt and the chosen checkpoint make.
    json body{{"prompt", job.prompt}, {"width", size}, {"height", size}, {"n_iter", 1}, {"batch_size", 1}};
    if (!checkpoint.empty()) body["override_settings"] = {{"sd_model_checkpoint", std::string{checkpoint}}};
    return body.dump();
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
