#include "skills/NewsSkill.hpp"

#include "Actions.hpp"
#include "Config.hpp"
#include "SpokenText.hpp"
#include "Utterance.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "news",
                   .description = "\"what's the news\", \"headlines\", \"news about ...\" (Google News or your RSS feed)",
                   .summary = "read the news headlines",
                   .group = "News and pictures",
                   .priority = 52,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<NewsSkill>(
                           c.fetch, NewsOptions{.feed = Setting(c.config, "news.feed"),
                                                .region = Setting(c.config, "news.region", "AU"),
                                                .count = SettingInt(c.config, "news.count", 5)});
                   }});

HC_REGISTER_SKILL({.name = "stocks",
                   .description = "\"how's the ASX today\", \"Apple's share price\", \"how's bitcoin\" (Yahoo Finance)",
                   .summary = "check share prices",
                   .group = "News and pictures",
                   .priority = 53,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<StocksSkill>(c.fetch, Setting(c.config, "stocks.default", "^AXJO"));
                   }});

}  // namespace

// --- news -------------------------------------------------------------------

std::vector<std::string> NewsSkill::Headlines(std::string_view feed) {
    std::vector<std::string> out;
    auto items = Elements(feed, "item");
    if (items.empty()) items = Elements(feed, "entry");  // Atom
    for (const auto& item : items) {
        const auto titles = Elements(item, "title");
        if (titles.empty()) continue;
        std::string t = PlainText(DecodeEntities(titles.front()));  // feeds often escape their HTML twice
        if (const auto dash = t.rfind(" - "); dash != std::string::npos && dash > t.size() / 3) t.resize(dash);
        if (t.empty()) continue;
        if (t.back() != '.' && t.back() != '?' && t.back() != '!') t.push_back('.');
        out.push_back(std::move(t));
    }
    return out;
}

std::optional<std::string> NewsSkill::ParseTopic(std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.')) n.pop_back();
    if (OneOf(n, {"news", "the news", "what's the news", "what is the news", "what's in the news", "headlines",
                  "the headlines", "news headlines", "what are the headlines", "what's the latest news", "latest news",
                  "the latest news", "top stories", "what are the top stories", "read me the news",
                  "read me the headlines", "tell me the news", "any news", "what's happening in the world",
                  "what's going on in the world", "give me the news", "today's news", "today's headlines",
                  "what's the news today", "news today", "the news today", "morning news"})) {
        return std::string{};
    }
    static constexpr std::array<std::string_view, 12> kAbout{
        "news about ", "news on ", "headlines about ", "headlines on ", "what's the latest on ", "what's the latest about ",
        "any news about ", "any news on ", "what's the news about ", "what's the news on ", "latest news on ",
        "latest news about "};
    for (auto lead : kAbout) {
        if (const auto at = n.find(lead); at != std::string::npos) {
            std::string topic = n.substr(at + lead.size());
            StripPrefix(topic, "the ");
            if (!topic.empty()) return topic;
        }
    }
    // "tech news", "sports headlines", "the latest business news"
    for (std::string_view tail : {" news", " headlines"}) {
        std::string t = n;
        if (!StripSuffix(t, tail)) continue;
        for (std::string_view lead : {"what's the latest ", "what's the ", "the latest ", "latest ", "read me the ",
                                      "the ", "any "}) {
            if (StripPrefix(t, lead)) break;
        }
        if (!t.empty() && SplitWords(t).size() <= 3 && !AnyWord(t, {"fake", "good", "bad", "what", "who", "how"})) {
            return t == "tech" ? std::string{"technology"} : t;
        }
    }
    return std::nullopt;
}

std::string NewsSkill::FeedFor(const std::string& topic) const {
    const std::string region = options_.region.empty() ? "AU" : options_.region;
    const std::string params = std::format("hl=en-{0}&gl={0}&ceid={0}:en", region);
    if (topic.empty()) {
        return options_.feed.empty() ? std::format("https://news.google.com/rss?{}", params) : options_.feed;
    }
    return std::format("https://news.google.com/rss/search?q={}&{}", UrlEncode(topic), params);
}

