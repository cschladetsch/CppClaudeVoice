#include "ChatBackend.hpp"
#include "Config.hpp"
#include "ImageGen.hpp"
#include "ModelPicker.hpp"
#include "Ollama.hpp"
#include "Refiner.hpp"
#include "skills/ModelSkill.hpp"

#include "TestUtil.hpp"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <fstream>

namespace {

using nlohmann::json;

class FakeLlm final : public hc::ChatBackend {
public:
    std::expected<hc::ChatReply, std::string> Ask(std::string_view) override { return hc::ChatReply{}; }
    void Remember(std::string_view, std::string_view) override {}
    void Reset() override {}
    [[nodiscard]] std::size_t Turns() const override { return 0; }
    [[nodiscard]] std::string Name() const override { return "Fake"; }
};

using Names = std::vector<std::string>;

hc::ModelPicker::ListFn List(Names names) {
    return [names] { return std::expected<Names, std::string>{names}; };
}

const Names kChat{"deepseek-r1:8b", "dolphin3:8b", "huihui_ai/qwen3-abliterated:8b", "llama3.1:8b",
                  "qwen2.5vl:7b"};
const Names kImages{"sd_turbo-f16-q8_0.gguf", "juggernautXL_v9.safetensors", "realisticVision_v51.safetensors"};

json ReadJson(const std::filesystem::path& file) {
    std::ifstream in{file};
    return json::parse(in);
}

}  // namespace

TEST(MatchModelName, ExactThenBareNameThenPrefix) {
    EXPECT_EQ(hc::MatchModelName("dolphin3:8b", kChat), "dolphin3:8b");
    EXPECT_EQ(hc::MatchModelName("Dolphin 3", kChat), "dolphin3:8b");
    EXPECT_EQ(hc::MatchModelName("dolphin", kChat), "dolphin3:8b");
    EXPECT_EQ(hc::MatchModelName("deep seek", kChat), "deepseek-r1:8b");
}

TEST(MatchModelName, SpokenNumbersAndWords) {
    EXPECT_EQ(hc::MatchModelName("dolphin three", kChat), "dolphin3:8b");
    EXPECT_EQ(hc::MatchModelName("llama three point one", kChat), "llama3.1:8b");
    EXPECT_EQ(hc::MatchModelName("qwen three abliterated", kChat), "huihui_ai/qwen3-abliterated:8b");
    EXPECT_EQ(hc::MatchModelName("the abliterated one", kChat), "huihui_ai/qwen3-abliterated:8b");
    EXPECT_EQ(hc::MatchModelName("juggernaut", kImages), "juggernautXL_v9.safetensors");
}

TEST(MatchModelName, NothingForUnknownNames) {
    EXPECT_FALSE(hc::MatchModelName("mistral", kChat));
    EXPECT_FALSE(hc::MatchModelName("", kChat));
    EXPECT_FALSE(hc::MatchModelName("dolphin", Names{}));
}

TEST(ImageModelFiles, ListsModelFilesOnly) {
    hc::test::TempDir dir;
    for (const char* f : {"b.safetensors", "a.gguf", "c.CKPT", "notes.txt", "d.json"}) std::ofstream{dir.path() / f} << "x";
    std::filesystem::create_directories(dir.path() / "sub.gguf");
    EXPECT_EQ(hc::ImageModelFiles(dir.path()), (Names{"a.gguf", "b.safetensors", "c.CKPT"}));
    EXPECT_TRUE(hc::ImageModelFiles(dir.path() / "missing").empty());
}

TEST(ImageModelSettings, StepsAndSizeFollowTheModel) {
    EXPECT_EQ(hc::StepsForModel("https://x/sd_turbo-f16-q8_0.gguf", 1), 1);
    EXPECT_EQ(hc::StepsForModel("sdxl_lightning_4step.safetensors", 4), 4);
    EXPECT_EQ(hc::StepsForModel("realisticVision_v51.safetensors", 1), 20);
    EXPECT_EQ(hc::StepsForModel("realisticVision_v51.safetensors", 30), 30);
    EXPECT_EQ(hc::SizeForModel("juggernautXL_v9.safetensors", 512), 1024);
    EXPECT_EQ(hc::SizeForModel("sd_turbo-f16-q8_0.gguf", 512), 512);
    EXPECT_EQ(hc::SizeForModel("juggernautXL_v9.safetensors", 768), 768);
}

