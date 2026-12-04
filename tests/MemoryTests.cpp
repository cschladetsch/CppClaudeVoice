// "remember that ...": facts kept across restarts and handed to the LLM.
#include "Memory.hpp"
#include "Ollama.hpp"
#include "Anthropic.hpp"
#include "TestUtil.hpp"
#include "skills/MemorySkill.hpp"

#include <gtest/gtest.h>

TEST(Memory, AddsForgetsAndKeepsAcrossRestarts) {
    hc::test::TempDir dir;
    const auto file = dir.path() / "memory.json";
    {
        hc::Memory m{hc::StateFile{file}};
        m.Add("my car is on level 3.");
        m.Add("My car is on level 3");  // a repeat
        m.Add("the wifi password is on the fridge");
        EXPECT_EQ(m.Facts().size(), 2u);
    }
    hc::Memory again{hc::StateFile{file}};
    ASSERT_EQ(again.Facts().size(), 2u);
    EXPECT_EQ(again.Facts()[0], "my car is on level 3");
    EXPECT_EQ(again.Forget("my car"), 1u);
    EXPECT_EQ(again.Forget("the dog"), 0u);
    EXPECT_EQ(hc::Memory{hc::StateFile{file}}.Facts().size(), 1u);
    again.Clear();
    EXPECT_TRUE(hc::Memory{hc::StateFile{file}}.Facts().empty());
}

TEST(Memory, KeepsTheNewestWhenFull) {
    hc::Memory m{{}, 2};
    m.Add("one");
    m.Add("two");
    m.Add("three");
    EXPECT_EQ(m.Facts(), (std::vector<std::string>{"two", "three"}));
}

TEST(Memory, GoesIntoTheSystemPrompt) {
    auto memory = std::make_shared<hc::Memory>();
    hc::OllamaClient ollama{{.systemPrompt = "Be brief."}};
    ollama.SetMemory(memory);
    EXPECT_EQ(ollama.BuildRequest()["messages"][0]["content"], "Be brief.");  // nothing to add yet
    memory->Add("my car is on level 3");
    const std::string system = ollama.BuildRequest()["messages"][0]["content"];
    EXPECT_TRUE(system.starts_with("Be brief."));
    EXPECT_NE(system.find("- my car is on level 3"), std::string::npos);

    hc::AnthropicClient anthropic{{.apiKey = "k", .model = "m", .systemPrompt = "Be brief."}};
    anthropic.SetMemory(memory);
    EXPECT_NE(anthropic.BuildRequest()["system"].get<std::string>().find("level 3"), std::string::npos);
}

TEST(MemorySkill, RemembersListsAndForgets) {
    auto memory = std::make_shared<hc::Memory>();
    hc::MemorySkill skill{memory};
    EXPECT_EQ(skill.Handle("what do you remember"),
              "I'm not remembering anything for you yet. Say, remember that, and then the thing.");
    EXPECT_EQ(skill.Handle("Remember that my car is on Level 3."), "Okay, I'll remember that your car is on Level 3.");
    EXPECT_EQ(skill.Handle("please remember I'm allergic to peanuts"),
              "Okay, I'll remember that you're allergic to peanuts.");
    EXPECT_EQ(memory->Facts().front(), "my car is on Level 3");  // their words, their casing
    EXPECT_EQ(skill.Handle("what do you remember?"),
              "I'm remembering 2 things: your car is on Level 3, and you're allergic to peanuts.");
    EXPECT_EQ(skill.Handle("forget about my car"), "Okay, forgotten.");
    EXPECT_EQ(skill.Handle("forget about the boat"), "I wasn't remembering anything about the boat.");
    EXPECT_EQ(skill.Handle("forget everything"), "Okay, I've forgotten everything you asked me to remember.");
    EXPECT_TRUE(memory->Facts().empty());
}

TEST(MemorySkill, LeavesOtherRequestsAlone) {
    hc::MemorySkill skill{std::make_shared<hc::Memory>()};
    for (auto s : {"remember to call mum at 5 pm", "remember when we went to Paris", "do you remember my name",
                   "forget it", "note that the plumber comes Tuesday", "where did I park"}) {
        EXPECT_EQ(skill.Handle(s), std::nullopt) << s;
    }
}
