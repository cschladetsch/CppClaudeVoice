#include "skills/ReadAloudSkill.hpp"

#include "SpokenText.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "read",
                   .description = "\"read this\" (the selection), \"read this page\" (the browser's page)",
                   .summary = "read the selection or a web page aloud",
                   .group = "Your computer",
                   .priority = 63,
                   .make = [](const SkillContext& c) { return std::make_unique<ReadAloudSkill>(SystemDesktop(), c.fetch); }});

/// Removes every <tag ...>...</tag> block (scripts, menus).
std::string Without(std::string html, std::string_view tag) {
    const std::string open = "<" + std::string{tag};
    const std::string close = "</" + std::string{tag} + ">";
    std::string low = Lowered(html);
    for (std::size_t pos = 0; (pos = low.find(open, pos)) != std::string::npos;) {
        const std::size_t after = pos + open.size();
        if (after < low.size() && low[after] != '>' && low[after] != ' ' && low[after] != '\n') {
            pos = after;
            continue;
        }
        auto end = low.find(close, after);
        end = end == std::string::npos ? low.size() : end + close.size();
        html.erase(pos, end - pos);
        low.erase(pos, end - pos);
    }
    return html;
}

/// The inner part of the first <tag> element, or "".
std::string Inside(const std::string& html, std::string_view tag) {
    const std::string low = Lowered(html);
    const auto open = low.find("<" + std::string{tag});
    if (open == std::string::npos) return {};
    const auto gt = low.find('>', open);
    const auto close = low.rfind("</" + std::string{tag} + ">");
    if (gt == std::string::npos || close == std::string::npos || close < gt) return {};
    return html.substr(gt + 1, close - gt - 1);
}

}  // namespace

std::string ReadAloudSkill::ArticleText(std::string_view page) {
    std::string html{page};
    for (std::string_view tag : {"script", "style", "noscript", "svg", "nav", "header", "footer", "aside", "form",
                                 "figure", "button"}) {
        html = Without(std::move(html), tag);
    }
    const std::string low = Lowered(html);
    std::string title;
    if (const auto t = Elements(low, "title"); !t.empty()) {
        // Element offsets match between html and its lower-case copy.
        const auto open = low.find("<title");
        const auto gt = low.find('>', open);
        const auto close = low.find("</title>", gt);
        if (gt != std::string::npos && close != std::string::npos) title = PlainText(html.substr(gt + 1, close - gt - 1));
        if (const auto bar = title.find_first_of("|"); bar != std::string::npos) title.resize(bar);  // "Story | Site"
        while (!title.empty() && (title.back() == ' ' || title.back() == '-')) title.pop_back();
    }
    std::string body = Inside(html, "article");
    if (body.empty()) body = Inside(html, "main");
    if (body.empty()) body = Inside(html, "body");
    if (body.empty()) body = html;

    // Paragraphs and headings in document order.
    std::string out;
    const std::string lowBody = Lowered(body);
    for (std::size_t pos = 0; pos < lowBody.size();) {
        std::size_t best = std::string::npos;
        std::string tag;
        for (std::string_view t : {"<p", "<h1", "<h2", "<h3", "<li"}) {
            for (std::size_t at = lowBody.find(t, pos); at != std::string::npos; at = lowBody.find(t, at + 1)) {
                const char next = at + t.size() < lowBody.size() ? lowBody[at + t.size()] : '\0';
                if (next != '>' && next != ' ') continue;  // <path>, <pre>, <hr>...
                if (at < best) {
                    best = at;
                    tag = std::string{t.substr(1)};
                }
                break;
            }
        }
        if (best == std::string::npos) break;
        const auto gt = lowBody.find('>', best);
        const auto close = lowBody.find("</" + tag + ">", gt == std::string::npos ? best : gt);
        if (gt == std::string::npos || close == std::string::npos) break;
        std::string text = PlainText(body.substr(gt + 1, close - gt - 1));
        pos = close + tag.size() + 3;
        if (text.size() < (tag == "p" ? 25u : 3u) && tag != "h1") continue;  // captions, bylines, crumbs
        if (tag == "li" && text.size() < 40) continue;                      // menus left inside the article
        if (!text.empty() && text.back() != '.' && text.back() != '!' && text.back() != '?' && text.back() != ':') {
            text.push_back('.');
        }
        if (tag == "h1" && !title.empty() && text.starts_with(title.substr(0, std::min<std::size_t>(20, title.size())))) {
            continue;  // the title again
        }
        out += (out.empty() ? "" : "\n") + text;
    }
    if (!title.empty()) out = title + ".\n" + out;
    return out;
}

std::string ReadAloudSkill::Limited(std::string text) const {
    if (text.size() <= limit_) return text;
    std::size_t cut = text.find_last_of(".!?", limit_);
    if (cut == std::string::npos || cut < limit_ / 2) cut = limit_;
    text.resize(cut + 1);
    return text + " That's the first part. Ask me to summarise it if you'd like the rest in short.";
}

std::optional<std::string> ReadAloudSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    const bool page = OneOf(n, {"read this page", "read the page", "read this article", "read the article",
                                "read the web page", "read this web page", "read this website", "read the website",
                                "read me this page", "read me the article", "read me this article",
                                "read this page out", "read this page aloud", "read the page aloud",
                                "read this page out loud", "read the article out loud", "read this story"});
    const bool selection = OneOf(n, {"read this", "read that", "read it", "read this out", "read that out",
                                     "read it out", "read this aloud", "read that aloud", "read it aloud",
                                     "read this out loud", "read that out loud", "read it out loud", "read aloud",
                                     "read the selection", "read the selected text", "read what i selected",
                                     "read what i've selected", "read the highlighted text", "read the text",
                                     "read selection", "read this to me", "read that to me", "read me this"});
    if (!page && !selection) return std::nullopt;

    if (page) {
        auto url = desktop_->BrowserUrl();
        if (!url) {
            spdlog::info("read page: {}", url.error());
            return "Bring the browser to the front with the page open, then ask me again.";
        }
        auto html = fetch_(*url);
        if (!html) {
            spdlog::warn("read page {}: {}", *url, html.error());
            return "Sorry, I couldn't load that page. It may need you to be signed in.";
        }
        std::string text = ArticleText(*html);
        if (text.size() < 80) return "I couldn't find any article text on that page.";
        return Limited(std::move(text));
    }
    auto text = desktop_->SelectedText();
    if (!text) {
        spdlog::warn("read selection: {}", text.error());
        return "Sorry, I couldn't copy the selection.";
    }
    std::string t;
    for (char c : *text) {  // one line: speech treats line breaks as sentence ends anyway
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && (t.empty() || t.back() == ' ')) continue;
        t.push_back(c);
    }
    while (!t.empty() && t.back() == ' ') t.pop_back();
    if (t.empty()) return "Select some text first, then ask me to read it.";
    return Limited(t);
}

}  // namespace hc
