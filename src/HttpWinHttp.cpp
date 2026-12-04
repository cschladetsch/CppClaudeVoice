// WinHTTP transport (Windows). Uses the OS certificate store and proxy
// configuration, so no OpenSSL or libcurl is needed.
#include "Http.hpp"

#include <windows.h>
#include <winhttp.h>

#include <format>
#include <memory>
#include <vector>

namespace hc {
namespace {

struct InternetCloser {
    void operator()(HINTERNET h) const noexcept {
        if (h) WinHttpCloseHandle(h);
    }
};
using Handle = std::unique_ptr<void, InternetCloser>;

std::wstring Widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string Fail(std::string_view what) {
    return std::format("{} failed (WinHTTP error {})", what, GetLastError());
}

struct Request {
    Handle session;
    Handle connect;
    Handle request;
};

std::expected<Request, std::string> Open(std::string_view url, const wchar_t* verb,
                                         std::chrono::seconds timeout) {
    const std::wstring wurl = Widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return std::unexpected(Fail("WinHttpCrackUrl"));

    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);

    Request r;
#if defined(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY)
    r.session.reset(WinHttpOpen(L"hey-computer/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
#endif
    if (!r.session) {
        r.session.reset(WinHttpOpen(L"hey-computer/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!r.session) return std::unexpected(Fail("WinHttpOpen"));

    const int ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(timeout).count());
    WinHttpSetTimeouts(r.session.get(), ms, ms, ms, ms);

    r.connect.reset(WinHttpConnect(r.session.get(), host.c_str(), uc.nPort, 0));
    if (!r.connect) return std::unexpected(Fail("WinHttpConnect"));

    const DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    r.request.reset(WinHttpOpenRequest(r.connect.get(), verb, path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!r.request) return std::unexpected(Fail("WinHttpOpenRequest"));
    return r;
}

std::expected<int, std::string> SendAndReceive(HINTERNET req, const std::wstring& headers,
                                               std::string_view body) {
    const DWORD len = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            headers.empty() ? 0 : static_cast<DWORD>(-1),
                            body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()), len, len,
                            0)) {
        return std::unexpected(Fail("WinHttpSendRequest"));
    }
    if (!WinHttpReceiveResponse(req, nullptr)) return std::unexpected(Fail("WinHttpReceiveResponse"));

    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return std::unexpected(Fail("WinHttpQueryHeaders"));
    }
    return static_cast<int>(status);
}

std::expected<void, std::string> ReadBody(HINTERNET req, const BodySink& sink, const ProgressFn& progress) {
    std::uint64_t total = 0;
    {
        DWORD length = 0;
        DWORD size = sizeof(length);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &length, &size, WINHTTP_NO_HEADER_INDEX)) {
            total = length;
        }
    }
    std::uint64_t received = 0;
    std::vector<char> buffer;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(req, &available)) return std::unexpected(Fail("WinHttpQueryDataAvailable"));
        if (available == 0) break;
        buffer.resize(available);
        DWORD read = 0;
        if (!WinHttpReadData(req, buffer.data(), available, &read)) return std::unexpected(Fail("WinHttpReadData"));
        if (read == 0) break;
        if (!sink(std::span<const char>{buffer.data(), read})) return std::unexpected("download aborted by sink");
        received += read;
        if (progress) progress(received, total);
    }
    return {};
}

}  // namespace

std::expected<HttpResponse, std::string> HttpPost(std::string_view url,
                                                  std::span<const Header> headers,
                                                  std::string_view body,
                                                  std::chrono::seconds timeout) {
    return HttpRequest("POST", url, headers, body, timeout);
}

std::expected<HttpResponse, std::string> HttpRequest(std::string_view method, std::string_view url,
                                                     std::span<const Header> headers, std::string_view body,
                                                     std::chrono::seconds timeout) {
    const std::wstring verb = Widen(method);
    auto r = Open(url, verb.c_str(), timeout);
    if (!r) return std::unexpected(r.error());

    std::string joined;
    for (const auto& h : headers) joined += std::format("{}: {}\r\n", h.name, h.value);

    auto status = SendAndReceive(r->request.get(), Widen(joined), body);
    if (!status) return std::unexpected(status.error());

    HttpResponse response{.status = *status, .body = {}};
    auto read = ReadBody(
        r->request.get(),
        [&response](std::span<const char> chunk) {
            response.body.append(chunk.data(), chunk.size());
            return true;
        },
        {});
    if (!read) return std::unexpected(read.error());
    return response;
}

std::expected<HttpResponse, std::string> HttpPostStream(std::string_view url, std::span<const Header> headers,
                                                        std::string_view body, const BodySink& sink,
                                                        std::chrono::seconds timeout) {
    auto r = Open(url, L"POST", timeout);
    if (!r) return std::unexpected(r.error());
    std::string joined;
    for (const auto& h : headers) joined += std::format("{}: {}\r\n", h.name, h.value);
    auto status = SendAndReceive(r->request.get(), Widen(joined), body);
    if (!status) return std::unexpected(status.error());

    HttpResponse response{.status = *status, .body = {}};
    bool stopped = false;
    auto read = ReadBody(
        r->request.get(),
        [&](std::span<const char> chunk) {
            if (response.status != 200) {
                response.body.append(chunk.data(), chunk.size());
                return true;
            }
            if (sink(chunk)) return true;
            stopped = true;
            return false;
        },
        {});
    if (!read && !stopped) return std::unexpected(read.error());
    return response;
}

std::expected<int, std::string> HttpGet(std::string_view url, const BodySink& sink,
                                        const ProgressFn& progress, std::chrono::seconds timeout) {
    // WinHTTP timeouts are per operation, so 60 s is safe for big downloads too.
    auto r = Open(url, L"GET", timeout.count() > 0 ? timeout : std::chrono::seconds{60});
    if (!r) return std::unexpected(r.error());

    auto status = SendAndReceive(r->request.get(), {}, {});
    if (!status) return std::unexpected(status.error());
    if (*status != 200) return *status;

    if (auto read = ReadBody(r->request.get(), sink, progress); !read) return std::unexpected(read.error());
    return *status;
}

}  // namespace hc
