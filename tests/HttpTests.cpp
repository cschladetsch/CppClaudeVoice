#include "Http.hpp"

#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <array>

// Offline tests only: port 1 on loopback refuses connections immediately.
constexpr std::string_view kDeadUrl = "http://127.0.0.1:1/x";

TEST(Http, PostReportsTransportFailure) {
    const std::array<hc::Header, 1> headers{{{"content-type", "application/json"}}};
    auto r = hc::HttpPost(kDeadUrl, headers, "{}", std::chrono::seconds{5});
    EXPECT_FALSE(r);
}

TEST(Http, DownloadFailureLeavesNoFiles) {
    hc::test::TempDir dir;
    const auto dest = dir.path() / "sub" / "file.bin";
    auto r = hc::HttpDownload(kDeadUrl, dest);
    EXPECT_FALSE(r);
    EXPECT_FALSE(std::filesystem::exists(dest));
    auto part = dest;
    part += ".part";
    EXPECT_FALSE(std::filesystem::exists(part));
}