TEST(ImageModelSettings, A1111RequestNamesTheCheckpointWithoutFilters) {
    const auto plain = json::parse(hc::A1111Request({.prompt = "a cat", .output = "x.png"}, 512));
    EXPECT_FALSE(plain.contains("override_settings"));
    EXPECT_FALSE(plain.contains("negative_prompt"));
    const auto picked = json::parse(hc::A1111Request({.prompt = "a cat", .output = "x.png"}, 1024, "juggernaut [abc]"));
    EXPECT_EQ(picked["override_settings"]["sd_model_checkpoint"], "juggernaut [abc]");
    EXPECT_EQ(picked["width"], 1024);
}

TEST(ModelPicker, SwitchesTheChatModelAndSavesIt) {
    hc::test::TempDir dir;
    const auto settings = dir.path() / "hey-computer.json";
    std::ofstream{settings} << R"({"location": "Melbourne"})";
    FakeLlm llm;
    llm.SetModel("deepseek-r1:8b");
    hc::ModelPicker picker{llm, {.listChat = List(kChat), .settingsFile = settings}};
    auto used = picker.UseChat("dolphin");
    ASSERT_TRUE(used) << used.error();
    EXPECT_EQ(*used, "dolphin3:8b");
    EXPECT_EQ(llm.Model(), "dolphin3:8b");
    const auto saved = ReadJson(settings);
    EXPECT_EQ(saved["ollama-model"], "dolphin3:8b");
    EXPECT_EQ(saved["location"], "Melbourne");  // the rest is kept
}

TEST(ModelPicker, UnknownChatModelChangesNothing) {
    FakeLlm llm;
    llm.SetModel("deepseek-r1:8b");
    hc::ModelPicker picker{llm, {.listChat = List(kChat)}};
    EXPECT_FALSE(picker.UseChat("mistral"));
    EXPECT_EQ(llm.Model(), "deepseek-r1:8b");
}

TEST(ModelPicker, AnthropicTakesTheNameAsGiven) {
    FakeLlm llm;
    llm.SetModel("model-a");
    hc::ModelPicker picker{llm, {.chatBackend = "anthropic", .chatKey = "model"}};
    EXPECT_EQ(picker.UseChat("model-b").value_or(""), "model-b");
    EXPECT_EQ(llm.Model(), "model-b");
}

TEST(ModelPicker, ListsTheCurrentModelEvenIfOllamaDoesNot) {
    FakeLlm llm;
    llm.SetModel("custom:1b");
    hc::ModelPicker picker{llm, {.listChat = List({"dolphin3:8b"})}};
    EXPECT_EQ(picker.ChatModels().value_or(Names{}), (Names{"custom:1b", "dolphin3:8b"}));
}

TEST(ModelPicker, SwitchesTheImageModelAndSavesIt) {
    hc::test::TempDir dir;
    const auto settings = dir.path() / "hey-computer.json";
    FakeLlm llm;
    hc::ModelPicker picker{llm, {.image = "https://x/sd_turbo-f16-q8_0.gguf", .listImage = List(kImages), .settingsFile = settings}};
    EXPECT_EQ(picker.ToJson()["image"]["shown"], "sd_turbo-f16-q8_0.gguf");
    EXPECT_EQ(picker.UseImage("realistic vision").value_or(""), "realisticVision_v51.safetensors");
    EXPECT_EQ(picker.Image(), "realisticVision_v51.safetensors");
    EXPECT_EQ(ReadJson(settings)["image-model"], "realisticVision_v51.safetensors");
    EXPECT_FALSE(picker.UseImage("no such picture model"));
}

