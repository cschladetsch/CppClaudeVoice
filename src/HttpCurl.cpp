// libcurl transport (Linux, macOS, other POSIX).
#include "Http.hpp"

#include <curl/curl.h>

#include <format>
#include <memory>

namespace hc {
namespace {

void EnsureCurlInit() {
    struct Global {
        Global() { curl_global_init(CURL_GLOBAL_DEFAULT); }
        ~Global() { curl_global_cleanup(); }
    };
    static Global global;
}

using Easy = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
using Slist = std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)>;

Easy MakeEasy() {
    EnsureCurlInit();
    return Easy{curl_easy_init(), &curl_easy_cleanup};
}

std::size_t AppendToString(char* data, std::size_t size, std::size_t n, void* user) {
    static_cast<std::string*>(user)->append(data, size * n);
    return size * n;
}

std::size_t ForwardToSink(char* data, std::size_t size, std::size_t n, void* user) {
    const auto& sink = *static_cast<const BodySink*>(user);
    return sink(std::span<const char>{data, size * n}) ? size * n : 0;
}

int ForwardProgress(void* user, curl_off_t dlTotal, curl_off_t dlNow, curl_off_t, curl_off_t) {
    const auto& progress = *static_cast<const ProgressFn*>(user);
    if (progress) progress(static_cast<std::uint64_t>(dlNow), static_cast<std::uint64_t>(dlTotal));
    return 0;
}

std::string CurlError(CURLcode code, const char* detail) {
    return std::format("{}{}{}", curl_easy_strerror(code), *detail ? ": " : "", detail);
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
    Easy curl = MakeEasy();
    if (!curl) return std::unexpected("curl_easy_init failed");

    Slist list{nullptr, &curl_slist_free_all};
    for (const auto& h : headers) {
        list.reset(curl_slist_append(list.release(), std::format("{}: {}", h.name, h.value).c_str()));
    }

    const std::string urlZ{url};
    HttpResponse response;
    char errbuf[CURL_ERROR_SIZE]{};
    curl_easy_setopt(curl.get(), CURLOPT_URL, urlZ.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, list.get());
    const std::string methodZ{method};
    if (method == "GET") {
        curl_easy_setopt(curl.get(), CURLOPT_HTTPGET, 1L);
        curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    } else {
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.data());
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
        if (method != "POST") curl_easy_setopt(curl.get(), CURLOPT_CUSTOMREQUEST, methodZ.c_str());
    }
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "hey-computer/0.1");
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, &AppendToString);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, static_cast<long>(timeout.count()));
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);

    if (CURLcode rc = curl_easy_perform(curl.get()); rc != CURLE_OK) {
        return std::unexpected(CurlError(rc, errbuf));
    }
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    response.status = static_cast<int>(status);
    return response;
}

namespace {

struct StreamTarget {
    CURL* curl;
    const BodySink* sink;
    HttpResponse* response;
    bool stopped = false;
};

std::size_t StreamOrCollect(char* data, std::size_t size, std::size_t n, void* user) {
    auto& t = *static_cast<StreamTarget*>(user);
    long status = 0;
    curl_easy_getinfo(t.curl, CURLINFO_RESPONSE_CODE, &status);
    if (status != 200) {
        t.response->body.append(data, size * n);
        return size * n;
    }
    if ((*t.sink)(std::span<const char>{data, size * n})) return size * n;
    t.stopped = true;
    return 0;  // curl ends the transfer with CURLE_WRITE_ERROR
}

}  // namespace

std::expected<HttpResponse, std::string> HttpPostStream(std::string_view url, std::span<const Header> headers,
                                                        std::string_view body, const BodySink& sink,
                                                        std::chrono::seconds timeout) {
    Easy curl = MakeEasy();
    if (!curl) return std::unexpected("curl_easy_init failed");
    Slist list{nullptr, &curl_slist_free_all};
    for (const auto& h : headers) {
        list.reset(curl_slist_append(list.release(), std::format("{}: {}", h.name, h.value).c_str()));
    }
    const std::string urlZ{url};
    HttpResponse response;
    StreamTarget target{.curl = curl.get(), .sink = &sink, .response = &response};
    char errbuf[CURL_ERROR_SIZE]{};
    curl_easy_setopt(curl.get(), CURLOPT_URL, urlZ.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, list.get());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.data());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "hey-computer/0.1");
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, &StreamOrCollect);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &target);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, static_cast<long>(timeout.count()));
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    if (CURLcode rc = curl_easy_perform(curl.get()); rc != CURLE_OK && !(rc == CURLE_WRITE_ERROR && target.stopped)) {
        return std::unexpected(CurlError(rc, errbuf));
    }
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    response.status = static_cast<int>(status);
    return response;
}

std::expected<int, std::string> HttpGet(std::string_view url, const BodySink& sink,
                                        const ProgressFn& progress, std::chrono::seconds timeout) {
    Easy curl = MakeEasy();
    if (!curl) return std::unexpected("curl_easy_init failed");

    const std::string urlZ{url};
    char errbuf[CURL_ERROR_SIZE]{};
    curl_easy_setopt(curl.get(), CURLOPT_URL, urlZ.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, &ForwardToSink);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, &ForwardProgress);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &progress);
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "hey-computer/0.1");
    if (timeout.count() > 0) {
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, static_cast<long>(timeout.count()));
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, static_cast<long>(timeout.count()));
    }

    if (CURLcode rc = curl_easy_perform(curl.get()); rc != CURLE_OK) {
        return std::unexpected(CurlError(rc, errbuf));
    }
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    return static_cast<int>(status);
}

}  // namespace hc
