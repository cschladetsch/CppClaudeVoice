#pragma once

#include "Config.hpp"
#include "Skill.hpp"

#include <chrono>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hc {

class Desktop;

/// An OAuth 2 service the skills sign in to with a refresh token: Spotify
/// (music) and Google (calendar and Gmail). The client id and secret come
/// from an app you register with the service; the refresh token from a
/// one-time `hey-computer --login <service>`.
struct OAuthService {
    std::string name;  // "spotify", "google": also the settings prefix
    std::string authUrl;
    std::string tokenUrl;
    std::string scopes;
    std::string extraAuthParams;  // "&access_type=offline&prompt=consent"
    std::string clientId;
    std::string clientSecret;
    std::string refreshToken;
};

/// The service with its <name>.client-id / .client-secret / .refresh-token settings.
std::optional<OAuthService> OAuthFor(const Config& config, std::string_view name);

/// Where --login listens for the browser to come back (register this as the
/// app's redirect URI).
inline constexpr std::string_view kOAuthRedirect = "http://127.0.0.1:8888/callback";

/// application/x-www-form-urlencoded body.
std::string FormEncode(const std::vector<std::pair<std::string, std::string>>& fields);

/// Access tokens from the refresh token, kept until shortly before they expire.
class OAuthToken {
public:
    using Clock = std::chrono::steady_clock;
    OAuthToken(OAuthService service, WebFn web, std::function<Clock::time_point()> now = Clock::now);

    /// Has a client id and a refresh token.
    [[nodiscard]] bool Configured() const;
    [[nodiscard]] const OAuthService& Service() const { return service_; }
    std::expected<std::string, std::string> Get();
    /// Forget the cached token (after a 401).
    void Invalidate() { access_.clear(); }

private:
    OAuthService service_;
    WebFn web_;
    std::function<Clock::time_point()> now_;
    std::string access_;
    Clock::time_point expires_{};
};

/// --login <service>: opens the service's sign-in page, waits for it to come
/// back to kOAuthRedirect, and prints the refresh token to put in
/// hey-computer.json. Returns the exit code.
int RunLogin(const Config& config, Desktop& desktop);

}  // namespace hc
