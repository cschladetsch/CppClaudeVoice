#include "WebServer.hpp"

#include "Http.hpp"

#include "Paths.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

namespace hc {

using nlohmann::json;

namespace {

constexpr std::size_t kHistory = 300;              // events kept for /api/history and reconnects
constexpr auto kKeepAlive = std::chrono::seconds{15};  // SSE comment so proxies keep the stream open

std::string KindName(Assistant::Response::Kind kind) {
    switch (kind) {
        case Assistant::Response::Kind::Stop: return "stop";
        case Assistant::Response::Kind::Reset: return "reset";
        case Assistant::Response::Kind::Skill: return "skill";
        case Assistant::Response::Kind::Llm: return "llm";
        case Assistant::Response::Kind::Error: return "error";
    }
    return "skill";
}

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

void SendJson(httplib::Response& res, const json& body, int status = 200) {
    res.status = status;
    res.set_header("Cache-Control", "no-store");
    res.set_content(body.dump(), "application/json");
}

void SendError(httplib::Response& res, int status, std::string_view message) {
    SendJson(res, json{{"error", message}}, status);
}

}  // namespace

bool AllowedOrigin(std::string_view origin, int port) {
    if (origin.empty()) return true;  // not a browser, or a same-origin GET
    for (const int p : {port, 5173}) {
        for (std::string_view host : {"127.0.0.1", "localhost", "[::1]"}) {
            if (origin == std::format("http://{}:{}", host, p)) return true;
        }
    }
    return false;
}

bool AllowedHost(std::string_view host, int port) {
    if (host.empty()) return true;  // HTTP/1.0 clients
    for (std::string_view name : {"127.0.0.1", "localhost", "[::1]"}) {
        if (host == name || host == std::format("{}:{}", name, port)) return true;
    }
    return false;
}

struct WebServer::Impl {
    Assistant& assistant;
    const Config& config;
    Info info;
    httplib::Server server;
    std::jthread listener;
    int port = 0;
    bool loopback = true;

    std::mutex mutex;
    std::condition_variable changed;
    std::deque<json> events;
    std::uint64_t nextId = 1;
    bool stopping = false;

    // Speech asked for by the page runs here, so a request never waits for it.
    std::deque<std::string> toSay;
    std::jthread speaker;

    Impl(Assistant& a, const Config& c, Info i) : assistant(a), config(c), info(std::move(i)) {}
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::function<void(bool)> onMuted;  // tells the tray

    void Push(const Assistant::Event& e) {
        {
            std::scoped_lock lock{mutex};
            // A streaming reply arrives a few words at a time: keep one
            // "partial" event holding everything so far (re-sent with a new
            // id each time) rather than hundreds of fragments.
            std::string text = e.text;
            if (e.type == "partial" && !events.empty() && events.back()["type"] == "partial") {
                text = events.back()["text"].get<std::string>() + text;
                events.pop_back();
            } else if (e.type == "reply") {
                std::erase_if(events, [](const json& old) { return old["type"] == "partial"; });
            }
            events.push_back(json{{"id", nextId++},
                                  {"type", e.type},
                                  {"text", std::move(text)},
                                  {"source", e.source},
                                  {"who", e.who},
                                  {"time", NowMs()}});
            while (events.size() > kHistory) events.pop_front();
        }
        changed.notify_all();
    }

    void QueueSpeech(std::string text) {
        {
            std::scoped_lock lock{mutex};
            toSay.push_back(std::move(text));
        }
        changed.notify_all();
    }

    void SpeakLoop(const std::stop_token& stop) {
        for (;;) {
            std::string text;
            {
                std::unique_lock lock{mutex};
                changed.wait(lock, [&] { return stopping || stop.stop_requested() || !toSay.empty(); });
                if (stopping || stop.stop_requested()) return;
                text = std::move(toSay.front());
                toSay.pop_front();
            }
            assistant.Speak(text);
        }
    }

