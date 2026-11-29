#include "SpokenText.hpp"

#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>

namespace hc {

std::string SpokenClockTime(int hour, int minute) {
    if (minute == 0 && hour == 0) return "midnight";
    if (minute == 0 && hour == 12) return "noon";
    const int h12 = hour % 12 == 0 ? 12 : hour % 12;
    const char* half = hour < 12 ? "AM" : "PM";
    if (minute == 0) return std::format("{} {}", h12, half);
    return std::format("{}:{:02} {}", h12, minute, half);
}

std::string WithCommas(double value, int decimals) {
    std::string digits = std::format("{:.{}f}", std::abs(value), decimals);
    const auto dot = digits.find('.');
    std::string whole = digits.substr(0, dot);
    const std::string frac = dot == std::string::npos ? "" : digits.substr(dot);
    std::string grouped;
    for (std::size_t i = 0; i < whole.size(); ++i) {
        if (i > 0 && (whole.size() - i) % 3 == 0) grouped.push_back(',');
        grouped.push_back(whole[i]);
    }
    return (value < 0 && std::abs(value) >= std::pow(10.0, -decimals) / 2 ? "-" : "") + grouped + frac;
}

std::string JoinAnd(const std::vector<std::string>& items) {
    if (items.empty()) return {};
    if (items.size() == 1) return items[0];
    if (items.size() == 2) return items[0] + " and " + items[1];
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += i + 1 == items.size() ? ", and " : ", ";
        out += items[i];
    }
    return out;
}

namespace {

void AppendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x110000) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

}  // namespace

std::string DecodeEntities(std::string_view text) {
    static constexpr std::array<std::pair<std::string_view, unsigned>, 22> kNamed{{
        {"amp", '&'},       {"lt", '<'},        {"gt", '>'},        {"quot", '"'},      {"apos", '\''},
        {"nbsp", ' '},      {"rsquo", 0x2019},  {"lsquo", 0x2018},  {"rdquo", 0x201D},  {"ldquo", 0x201C},
        {"mdash", 0x2014},  {"ndash", 0x2013},  {"hellip", 0x2026}, {"copy", 0xA9},     {"reg", 0xAE},
        {"trade", 0x2122},  {"eacute", 0xE9},   {"egrave", 0xE8},   {"aacute", 0xE1},   {"uuml", 0xFC},
        {"ouml", 0xF6},     {"auml", 0xE4},
    }};
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out.push_back(text[i]);
            continue;
        }
        const auto semi = text.find(';', i);
        if (semi == std::string_view::npos || semi - i > 10) {
            out.push_back('&');
            continue;
        }
        const std::string_view name = text.substr(i + 1, semi - i - 1);
        bool done = false;
        if (name.size() > 1 && name[0] == '#') {
            unsigned cp = 0;
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const std::string_view digits = name.substr(hex ? 2 : 1);
            auto [p, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
            if (ec == std::errc{} && p == digits.data() + digits.size()) {
                AppendUtf8(out, cp == 0xA0 ? ' ' : cp);
                done = true;
            }
        } else {
            for (const auto& [n, cp] : kNamed) {
                if (n == name) {
                    AppendUtf8(out, cp);
                    done = true;
                    break;
                }
            }
        }
        if (done) i = semi;
        else out.push_back('&');
    }
    return out;
}

std::string PlainText(std::string_view html) {
    std::string stripped;
    bool inTag = false;
    for (char c : html) {
        if (c == '<') {
            inTag = true;
            stripped.push_back(' ');
        } else if (c == '>') {
            inTag = false;
        } else if (!inTag) {
            stripped.push_back(c);
        }
    }
    const std::string decoded = DecodeEntities(stripped);
    std::string out;
    for (char c : decoded) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    // "word ." left by tags around punctuation.
    std::string tidy;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i] == ' ' && i + 1 < out.size() && (out[i + 1] == '.' || out[i + 1] == ',' || out[i + 1] == '!' ||
                                                     out[i + 1] == '?' || out[i + 1] == ';' || out[i + 1] == ':')) {
            continue;
        }
        tidy.push_back(out[i]);
    }
    return tidy;
}

std::vector<std::string> Elements(std::string_view doc, std::string_view tag) {
    std::vector<std::string> out;
    const std::string open = "<" + std::string{tag};
    const std::string close = "</" + std::string{tag} + ">";
    for (std::size_t pos = 0;;) {
        pos = doc.find(open, pos);
        if (pos == std::string_view::npos) break;
        const std::size_t after = pos + open.size();
        if (after >= doc.size() || (doc[after] != '>' && doc[after] != ' ' && doc[after] != '\n' && doc[after] != '\t' &&
                                    doc[after] != '/')) {
            pos = after;  // <titles> is not <title>
            continue;
        }
        const auto gt = doc.find('>', after);
        if (gt == std::string_view::npos) break;
        if (doc[gt - 1] == '/') {  // <tag/>
            out.emplace_back();
            pos = gt + 1;
            continue;
        }
        const auto end = doc.find(close, gt + 1);
        if (end == std::string_view::npos) break;
        std::string inner{doc.substr(gt + 1, end - gt - 1)};
        if (const auto cdata = inner.find("<![CDATA["); cdata != std::string::npos &&
                                                         inner.find_first_not_of(" \t\r\n") == cdata) {
            const auto cend = inner.find("]]>", cdata);
            inner = inner.substr(cdata + 9, cend == std::string::npos ? std::string::npos : cend - cdata - 9);
        }
        out.push_back(std::move(inner));
        pos = end + close.size();
    }
    return out;
}

std::string Lowered(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

}  // namespace hc
