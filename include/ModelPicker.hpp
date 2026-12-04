#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace hc {

class ChatBackend;
class Refiner;
struct Config;

/// The chat model, the picture model and the persona, switchable while the
/// app runs: the web page's lists and "Computer, switch the model to
/// dolphin". A choice is saved to hey-computer.json, so it survives a restart.
///
/// The app adds no content filter of its own anywhere: what a reply or a
/// picture may contain is up to the model you pick (and the persona's
/// system prompt). See docs/models.md.
class ModelPicker {
public:
    using ListFn = std::function<std::expected<std::vector<std::string>, std::string>()>;

    struct Options {
        std::string chatBackend = "ollama";  // "ollama" or "anthropic"
        std::string chatKey = "ollama-model";  // the hey-computer.json key the chat choice is saved under
        ListFn listChat;   // the models that could answer (Ollama's pulled models)
        std::string image; // the picture model now (--image-model)
        ListFn listImage;  // sd.cpp files in the model store, A1111 checkpoints
        std::string persona = "default";
        bool personaLocked = false;  // --system / --system-file: the persona list doesn't apply
        std::filesystem::path settingsFile;  // "" = don't save
        Refiner* input = nullptr;  // the input model every request passes through first (null: none)
        ListFn listInput;          // the models it can be (Ollama's, even when Anthropic answers)
    };

    ModelPicker(ChatBackend& chat, Options options);

    [[nodiscard]] std::string Chat() const;
    [[nodiscard]] std::string Image() const;
    [[nodiscard]] std::string Persona() const;

    /// Switches to the model whose name best matches `name` (spoken names
    /// are fuzzy: "dolphin" picks "dolphin3:8b"). Returns the full name.
    std::expected<std::string, std::string> UseChat(std::string_view name);
    std::expected<std::string, std::string> UseImage(std::string_view name);
    /// "default" or "adult".
    std::expected<std::string, std::string> UsePersona(std::string_view name);
    /// The input model: one of the chat models, or "off" (and "on" again).
    /// Returns the model name, or "off".
    std::expected<std::string, std::string> UseInput(std::string_view name);
    /// The input model's name, or "off".
    [[nodiscard]] std::string Input() const;

    std::expected<std::vector<std::string>, std::string> ChatModels() const;
    std::expected<std::vector<std::string>, std::string> ImageModels() const;
    std::expected<std::vector<std::string>, std::string> InputModels() const;

    /// Everything the page's lists need:
    /// {chat: {backend, current, options[], error?}, image: {...}, persona: {current, options[], locked},
    ///  input: {current, enabled, options[]} (no input key without an input model)}
    [[nodiscard]] nlohmann::json ToJson() const;

private:
    void Save(const nlohmann::json& changes) const;

    ChatBackend& chat_;
    Options options_;
    mutable std::mutex mutex_;
    std::string image_;
    std::string persona_;
};

/// The picker for this session: Ollama's pulled models (or the Anthropic
/// model as configured), the picture models in <model home>/sd-models plus
/// an AUTOMATIC1111 server's checkpoints when one answers.
std::shared_ptr<ModelPicker> MakeModelPicker(ChatBackend& chat, const Config& config,
                                             std::filesystem::path settingsFile, Refiner* input = nullptr);

/// The name in `names` that `spoken` means: an exact match, then one that
/// starts with it ("dolphin" -> "dolphin3:8b"), then the one sharing the most
/// words ("qwen abliterated" -> "huihui_ai/qwen3-abliterated:8b"). Case,
/// punctuation and spaces don't matter.
std::optional<std::string> MatchModelName(std::string_view spoken, std::span<const std::string> names);

/// Picture model files directly in dir (.gguf, .safetensors, .ckpt), by file name, sorted.
std::vector<std::string> ImageModelFiles(const std::filesystem::path& dir);

/// The system prompt for a persona: "default" or "adult".
std::optional<std::string> PersonaPrompt(std::string_view persona);

/// Turbo, Lightning, Hyper and LCM models draw in a few steps without
/// guidance; any other checkpoint needs about 20. `configured` is
/// --image-steps; kept when it already suits the model.
int StepsForModel(std::string_view model, int configured);

/// SDXL checkpoints want 1024 pixels; --image-size 512 is bumped for them.
int SizeForModel(std::string_view model, int configured);

}  // namespace hc
