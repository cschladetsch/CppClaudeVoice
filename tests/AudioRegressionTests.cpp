// Real recordings through the real listening loop: see tests/audio/README.md.
#include "Assistant.hpp"
#include "Audio.hpp"
#include "Models.hpp"
#include "Stt.hpp"
#include "UtteranceLog.hpp"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <mutex>

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

struct Case {
    std::filesystem::path dir;  // the repo's tests/audio, or your own (local) cases
    bool local = false;
    std::string file;
    std::vector<std::string> questions;
    std::vector<std::string> args;
    double maxWer = 0.25;
};

fs::path CasesDir() { return fs::path{HC_AUDIO_CASES_DIR}; }

/// Your own cases, made on the web page from your recordings: kept in the
/// state dir, never in the repo. HC_AUDIO_CASES points elsewhere.
fs::path LocalCasesDir() {
    if (const char* env = std::getenv("HC_AUDIO_CASES"); env && *env) return fs::path{env};
    return hc::LocalAudioCasesDir(hc::Config{});
}

void LoadCasesFrom(const fs::path& dir, bool local, std::vector<Case>& out) {
    std::ifstream in(dir / "cases.json");
    if (!in) return;
    auto j = json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.contains("cases")) return;
    for (const auto& c : j["cases"]) {
        Case k;
        k.dir = dir;
        k.local = local;
        k.file = c.value("file", "");
        for (const auto& q : c.value("questions", json::array())) k.questions.push_back(q.get<std::string>());
        for (const auto& a : c.value("args", json::array())) k.args.push_back(a.get<std::string>());
        k.maxWer = c.value("max-wer", 0.25);
        if (!k.file.empty()) out.push_back(std::move(k));
    }
}

std::vector<Case> LoadCases() {
    std::vector<Case> out;
    LoadCasesFrom(CasesDir(), false, out);
    LoadCasesFrom(LocalCasesDir(), true, out);
    return out;
}

std::vector<std::string> Words(std::string_view s) {
    std::vector<std::string> out;
    std::string w;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '\'') {
            w.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (!w.empty()) {
            out.push_back(std::move(w));
            w.clear();
        }
    }
    if (!w.empty()) out.push_back(std::move(w));
    return out;
}

/// Word error rate of heard against expected (edit distance over words).
double Wer(std::string_view expected, std::string_view heard) {
    const auto a = Words(expected), b = Words(heard);
    if (a.empty()) return b.empty() ? 0.0 : 1.0;
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diag = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t up = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diag = up;
        }
    }
    return static_cast<double>(row[b.size()]) / static_cast<double>(a.size());
}

class Recorder final : public hc::ChatBackend {
public:
    std::expected<hc::ChatReply, std::string> Ask(std::string_view text) override {
        std::scoped_lock lock{mutex_};
        asked.emplace_back(text);
        return hc::ChatReply{.text = "Okay.", .stopReason = "end", .model = "recorder"};
    }
    void Remember(std::string_view, std::string_view) override {}
    void Reset() override {}
    [[nodiscard]] std::size_t Turns() const override { return 0; }
    [[nodiscard]] std::string Name() const override { return "Recorder"; }
    std::vector<std::string> asked;

private:
    std::mutex mutex_;
};

/// The whisper models, loaded once for every case (they take a few seconds).
struct Ears {
    std::unique_ptr<hc::Transcriber> wake, stt;
    std::unique_ptr<hc::SileroVad> vad;
    std::string missing;

    static Ears& Get() {
        static Ears ears = [] {
            Ears e;
            hc::Transcriber::QuietLogging();
            hc::ModelManager models{std::nullopt};
            const auto dir = models.Home() / "whisper";
            const auto tiny = dir / "ggml-tiny.en.bin", base = dir / "ggml-base.en.bin";
            if (!fs::exists(tiny) || !fs::exists(base)) {
                e.missing = std::format("no whisper models in {} (run hey-computer --download-only)", dir.string());
                return e;
            }
            auto w = hc::Transcriber::Load(tiny, 0);
            auto s = hc::Transcriber::Load(base, 0);
            if (!w || !s) {
                e.missing = !w ? w.error() : s.error();
                return e;
            }
            e.wake = std::move(*w);
            e.stt = std::move(*s);
            if (const auto silero = dir / "ggml-silero-v6.2.0.bin"; fs::exists(silero)) {
                if (auto v = hc::SileroVad::Load(silero, 0.5f)) e.vad = std::move(*v);
            }
            return e;
        }();
        return ears;
    }
};