TEST(ModelPicker, PersonaSwitchesTheSystemPrompt) {
    hc::test::TempDir dir;
    const auto settings = dir.path() / "hey-computer.json";
    FakeLlm llm;
    llm.SetSystemPrompt(std::string{hc::kDefaultSystemPrompt});
    hc::ModelPicker picker{llm, {.settingsFile = settings}};
    EXPECT_EQ(picker.UsePersona("Adult").value_or(""), "adult");
    EXPECT_EQ(llm.SystemPrompt(), hc::kAdultSystemPrompt);
    EXPECT_EQ(ReadJson(settings)["persona"], "adult");
    EXPECT_FALSE(picker.UsePersona("pirate"));
}

TEST(ModelPicker, PersonaIsLockedByACustomSystemPrompt) {
    FakeLlm llm;
    llm.SetSystemPrompt("my own prompt");
    hc::ModelPicker picker{llm, {.personaLocked = true}};
    EXPECT_FALSE(picker.UsePersona("adult"));
    EXPECT_EQ(llm.SystemPrompt(), "my own prompt");
    EXPECT_EQ(picker.ToJson()["persona"]["locked"], true);
}

TEST(OllamaModelSwitch, NextRequestUsesTheNewModelAndName) {
    hc::OllamaOptions o;
    o.model = "deepseek-r1:8b";
    o.systemPrompt = "be brief";
    hc::OllamaClient client{o};
    EXPECT_EQ(client.Name(), "DeepSeek");
    client.SetModel("huihui_ai/qwen3-abliterated:8b");
    EXPECT_EQ(client.BuildRequest()["model"], "huihui_ai/qwen3-abliterated:8b");
    EXPECT_EQ(client.Name(), "qwen3-abliterated");
    client.SetSystemPrompt("be rude");
    EXPECT_EQ(client.BuildRequest()["messages"][0]["content"], "be rude");
}

namespace {
struct SkillRig {
    hc::test::TempDir dir;
    FakeLlm llm;
    std::shared_ptr<hc::ModelPicker> picker;
    hc::ModelSkill skill;
    SkillRig()
        : picker{[this] {
              llm.SetModel("deepseek-r1:8b");
              return std::make_shared<hc::ModelPicker>(
                  llm, hc::ModelPicker::Options{.listChat = List(kChat), .image = "sd_turbo-f16-q8_0.gguf",
                                                .listImage = List(kImages)});
          }()},
          skill{picker} {}
};
}  // namespace

TEST(ModelSkill, SwitchesTheChatModel) {
    SkillRig r;
    EXPECT_EQ(r.skill.Handle("Switch the model to Dolphin."), "Now using dolphin3 8b.");
    EXPECT_EQ(r.llm.Model(), "dolphin3:8b");
    EXPECT_EQ(r.skill.Handle("use the qwen three abliterated model"), "Now using qwen3 abliterated 8b.");
    EXPECT_EQ(r.skill.Handle("change model to llama three point one please"), "Now using llama3.1 8b.");
    EXPECT_EQ(r.llm.Model(), "llama3.1:8b");
}

TEST(ModelSkill, SwitchesThePictureModel) {
    SkillRig r;
    EXPECT_EQ(r.skill.Handle("switch the image model to juggernaut"), "Pictures now use juggernautXL v9.");
    EXPECT_EQ(r.picker->Image(), "juggernautXL_v9.safetensors");
    EXPECT_EQ(r.skill.Handle("use realistic vision for pictures"), "Pictures now use realisticVision v51.");
    EXPECT_EQ(r.llm.Model(), "deepseek-r1:8b");  // the chat model stays
}

TEST(ModelSkill, PersonaAndQuestions) {
    SkillRig r;
    EXPECT_EQ(r.skill.Handle("use the adult persona"), "Switched to the adult persona.");
    EXPECT_EQ(r.llm.SystemPrompt(), hc::kAdultSystemPrompt);
    EXPECT_EQ(r.skill.Handle("what model are you using?"), "I'm using deepseek r1 8b, and sd turbo f16 q8 0 for pictures.");
    const auto list = r.skill.Handle("list the models").value_or("");
    EXPECT_TRUE(list.starts_with("I can use deepseek r1 8b, dolphin3 8b")) << list;
    EXPECT_EQ(r.skill.Handle("switch the model to mistral"),
              "There's no model called mistral (pull it first: ollama pull NAME).");
}

