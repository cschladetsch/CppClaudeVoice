#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

struct Config;

/// One picture to make.
struct ImageJob {
    std::string prompt;
    std::filesystem::path output;  // .png to write
};

/// Something to say while a job runs ("Downloading the image model first...").
using NotifyFn = std::function<void(std::string)>;

/// Makes job.output from job.prompt. Runs on the image skill's worker thread.
using ImageGenerator = std::function<std::expected<void, std::string>(const ImageJob& job, const NotifyFn& notify)>;

/// Where pictures go: --image-dir, else ~/Pictures/HeyComputer.
std::filesystem::path DefaultImageDir();

/// The generator for --image-backend:
///   auto   - an AUTOMATIC1111 / Forge server at --image-url if one answers,
///            otherwise stable-diffusion.cpp
///   a1111  - only the server (A1111, Forge, SD.Next: /sdapi/v1/txt2img)
///   sdcpp  - only stable-diffusion.cpp: the `sd` CLI and an SD-Turbo model,
///            both fetched into the model store on first use
/// currentModel, if given, is asked before each picture for the model to use
/// (the page's or a spoken choice); "" keeps --image-model. A bare file name
/// means <model home>/sd-models/NAME for sd.cpp and a checkpoint for A1111.
ImageGenerator MakeImageGenerator(const Config& config, std::function<std::string()> currentModel = {});

// Pieces, exposed for tests.

/// Picks the stable-diffusion.cpp release asset (a .zip) for this platform
/// and build ("cpu", "vulkan", "cuda12", "rocm", ...; "" = the platform's CPU
/// build). On Windows the old CPU build names (avx, avx2, avx512, noavx) fall
/// back to the single win-cpu build current releases ship.
/// platform is "windows", "linux" or "macos".
std::optional<std::string> PickSdAsset(std::span<const std::string> assetNames, std::string_view platform,
                                       std::string_view build);

/// "", cpu, avx, avx2, avx512, noavx: a CPU-only build.
bool IsSdCpuBuild(std::string_view build);

/// What an sd exit code means ("sd crashed (0xC0000409: ...)").
std::string SdExitText(int code);

/// Builds tried in order for --image-build auto on this platform.
std::vector<std::string> SdBuildsToTry(std::string_view platform, std::string_view build);

/// argv for one sd.cpp run.
std::vector<std::string> SdCommand(const std::filesystem::path& exe, const std::filesystem::path& model,
                                   const ImageJob& job, int steps, int size);

/// Body for POST /sdapi/v1/txt2img; a checkpoint switches the server's model for this picture.
std::string A1111Request(const ImageJob& job, int size, std::string_view checkpoint = {});

/// The first image of a /sdapi/v1/txt2img response, decoded to PNG bytes.
std::expected<std::string, std::string> A1111Image(std::string_view responseJson);

std::expected<std::string, std::string> Base64Decode(std::string_view text);
std::string Base64Encode(std::string_view bytes);

}  // namespace hc
