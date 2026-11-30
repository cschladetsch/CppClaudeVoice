#include "Config.hpp"
#include "ImageGen.hpp"
#include "TestUtil.hpp"
#include "skills/ImageSkill.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <fstream>

namespace {

using hc::ParseImageRequest;

hc::ClockSource FixedClock() {
    return hc::ClockSource{
        .now = [] { return std::chrono::system_clock::time_point{}; },
        .local =
            [](std::chrono::system_clock::time_point) {
                std::tm t{};
                t.tm_year = 126;
                t.tm_mon = 10;
                t.tm_mday = 28;
                t.tm_hour = 18;
                t.tm_min = 15;
                t.tm_sec = 2;
                return t;
            },
    };
}

TEST(ImageRequest, RecognisesPictureRequests) {
    EXPECT_EQ(ParseImageRequest("draw a cat on a skateboard"), "a cat on a skateboard");
    EXPECT_EQ(ParseImageRequest("draw me a picture of a lighthouse at night"), "a lighthouse at night");
    EXPECT_EQ(ParseImageRequest("make me an image of a red fox in the snow"), "a red fox in the snow");
    EXPECT_EQ(ParseImageRequest("generate a picture of mount fuji"), "mount fuji");
    EXPECT_EQ(ParseImageRequest("create an illustration of a dragon"), "a dragon");
    EXPECT_EQ(ParseImageRequest("show me a picture of a sunset over the sea"), "a sunset over the sea");
    EXPECT_EQ(ParseImageRequest("paint a bowl of fruit"), "a bowl of fruit");
    EXPECT_EQ(ParseImageRequest("give me a quick sketch of a robot"), "a robot");
    EXPECT_EQ(ParseImageRequest("a picture of a castle"), "a castle");
    EXPECT_EQ(ParseImageRequest("make pictures of dogs"), "dogs");
}

TEST(ImageRequest, WantsASubject) {
    EXPECT_EQ(ParseImageRequest("draw"), "");
    EXPECT_EQ(ParseImageRequest("draw me a picture"), "");
    EXPECT_EQ(ParseImageRequest("make an image"), "");
}

TEST(ImageRequest, LeavesOtherRequestsAlone) {
    EXPECT_EQ(ParseImageRequest("what is the weather"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("make a list of fruit"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("show me the weather"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("draw a bath"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("draw the curtains"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("how do i draw a cat"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("drawing tips"), std::nullopt);
    EXPECT_EQ(ParseImageRequest("open pictures"), std::nullopt);
}

TEST(ImageRequest, FileNames) {
    std::tm t = FixedClock().local({});
    EXPECT_EQ(hc::ImageFileName("a cat on a skateboard!", t), "2026-11-28_181502-a-cat-on-a-skateboard.png");
    EXPECT_EQ(hc::ImageFileName("...", t), "2026-11-28_181502-picture.png");
    EXPECT_LE(hc::ImageFileName(std::string(200, 'x'), t).size(), 90u);
}

TEST(ImageSkill, GeneratesInTheBackgroundThenAnnounces) {
    hc::test::TempDir dir;
    std::vector<std::filesystem::path> opened;
    hc::ImageJob seen;
    hc::ImageSkill skill{[&](const hc::ImageJob& job, const hc::NotifyFn& notify) -> std::expected<void, std::string> {
                             seen = job;
                             notify("Downloading the image model first.");
                             std::ofstream{job.output, std::ios::binary} << "png";
                             return {};
                         },
                         dir.path() / "pics", FixedClock(),
                         [&](const std::filesystem::path& p) { opened.push_back(p); }};

    EXPECT_EQ(skill.Handle("what time is it"), std::nullopt);
    EXPECT_EQ(skill.Handle("Please draw me a picture of my dog."),
              "Okay, drawing your dog. I'll tell you when it's ready.");
    skill.Wait();
    EXPECT_EQ(seen.prompt, "my dog");
    EXPECT_EQ(seen.output, dir.path() / "pics" / "2026-11-28_181502-my-dog.png");
    EXPECT_TRUE(std::filesystem::exists(seen.output));
    EXPECT_EQ(opened, std::vector<std::filesystem::path>{seen.output});
    EXPECT_EQ(skill.Poll(),
              (std::vector<std::string>{"Downloading the image model first.", "Here's your picture of your dog."}));
    EXPECT_TRUE(skill.Poll().empty());

    // A second picture works once the first is done.
    EXPECT_EQ(skill.Handle("draw a tree"), "Okay, drawing a tree. I'll tell you when it's ready.");
    skill.Wait();
    EXPECT_EQ(skill.Poll(),
              (std::vector<std::string>{"Downloading the image model first.", "Here's your picture of a tree."}));
}

TEST(ImageSkill, OnePictureAtATime) {
    hc::test::TempDir dir;
    std::atomic<bool> release{false};
    hc::ImageSkill skill{[&](const hc::ImageJob&, const hc::NotifyFn&) -> std::expected<void, std::string> {
                             while (!release) std::this_thread::yield();
                             return {};
                         },
                         dir.path(), FixedClock(), {}};
    ASSERT_TRUE(skill.Handle("draw a boat").has_value());
    EXPECT_EQ(skill.Handle("draw a car"), "I'm still working on your picture of a boat.");
    release = true;
    skill.Wait();
    EXPECT_EQ(skill.Poll(), std::vector<std::string>{"Here's your picture of a boat."});
}

TEST(ImageSkill, ReportsFailure) {
    hc::test::TempDir dir;
    bool opened = false;
    hc::ImageSkill skill{[](const hc::ImageJob&, const hc::NotifyFn&) -> std::expected<void, std::string> {
                             return std::unexpected("sd exited with code 1");
                         },
                         dir.path(), FixedClock(), [&](const std::filesystem::path&) { opened = true; }};
    ASSERT_TRUE(skill.Handle("draw a boat").has_value());
    skill.Wait();
    EXPECT_FALSE(opened);
    ASSERT_EQ(skill.Poll().size(), 1u);
}

TEST(ImageSkill, AsksWhatToDraw) {
    hc::test::TempDir dir;
    bool called = false;
    hc::ImageSkill skill{[&](const hc::ImageJob&, const hc::NotifyFn&) -> std::expected<void, std::string> {
                             called = true;
                             return {};
                         },
                         dir.path(), FixedClock(), {}};
    auto reply = skill.Handle("draw me a picture");
    ASSERT_TRUE(reply.has_value());
    EXPECT_NE(reply->find("What should I draw"), std::string::npos);
    skill.Wait();
    EXPECT_FALSE(called);
}

TEST(SdCpp, PicksTheRightReleaseAsset) {
    const std::array<std::string, 9> assets{
        "cudart-sd-bin-win-cu12-x64.zip",
        "sd-master-abc1234-bin-win-avx-x64.zip",
        "sd-master-abc1234-bin-win-avx2-x64.zip",
        "sd-master-abc1234-bin-win-avx512-x64.zip",
        "sd-master-abc1234-bin-win-cuda12-x64.zip",
        "sd-master-abc1234-bin-win-vulkan-x64.zip",
        "sd-master-abc1234-bin-Linux-Ubuntu-24.04-x86_64.zip",
        "sd-master-abc1234-bin-Linux-Ubuntu-24.04-x86_64-vulkan.zip",
        "sd-master-abc1234-bin-Darwin-macOS-15.6-arm64.zip",
    };
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", ""), "sd-master-abc1234-bin-win-avx2-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "vulkan"), "sd-master-abc1234-bin-win-vulkan-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "cuda12"), "sd-master-abc1234-bin-win-cuda12-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "avx"), "sd-master-abc1234-bin-win-avx-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "linux", ""), "sd-master-abc1234-bin-Linux-Ubuntu-24.04-x86_64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "linux", "vulkan"), "sd-master-abc1234-bin-Linux-Ubuntu-24.04-x86_64-vulkan.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "macos", ""), "sd-master-abc1234-bin-Darwin-macOS-15.6-arm64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "linux-arm64", ""), std::nullopt);
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "rocm"), std::nullopt);
}

