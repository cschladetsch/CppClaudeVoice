#include "Models.hpp"

#include "Config.hpp"
#include "Http.hpp"
#include "Process.hpp"

#include <ModelStore.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <iostream>
#include <vector>

namespace hc {
namespace fs = std::filesystem;

namespace {

constexpr std::string_view kPiperRelease = "2023.11.14-2";

constexpr std::string_view PiperAsset() {
#if defined(_WIN32)
    return "piper_windows_amd64.zip";
#elif defined(__APPLE__) && defined(__aarch64__)
    return "piper_macos_aarch64.tar.gz";
#elif defined(__APPLE__)
    return "piper_macos_x64.tar.gz";
#elif defined(__aarch64__)
    return "piper_linux_aarch64.tar.gz";
#else
    return "piper_linux_x86_64.tar.gz";
#endif
}

constexpr std::string_view kExeSuffix =
#if defined(_WIN32)
    ".exe";
#else
    "";
#endif

/// Prints a single updating progress line, at most a few times a second.
ProgressFn ConsoleProgress(std::string label) {
    using Clock = std::chrono::steady_clock;
    return [label = std::move(label), last = Clock::time_point{}](std::uint64_t done, std::uint64_t total) mutable {
        if (done == 0) return;
        const auto now = Clock::now();
        const bool finished = total > 0 && done == total;
        if (!finished && now - last < std::chrono::milliseconds{250}) return;
        if (finished && last == Clock::time_point::max()) return;  // already printed 100%
        last = finished ? Clock::time_point::max() : now;
        constexpr double kMiB = 1024.0 * 1024.0;
        if (total > 0) {
            std::cerr << std::format("\r  {}: {:.1f} / {:.1f} MiB ({:3.0f}%)", label, static_cast<double>(done) / kMiB,
                                     static_cast<double>(total) / kMiB,
                                     100.0 * static_cast<double>(done) / static_cast<double>(total))
                      << std::flush;
        } else {
            std::cerr << std::format("\r  {}: {:.1f} MiB", label, static_cast<double>(done) / kMiB) << std::flush;
        }
    };
}

}  // namespace

ModelManager::ModelManager(const std::optional<fs::path>& modelHome) {
    // CppLmmModelStore picks the folder every app shares: DEEPSEEK_MODEL_HOME,
    // else ~/.models (an older ~/.local/share/deepseek/models is still used
    // if that's all there is). --model-home overrides it for this run.
    if (modelHome) SetEnv("DEEPSEEK_MODEL_HOME", fs::absolute(*modelHome).generic_string());
    spdlog::debug("model home: {}", Home().string());
}

fs::path ModelManager::Home() const { return fs::path{deepseek::ModelStore::ResolveModelHome()}; }

std::string ModelManager::WhisperUrl(std::string_view name) {
    return std::format("https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-{}.bin", name);
}

std::string ModelManager::VadUrl(std::string_view name) {
    return std::format("https://huggingface.co/ggml-org/whisper-vad/resolve/main/ggml-{}.bin", name);
}

std::expected<fs::path, std::string> ModelManager::EnsureVad(std::string_view name) {
    return EnsureFile("whisper", std::format("ggml-{}.bin", name), VadUrl(name));
}

std::expected<std::string, std::string> ModelManager::PiperVoiceUrl(std::string_view voice) {
    // <locale>-<speaker>-<quality>, e.g. en_US-lessac-medium,
    // en_GB-northern_english_male-medium.
    const auto first = voice.find('-');
    const auto last = voice.rfind('-');
    if (first == std::string_view::npos || first == last) {
        return std::unexpected(std::format("voice '{}' is not of the form <locale>-<name>-<quality>", voice));
    }
    const auto locale = voice.substr(0, first);
    const auto name = voice.substr(first + 1, last - first - 1);
    const auto quality = voice.substr(last + 1);
    const auto family = locale.substr(0, locale.find('_'));
    return std::format("https://huggingface.co/rhasspy/piper-voices/resolve/main/{}/{}/{}/{}/{}.onnx", family, locale,
                       name, quality, voice);
}

std::expected<fs::path, std::string> ModelManager::EnsureFile(std::string_view storeName, std::string_view fileName,
                                                              std::string_view url) {
    std::string error;
    auto dir = deepseek::ModelStore::EnsureModelDir(storeName, &error);
    if (!dir) return std::unexpected(error);

    fs::path path = fs::path{*dir} / fileName;
    std::error_code ec;
    if (fs::exists(path, ec) && fs::file_size(path, ec) > 0) {
        spdlog::debug("found {}", path.string());
        return path;
    }

    std::cerr << std::format("Downloading {}\n  from {}\n", path.string(), url);
    auto ok = HttpDownload(url, path, ConsoleProgress(std::string{fileName}));
    std::cerr << '\n';
    if (!ok) return std::unexpected(ok.error());
    return path;
}

std::expected<fs::path, std::string> ModelManager::EnsureWhisper(std::string_view name) {
    return EnsureFile("whisper", std::format("ggml-{}.bin", name), WhisperUrl(name));
}

std::expected<ModelManager::PiperVoice, std::string> ModelManager::EnsurePiperVoice(std::string_view voice) {
    auto url = PiperVoiceUrl(voice);
    if (!url) return std::unexpected(url.error());

    auto model = EnsureFile("piper-voices", std::format("{}.onnx", voice), *url);
    if (!model) return std::unexpected(model.error());
    auto config = EnsureFile("piper-voices", std::format("{}.onnx.json", voice), *url + ".json");
    if (!config) return std::unexpected(config.error());
    if (auto removed = SanitizePiperConfig(*config); !removed) {
        spdlog::warn("could not check {}: {}", config->string(), removed.error());
    } else if (*removed > 0) {
        spdlog::info("removed {} multi-codepoint phonemes from {} (unsupported by piper {})", *removed,
                     config->filename().string(), kPiperRelease);
    }
    return PiperVoice{.model = *model, .config = *config};
}

std::expected<int, std::string> ModelManager::SanitizePiperConfig(const fs::path& config) {
    nlohmann::json json;
    {
        std::ifstream in{config, std::ios::binary};
        if (!in) return std::unexpected(std::format("cannot open {}", config.string()));
        json = nlohmann::json::parse(in, nullptr, false);
    }
    if (json.is_discarded()) return std::unexpected(std::format("{} is not valid JSON", config.string()));
    auto map = json.find("phoneme_id_map");
    if (map == json.end() || !map->is_object()) return 0;

    const auto codepoints = [](const std::string& s) {
        int n = 0;
        for (unsigned char c : s) n += (c & 0xC0) != 0x80;
        return n;
    };
    std::vector<std::string> drop;
    for (const auto& [key, _] : map->items()) {
        if (codepoints(key) != 1) drop.push_back(key);
    }
    if (drop.empty()) return 0;
    for (const auto& key : drop) map->erase(key);

    std::ofstream out{config, std::ios::binary | std::ios::trunc};
    if (!out) return std::unexpected(std::format("cannot write {}", config.string()));
    out << json.dump(2);
    return static_cast<int>(drop.size());
}

std::expected<fs::path, std::string> ModelManager::EnsurePiperExecutable() {
    const std::string storeName = std::format("piper-{}", kPiperRelease);
    std::string error;
    auto dir = deepseek::ModelStore::EnsureModelDir(storeName, &error);
    if (!dir) return std::unexpected(error);

    const fs::path exe = fs::path{*dir} / "piper" / std::format("piper{}", kExeSuffix);
    std::error_code ec;
    if (fs::exists(exe, ec)) return exe;

    const auto url = std::format("https://github.com/rhasspy/piper/releases/download/{}/{}", kPiperRelease, PiperAsset());
    auto archive = EnsureFile(storeName, PiperAsset(), url);
    if (!archive) return std::unexpected(archive.error());

    // bsdtar ships with Windows 10+ and reads .zip as well as .tar.gz.
    const std::array<std::string, 5> tar{"tar", "-xf", archive->string(), "-C", *dir};
    auto rc = RunProcess(tar);
    if (!rc) return std::unexpected(rc.error());
    if (*rc != 0 || !fs::exists(exe, ec)) {
        return std::unexpected(std::format("unpacking {} failed (tar exit {})", archive->string(), *rc));
    }
    fs::remove(*archive, ec);
    return exe;
}

}  // namespace hc
