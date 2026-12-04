#include "EchoCancel.hpp"
#include "Assistant.hpp"
#include "WebServer.hpp"
#include "Audio.hpp"
#include "Anthropic.hpp"
#include "Config.hpp"
#include "Desktop.hpp"
#include "Models.hpp"
#include "OAuth.hpp"
#include "Ollama.hpp"
#include "Refiner.hpp"
#include "SkillRouter.hpp"
#include "Tray.hpp"
#include "Memory.hpp"
#include "ModelPicker.hpp"
#include "Desktop.hpp"
#include "Skill.hpp"
#include "Stt.hpp"
#include "Tts.hpp"

#include <ModelStore.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <csignal>
#include <filesystem>
#include <cctype>
#include <format>
#include <fstream>
#include <sstream>
#include <iostream>
#include <vector>

namespace {

std::atomic<bool> g_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free);

extern "C" void OnSignal(int) { g_stop.store(true); }

int Fail(std::string_view message) {
    spdlog::error("{}", message);
    return 1;
}

std::expected<std::unique_ptr<hc::ChatBackend>, std::string> MakeBackend(hc::Config& config) {
    if (config.llm == hc::LlmBackend::Anthropic) {
        if (auto key = hc::GetEnv("ANTHROPIC_API_KEY")) config.apiKey = *key;
        if (config.apiKey.empty()) return std::unexpected("--llm anthropic needs ANTHROPIC_API_KEY");
        spdlog::info("llm: Anthropic {} (effort {})", config.model, config.effort);
        return std::make_unique<hc::AnthropicClient>(hc::AnthropicOptions{
            .apiKey = config.apiKey,
            .model = config.model,
            .effort = config.effort,
            .maxTokens = config.maxTokens,
            .systemPrompt = config.systemPrompt,
            .serverFallbacks = config.serverFallbacks,
            .maxTurns = config.historyTurns,
        });
    }

    auto client = std::make_unique<hc::OllamaClient>(hc::OllamaOptions{
        .baseUrl = config.ollamaUrl,
        .model = config.ollamaModel,
        .systemPrompt = config.systemPrompt,
        .numCtx = config.ollamaContext,
        .think = config.think,
        .maxTurns = config.historyTurns,
    });
    // Ollama owns the weights; the shared store is only consulted for
    // information, exactly as CppLocalLlmCodeAssist does.
    if (!deepseek::ModelStore::ModelExists(config.ollamaModel)) {
        spdlog::debug("'{}' is not in the shared model store ({}); Ollama manages its own copy", config.ollamaModel,
                      deepseek::ModelStore::ResolveModelPath(config.ollamaModel));
    }
    auto pulled = client->ListModels();
    if (!pulled) return std::unexpected(pulled.error());
    if (!hc::OllamaClient::HasModel(*pulled, config.ollamaModel)) {
        return std::unexpected(std::format("Ollama has not pulled '{0}'. Run: ollama pull {0}", config.ollamaModel));
    }
    spdlog::info("llm: DeepSeek {} via Ollama at {}", config.ollamaModel, config.ollamaUrl);
    return client;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> args(argv + 1, argv + argc);

    // Options file first (<repo>/hey-computer.json or --config FILE); the command line wins.
    std::optional<std::filesystem::path> configFile;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--config" && i + 1 < args.size()) configFile = std::filesystem::path{std::string{args[i + 1]}};
        else if (args[i].starts_with("--config=")) configFile = std::filesystem::path{std::string{args[i].substr(9)}};
    }
    hc::Config base;
    const auto file = configFile.value_or(hc::DefaultConfigFile());
    const std::filesystem::path settingsFile = file;  // where training writes what it learns
    if (std::error_code ec; std::filesystem::exists(file, ec)) {
        std::ifstream in(file, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        auto fileArgs = hc::ConfigFileArgs(text.str());
        if (!fileArgs) {
            std::cerr << "hey-computer: " << file.string() << ": " << fileArgs.error() << '\n';
            return 2;
        }
        const std::vector<std::string_view> views(fileArgs->begin(), fileArgs->end());
        auto fromFile = hc::ParseCommandLine(views);
        if (!fromFile) {
            std::cerr << "hey-computer: " << file.string() << ": " << fromFile.error() << '\n';
            return 2;
        }
        base = std::move(*fromFile);
    } else if (configFile) {
        std::cerr << "hey-computer: cannot read " << file.string() << '\n';
        return 2;
    }
    auto parsed = hc::ParseCommandLine(args, std::move(base));
    if (!parsed) {
        std::cerr << "hey-computer: " << parsed.error() << "\n\n" << hc::Usage();
        return 2;
    }
    hc::Config config = std::move(*parsed);
    if (!config.stateDir) config.stateDir = hc::DefaultStateDir();  // timers and alarms outlive a restart
    if (config.showHelp) {
        std::cout << hc::Usage();
        return 0;
    }

    spdlog::set_pattern("%^[%l]%$ %v");
    spdlog::set_level(config.verbose ? spdlog::level::debug : spdlog::level::info);
    hc::Transcriber::QuietLogging();

    if (config.listSkills) {
        std::cout << hc::DescribeSkills(config);
        return 0;
    }

    if (!config.login.empty()) return hc::RunLogin(config, *hc::SystemDesktop());

    if (config.echoTest) return hc::RunEchoTest(config.captureDevice);

    if (config.listDevices) {
        auto devices = hc::ListCaptureDevices();
        if (!devices) return Fail(devices.error());
        for (std::size_t i = 0; i < devices->size(); ++i) std::cout << i << ": " << (*devices)[i] << '\n';
        return 0;
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    hc::ModelManager models{config.modelHome};
    spdlog::info("model store: {}", models.Home().string());

    // Models first, so --download-only works without an API key or microphone.
    std::unique_ptr<hc::Transcriber> wake, stt;
    std::unique_ptr<hc::SileroVad> vad;
    if ((!config.textMode && !config.webOnly) || config.downloadOnly) {
        auto sttPath = models.EnsureWhisper(config.sttModel);
        if (!sttPath) return Fail(sttPath.error());
        auto wakePath = models.EnsureWhisper(config.wakeModel);
        if (!wakePath) return Fail(wakePath.error());
        if (config.silero) {
            // Optional: without it every burst of sound goes to whisper, as before.
            if (auto vadPath = models.EnsureVad(config.sileroModel); !vadPath) {
                spdlog::warn("voice detection off: {}", vadPath.error());
            } else if (!config.downloadOnly) {
                if (auto v = hc::SileroVad::Load(*vadPath, config.sileroThreshold); v) vad = std::move(*v);
                else spdlog::warn("voice detection off: {}", v.error());
            }
        }

        if (!config.downloadOnly) {
            auto s = hc::Transcriber::Load(*sttPath, config.threads);
            if (!s) return Fail(s.error());
            stt = std::move(*s);
            if (config.wakeModel != config.sttModel) {
                auto w = hc::Transcriber::Load(*wakePath, config.threads);
                if (!w) return Fail(w.error());
                wake = std::move(*w);
            }
        }
    }
    auto speech = hc::MakeSpeech(config, models);
    if (!speech) return Fail(speech.error());
    if (config.downloadOnly) {
        std::cout << "All models are in " << models.Home().string() << '\n';
        return 0;
    }

    auto llm = MakeBackend(config);
    if (!llm) return Fail(llm.error());

    // "remember that ...": kept in the state dir and given to the LLM with every question.
    auto memory = std::make_shared<hc::Memory>(hc::StateFileFor(config, "memory.json"));
    (*llm)->SetMemory(memory);
    // The page's model lists and "switch the model to ...": saved to hey-computer.json.
    // The input model: every request the skills don't take as heard is tidied by it first.
    std::unique_ptr<hc::Refiner> refiner = hc::MakeRefiner(config);
    auto picker = hc::MakeModelPicker(**llm, config, settingsFile, refiner.get());
    hc::SkillSet skills = hc::BuildSkills(config, hc::DefaultFetch(), hc::ClockSource::System(), memory, picker);
    hc::Speech& voice = **speech;
    for (const auto& ack : config.acknowledgements) {
        if (auto ok = voice.Prepare(ack); !ok) spdlog::warn("preparing '{}': {}", ack, ok.error());
    }
    if (config.llm == hc::LlmBackend::DeepSeek || config.refine) hc::WarmUpModels(config);
    auto refine = [&refiner](std::string_view heard) -> std::optional<std::string> {
        return refiner ? refiner->Refine(heard) : std::nullopt;
    };
    auto router = hc::MakeSkillRouter(config, skills);
    auto route = [&router](std::string_view heard) -> std::optional<std::vector<hc::SkillCall>> {
        return router ? router->Route(heard) : std::nullopt;
    };
    // --serve: the web page's API alongside whichever mode runs (--web-only: on its own).
    std::unique_ptr<hc::WebServer> web;
    std::unique_ptr<hc::Tray> tray;
    auto serve = [&](hc::Assistant& assistant, std::string mode) -> bool {
        if (config.serve) {
            std::vector<std::string> addresses;
            if (config.remote) {
                if (auto a = hc::SystemDesktop()->LocalAddresses()) addresses = std::move(*a);
                else spdlog::warn("can't list this PC's network addresses: {}", a.error());
                // No IPv4 address found: the PC's name still works on most home networks.
                if (std::ranges::none_of(addresses, [](const std::string& x) { return x.find(':') == std::string::npos; })) {
                    const char* name = std::getenv("COMPUTERNAME");
                    if (name == nullptr) name = std::getenv("HOSTNAME");
                    if (name != nullptr && *name) addresses.emplace_back(name);
                }
            }
            web = std::make_unique<hc::WebServer>(
                assistant, config,
                hc::WebServer::Info{.mode = mode, .skills = hc::ListSkills(config), .addresses = std::move(addresses),
                                    .settingsFile = settingsFile, .models = picker});
            if (auto ok = web->Start(); !ok) {
                spdlog::error("web page: {}", ok.error());
                web.reset();
                return false;
            }
        }
        // The notification-area icon: mute, the page, quit (Windows; not with --text).
        if (config.tray && mode != "text") {
            hc::TrayActions actions{.setMuted = [&assistant](bool m) { assistant.SetMuted(m); },
                                    .openPage = {},
                                    .quit = [] { g_stop.store(true); }};
            if (web) {
                actions.openPage = [port = web->Port()] {
                    if (auto ok = hc::SystemDesktop()->OpenUri(std::format("http://127.0.0.1:{}/", port)); !ok) {
                        spdlog::warn("opening the page: {}", ok.error());
                    }
                };
            }
            std::string name = config.wakeWords.empty() ? std::string{"computer"} : config.wakeWords.front();
            if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            tray = hc::Tray::Start("Hey " + name, std::move(actions));
            if (tray && web) web->OnMuted([t = tray.get()](bool m) { t->ShowMuted(m); });
        }
        return true;
    };
    if (config.webOnly) {
        hc::Assistant assistant{config, **llm, skills, voice, std::nullopt};
        assistant.SetRefiner(refine);
        assistant.SetRouter(route);
        if (!serve(assistant, "web")) return 1;
        assistant.RunServer(g_stop);
        tray.reset();
        web->Stop();
    } else if (config.textMode) {
        hc::Assistant assistant{config, **llm, skills, voice, std::nullopt};
        assistant.SetRefiner(refine);
        assistant.SetRouter(route);
        if (!serve(assistant, "text")) return 1;
        assistant.RunText(g_stop);
        if (web) web->Stop();
    } else {
        std::unique_ptr<hc::AudioSource> source;
        if (config.listenFile) {
            auto file = hc::AudioFile::Load(*config.listenFile);
            if (!file) return Fail(file.error());
            source = std::move(*file);
        } else {
            if (config.echoCancel && config.captureDevice < 0) {
                if (auto aec = hc::EchoCancelledMicrophone::Open()) {
                    source = std::move(*aec);
                } else {
#if defined(_WIN32)
                    spdlog::warn("echo cancellation unavailable, using the plain microphone: {}", aec.error());
#endif
                }
            } else if (config.echoCancel) {
                spdlog::info("--device given: echo cancellation only works with the default microphone, so it's off");
            }
            if (!source) {
                auto mic = hc::Microphone::Open(config.captureDevice);
                if (!mic) return Fail(mic.error());
                source = std::move(*mic);
            }
        }
        hc::Transcriber& wakeModel = wake ? *wake : *stt;
        hc::Assistant assistant{config, **llm, skills, voice,
                                hc::Assistant::Ears{.mic = *source, .wake = wakeModel, .stt = *stt, .now = {}, .vad = vad.get()}};
        assistant.SetRefiner(refine);
        assistant.SetRouter(route);
        if (!serve(assistant, "voice")) return 1;
        assistant.Run(g_stop);
        tray.reset();
        if (web) web->Stop();
    }
    std::cout << "\nBye.\n";
    return 0;
}