    json Status() const {
        json wakeWords = json::array();
        for (const auto& w : config.wakeWords) wakeWords.push_back(w);
        const bool anthropic = config.llm == LlmBackend::Anthropic;
        return json{{"name", config.wakeWords.empty() ? std::string{"Computer"} : config.wakeWords.front()},
                    {"wakeWords", wakeWords},
                    {"llm", anthropic ? "Anthropic" : "DeepSeek"},
                    {"model", anthropic ? config.model : config.ollamaModel},
                    {"refine", config.refine},
                    {"refineModel", config.refineModel.empty() ? config.ollamaModel : config.refineModel},
                    {"voice", config.tts == TtsEngine::Piper ? config.piperVoice
                                                             : config.tts == TtsEngine::Espeak ? "espeak" : "none"},
                    {"mode", info.mode},
                    {"muted", assistant.Muted()},
                    {"skills", info.skills.size()}};
    }

    json Health() const {
        const auto h = assistant.GetHealth();
        json recent = json::array();
        for (const auto& t : h.recent) {
            recent.push_back({{"at", std::chrono::duration_cast<std::chrono::milliseconds>(t.at.time_since_epoch()).count()},
                              {"request", t.request},
                              {"route", t.route},
                              {"heardMs", t.heardMs},
                              {"answerMs", t.answerMs},
                              {"speakingMs", t.speakingMs},
                              {"totalMs", t.totalMs}});
        }
        // Ollama: is it up, and which models are loaded right now?
        json ollama{{"url", config.ollamaUrl}, {"reachable", false}, {"loaded", json::array()}};
        if (auto ps = HttpGetText(config.ollamaUrl + "/api/ps", std::chrono::seconds{2})) {
            ollama["reachable"] = true;
            auto parsed = json::parse(*ps, nullptr, false);
            if (!parsed.is_discarded()) {
                for (const auto& m : parsed.value("models", json::array())) ollama["loaded"].push_back(m.value("name", ""));
            }
        } else {
            ollama["error"] = ps.error();
        }
        return json{{"uptimeS", std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count()},
                    {"mode", info.mode},
                    {"listening", h.voice},
                    {"muted", h.muted},
                    {"voiceDetector", h.voiceDetector},
                    {"skippedNoise", h.skippedNoise},
                    {"ollama", std::move(ollama)},
                    {"recent", std::move(recent)}};
    }

    json Skills() const {
        json out = json::array();
        for (const auto& s : info.skills) {
            out.push_back({{"name", s.name},
                           {"description", s.description},
                           {"priority", s.priority},
                           {"enabled", s.enabled},
                           {"origin", s.origin}});
        }
        return out;
    }

    /// Events newer than `after`, oldest first.
    json Since(std::uint64_t after) {
        std::scoped_lock lock{mutex};
        json out = json::array();
        for (const auto& e : events) {
            if (e["id"].get<std::uint64_t>() > after) out.push_back(e);
        }
        return out;
    }

    static std::optional<json> Body(const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object()) {
            SendError(res, 400, "expected a JSON object");
            return std::nullopt;
        }
        return body;
    }

    void Routes() {
        // Guard every POST before routing: JSON only (so a cross-site form or
        // no-cors fetch can't reach us without a CORS preflight we never
        // answer), and only from our own page.
        server.set_pre_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
            // A web site that points its own name at 127.0.0.1 (DNS rebinding)
            // still sends that name as Host, so on loopback only our names pass.
            if (loopback && !AllowedHost(req.get_header_value("Host"), port)) {
                SendError(res, 403, "unknown host");
                return httplib::Server::HandlerResponse::Handled;
            }
            const std::string origin = req.get_header_value("Origin");
            if (!AllowedOrigin(origin, port)) {
                spdlog::warn("web: refused a request from {}", origin);
                SendError(res, 403, "this page may only be used from its own address");
                return httplib::Server::HandlerResponse::Handled;
            }
            if (req.method == "POST" && !req.get_header_value("Content-Type").starts_with("application/json")) {
                SendError(res, 415, "send application/json");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });

