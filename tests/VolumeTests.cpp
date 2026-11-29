#include "skills/VolumeSkill.hpp"

#include <gtest/gtest.h>

using Kind = hc::VolumeRequest::Kind;

namespace {

struct FakeVolume final : hc::VolumeControl {
    float level = 0.5f;
    bool muted = false;
    bool canRead = true;
    std::expected<float, std::string> Get() override {
        if (!canRead) return std::unexpected("nope");
        return level;
    }
    std::expected<void, std::string> Set(float l) override {
        level = l;
        return {};
    }
    std::expected<bool, std::string> Muted() override { return muted; }
    std::expected<void, std::string> SetMuted(bool m) override {
        muted = m;
        return {};
    }
};

std::pair<hc::VolumeSkill, FakeVolume*> Make() {
    auto fake = std::make_unique<FakeVolume>();
    FakeVolume* raw = fake.get();
    return {hc::VolumeSkill{std::move(fake)}, raw};
}

}  // namespace

TEST(VolumeRequest, Parses) {
    auto r = hc::ParseVolumeRequest("Set volume to 3.");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->kind, Kind::Set);
    EXPECT_FLOAT_EQ(r->level, 0.3f);

    r = hc::ParseVolumeRequest("set the volume to 40 percent");
    ASSERT_TRUE(r);
    EXPECT_FLOAT_EQ(r->level, 0.4f);
    EXPECT_TRUE(r->percent);

    r = hc::ParseVolumeRequest("volume 75%");
    ASSERT_TRUE(r);
    EXPECT_FLOAT_EQ(r->level, 0.75f);

    r = hc::ParseVolumeRequest("turn the volume to max");
    ASSERT_TRUE(r);
    EXPECT_FLOAT_EQ(r->level, 1.0f);

    r = hc::ParseVolumeRequest("change the volume to five");
    ASSERT_TRUE(r);
    EXPECT_FLOAT_EQ(r->level, 0.5f);

    r = hc::ParseVolumeRequest("volume 60");
    ASSERT_TRUE(r);
    EXPECT_FLOAT_EQ(r->level, 0.6f);

    EXPECT_EQ(hc::ParseVolumeRequest("louder")->kind, Kind::Change);
    EXPECT_GT(hc::ParseVolumeRequest("turn it up")->level, 0.0f);
    EXPECT_LT(hc::ParseVolumeRequest("Turn the volume down.")->level, 0.0f);
    EXPECT_FLOAT_EQ(hc::ParseVolumeRequest("turn it down a lot")->level, -0.2f);
    EXPECT_EQ(hc::ParseVolumeRequest("mute")->kind, Kind::Mute);
    for (auto s : {"mute everything", "mute the computer", "mute all sound", "silence", "mute it"}) {
        EXPECT_EQ(hc::ParseVolumeRequest(s)->kind, Kind::Mute) << s;
    }
    EXPECT_EQ(hc::ParseVolumeRequest("unmute everything")->kind, Kind::Unmute);
    EXPECT_EQ(hc::ParseVolumeRequest("unmute the sound")->kind, Kind::Unmute);
    EXPECT_EQ(hc::ParseVolumeRequest("what's the volume")->kind, Kind::Query);

    for (auto s : {"what is the volume of a sphere", "turn it into a poem", "set a timer for 3 minutes",
                   "what's the weather"}) {
        auto q = hc::ParseVolumeRequest(s);
        EXPECT_TRUE(!q || q->kind == Kind::Query) << s;
    }
    EXPECT_FALSE(hc::ParseVolumeRequest("what is the volume of a sphere"));
    EXPECT_FALSE(hc::ParseVolumeRequest("turn it into a poem"));
    EXPECT_FLOAT_EQ(hc::ParseVolumeRequest("set the volume to 7 out of 10")->level, 0.7f);
    EXPECT_FALSE(hc::ParseVolumeRequest("set a timer for 3 minutes"));
}

TEST(VolumeSkill, SetsAndReports) {
    auto [skill, vol] = Make();
    vol->muted = true;
    EXPECT_EQ(skill.Handle("set volume to 3"), "Volume set to 3.");
    EXPECT_FLOAT_EQ(vol->level, 0.3f);
    EXPECT_FALSE(vol->muted);  // setting a level unmutes
    EXPECT_EQ(skill.Handle("louder"), "Volume up to 4.");
    EXPECT_EQ(skill.Handle("turn it down a lot"), "Volume down to 2.");
    EXPECT_EQ(skill.Handle("volume 35 percent"), "Volume set to 35 percent.");
    EXPECT_EQ(skill.Handle("what's the volume"), "The volume is 35 percent.");
    #if defined(_WIN32)
    EXPECT_EQ(skill.Handle("mute"), "Okay, everything else is muted.");
#else
    EXPECT_EQ(skill.Handle("mute"), "Muted.");
#endif
    EXPECT_TRUE(vol->muted);
    EXPECT_EQ(skill.Handle("what's the volume"), "The volume is 35 percent, and muted.");
    EXPECT_EQ(skill.Handle("unmute"), "Sound is back on.");
    vol->level = 0.95f;
    EXPECT_EQ(skill.Handle("louder"), "That's as loud as it goes.");
    EXPECT_FALSE(skill.Handle("tell me a joke"));
}

TEST(VolumeSkill, UnreadableLevel) {
    auto [skill, vol] = Make();
    vol->canRead = false;
    EXPECT_EQ(skill.Handle("set the volume to 7"), "Volume set to 7.");
    EXPECT_EQ(skill.Handle("louder"), "Sorry, I couldn't change the volume.");
}
