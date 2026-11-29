#include "Paths.hpp"
#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <fstream>

namespace {

namespace fs = std::filesystem;

void Touch(const fs::path& p) { std::ofstream{p} << "{}"; }

TEST(Paths, SettingsLiveInTheRepoRoot) {
    hc::test::TempDir root, home;
    EXPECT_EQ(hc::PickSettingsFile(root.path(), home.path(), "hey-computer.json"), root.path() / "hey-computer.json");

    Touch(home.path() / "hey-computer.json");  // an old copy in the home folder still works
    EXPECT_EQ(hc::PickSettingsFile(root.path(), home.path(), "hey-computer.json"), home.path() / "hey-computer.json");

    Touch(root.path() / "hey-computer.json");  // ... until there's one in the repo root
    EXPECT_EQ(hc::PickSettingsFile(root.path(), home.path(), "hey-computer.json"), root.path() / "hey-computer.json");
    EXPECT_EQ(hc::PickSettingsFile(root.path(), {}, "actions.json"), root.path() / "actions.json");
}

TEST(Paths, AppRootIsAboveBin) {
    const fs::path exe = hc::ExecutableDir();
    EXPECT_TRUE(fs::exists(exe));
    if (exe.filename() == "bin") EXPECT_EQ(hc::AppRoot(), exe.parent_path());
    else EXPECT_EQ(hc::AppRoot(), exe);
}

}  // namespace