TEST(ModelSkill, LeavesOtherRequestsAlone) {
    SkillRig r;
    EXPECT_FALSE(r.skill.Handle("what is a language model"));
    EXPECT_FALSE(r.skill.Handle("draw a model railway"));
    EXPECT_FALSE(r.skill.Handle("what time is it"));
}

namespace {
struct InputRig {
    FakeLlm llm;
    std::vector<std::string> askedModels;
    hc::Refiner input{[this](const std::string& model, std::string_view, std::string_view text)
                          -> std::expected<std::string, std::string> {
                          askedModels.push_back(model);
                          return std::string{"tidied: "} + std::string{text};
                      },
                      "deepseek-r1:8b"};
    hc::test::TempDir dir;
    std::shared_ptr<hc::ModelPicker> picker = std::make_shared<hc::ModelPicker>(
        llm, hc::ModelPicker::Options{.listChat = List(kChat),
                                      .settingsFile = dir.path() / "hey-computer.json",
                                      .input = &input,
                                      .listInput = List(kChat)});
    hc::ModelSkill skill{picker};
};
}  // namespace

TEST(InputModel, SwitchesWhichModelTidies) {
    InputRig r;
    EXPECT_EQ(r.picker->UseInput("qwen three abliterated").value_or(""), "huihui_ai/qwen3-abliterated:8b");
    (void)r.input.Refine("um tell me a joke");
    EXPECT_EQ(r.askedModels, Names{"huihui_ai/qwen3-abliterated:8b"});
    const auto saved = ReadJson(r.dir.path() / "hey-computer.json");
    EXPECT_EQ(saved["refine-model"], "huihui_ai/qwen3-abliterated:8b");
    EXPECT_EQ(saved["refine"], true);
    EXPECT_EQ(r.picker->ToJson()["input"]["current"], "huihui_ai/qwen3-abliterated:8b");
    EXPECT_FALSE(r.picker->UseInput("mistral"));
}

TEST(InputModel, TurnsOffAndOn) {
    InputRig r;
    EXPECT_EQ(r.picker->UseInput("off").value_or(""), "off");
    EXPECT_EQ(r.picker->Input(), "off");
    EXPECT_FALSE(r.input.Refine("um tell me a joke"));
    EXPECT_TRUE(r.askedModels.empty());
    EXPECT_EQ(ReadJson(r.dir.path() / "hey-computer.json")["refine"], false);
    EXPECT_EQ(r.picker->UseInput("on").value_or(""), "deepseek-r1:8b");
    EXPECT_TRUE(r.input.Refine("um tell me a joke").has_value() || !r.askedModels.empty());
    EXPECT_EQ(r.askedModels.size(), 1u);
}

TEST(InputModel, ByVoice) {
    InputRig r;
    EXPECT_EQ(r.skill.Handle("switch the input model to dolphin"), "Dolphin3 8b tidies your words first now.");
    EXPECT_EQ(r.input.Model(), "dolphin3:8b");
    EXPECT_EQ(r.skill.Handle("turn the input model off"), "Okay, your words go straight to the chat model now.");
    EXPECT_FALSE(r.input.Enabled());
    EXPECT_EQ(r.skill.Handle("turn on the input model"), "Okay, dolphin3 8b tidies your words first again.");
    EXPECT_EQ(r.skill.Handle("use llama three point one for input"), "Llama3.1 8b tidies your words first now.");
    EXPECT_EQ(r.llm.Model(), "");  // the chat model is untouched
}

TEST(InputModel, ModelChangeClearsGivingUp) {
    int calls = 0;
    hc::Refiner input{[&](const std::string&, std::string_view, std::string_view) -> std::expected<std::string, std::string> {
                          ++calls;
                          return std::unexpected("down");
                      },
                      "a"};
    for (int i = 0; i < 5; ++i) (void)input.Refine("hello there");
    EXPECT_TRUE(input.Disabled());
    const int before = calls;
    input.SetModel("b");
    EXPECT_FALSE(input.Disabled());
    (void)input.Refine("hello there");
    EXPECT_EQ(calls, before + 1);
}