std::optional<std::string> NewsSkill::Handle(std::string_view request) {
    const auto topic = ParseTopic(request);
    if (!topic) return std::nullopt;
    auto body = fetch_(FeedFor(*topic));
    if (!body) {
        spdlog::warn("news: {}", body.error());
        return "Sorry, I couldn't get the news right now.";
    }
    auto headlines = Headlines(*body);
    if (headlines.empty()) return topic->empty() ? "I couldn't find any headlines." : std::format("I couldn't find any news about {}.", *topic);
    if (headlines.size() > static_cast<std::size_t>(std::max(1, options_.count))) headlines.resize(static_cast<std::size_t>(std::max(1, options_.count)));
    std::string out = topic->empty() ? "Here are the headlines." : std::format("Here's the latest on {}.", *topic);
    for (const auto& h : headlines) out += " " + h;
    return out;
}

// --- stocks -----------------------------------------------------------------

std::string StocksSkill::KnownSymbol(std::string_view name) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 44> kSymbols{{
        {"asx", "^AXJO"},           {"the asx", "^AXJO"},        {"asx 200", "^AXJO"},       {"all ords", "^AORD"},
        {"all ordinaries", "^AORD"}, {"dow", "^DJI"},            {"dow jones", "^DJI"},      {"the dow", "^DJI"},
        {"nasdaq", "^IXIC"},        {"s&p", "^GSPC"},            {"s&p 500", "^GSPC"},       {"s and p", "^GSPC"},
        {"s and p 500", "^GSPC"},   {"ftse", "^FTSE"},           {"ftse 100", "^FTSE"},      {"nikkei", "^N225"},
        {"hang seng", "^HSI"},      {"dax", "^GDAXI"},           {"bitcoin", "BTC-USD"},     {"ethereum", "ETH-USD"},
        {"gold", "GC=F"},           {"oil", "CL=F"},             {"apple", "AAPL"},          {"microsoft", "MSFT"},
        {"google", "GOOGL"},        {"alphabet", "GOOGL"},       {"amazon", "AMZN"},         {"nvidia", "NVDA"},
        {"tesla", "TSLA"},          {"meta", "META"},            {"facebook", "META"},       {"netflix", "NFLX"},
        {"amd", "AMD"},             {"intel", "INTC"},           {"bhp", "BHP.AX"},          {"commonwealth bank", "CBA.AX"},
        {"cba", "CBA.AX"},          {"csl", "CSL.AX"},           {"telstra", "TLS.AX"},      {"woolworths", "WOW.AX"},
        {"wesfarmers", "WES.AX"},   {"qantas", "QAN.AX"},        {"anz", "ANZ.AX"},          {"westpac", "WBC.AX"},
    }};
    for (const auto& [n, s] : kSymbols) {
        if (n == name) return std::string{s};
    }
    return {};
}

std::optional<std::string> StocksSkill::ParseSubject(std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.')) n.pop_back();
    if (OneOf(n, {"how's the market", "how is the market", "how's the stock market", "how is the stock market",
                  "how are the markets", "how's the market today", "how's the stock market today",
                  "how are the markets today", "how did the market do", "how did the market do today",
                  "stock market", "the market", "markets", "market update"})) {
        return std::string{};
    }
    std::string s = n;
    // Leading question forms.
    for (std::string_view lead : {"how's ", "how is ", "how are ", "how did ", "what's ", "what is ", "what are ",
                                  "check ", "price of ", "the price of ", "stock price of ", "share price of "}) {
        if (StripPrefix(s, lead)) break;
    }
    for (std::string_view lead : {"the price of ", "the share price of ", "the stock price of ", "the value of "}) {
        StripPrefix(s, lead);
    }
    for (std::string_view tail : {" doing today", " doing", " trading at", " at today", " at", " today", " do today",
                                  " do", " worth"}) {
        StripSuffix(s, tail);
    }
    bool marketWords = false;
    for (std::string_view tail : {"'s share price", "'s stock price", " share price", " stock price", " stock",
                                  " shares", " stocks", "'s stock", "'s shares", " price", " index"}) {
        if (StripSuffix(s, tail)) {
            marketWords = true;
            break;
        }
    }
    StripPrefix(s, "the ");
    if (s.ends_with("'s")) s.resize(s.size() - 2);
    if (s.empty()) return std::nullopt;
    if (!KnownSymbol(s).empty()) {
        // "how's the dow" yes; "what's google" is a question for the LLM.
        if (marketWords || !OneOf(s, {"google", "apple", "amazon", "meta", "facebook", "microsoft", "netflix", "intel",
                                      "gold", "oil", "telstra", "qantas", "woolworths", "tesla", "nvidia"})) {
            return s;
        }
    }
    if (marketWords && SplitWords(s).size() <= 4 && !AnyWord(s, {"what", "how", "why", "buy", "sell", "should"})) return s;
    return std::nullopt;
}

