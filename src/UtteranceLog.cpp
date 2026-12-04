#include "UtteranceLog.hpp"

#include "Audio.hpp"
#include "StateFile.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>

namespace hc {

namespace fs = std::filesystem;
using nlohmann::json;

json UtteranceRecord::ToJson() const {
    json j{{"name", name}, {"time", time},         {"seconds", seconds}, {"state", state},
           {"heard", heard}, {"woke", woke}, {"question", question}, {"kept", kept}};
    j["voice"] = voice ? json(*voice) : json(nullptr);
    j["voiceScore"] = voiceScore ? json(*voiceScore) : json(nullptr);
    return j;
}

UtteranceRecord UtteranceRecord::FromJson(const json& j) {
    UtteranceRecord r;
    r.name = j.value("name", "");
    r.time = j.value("time", "");
    r.seconds = j.value("seconds", 0.0);
    r.state = j.value("state", "");
    if (j.contains("voice") && j["voice"].is_boolean()) r.voice = j["voice"].get<bool>();
    if (j.contains("voiceScore") && j["voiceScore"].is_number()) r.voiceScore = j["voiceScore"].get<float>();
    r.heard = j.value("heard", "");
    r.woke = j.value("woke", false);
    r.question = j.value("question", "");
    r.kept = j.value("kept", false);
    return r;
}

bool ValidUtteranceName(std::string_view name) {
    if (name.empty() || name.size() > 40 || name.front() == '.') return false;
    return std::ranges::all_of(name, [](char c) { return (c >= '0' && c <= '9') || c == '-' || c == '.'; });
}

UtteranceLog::UtteranceLog(fs::path dir, std::size_t keep) : dir_(std::move(dir)), keep_(keep) {}

std::optional<UtteranceRecord> UtteranceLog::Start(std::span<const float> pcm, std::string state) {
    if (!Enabled()) return std::nullopt;
    std::scoped_lock lock{mutex_};
    std::error_code ec;
    fs::create_directories(dir_, ec);
    const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
    UtteranceRecord r;
    // The time to the millisecond, then a count, so names sort oldest first: 20261204-133334.123-007
    do {
        r.name = std::format("{:%Y%m%d-%H%M%S}-{:03}", now, sequence_++ % 1000);
    } while (fs::exists(dir_ / (r.name + ".wav")));
    try {
        const auto local = std::chrono::current_zone()->to_local(now);
        r.time = std::format("{:%Y-%m-%dT%H:%M:%S}", local);
    } catch (const std::exception&) {
        r.time = std::format("{:%Y-%m-%dT%H:%M:%S}Z", now);
    }
    r.seconds = static_cast<double>(pcm.size()) / 16000.0;
    r.state = std::move(state);
    if (auto ok = SaveWav16k(dir_ / (r.name + ".wav"), pcm); !ok) {
        spdlog::warn("utterances: {}", ok.error());
        return std::nullopt;
    }
    return r;
}

void UtteranceLog::Finish(const UtteranceRecord& record) {
    if (!Enabled()) return;
    std::scoped_lock lock{mutex_};
    StateFile{dir_ / (record.name + ".json")}.Save(record.ToJson());
    Prune();
}

void UtteranceLog::Prune() {
    std::vector<fs::path> wavs;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir_, ec)) {
        if (e.path().extension() == ".wav" && ValidUtteranceName(e.path().stem().string())) wavs.push_back(e.path());
    }
    if (wavs.size() <= keep_) return;
    std::ranges::sort(wavs);  // names are times, so oldest first
    for (std::size_t i = 0; i + keep_ < wavs.size(); ++i) {
        fs::remove(wavs[i], ec);
        auto side = wavs[i];
        fs::remove(side.replace_extension(".json"), ec);
    }
}

std::vector<UtteranceRecord> UtteranceLog::Recent() const {
    std::vector<UtteranceRecord> out;
    if (!Enabled()) return out;
    std::scoped_lock lock{mutex_};
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir_, ec)) {
        if (e.path().extension() != ".json" || !ValidUtteranceName(e.path().stem().string())) continue;
        auto j = StateFile{e.path()}.Load();
        if (!j.is_object()) continue;
        auto r = UtteranceRecord::FromJson(j);
        if (r.name == e.path().stem().string() && fs::exists(dir_ / (r.name + ".wav"))) out.push_back(std::move(r));
    }
    std::ranges::sort(out, [](const auto& a, const auto& b) { return a.name > b.name; });
    return out;
}

std::optional<fs::path> UtteranceLog::Wav(std::string_view name) const {
    if (!Enabled() || !ValidUtteranceName(name)) return std::nullopt;
    auto p = dir_ / (std::string{name} + ".wav");
    if (!fs::exists(p)) return std::nullopt;
    return p;
}

std::expected<std::string, std::string> UtteranceLog::KeepAsCase(std::string_view name,
                                                                  const std::vector<std::string>& questions,
                                                                  const std::vector<std::string>& args,
                                                                  const fs::path& casesDir) {
    const auto wav = Wav(name);
    if (!wav) return std::unexpected(std::format("no recording called '{}'", name));
    std::error_code ec;
    fs::create_directories(casesDir, ec);
    const std::string file = std::string{name} + ".wav";
    fs::copy_file(*wav, casesDir / file, fs::copy_options::overwrite_existing, ec);
    if (ec) return std::unexpected(std::format("can't copy it to {}: {}", casesDir.string(), ec.message()));

    const StateFile cases{casesDir / "cases.json"};
    json all = cases.Load();
    if (!all.is_object() || !all["cases"].is_array()) all = json{{"cases", json::array()}};
    auto& list = all["cases"];
    // Labelling the same clip again replaces its case.
    for (auto it = list.begin(); it != list.end();) it = it->value("file", "") == file ? list.erase(it) : it + 1;
    json c{{"file", file}, {"questions", questions}};
    if (!args.empty()) c["args"] = args;
    list.push_back(std::move(c));
    cases.Save(all);

    // Mark it kept, so the page shows it.
    std::scoped_lock lock{mutex_};
    const StateFile side{dir_ / (std::string{name} + ".json")};
    if (auto j = side.Load(); j.is_object()) {
        j["kept"] = true;
        side.Save(j);
    }
    return (casesDir / file).string();
}

UtteranceLog UtteranceLogFor(const Config& config) {
    if (config.listenFile || config.keepUtterances <= 0) return {};
    const auto keep = static_cast<std::size_t>(config.keepUtterances);
    if (config.utteranceDir) return UtteranceLog{*config.utteranceDir, keep};
    if (!config.stateDir) return {};
    return UtteranceLog{*config.stateDir / "utterances", keep};
}

fs::path LocalAudioCasesDir(const Config& config) {
    return config.stateDir.value_or(DefaultStateDir()) / "audio-tests";
}

}  // namespace hc