// Current releases (master-995 onwards) ship one CPU build for Windows.
TEST(PickSdAsset, CurrentWindowsReleaseNames) {
    const std::vector<std::string> assets{
        "cudart-sd-bin-win-cu12-x64.zip",
        "sd-master-fd21ecf-bin-Darwin-macOS-26.6.2-arm64.zip",
        "sd-master-fd21ecf-bin-Linux-Ubuntu-24.04-x86_64-rocm-10.1.0.zip",
        "sd-master-fd21ecf-bin-Linux-Ubuntu-24.04-x86_64-vulkan.zip",
        "sd-master-fd21ecf-bin-Linux-Ubuntu-24.04-x86_64.zip",
        "sd-master-fd21ecf-bin-win-cpu-x64.zip",
        "sd-master-fd21ecf-bin-win-cuda12-x64.zip",
        "sd-master-fd21ecf-bin-win-rocm-10.1.0-x64.zip",
        "sd-master-fd21ecf-bin-win-vulkan-x64.zip",
    };
    const std::string cpu = "sd-master-fd21ecf-bin-win-cpu-x64.zip";
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", ""), cpu);
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "cpu"), cpu);
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "avx2"), cpu);
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "AVX512"), cpu);
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "vulkan"), "sd-master-fd21ecf-bin-win-vulkan-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "cuda12"), "sd-master-fd21ecf-bin-win-cuda12-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "rocm"), "sd-master-fd21ecf-bin-win-rocm-10.1.0-x64.zip");
    EXPECT_EQ(hc::PickSdAsset(assets, "windows", "sycl"), std::nullopt);
    EXPECT_EQ(hc::PickSdAsset(assets, "linux", ""), "sd-master-fd21ecf-bin-Linux-Ubuntu-24.04-x86_64.zip");
}