std::optional<StockQuote> StocksSkill::ParseChart(std::string_view text) {
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded()) return std::nullopt;
    const auto* result = j.contains("chart") && j["chart"].contains("result") && j["chart"]["result"].is_array() &&
                                 !j["chart"]["result"].empty()
                             ? &j["chart"]["result"][0]
                             : nullptr;
    if (!result || !result->contains("meta")) return std::nullopt;
    const auto& m = (*result)["meta"];
    StockQuote q;
    q.price = m.value("regularMarketPrice", 0.0);
    q.previousClose = m.value("chartPreviousClose", m.value("previousClose", 0.0));
    q.currency = m.value("currency", std::string{});
    q.name = m.value("shortName", m.value("longName", m.value("symbol", std::string{})));
    if (q.price <= 0) return std::nullopt;
    return q;
}

std::string StocksSkill::Describe(const StockQuote& q) {
    const bool index = q.currency.empty() || q.name.find("ASX") != std::string::npos ||
                       q.name.find("Dow") != std::string::npos || q.name.find("NASDAQ") != std::string::npos ||
                       q.name.find("S&P") != std::string::npos || q.name.find("FTSE") != std::string::npos ||
                       q.name.find("Nikkei") != std::string::npos || q.name.find("HANG SENG") != std::string::npos ||
                       q.name.find("DAX") != std::string::npos || q.name.find("ORDINARIES") != std::string::npos;
    const int decimals = q.price >= 1000 ? 0 : 2;
    std::string price = WithCommas(q.price, decimals);
    if (!index) {
        static constexpr std::array<std::pair<std::string_view, std::string_view>, 5> kCurrencies{
            {{"USD", "US dollars"}, {"AUD", "dollars"}, {"GBp", "pence"}, {"EUR", "euros"}, {"JPY", "yen"}}};
        std::string unit = q.currency;
        for (const auto& [code, spoken] : kCurrencies) {
            if (code == q.currency) unit = spoken;
        }
        price += " " + unit;
    }
    std::string out = std::format("{} is at {}", q.name, price);
    if (q.previousClose > 0) {
        const double pct = (q.price - q.previousClose) / q.previousClose * 100;
        if (std::abs(pct) < 0.05) out += ", flat on the day";
        else out += std::format(", {} {:.1f} percent today", pct > 0 ? "up" : "down", std::abs(pct));
    }
    return out + ".";
}

std::expected<std::string, std::string> StocksSkill::Lookup(const std::string& name) {
    if (auto s = KnownSymbol(name); !s.empty()) return s;
    // A plain ticker: "msft", "cba.ax".
    auto body = fetch_(std::format("https://query2.finance.yahoo.com/v1/finance/search?q={}&quotesCount=1&newsCount=0",
                                   UrlEncode(name)));
    if (!body) return std::unexpected(body.error());
    const auto j = nlohmann::json::parse(*body, nullptr, false);
    if (j.is_discarded() || !j.contains("quotes") || !j["quotes"].is_array() || j["quotes"].empty()) {
        return std::unexpected("no match");
    }
    return j["quotes"][0].value("symbol", std::string{});
}

std::optional<std::string> StocksSkill::Handle(std::string_view request) {
    const auto subject = ParseSubject(request);
    if (!subject) return std::nullopt;
    auto symbol = subject->empty() ? std::expected<std::string, std::string>{default_} : Lookup(*subject);
    if (!symbol || symbol->empty()) return std::format("I couldn't find a stock called {}.", *subject);
    auto body = fetch_(std::format("https://query1.finance.yahoo.com/v8/finance/chart/{}?range=1d&interval=1d",
                                   UrlEncode(*symbol)));
    if (!body) {
        spdlog::warn("stocks {}: {}", *symbol, body.error());
        return "Sorry, I couldn't get the market prices right now.";
    }
    const auto quote = ParseChart(*body);
    if (!quote) return "Sorry, I couldn't read the price.";
    return Describe(*quote);
}

}  // namespace hc
