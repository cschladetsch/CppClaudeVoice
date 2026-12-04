#include "skills/ImageSkill.hpp"

#include "Config.hpp"
#include "ModelPicker.hpp"
#include "Process.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cctype>
#include <format>
#include <utility>

namespace hc {
namespace fs = std::filesystem;

namespace {

void OpenImage(const fs::path& path) {
#if defined(_WIN32)
    const std::vector<std::string> argv{"explorer.exe", path.string()};
#elif defined(__APPLE__)
    const std::vector<std::string> argv{"open", path.string()};
#else
    const std::vector<std::string> argv{"xdg-open", path.string()};
#endif
    if (auto ok = RunProcess(argv, ProcessOptions{.stdinFile = std::nullopt, .quiet = true, .wait = false}); !ok) {
        spdlog::warn("opening {}: {}", path.string(), ok.error());
    }
}

HC_REGISTER_SKILL({.name = "image",
                   .description = "local image generation: \"draw a cat on a skateboard\", \"make a picture of ...\"",
                   .summary = "draw pictures",
                   .group = "News and pictures",
                   .priority = 80,
                   .make = [](const SkillContext& c) {
                       ImageSkill::OpenFn open;
                       if (c.config.openImages) open = OpenImage;
                       std::function<std::string()> model;
                       if (c.models) model = [m = c.models] { return m->Image(); };
                       return std::make_unique<ImageSkill>(MakeImageGenerator(c.config, std::move(model)),
                                                           c.config.imageDir.value_or(DefaultImageDir()), c.clock,
                                                           std::move(open));
                   }});

constexpr std::array<std::string_view, 6> kDrawVerbs{"draw", "paint", "sketch", "doodle", "illustrate", "imagine"};
constexpr std::array<std::string_view, 6> kMakeVerbs{"generate", "make", "create", "render", "show", "give"};
constexpr std::array<std::string_view, 13> kNouns{"picture",  "image",  "photo",    "photograph", "drawing",
                                                  "painting", "sketch", "portrait", "illustration", "pic",
                                                  "wallpaper", "artwork", "doodle"};
// "draw a bath", "draw the curtains", "draw a conclusion": not pictures.
constexpr std::array<std::string_view, 9> kNotPictures{"bath",     "curtains",  "curtain",  "blinds",  "conclusion",
                                                       "conclusions", "attention", "straws", "breath"};

bool StartsWithWord(const std::string& s, std::string_view word) {
    return s.starts_with(word) && (s.size() == word.size() || s[word.size()] == ' ');
}

/// Strips "word " (or a trailing "word") from the front; true if it was there.
bool TakeWord(std::string& s, std::string_view word) {
    if (!StartsWithWord(s, word)) return false;
    s.erase(0, std::min(s.size(), word.size() + 1));
    return true;
}

template <std::size_t N>
bool TakeAny(std::string& s, const std::array<std::string_view, N>& words) {
    for (auto w : words) {
        if (TakeWord(s, w)) return true;
    }
    return false;
}

/// "a picture of", "an image showing", "pictures of": true if a picture noun was taken.
bool TakePictureNoun(std::string& s) {
    std::string t = s;
    TakeAny(t, std::array<std::string_view, 6>{"a", "an", "some", "another", "the", "me"});
    TakeAny(t, std::array<std::string_view, 5>{"quick", "nice", "new", "little", "cool"});
    bool noun = false;
    for (auto n : kNouns) {
        if (TakeWord(t, n) || TakeWord(t, std::format("{}s", n))) {
            noun = true;
            break;
        }
    }
    if (!noun) return false;
    TakeAny(t, std::array<std::string_view, 4>{"of", "showing", "with", "about"});
    s = t;
    return true;
}

std::string PersonSwap(std::string_view text) {
    std::string out;
    for (const auto& w : SplitWords(text)) {
        std::string_view r = w;
        if (w == "my") r = "your";
        else if (w == "me" || w == "i") r = "you";
        else if (w == "myself") r = "yourself";
        else if (w == "mine") r = "yours";
        if (!out.empty()) out += ' ';
        out += r;
    }
    return out;
}

}  // namespace

std::optional<std::string> ParseImageRequest(std::string_view normalizedRequest) {
    std::string s{normalizedRequest};
    TakeWord(s, "go");  // "go draw ..."
    if (TakeAny(s, kDrawVerbs)) {
        TakeAny(s, std::array<std::string_view, 2>{"me", "us"});
        TakePictureNoun(s);
        for (auto w : kNotPictures) {
            std::string t = s;
            TakeAny(t, std::array<std::string_view, 3>{"a", "the", "my"});
            if (StartsWithWord(t, w)) return std::nullopt;
        }
        return s;
    }
    if (TakeAny(s, kMakeVerbs)) {
        TakeAny(s, std::array<std::string_view, 2>{"me", "us"});
        if (!TakePictureNoun(s)) return std::nullopt;  // "make a list", "show me the weather"
        return s;
    }
    // "a picture of a fox in the snow" (but not "drawing tips")
    if ((StartsWithWord(s, "a") || StartsWithWord(s, "an")) && HasWord(s, "of") && TakePictureNoun(s) && !s.empty()) {
        return s;
    }
    return std::nullopt;
}

std::string ImageFileName(std::string_view subject, const std::tm& when) {
    std::string stem;
    for (char c : subject) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) stem.push_back(static_cast<char>(std::tolower(u)));
        else if (!stem.empty() && stem.back() != '-') stem.push_back('-');
        if (stem.size() >= 60) break;
    }
    while (!stem.empty() && stem.back() == '-') stem.pop_back();
    if (stem.empty()) stem = "picture";
    return std::format("{:04}-{:02}-{:02}_{:02}{:02}{:02}-{}.png", when.tm_year + 1900, when.tm_mon + 1, when.tm_mday,
                       when.tm_hour, when.tm_min, when.tm_sec, stem);
}

