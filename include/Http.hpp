#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace hc {

struct Header {
    std::string name;
    std::string value;
};

struct HttpResponse {
    int status = 0;
    std::string body;
};

/// Receives body bytes as they arrive; return false to abort the transfer.
using BodySink = std::function<bool(std::span<const char>)>;
/// (bytes received, total bytes or 0 if unknown)
using ProgressFn = std::function<void(std::uint64_t, std::uint64_t)>;

/// Blocking request with any method (GET, POST, PUT, DELETE, ...) and
/// optional body. Transport errors are returned as unexpected; HTTP error
/// statuses are a successful HttpResponse with status >= 400.
std::expected<HttpResponse, std::string> HttpRequest(std::string_view method, std::string_view url,
                                                     std::span<const Header> headers, std::string_view body,
                                                     std::chrono::seconds timeout);

/// Blocking HTTPS POST. Transport errors are returned as unexpected; HTTP
/// error statuses are a successful HttpResponse with status >= 400.
std::expected<HttpResponse, std::string> HttpPost(std::string_view url,
                                                  std::span<const Header> headers,
                                                  std::string_view body,
                                                  std::chrono::seconds timeout);

/// POST whose answer arrives a piece at a time (server-sent events, NDJSON):
/// a 200 body goes to sink as it arrives and is not kept. Any other status's
/// body is collected into the returned response instead. The sink returning
/// false ends the transfer early; that is not an error.
std::expected<HttpResponse, std::string> HttpPostStream(std::string_view url, std::span<const Header> headers,
                                                        std::string_view body, const BodySink& sink,
                                                        std::chrono::seconds timeout);

/// Streams a GET (following redirects) into sink. Returns the final HTTP
/// status. A zero timeout means no overall limit (large model downloads).
std::expected<int, std::string> HttpGet(std::string_view url, const BodySink& sink,
                                        const ProgressFn& progress,
                                        std::chrono::seconds timeout = std::chrono::seconds{0});

/// Small GET for APIs: the whole body as text. Statuses other than 200 and
/// bodies over maxBytes are errors.
std::expected<std::string, std::string> HttpGetText(std::string_view url, std::chrono::seconds timeout,
                                                    std::size_t maxBytes = std::size_t{1} << 20);

/// Downloads url to dest atomically (via dest + ".part"), creating parent dirs.
std::expected<void, std::string> HttpDownload(std::string_view url,
                                              const std::filesystem::path& dest,
                                              const ProgressFn& progress = {});

}  // namespace hc