        server.Get("/api/status", [this](const httplib::Request&, httplib::Response& res) { SendJson(res, Status()); });
        server.Get("/api/skills", [this](const httplib::Request&, httplib::Response& res) { SendJson(res, Skills()); });
        server.Get("/api/health", [this](const httplib::Request&, httplib::Response& res) { SendJson(res, Health()); });
        server.Get("/api/history", [this](const httplib::Request&, httplib::Response& res) { SendJson(res, Since(0)); });

        server.Get("/api/events", [this](const httplib::Request& req, httplib::Response& res) {
            std::uint64_t after = 0;
            const std::string last = req.has_header("Last-Event-ID") ? req.get_header_value("Last-Event-ID")
                                                                      : req.get_param_value("after");
            if (!last.empty()) {
                try {
                    after = std::stoull(last);
                } catch (...) {
                }
            } else {
                std::scoped_lock lock{mutex};
                after = nextId - 1;  // a new page gets history from /api/history, then only what's new
            }
            res.set_header("Cache-Control", "no-store");
            res.set_header("X-Accel-Buffering", "no");
            res.set_chunked_content_provider(
                "text/event-stream", [this, after, greeted = false](std::size_t, httplib::DataSink& sink) mutable {
                    if (!greeted) {  // headers go out with the first chunk, so send one now
                        greeted = true;
                        constexpr std::string_view kHello = "retry: 2000\n: connected\n\n";
                        return sink.write(kHello.data(), kHello.size());
                    }
                    std::vector<json> fresh;
                    {
                        std::unique_lock lock{mutex};
                        changed.wait_for(lock, kKeepAlive, [&] {
                            return stopping || (!events.empty() && events.back()["id"].get<std::uint64_t>() > after);
                        });
                        if (stopping) return false;
                        for (const auto& e : events) {
                            if (e["id"].get<std::uint64_t>() > after) fresh.push_back(e);
                        }
                    }
                    if (fresh.empty()) {
                        constexpr std::string_view kPing = ": keep-alive\n\n";
                        return sink.write(kPing.data(), kPing.size());
                    }
                    for (const auto& e : fresh) {
                        after = e["id"].get<std::uint64_t>();
                        const std::string chunk = std::format("id: {}\ndata: {}\n\n", after, e.dump());
                        if (!sink.write(chunk.data(), chunk.size())) return false;
                    }
                    return true;
                });
        });

        server.Post("/api/ask", [this](const httplib::Request& req, httplib::Response& res) {
            auto body = Body(req, res);
            if (!body) return;
            const std::string text = body->value("text", "");
            if (text.find_first_not_of(" \t\r\n") == std::string::npos) return SendError(res, 400, "text is empty");
            if (text.size() > 2000) return SendError(res, 413, "text is too long");
            const bool speak = body->value("speak", false);
            const auto started = std::chrono::steady_clock::now();
            const auto r = assistant.Ask(text, /*speak=*/false);
            if (speak && r.kind != Assistant::Response::Kind::Stop && !r.text.empty()) QueueSpeech(r.text);
            const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
            SendJson(res, json{{"kind", KindName(r.kind)},
                               {"text", DisplayText(r.text)},
                               {"who", assistant.Speaker(r)},
                               {"understoodAs", r.understoodAs},
                               {"ms", ms.count()}});
        });

        server.Post("/api/say", [this](const httplib::Request& req, httplib::Response& res) {
            auto body = Body(req, res);
            if (!body) return;
            std::string text = body->value("text", "");
            if (text.empty() || text.size() > 2000) return SendError(res, 400, "text must be 1 to 2000 characters");
            QueueSpeech(std::move(text));
            SendJson(res, json{{"ok", true}});
        });
        server.Post("/api/stop", [this](const httplib::Request&, httplib::Response& res) {
            {
                std::scoped_lock lock{mutex};
                toSay.clear();
            }
            assistant.StopSpeaking();
            SendJson(res, json{{"ok", true}});
        });
        server.Post("/api/mute", [this](const httplib::Request& req, httplib::Response& res) {
            auto body = Body(req, res);
            if (!body) return;
            const bool muted = body->value("muted", true);
            assistant.SetMuted(muted);
            if (onMuted) onMuted(muted);
            SendJson(res, json{{"muted", muted}});
        });
        server.Post("/api/reset", [this](const httplib::Request&, httplib::Response& res) {
            assistant.NewConversation();
            Push({.type = "reply", .text = "Okay, starting a new conversation.", .source = "reset"});
            SendJson(res, json{{"ok", true}});
        });