ImageSkill::ImageSkill(ImageGenerator generate, fs::path outputDir, ClockSource clock, OpenFn open)
    : generate_(std::move(generate)), outputDir_(std::move(outputDir)), clock_(std::move(clock)), open_(std::move(open)) {}

ImageSkill::~ImageSkill() = default;  // the jthread joins an unfinished picture

std::optional<std::string> ImageSkill::Handle(std::string_view request) {
    auto subject = ParseImageRequest(NormalizeRequest(request));
    if (!subject) return std::nullopt;
    if (subject->empty()) return "What should I draw? Tell me what you'd like a picture of.";

    std::scoped_lock lock{mutex_};
    if (busy_) return std::format("I'm still working on your picture of {}.", subject_);

    std::error_code ec;
    fs::create_directories(outputDir_, ec);
    if (ec) return std::format("I can't save pictures in {}.", outputDir_.string());

    ImageJob job{.prompt = *subject, .output = outputDir_ / ImageFileName(*subject, clock_.local(clock_.now()))};
    busy_ = true;
    subject_ = PersonSwap(*subject);
    if (worker_.joinable()) worker_.join();  // the previous picture, already finished
    worker_ = std::jthread{[this, s = subject_, job = std::move(job)] { Work(s, job); }};
    return std::format("Okay, drawing {}. I'll tell you when it's ready.", subject_);
}

void ImageSkill::Work(std::string subject, ImageJob job) {
    const NotifyFn notify = [this](std::string line) {
        std::scoped_lock lock{mutex_};
        announcements_.push_back(std::move(line));
    };
    std::expected<void, std::string> result;
    try {
        result = generate_(job, notify);
    } catch (const std::exception& e) {
        result = std::unexpected(std::string{e.what()});
    }

    std::string line;
    if (result) {
        spdlog::info("picture saved to {}", job.output.string());
        if (open_) open_(job.output);
        line = std::format("Here's your picture of {}.", subject);
    } else {
        spdlog::error("image generation failed: {}", result.error());
        line = "Sorry, I couldn't make that picture. The details are in the log.";
    }
    std::scoped_lock lock{mutex_};
    announcements_.push_back(std::move(line));
    busy_ = false;
}

std::vector<std::string> ImageSkill::Poll() {
    std::scoped_lock lock{mutex_};
    return std::exchange(announcements_, {});
}

void ImageSkill::Wait() {
    std::jthread done;
    {
        std::scoped_lock lock{mutex_};
        done = std::move(worker_);
    }
    if (done.joinable()) done.join();
}

}  // namespace hc