TEST(SdExitText, ExplainsWindowsCrashCodes) {
    EXPECT_NE(hc::SdExitText(-1073740791).find("0xC0000409"), std::string::npos);  // what Vulkan did
    EXPECT_NE(hc::SdExitText(-1073741515).find("DLL"), std::string::npos);
    EXPECT_EQ(hc::SdExitText(1), "sd exited with code 1");
}

TEST(SdCpp, BuildOrder) {
    EXPECT_EQ(hc::SdBuildsToTry("windows", "auto"), (std::vector<std::string>{"vulkan", "cpu"}));
    EXPECT_EQ(hc::SdBuildsToTry("windows", "cuda12"), std::vector<std::string>{"cuda12"});
    EXPECT_EQ(hc::SdBuildsToTry("linux", "auto"), std::vector<std::string>{""});
}

TEST(SdCpp, CommandLine) {
    const hc::ImageJob job{.prompt = "a \"quoted\" cat", .output = "out.png"};
    const auto argv = hc::SdCommand("sd-cli", "m.gguf", job, 1, 512);
    const std::vector<std::string> want{"sd-cli", "-m", "m.gguf", "-p", "a \"quoted\" cat", "-o", "out.png",
                                        "--steps", "1", "--cfg-scale", "1.0", "-W", "512", "-H", "512", "-s", "-1"};
    EXPECT_EQ(argv, want);
    EXPECT_EQ(hc::SdCommand("sd", "m", job, 25, 768)[10], "7.0");
}

TEST(A1111, RequestAndResponse) {
    const auto body = hc::A1111Request({.prompt = "a cat", .output = "x.png"}, 512);
    EXPECT_NE(body.find("\"prompt\":\"a cat\""), std::string::npos);
    EXPECT_NE(body.find("\"width\":512"), std::string::npos);

    EXPECT_EQ(hc::A1111Image(R"({"images":["iVBORw0KGgo="]})"), std::string("\x89PNG\r\n\x1a\n", 8));
    EXPECT_EQ(hc::A1111Image(R"({"images":["data:image/png;base64,aGk="]})"), "hi");
    EXPECT_FALSE(hc::A1111Image(R"({"images":[]})").has_value());
    EXPECT_FALSE(hc::A1111Image("not json").has_value());
}

TEST(Base64, Decodes) {
    EXPECT_EQ(hc::Base64Decode("aGVsbG8gd29ybGQ="), "hello world");
    EXPECT_EQ(hc::Base64Decode("YQ=="), "a");
    EXPECT_EQ(hc::Base64Decode(""), "");
    EXPECT_FALSE(hc::Base64Decode("a$b").has_value());
}

TEST(ImageConfig, Options) {
    const std::array<std::string_view, 12> args{"--image-backend", "sdcpp", "--image-steps", "4", "--image-size", "768",
                                                "--image-dir", "pics", "--no-open-image", "--image-url",
                                                "http://box:7860/", "--image-build=cuda12"};
    auto c = hc::ParseCommandLine(args);
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->imageBackend, "sdcpp");
    EXPECT_EQ(c->imageSteps, 4);
    EXPECT_EQ(c->imageSize, 768);
    EXPECT_EQ(c->imageDir, std::filesystem::path{"pics"});
    EXPECT_FALSE(c->openImages);
    EXPECT_EQ(c->imageUrl, "http://box:7860");
    EXPECT_EQ(c->imageBuild, "cuda12");

    const std::array<std::string_view, 2> bad{"--image-size", "500"};
    EXPECT_FALSE(hc::ParseCommandLine(bad).has_value());
    const std::array<std::string_view, 2> badBackend{"--image-backend", "dalle"};
    EXPECT_FALSE(hc::ParseCommandLine(badBackend).has_value());

    auto fileArgs = hc::ConfigFileArgs(R"({"open-image": false, "image-steps": 2})");
    ASSERT_TRUE(fileArgs);
    EXPECT_EQ(*fileArgs, (std::vector<std::string>{"--image-steps", "2", "--no-open-image"}));
}

}  // namespace