        const auto root = config.webRoot.value_or(AppRoot() / "web" / "dist");
        std::error_code ec;
        if (std::filesystem::is_directory(root, ec) && server.set_mount_point("/", root.string())) {
            spdlog::debug("web: serving the page from {}", root.string());
        } else {
            server.Get("/", [root](const httplib::Request&, httplib::Response& res) {
                res.set_content(std::format("<!doctype html><meta charset=utf-8><title>Hey Computer</title>"
                                            "<p>The page isn't built yet ({} is missing). Run <code>./web.ps1</code>,"
                                            " or <code>npm ci &amp;&amp; npm run build</code> in web/.</p>",
                                            root.string()),
                                "text/html; charset=utf-8");
            });
        }
        server.set_exception_handler([](const httplib::Request& req, httplib::Response& res, std::exception_ptr ep) {
            std::string what = "unknown error";
            try {
                if (ep) std::rethrow_exception(ep);
            } catch (const std::exception& e) {
                what = e.what();
            } catch (...) {
            }
            spdlog::error("web: {} {}: {}", req.method, req.path, what);
            SendError(res, 500, what);
        });
    }
};

WebServer::WebServer(Assistant& assistant, const Config& config, Info info)
    : impl_(std::make_unique<Impl>(assistant, config, std::move(info))) {}

WebServer::~WebServer() { Stop(); }

std::expected<void, std::string> WebServer::Start() {
    auto& d = *impl_;
    if (d.config.webHost != "127.0.0.1" && d.config.webHost != "localhost" && d.config.webHost != "::1") {
        spdlog::warn("web: listening on {}: anyone who can reach this PC can use the assistant, "
                     "including your actions.json commands",
                     d.config.webHost);
    }
    d.loopback = d.config.webHost == "127.0.0.1" || d.config.webHost == "localhost" || d.config.webHost == "::1";
    d.assistant.SetEventSink([&d](const Assistant::Event& e) { d.Push(e); });
    d.Routes();
    d.port = d.config.webPort == 0 ? d.server.bind_to_any_port(d.config.webHost)
                                   : (d.server.bind_to_port(d.config.webHost, d.config.webPort) ? d.config.webPort : -1);
    if (d.port <= 0) {
        d.assistant.SetEventSink({});
        return std::unexpected(std::format("can't listen on {}:{} (is another copy running?)", d.config.webHost,
                                           d.config.webPort));
    }
    d.speaker = std::jthread{[&d](std::stop_token st) { d.SpeakLoop(st); }};
    d.listener = std::jthread{[&d] { d.server.listen_after_bind(); }};
    spdlog::info("web page: http://{}:{}/", d.config.webHost == "0.0.0.0" ? "127.0.0.1" : d.config.webHost, d.port);
    return {};
}

void WebServer::Stop() {
    if (!impl_) return;
    auto& d = *impl_;
    {
        std::scoped_lock lock{d.mutex};
        if (d.stopping) return;
        d.stopping = true;
    }
    d.changed.notify_all();  // ends the event streams, so the listener can finish
    if (d.server.is_running() || d.listener.joinable()) d.server.stop();
    if (d.listener.joinable()) d.listener.join();
    d.assistant.SetEventSink({});
    d.assistant.StopSpeaking();
    if (d.speaker.joinable()) {
        d.speaker.request_stop();
        d.speaker.join();
    }
}

void WebServer::OnMuted(std::function<void(bool)> f) { impl_->onMuted = std::move(f); }

int WebServer::Port() const { return impl_->port; }

}  // namespace hc
