#pragma once

#include "Skill.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

struct NewsOptions {
    std::string feed;     // news.feed: an RSS URL; "" = Google News top stories for the region
    std::string region = "AU";  // news.region: Google News edition (AU, US, GB, ...)
    int count = 5;        // news.count: headlines to read
};

/// "what's the news", "headlines", "news about the Ashes", "tech news":
/// headlines from an RSS feed (Google News by default; no key needed).
class NewsSkill final : public ISkill {
public:
    NewsSkill(FetchFn fetch, NewsOptions options) : fetch_(std::move(fetch)), options_(std::move(options)) {}
    std::string_view Name() const override { return "news"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// Item titles from an RSS or Atom feed, without " - Source" tails.
    static std::vector<std::string> Headlines(std::string_view feed);
    /// nullopt: not a news request; "" = top stories; else the topic.
    static std::optional<std::string> ParseTopic(std::string_view request);

private:
    std::string FeedFor(const std::string& topic) const;
    FetchFn fetch_;
    NewsOptions options_;
};

struct StockQuote {
    std::string name;      // "S&P/ASX 200"
    std::string currency;  // "AUD"
    double price = 0;
    double previousClose = 0;
};

/// "how's the ASX today", "what's Apple's share price", "how's bitcoin":
/// prices from Yahoo Finance's public chart API (no key needed).
class StocksSkill final : public ISkill {
public:
    StocksSkill(FetchFn fetch, std::string defaultSymbol) : fetch_(std::move(fetch)), default_(std::move(defaultSymbol)) {}
    std::string_view Name() const override { return "stocks"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// nullopt: not a market question; "" = the default index; else a spoken name.
    static std::optional<std::string> ParseSubject(std::string_view request);
    /// Spoken names of well-known indexes and companies -> ticker; "" if unknown.
    static std::string KnownSymbol(std::string_view name);
    static std::optional<StockQuote> ParseChart(std::string_view json);
    static std::string Describe(const StockQuote& q);

private:
    std::expected<std::string, std::string> Lookup(const std::string& name);
    FetchFn fetch_;
    std::string default_;
};

}  // namespace hc
