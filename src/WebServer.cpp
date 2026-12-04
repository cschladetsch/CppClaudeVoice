#include "WebServer.hpp"

#include "Http.hpp"

#include "Paths.hpp"
#include "StateFile.hpp"
#include "Training.hpp"
#include "UtteranceLog.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <condition_variable>
#include <array>
#include <fstream>
#include <iterator>
#include <deque>
#include <format>
#include <mutex>
#include <random>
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

bool IsLoopbackAddress(std::string_view a) {
    return a == "::1" || a.starts_with("127.") || a.starts_with("::ffff:127.");
}

std::string RequestToken(std::string_view cookie, std::string_view authorization, std::string_view query) {
    if (authorization.starts_with("Bearer ")) return std::string{authorization.substr(7)};
    for (std::size_t pos = 0; pos < cookie.size();) {
        auto end = cookie.find(';', pos);
        if (end == std::string_view::npos) end = cookie.size();
        auto part = cookie.substr(pos, end - pos);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        if (part.starts_with("hc_token=")) return std::string{part.substr(9)};
        pos = end + 1;
    }
    return std::string{query};
}

bool SameSecret(std::string_view a, std::string_view b) {
    if (a.size() != b.size() || a.empty()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

namespace {

std::string NewToken() {
    std::random_device rd;
    std::string t;
    for (int i = 0; i < 4; ++i) t += std::format("{:08x}", rd());
    return t;
}

/// --remote-token, else the one kept in the state dir, else a new one (saved).
std::string RemoteToken(const Config& config) {
    if (!config.remoteToken.empty()) return config.remoteToken;
    const StateFile file = StateFileFor(config, "remote.json");
    if (auto saved = file.Load(); saved.is_object() && saved.value("token", "").size() >= 16) return saved["token"];
    std::string token = NewToken();
    file.Save(json{{"token", token}});
    return token;
}

}  // namespace

/// True if anything in web/src is newer than the built page.
static bool PageOutOfDate(const std::filesystem::path& web, const std::filesystem::path& dist) {
    std::error_code ec;
    const auto built = std::filesystem::last_write_time(dist / "index.html", ec);
    if (ec) return false;
    for (auto it = std::filesystem::recursive_directory_iterator(web / "src", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec) && it->last_write_time(ec) > built) return true;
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
    std::string token;  // --remote: what a request from elsewhere must carry

    /// From this PC: by loopback (with one of its own names, so not DNS
    /// rebinding), or from one of its own network addresses, which only it can
    /// connect from (opening the page at http://192.168.x.y:8766 on the PC).
    bool OnThisPc(const httplib::Request& req) const {
        // A proxy on this PC (Tailscale Serve) also connects from loopback, but
        // with its own name as Host: that's a phone, not this PC.
        if (IsLoopbackAddress(req.remote_addr)) return AllowedHost(req.get_header_value("Host"), port);
        std::string_view from = req.remote_addr;
        if (from.starts_with("::ffff:")) from.remove_prefix(7);
        return std::ranges::contains(info.addresses, from);
    }

    std::vector<std::string> RemoteLinks() const {
        std::vector<std::string> out;
        for (const auto& a : info.addresses) {
            if (a.find(':') != std::string::npos) continue;  // IPv4 only: easier to type, and what phones use at home
            out.push_back(std::format("http://{}:{}/?token={}", a, port, token));
        }
        return out;
    }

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
                    {"llm", anthropic ? "Anthropic" : "Ollama"},
                    {"model", info.models ? info.models->Chat() : anthropic ? config.model : config.ollamaModel},
                    {"refine", info.models ? info.models->Input() != "off" : config.refine},
                    {"refineModel", info.models && info.models->Input() != "off" ? info.models->Input()
                                    : config.refineModel.empty()                 ? config.ollamaModel
                                                                                 : config.refineModel},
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
            const std::string host = req.get_header_value("Host");
            const std::string origin = req.get_header_value("Origin");
            // From this PC, by one of its own names. A web site that points its
            // own name at 127.0.0.1 (DNS rebinding) still sends that name as
            // Host, so it doesn't count; nor does a proxy such as Tailscale Serve.
            const bool local = IsLoopbackAddress(req.remote_addr) && AllowedHost(host, port);
            const auto refuse = [&](int status, std::string_view why) {
                SendError(res, status, std::string{why});
                return httplib::Server::HandlerResponse::Handled;
            };
            const bool ownOrigin = origin.empty() || origin == "http://" + host || origin == "https://" + host;
            if (local) {
                if (!AllowedOrigin(origin, port)) {
                    spdlog::warn("web: refused a request from {}", origin);
                    return refuse(403, "this page may only be used from its own address");
                }
            } else if (config.remote) {
                const std::string given = RequestToken(req.get_header_value("Cookie"),
                                                       req.get_header_value("Authorization"),
                                                       req.get_param_value("token"));
                if (!SameSecret(given, token)) {
                    if (req.path.starts_with("/api/")) {
                        return refuse(401, "open the link the PC shows (the Phone button on its page, or its console) first");
                    }
                    res.status = 401;
                    res.set_content("<!doctype html><meta charset=utf-8><meta name=viewport content=\"width=device-width\">"
                                    "<title>Hey Computer</title><p>Open the link shown on the PC instead: "
                                    "the web page's Phone button shows it as a QR code, and the console "
                                    "prints it at start-up.</p>",
                                    "text/html; charset=utf-8");
                    return httplib::Server::HandlerResponse::Handled;
                }
                if (!ownOrigin) {
                    spdlog::warn("web: refused a request from {}", origin);
                    return refuse(403, "this page may only be used from its own address");
                }
            } else if (loopback) {
                return refuse(403, "unknown host");
            } else if (!AllowedOrigin(origin, port) && !ownOrigin) {
                // --web-host 0.0.0.0 without --remote: open to the network, as before.
                spdlog::warn("web: refused a request from {}", origin);
                return refuse(403, "this page may only be used from its own address");
            }
            if (req.method == "POST" && !req.get_header_value("Content-Type").starts_with("application/json")) {
                SendError(res, 415, "send application/json");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        // The link's ?token= becomes a cookie, so the page's own requests carry it.
        server.set_post_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
            if (config.remote && req.has_param("token") && SameSecret(req.get_param_value("token"), token)) {
                res.set_header("Set-Cookie",
                               std::format("hc_token={}; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict", token));
            }
        });
        server.Get("/api/remote", [this](const httplib::Request& req, httplib::Response& res) {
            if (!OnThisPc(req)) return SendError(res, 403, "only on the PC itself");
            SendJson(res, json{{"enabled", config.remote}, {"links", config.remote ? RemoteLinks() : std::vector<std::string>{}}});
        });

        // Recordings of your voice and training: only on the PC itself.
        auto onThisPc = [this](const httplib::Request& req, httplib::Response& res) {
            if (OnThisPc(req)) return true;
            SendError(res, 403, "only on the PC itself");
            return false;
        };
        server.Get("/api/utterances", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            auto& log = assistant.Utterances();
            json items = json::array();
            for (const auto& r : log.Recent()) items.push_back(r.ToJson());
            SendJson(res, json{{"enabled", log.Enabled()},
                               {"dir", log.Dir().string()},
                               {"casesDir", LocalAudioCasesDir(config).string()},
                               {"items", items}});
        });
        server.Get(R"(/api/utterances/([0-9.\-]+)\.wav)", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            const auto wav = assistant.Utterances().Wav(req.matches[1].str());
            if (!wav) return SendError(res, 404, "no such recording");
            std::ifstream in{*wav, std::ios::binary};
            std::string bytes{std::istreambuf_iterator<char>{in}, {}};
            res.set_content(std::move(bytes), "audio/wav");
        });
        server.Post("/api/utterances/keep", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            auto body = Body(req, res);
            if (!body) return;
            std::vector<std::string> questions;
            for (const auto& q : body->value("questions", json::array())) {
                if (q.is_string() && !q.get<std::string>().empty()) questions.push_back(q.get<std::string>());
            }
            auto kept = assistant.Utterances().KeepAsCase(body->value("name", ""), questions, ListeningArgs(config),
                                                          LocalAudioCasesDir(config));
            if (!kept) return SendError(res, 400, kept.error());
            SendJson(res, json{{"ok", true}, {"file", *kept}});
        });
        server.Get("/api/train", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            json prompts = json::array();
            for (const auto& p : TrainingPrompts(config)) prompts.push_back({{"expect", ExpectName(p.expect)}, {"text", p.text}});
            SendJson(res, json{{"training", assistant.Training()},
                               {"available", info.mode == "voice" && assistant.Utterances().Enabled()},
                               {"settingsFile", info.settingsFile.string()},
                               {"prompts", prompts}});
        });
        server.Post("/api/train", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            auto body = Body(req, res);
            if (!body) return;
            if (info.mode != "voice") return SendError(res, 409, "training needs the microphone: start with ./web.ps1 -Voice");
            if (!assistant.Utterances().Enabled()) return SendError(res, 409, "training needs --keep-utterances above 0");
            assistant.SetTraining(body->value("on", false));
            SendJson(res, json{{"training", assistant.Training()}});
        });
        server.Post("/api/train/tune", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            auto body = Body(req, res);
            if (!body) return;
            std::vector<TrainingClip> clips;
            json results = json::array();
            for (const auto& c : body->value("clips", json::array())) {
                const auto expect = ExpectFromName(c.value("expect", ""));
                if (!expect || !c.contains("record")) continue;
                TrainingClip clip{.expect = *expect, .text = c.value("text", ""),
                                  .record = UtteranceRecord::FromJson(c["record"])};
                // Each one becomes a test, expecting what you were asked to say.
                std::string kept;
                if (!clip.record.name.empty()) {
                    auto k = assistant.Utterances().KeepAsCase(clip.record.name, ExpectedQuestions(clip, config),
                                                               ListeningArgs(config), LocalAudioCasesDir(config));
                    kept = k ? *k : "";
                }
                results.push_back({{"right", ClipRight(clip, config)}, {"kept", kept}});
                clips.push_back(std::move(clip));
            }
            std::vector<UtteranceRecord> noise;
            for (auto& r : assistant.Utterances().Recent()) {
                if (r.voice == false) noise.push_back(std::move(r));
            }
            const Tuning t = TuneListening(clips, config, noise);
            SendJson(res, json{{"tuning", t.ToJson()}, {"results", results}, {"casesDir", LocalAudioCasesDir(config).string()}});
        });
        server.Post("/api/train/apply", [this, onThisPc](const httplib::Request& req, httplib::Response& res) {
            if (!onThisPc(req, res)) return;
            auto body = Body(req, res);
            if (!body) return;
            const json changes = body->value("changes", json::object());
            static const std::array allowed{"silero-threshold", "question-silence-ms", "wake-word"};
            for (const auto& [k, v] : changes.items()) {
                if (std::ranges::find(allowed, k) == allowed.end()) return SendError(res, 400, "training can't change " + k);
            }
            if (info.settingsFile.empty()) return SendError(res, 409, "no settings file");
            if (auto ok = ApplySettings(info.settingsFile, changes); !ok) return SendError(res, 500, ok.error());
            SendJson(res, json{{"ok", true}, {"file", info.settingsFile.string()}});
        });

        server.Get("/api/status", [this](const httplib::Request& req, httplib::Response& res) {
            auto s = Status();
            s["onThisPc"] = OnThisPc(req);  // the page shows the PC-only panels from this
            SendJson(res, s);
        });
        server.Get("/api/models", [this](const httplib::Request&, httplib::Response& res) {
            if (!info.models) return SendError(res, 404, "model switching is off");
            SendJson(res, info.models->ToJson());
        });
        server.Post("/api/models", [this](const httplib::Request& req, httplib::Response& res) {
            if (!info.models) return SendError(res, 404, "model switching is off");
            auto body = Body(req, res);
            if (!body) return;
            const auto pick = [&](const char* key, auto use) -> bool {
                if (!body->contains(key)) return true;
                if (!(*body)[key].is_string()) {
                    SendError(res, 400, std::string{key} + " must be a string");
                    return false;
                }
                if (auto ok = use((*body)[key].template get<std::string>()); !ok) {
                    SendError(res, 400, ok.error());
                    return false;
                }
                return true;
            };
            auto& m = *info.models;
            if (!pick("chat", [&](const std::string& n) { return m.UseChat(n); })) return;
            if (!pick("image", [&](const std::string& n) { return m.UseImage(n); })) return;
            if (!pick("persona", [&](const std::string& n) { return m.UsePersona(n); })) return;
            if (!pick("input", [&](const std::string& n) { return m.UseInput(n); })) return;
            SendJson(res, m.ToJson());
        });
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
            if (!config.webRoot && PageOutOfDate(AppRoot() / "web", root)) {
                spdlog::warn("web: the page in {} is older than web/src, so it may lack newer panels. "
                             "Rebuild it with ./b.ps1 (or ./web.ps1)",
                             root.string());
            }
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
    if (!d.config.remote && d.config.webHost != "127.0.0.1" && d.config.webHost != "localhost" && d.config.webHost != "::1") {
        spdlog::warn("web: listening on {}: anyone who can reach this PC can use the assistant, "
                     "including your actions.json commands",
                     d.config.webHost);
    }
    d.loopback = d.config.webHost == "127.0.0.1" || d.config.webHost == "localhost" || d.config.webHost == "::1";
    std::string bindHost = d.config.webHost;
    if (d.config.remote) {
        d.token = RemoteToken(d.config);
        if (d.loopback) bindHost = "0.0.0.0";  // every address: the phone reaches it over Wi-Fi
    }
    d.assistant.SetEventSink([&d](const Assistant::Event& e) { d.Push(e); });
    d.Routes();
    d.port = d.config.webPort == 0 ? d.server.bind_to_any_port(bindHost)
                                   : (d.server.bind_to_port(bindHost, d.config.webPort) ? d.config.webPort : -1);
    if (d.port <= 0) {
        d.assistant.SetEventSink({});
        return std::unexpected(std::format("can't listen on {}:{} (is another copy running?)", d.config.webHost,
                                           d.config.webPort));
    }
    d.speaker = std::jthread{[&d](std::stop_token st) { d.SpeakLoop(st); }};
    d.listener = std::jthread{[&d] { d.server.listen_after_bind(); }};
    spdlog::info("web page: http://{}:{}/", bindHost == "0.0.0.0" ? "127.0.0.1" : bindHost, d.port);
    if (d.config.remote) {
        for (const auto& link : d.RemoteLinks()) spdlog::info("on your phone: {}", link);
        if (d.RemoteLinks().empty()) {
            spdlog::warn("--remote is on, but no network address was found for this PC: is it on Wi-Fi or Ethernet?");
        }
    }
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
