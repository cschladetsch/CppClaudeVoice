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

/// Blocking HTTPS POST. Transport errors are returned as unexpected; HTTP
/// error statuses are a successful HttpResponse with status >= 400.
std::expected<HttpResponse, std::string> HttpPost(std::string_view url,
                                                  std::span<const Header> headers,
                                                  std::string_view body,
                                                  std::chrono::seconds timeout);

/// Streams a GET (following redirects) into sink. Returns the final HTTP status.
std::expected<int, std::string> HttpGet(std::string_view url, const BodySink& sink,
                                        const ProgressFn& progress);

/// Downloads url to dest atomically (via dest + ".part"), creating parent dirs.
std::expected<void, std::string> HttpDownload(std::string_view url,
                                              const std::filesystem::path& dest,
                                              const ProgressFn& progress = {});

}  // namespace hc