class AudioCase : public testing::TestWithParam<Case> {};

TEST_P(AudioCase, HearsTheRightQuestions) {
    const Case& c = GetParam();
    Ears& ears = Ears::Get();
    if (!ears.missing.empty()) GTEST_SKIP() << ears.missing;

    std::vector<std::string_view> args{"--no-skills", "--no-chime", "--no-barge-in", "--no-ready", "--tts", "none"};
    for (const auto& a : c.args) args.push_back(a);
    auto config = hc::ParseCommandLine(args);
    ASSERT_TRUE(config) << config.error();
    auto file = hc::AudioFile::Load(c.dir / c.file);
    ASSERT_TRUE(file) << file.error();
    // Played as fast as it can be, not in real time.
    hc::AudioFile fast{[&] {
                           std::vector<float> pcm;
                           while (!(*file)->Finished()) {
                               auto chunk = (*file)->Read(std::chrono::milliseconds{1000});
                               pcm.insert(pcm.end(), chunk.begin(), chunk.end());
                           }
                           return pcm;
                       }(),
                       false};

    Recorder llm;
    hc::SkillSet skills;
    hc::SilentSpeech speech;
    hc::Assistant assistant{*config, llm, skills, speech,
                            hc::Assistant::Ears{.mic = fast, .wake = *ears.wake, .stt = *ears.stt, .now = {},
                                                .vad = config->silero ? ears.vad.get() : nullptr}};
    const std::atomic<bool> stop{false};
    assistant.Run(stop);

    ASSERT_EQ(llm.asked.size(), c.questions.size()) << "heard: " << json(llm.asked).dump();
    for (std::size_t i = 0; i < c.questions.size(); ++i) {
        EXPECT_LE(Wer(c.questions[i], llm.asked[i]), c.maxWer)
            << "expected '" << c.questions[i] << "', heard '" << llm.asked[i] << "'";
    }
}

std::string CaseName(const testing::TestParamInfo<Case>& info) {
    std::string name;
    for (char ch : fs::path{info.param.file}.stem().string()) {
        name.push_back(std::isalnum(static_cast<unsigned char>(ch)) ? ch : '_');
    }
    return std::format("{}{}_{}", info.param.local ? "mine_" : "", info.index, name);
}

INSTANTIATE_TEST_SUITE_P(Recordings, AudioCase, testing::ValuesIn(LoadCases()), CaseName);
GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(AudioCase);

TEST(AudioHarness, WordErrorRate) {
    EXPECT_EQ(Wer("What's the weather?", "whats the weather"), 1.0 / 3.0);  // "what's" != "whats"
    EXPECT_EQ(Wer("set a timer for ten minutes", "Set a timer for ten minutes."), 0.0);
    EXPECT_EQ(Wer("", ""), 0.0);
    EXPECT_EQ(Wer("a b c d", "a x c"), 0.5);
}

TEST(AudioHarness, CasesFileParses) {
    std::ifstream in(CasesDir() / "cases.json");
    ASSERT_TRUE(in);
    EXPECT_FALSE(json::parse(in, nullptr, false).is_discarded());
}

TEST(AudioHarness, SavedUtterancesReadBack) {
    const auto file = fs::temp_directory_path() / "hc-audio-harness.wav";
    std::vector<float> pcm(16000);
    for (std::size_t i = 0; i < pcm.size(); ++i) pcm[i] = (i / 40) % 2 ? 0.25f : -0.25f;
    ASSERT_TRUE(hc::SaveWav16k(file, pcm));
    std::uint32_t rate = 0;
    auto back = hc::speaker::LoadMono(file, rate);
    ASSERT_TRUE(back) << back.error();
    EXPECT_EQ(rate, 16000u);
    ASSERT_EQ(back->size(), pcm.size());
    EXPECT_NEAR((*back)[0], -0.25f, 1e-3);
    fs::remove(file);
}

}  // namespace
