#include "Http.hpp"

#include <format>
#include <fstream>
#include <system_error>

namespace hc {

std::expected<void, std::string> HttpDownload(std::string_view url,
                                              const std::filesystem::path& dest,
                                              const ProgressFn& progress) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    if (ec) return std::unexpected(std::format("cannot create {}: {}", dest.parent_path().string(), ec.message()));

    fs::path part = dest;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected(std::format("cannot write {}", part.string()));

        auto status = HttpGet(
            url,
            [&out](std::span<const char> chunk) {
                out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                return static_cast<bool>(out);
            },
            progress);
        if (!status) {
            out.close();
            fs::remove(part, ec);
            return std::unexpected(status.error());
        }
        if (*status != 200) {
            out.close();
            fs::remove(part, ec);
            return std::unexpected(std::format("GET {} returned HTTP {}", url, *status));
        }
        if (!out.flush()) return std::unexpected(std::format("write to {} failed", part.string()));
    }
    fs::rename(part, dest, ec);
    if (ec) return std::unexpected(std::format("cannot rename {}: {}", part.string(), ec.message()));
    return {};
}

}  // namespace hc
