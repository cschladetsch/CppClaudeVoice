#include "Config.hpp"
#include "Plugins.hpp"
#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <fstream>

// HC_TEST_PLUGIN is the sample dice plugin the build puts in bin/plugins.
TEST(Plugins, LoadsSampleThroughCAbi) {
    hc::Config config;
    auto p = hc::LoadPlugin(HC_TEST_PLUGIN, config);
    ASSERT_TRUE(p) << p.error();
    EXPECT_EQ(p->name, "dice");
    EXPECT_EQ(p->priority, 70);
    EXPECT_FALSE(p->description.empty());
    auto roll = p->skill->Handle("Roll a die, please.");
    ASSERT_TRUE(roll);
    EXPECT_TRUE(roll->starts_with("You rolled a ")) << *roll;
    auto coin = p->skill->Handle("flip a coin");
    ASSERT_TRUE(coin);
    EXPECT_TRUE(*coin == "It's heads." || *coin == "It's tails.") << *coin;
    EXPECT_FALSE(p->skill->Handle("what's the weather"));
    EXPECT_TRUE(p->skill->Poll().empty());
}

TEST(Plugins, DirectoryScanSkipsJunk) {
    hc::test::TempDir dir;
    std::filesystem::copy_file(HC_TEST_PLUGIN, dir.path() / std::filesystem::path{HC_TEST_PLUGIN}.filename());
#if defined(_WIN32)
    const auto junk = dir.path() / "broken.dll";
#elif defined(__APPLE__)
    const auto junk = dir.path() / "broken.dylib";
#else
    const auto junk = dir.path() / "broken.so";
#endif
    std::ofstream{junk} << "not a library";
    std::ofstream{dir.path() / "readme.txt"} << "ignored";
    auto plugins = hc::LoadPlugins(dir.path(), hc::Config{});
    ASSERT_EQ(plugins.size(), 1u);
    EXPECT_EQ(plugins[0].name, "dice");
    EXPECT_TRUE(hc::LoadPlugins(dir.path() / "missing", hc::Config{}).empty());
}

TEST(Plugins, DefaultDirIsNextToExe) { EXPECT_EQ(hc::DefaultPluginDir().filename(), "plugins"); }
