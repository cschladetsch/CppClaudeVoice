#pragma once

#include "Assistant.hpp"
#include "Config.hpp"
#include "ModelPicker.hpp"
#include "Skill.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hc {

/// The web page's backend (--serve): a small HTTP API on 127.0.0.1 plus
/// the built React page from web/dist.
///
///   GET  /api/status   name, wake words, LLM, model, mode
///   GET  /api/skills   every skill, in the order they are asked
///   GET  /api/health   Ollama up and loaded models, voice detector, recent timings
///   GET  /api/history  the recent events, oldest first
///   GET  /api/events   the same events, live (Server-Sent Events)
///   POST /api/ask      {"text": "...", "speak": false} -> the reply
///   POST /api/say      {"text": "..."}: say it on this PC
///   POST /api/stop     stop talking
///   POST /api/reset    start a new conversation
///   POST /api/mute     {"muted": true}: stop (or start) listening to the microphone
///   GET  /api/models   the chat and picture models to pick from, and the persona
///   POST /api/models   {"chat": "dolphin3:8b"} / {"image": "..."} / {"persona": "adult"} /
///                      {"input": "qwen3:4b"} (or "off"):
///                      switch now, and save it to hey-computer.json
///
/// POSTs must be application/json, any request carrying an Origin must come
/// from this server's own page (or the Vite dev server on :5173), and on
/// loopback the Host must be 127.0.0.1, localhost or [::1], so another web
/// site can't drive this PC or read its history through your browser.
///
/// With --remote it also listens on the network. A request that isn't from
/// this PC by its own name must then carry the secret token (from the link,
/// kept in a SameSite=Strict cookie) and come from the page's own address.
///   GET  /api/remote   (this PC only) the phone links, token included
///
/// Recordings and training, this PC only (never from a phone):
///   GET  /api/utterances            the last things it heard, newest first
///   GET  /api/utterances/NAME.wav   one of them
///   POST /api/utterances/keep       {name, questions}: make it a local test case
///   GET  /api/train                 {training, available, prompts}
///   POST /api/train                 {on}: start or stop training
///   POST /api/train/tune            {clips: [{expect, text, record}]}: keep them as tests, suggest settings
///   POST /api/train/apply           {changes}: write them to hey-computer.json
class WebServer {
public:
    struct Info {
        std::string mode;  // "voice", "text" or "web"
        std::vector<SkillListing> skills;
        std::vector<std::string> addresses{};  // this PC's network addresses, for --remote links
        std::filesystem::path settingsFile{};   // hey-computer.json, where training saves its settings
        std::shared_ptr<ModelPicker> models{};  // the model lists (null: /api/models answers 404)
    };

    WebServer(Assistant& assistant, const Config& config, Info info);
    ~WebServer();
    WebServer(const WebServer&) = delete;
    WebServer& operator=(const WebServer&) = delete;

    /// Binds config.webHost:webPort (0 = any free port) and serves on a
    /// background thread. Also hooks the assistant's events.
    std::expected<void, std::string> Start();
    void Stop();
    [[nodiscard]] int Port() const;
    /// Called when the page mutes or unmutes the microphone (to update the tray).
    void OnMuted(std::function<void(bool)> f);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

/// True if a browser Origin header may POST to a server on `port`: this
/// server's own page, or the Vite dev server on 5173.
bool AllowedOrigin(std::string_view origin, int port);

/// True if a Host header names this PC's loopback on `port`, so a web site
/// can't reach the API by pointing its own name at 127.0.0.1.
bool AllowedHost(std::string_view host, int port);

/// 127.0.0.1, ::1, ::ffff:127.0.0.1 and the like.
bool IsLoopbackAddress(std::string_view address);

/// The token a request carries: the hc_token cookie, a Bearer header or ?token=.
std::string RequestToken(std::string_view cookieHeader, std::string_view authorization, std::string_view query);

/// Equal, in time that doesn't depend on where they differ.
bool SameSecret(std::string_view a, std::string_view b);

}  // namespace hc
