#include "StreamText.hpp"

#include <utility>

namespace hc {

bool LineSplitter::Feed(std::span<const char> chunk, const std::function<bool(std::string_view line)>& onLine) {
    partial_.append(chunk.data(), chunk.size());
    std::size_t start = 0;
    for (;;) {
        const auto nl = partial_.find('\n', start);
        if (nl == std::string::npos) break;
        std::string_view line{partial_.data() + start, nl - start};
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        start = nl + 1;
        if (!onLine(line)) {
            partial_.erase(0, start);
            return false;
        }
    }
    partial_.erase(0, start);
    return true;
}

namespace {

constexpr std::string_view kOpen = "<think>";
constexpr std::string_view kClose = "</think>";

/// Length of the longest suffix of text that is a proper prefix of tag.
std::size_t PartialTag(std::string_view text, std::string_view tag) {
    for (std::size_t n = std::min(text.size(), tag.size() - 1); n > 0; --n) {
        if (text.substr(text.size() - n) == tag.substr(0, n)) return n;
    }
    return 0;
}

}  // namespace

std::string ThinkFilter::Feed(std::string_view delta) {
    held_.append(delta);
    std::string out;
    for (;;) {
        const std::string_view tag = inside_ ? kClose : kOpen;
        const auto at = held_.find(tag);
        if (at != std::string::npos) {
            if (!inside_) out.append(held_, 0, at);
            held_.erase(0, at + tag.size());
            inside_ = !inside_;
            continue;
        }
        const auto keep = PartialTag(held_, tag);
        if (!inside_) out.append(held_, 0, held_.size() - keep);
        held_.erase(0, held_.size() - keep);
        return out;
    }
}

std::string ThinkFilter::Finish() {
    if (inside_) {
        held_.clear();
        return {};
    }
    return std::exchange(held_, {});
}

}  // namespace hc
