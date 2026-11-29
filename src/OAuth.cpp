#include "OAuth.hpp"

#include "Actions.hpp"
#include "Desktop.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <format>
#include <iostream>
#include <random>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace hc {

std::optional<OAuthService> OAuthFor(const Config& config, std::string_view name) {
    OAuthService s;
    if (name == "spotify") {
        s.authUrl = "https://accounts.spotify.com/authorize";
        s.tokenUrl = "https://accounts.spotify.com/api/token";
        s.scopes = "user-read-playback-state user-modify-playback-state user-read-currently-playing "
                   "playlist-read-private playlist-read-collaborative user-library-read";
    } else if (name == "google") {
        s.authUrl = "https://accounts.google.com/o/oauth2/v2/auth";
        s.tokenUrl = "https://oauth2.googleapis.com/token";
        s.scopes = "https://www.googleapis.com/auth/calendar.readonly https://www.googleapis.com/auth/gmail.readonly";
        s.extraAuthParams = "&access_type=offline&prompt=consent";
    } else {
        return std::nullopt;
    }
    s.name = name;
    s.clientId = Setting(config, s.name + ".client-id");
    s.clientSecret = Setting(config, s.name + ".client-secret");
    s.refreshToken = Setting(config, s.name + ".refresh-token");
    return s;
}

std::string FormEncode(const std::vector<std::pair<std::string, std::string>>& fields) {
    std::string out;
    for (const auto& [k, v] : fields) {
        if (!out.empty()) out.push_back('&');
        out += UrlEncode(k) + "=" + UrlEncode(v);
    }
    return out;
}

OAuthToken::OAuthToken(OAuthService service, WebFn web, std::function<Clock::time_point()> now)
    : service_(std::move(service)), web_(std::move(web)), now_(std::move(now)) {}

bool OAuthToken::Configured() const { return !service_.clientId.empty() && !service_.refreshToken.empty(); }

std::expected<std::string, std::string> OAuthToken::Get() {
    if (!access_.empty() && now_() < expires_) return access_;
    if (!Configured()) return std::unexpected(std::format("{} isn't signed in", service_.name));
    WebRequest r;
    r.method = "POST";
    r.url = service_.tokenUrl;
    r.headers = {{"content-type", "application/x-www-form-urlencoded"}};
    r.body = FormEncode({{"grant_type", "refresh_token"},
                         {"refresh_token", service_.refreshToken},
                         {"client_id", service_.clientId},
                         {"client_secret", service_.clientSecret}});
    auto response = web_(r);
    if (!response) return std::unexpected(response.error());
    const auto j = nlohmann::json::parse(response->body, nullptr, false);
    if (response->status != 200 || j.is_discarded() || !j.contains("access_token")) {
        return std::unexpected(std::format("{} token refresh failed (HTTP {}): {}", service_.name, response->status,
                                           response->body.substr(0, 200)));
    }
    access_ = j["access_token"].get<std::string>();
    const int seconds = j.value("expires_in", 3600);
    expires_ = now_() + std::chrono::seconds{std::max(60, seconds - 60)};
    return access_;
}

namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void CloseSocket(Socket s) { ::close(s); }
#endif

std::string QueryValue(std::string_view query, std::string_view key) {
    const std::string needle = std::string{key} + "=";
    for (std::size_t pos = 0; pos < query.size();) {
        const auto amp = query.find('&', pos);
        const std::string_view part = query.substr(pos, amp == std::string_view::npos ? std::string_view::npos : amp - pos);
        if (part.starts_with(needle)) {
            std::string out;
            const std::string_view v = part.substr(needle.size());
            for (std::size_t i = 0; i < v.size(); ++i) {
                if (v[i] == '+') out.push_back(' ');
                else if (v[i] == '%' && i + 2 < v.size()) {
                    out.push_back(static_cast<char>(std::stoi(std::string{v.substr(i + 1, 2)}, nullptr, 16)));
                    i += 2;
                } else out.push_back(v[i]);
            }
            return out;
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    return {};
}

/// Waits for one GET on 127.0.0.1:8888 and returns its query string.
std::expected<std::string, std::string> AwaitRedirect(std::chrono::seconds timeout) {
#if defined(_WIN32)
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return std::unexpected("WSAStartup failed");
    struct Cleanup {
        ~Cleanup() { WSACleanup(); }
    } cleanup;
#endif
    const Socket server = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == kNoSocket) return std::unexpected("cannot create a socket");
    int yes = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8888);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(server, 4) != 0) {
        CloseSocket(server);
        return std::unexpected("port 8888 on 127.0.0.1 is busy");
    }
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < until) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(server, &fds);
        timeval tv{1, 0};
        if (::select(static_cast<int>(server) + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
        const Socket client = ::accept(server, nullptr, nullptr);
        if (client == kNoSocket) continue;
        std::string request;
        char buf[4096];
        while (request.find("\r\n") == std::string::npos && request.size() < 16384) {
            const auto n = ::recv(client, buf, sizeof buf, 0);
            if (n <= 0) break;
            request.append(buf, static_cast<std::size_t>(n));
        }
        const auto line = request.substr(0, request.find("\r\n"));  // GET /callback?code=... HTTP/1.1
        const auto q = line.find('?');
        const auto sp = line.rfind(' ');
        const bool ours = line.starts_with("GET /callback");
        const std::string body = ours ? "<html><body style='font-family:sans-serif'><h2>Signed in.</h2>"
                                        "<p>You can close this tab and go back to hey-computer.</p></body></html>"
                                      : "Not found";
        const std::string reply = std::format("HTTP/1.1 {}\r\nContent-Type: text/html\r\nContent-Length: {}\r\n"
                                              "Connection: close\r\n\r\n{}",
                                              ours ? "200 OK" : "404 Not Found", body.size(), body);
        ::send(client, reply.data(), static_cast<int>(reply.size()), 0);
        CloseSocket(client);
        if (!ours) continue;  // a favicon request, say
        CloseSocket(server);
        if (q == std::string::npos || sp == std::string::npos || sp < q) return std::string{};
        return line.substr(q + 1, sp - q - 1);
    }
    CloseSocket(server);
    return std::unexpected("timed out waiting for the browser");
}

}  // namespace

int RunLogin(const Config& config, Desktop& desktop) {
    auto service = OAuthFor(config, config.login);
    if (!service) {
        std::cerr << "unknown service '" << config.login << "'\n";
        return 2;
    }
    if (service->clientId.empty() || service->clientSecret.empty()) {
        std::cerr << std::format(
            "Set \"{0}\": {{\"client-id\": \"...\", \"client-secret\": \"...\"}} in hey-computer.json first, from the "
            "app you registered with {0} (redirect URI {1}). The README has the steps.\n",
            service->name, kOAuthRedirect);
        return 2;
    }
    std::random_device rd;
    const std::string state = std::format("{:08x}{:08x}", rd(), rd());
    const std::string url = std::format("{}?response_type=code&client_id={}&redirect_uri={}&scope={}&state={}{}",
                                        service->authUrl, UrlEncode(service->clientId), UrlEncode(kOAuthRedirect),
                                        UrlEncode(service->scopes), state, service->extraAuthParams);
    std::cout << "Opening your browser to sign in to " << service->name << ". If it doesn't open, go to:\n"
              << url << "\n" << std::flush;
    if (auto ok = desktop.OpenUri(url); !ok) spdlog::warn("couldn't open the browser: {}", ok.error());

    auto query = AwaitRedirect(std::chrono::minutes{5});
    if (!query) {
        std::cerr << "Sign-in failed: " << query.error() << '\n';
        return 1;
    }
    if (QueryValue(*query, "state") != state) {
        std::cerr << "Sign-in failed: the reply didn't match this request (" << QueryValue(*query, "error") << ").\n";
        return 1;
    }
    const std::string code = QueryValue(*query, "code");
    if (code.empty()) {
        std::cerr << "Sign-in was declined: " << QueryValue(*query, "error") << '\n';
        return 1;
    }
    WebRequest r;
    r.method = "POST";
    r.url = service->tokenUrl;
    r.headers = {{"content-type", "application/x-www-form-urlencoded"}};
    r.body = FormEncode({{"grant_type", "authorization_code"},
                         {"code", code},
                         {"redirect_uri", std::string{kOAuthRedirect}},
                         {"client_id", service->clientId},
                         {"client_secret", service->clientSecret}});
    auto response = DefaultWeb()(r);
    if (!response) {
        std::cerr << "Token exchange failed: " << response.error() << '\n';
        return 1;
    }
    const auto j = nlohmann::json::parse(response->body, nullptr, false);
    if (response->status != 200 || j.is_discarded() || !j.contains("refresh_token")) {
        std::cerr << std::format("Token exchange failed (HTTP {}): {}\n", response->status, response->body);
        return 1;
    }
    std::cout << std::format("\nSigned in. Add this inside \"{}\" in hey-computer.json:\n\n  \"refresh-token\": \"{}\"\n\n"
                             "Keep it private: it lets hey-computer act as you on {}.\n",
                             service->name, j["refresh_token"].get<std::string>(), service->name);
    return 0;
}

}  // namespace hc
