// Skills that talk to web APIs (news, stocks, Spotify, Home Assistant,
// calendar, Gmail), against canned responses.
#include "FakeDesktop.hpp"

#include "OAuth.hpp"
#include "skills/CalendarSkill.hpp"
#include "skills/HomeAssistantSkill.hpp"
#include "skills/NewsSkill.hpp"
#include "skills/SpotifySkill.hpp"

#include <gtest/gtest.h>

#include <map>

namespace {

using namespace std::chrono_literals;
using hc::test::FakeDesktop;
using Strings = std::vector<std::string>;

/// Answers requests by URL prefix and remembers what was asked.
struct FakeWeb {
    std::vector<std::pair<std::string, hc::HttpResponse>> routes;  // url prefix -> response
    std::vector<hc::WebRequest> seen;
    hc::WebFn Fn() {
        return [this](const hc::WebRequest& r) -> std::expected<hc::HttpResponse, std::string> {
            seen.push_back(r);
            const hc::HttpResponse* best = nullptr;
            std::size_t bestLen = 0;
            for (const auto& [prefix, resp] : routes) {
                const std::string key = prefix.starts_with("PUT ") || prefix.starts_with("POST ") ? prefix : "GET " + prefix;
                const std::string asked = r.method + " " + r.url;
                if (asked.starts_with(key) && key.size() > bestLen) {
                    best = &resp;
                    bestLen = key.size();
                }
            }
            if (!best) return hc::HttpResponse{404, "{}"};
            return *best;
        };
    }
    void On(std::string prefix, int status, std::string body) { routes.emplace_back(std::move(prefix), hc::HttpResponse{status, std::move(body)}); }
};

hc::OAuthService Service(std::string name, std::string tokenUrl) {
    return hc::OAuthService{.name = std::move(name), .authUrl = "https://auth", .tokenUrl = std::move(tokenUrl), .scopes = "",
                            .extraAuthParams = "", .clientId = "id", .clientSecret = "secret", .refreshToken = "refresh"};
}

hc::ClockSource UtcClock(std::chrono::system_clock::time_point now) {
    return {.now = [now] { return now; },
            .local = [](std::chrono::system_clock::time_point t) {
                const auto day = std::chrono::floor<std::chrono::days>(t);
                const std::chrono::year_month_day ymd{day};
                const std::chrono::hh_mm_ss hms{std::chrono::floor<std::chrono::seconds>(t - day)};
                std::tm tm{};
                tm.tm_year = static_cast<int>(ymd.year()) - 1900;
                tm.tm_mon = static_cast<int>(static_cast<unsigned>(ymd.month())) - 1;
                tm.tm_mday = static_cast<int>(static_cast<unsigned>(ymd.day()));
                tm.tm_hour = static_cast<int>(hms.hours().count());
                tm.tm_min = static_cast<int>(hms.minutes().count());
                tm.tm_wday = static_cast<int>(std::chrono::weekday{day}.c_encoding());
                return tm;
            }};
}

// --- OAuth --------------------------------------------------------------------

TEST(OAuth, RefreshesOnceAndCaches) {
    FakeWeb web;
    web.On("POST https://token", 200, R"({"access_token":"A1","expires_in":3600})");
    auto now = std::make_shared<std::chrono::steady_clock::time_point>();
    hc::OAuthToken token{Service("spotify", "https://token"), web.Fn(), [now] { return *now; }};
    EXPECT_TRUE(token.Configured());
    EXPECT_EQ(token.Get(), "A1");
    EXPECT_EQ(token.Get(), "A1");
    EXPECT_EQ(web.seen.size(), 1u);
    EXPECT_NE(web.seen[0].body.find("grant_type=refresh_token"), std::string::npos);
    EXPECT_NE(web.seen[0].body.find("refresh_token=refresh"), std::string::npos);
    *now += 2h;
    EXPECT_EQ(token.Get(), "A1");
    EXPECT_EQ(web.seen.size(), 2u);
    EXPECT_EQ(hc::FormEncode({{"a b", "c&d"}}), "a+b=c%26d");
}

// --- news and stocks ---------------------------------------------------------------

TEST(News, ParsesAndReads) {
    EXPECT_EQ(hc::NewsSkill::ParseTopic("what's the news"), std::string{});
    EXPECT_EQ(hc::NewsSkill::ParseTopic("any news about the Ashes?"), "ashes");
    EXPECT_EQ(hc::NewsSkill::ParseTopic("tech news"), "technology");
    EXPECT_EQ(hc::NewsSkill::ParseTopic("what's the latest sports news"), "sports");
    EXPECT_FALSE(hc::NewsSkill::ParseTopic("what's fake news"));
    EXPECT_FALSE(hc::NewsSkill::ParseTopic("what's the weather"));

    const std::string rss = R"(<rss><channel><title>Google News</title>
<item><title>Rates held steady - ABC News</title></item>
<item><title><![CDATA[Storm hits coast &amp; city - The Age]]></title></item>
<item><title>Third story</title></item></channel></rss>)";
    EXPECT_EQ(hc::NewsSkill::Headlines(rss), (Strings{"Rates held steady.", "Storm hits coast & city.", "Third story."}));
    std::string asked;
    hc::NewsSkill skill{[&](const std::string& url) -> std::expected<std::string, std::string> {
                            asked = url;
                            return rss;
                        },
                        {.feed = {}, .region = "AU", .count = 2}};
    EXPECT_EQ(skill.Handle("headlines"), "Here are the headlines. Rates held steady. Storm hits coast & city.");
    EXPECT_EQ(asked, "https://news.google.com/rss?hl=en-AU&gl=AU&ceid=AU:en");
    EXPECT_EQ(skill.Handle("news about the Melbourne Cup"), "Here's the latest on melbourne cup. Rates held steady. Storm hits coast & city.");
    EXPECT_EQ(asked, "https://news.google.com/rss/search?q=melbourne+cup&hl=en-AU&gl=AU&ceid=AU:en");
}

TEST(Stocks, ParsesAndDescribes) {
    EXPECT_EQ(hc::StocksSkill::ParseSubject("how's the ASX today"), "asx");
    EXPECT_EQ(hc::StocksSkill::ParseSubject("how's the market"), std::string{});
    EXPECT_EQ(hc::StocksSkill::ParseSubject("what's bitcoin at"), "bitcoin");
    EXPECT_EQ(hc::StocksSkill::ParseSubject("what's apple's share price"), "apple");
    EXPECT_EQ(hc::StocksSkill::ParseSubject("how are nvidia shares doing"), "nvidia");
    EXPECT_FALSE(hc::StocksSkill::ParseSubject("what's google"));
    EXPECT_FALSE(hc::StocksSkill::ParseSubject("what's the price of milk"));
    EXPECT_FALSE(hc::StocksSkill::ParseSubject("how's the weather"));
    EXPECT_EQ(hc::StocksSkill::KnownSymbol("asx"), "^AXJO");

    const auto q = hc::StocksSkill::ParseChart(
        R"({"chart":{"result":[{"meta":{"currency":"AUD","symbol":"^AXJO","shortName":"S&P/ASX 200","regularMarketPrice":8452.3,"chartPreviousClose":8401.9}}]}})");
    ASSERT_TRUE(q);
    EXPECT_EQ(hc::StocksSkill::Describe(*q), "S&P/ASX 200 is at 8,452, up 0.6 percent today.");
    EXPECT_EQ(hc::StocksSkill::Describe({.name = "Apple Inc.", .currency = "USD", .price = 231.5, .previousClose = 235}),
              "Apple Inc. is at 231.50 US dollars, down 1.5 percent today.");
    std::string asked;
    hc::StocksSkill skill{[&](const std::string& url) -> std::expected<std::string, std::string> {
                              asked = url;
                              return R"({"chart":{"result":[{"meta":{"currency":"USD","shortName":"Bitcoin USD","regularMarketPrice":91234,"chartPreviousClose":91234}}]}})";
                          },
                          "^AXJO"};
    EXPECT_EQ(skill.Handle("what's bitcoin at"), "Bitcoin USD is at 91,234 US dollars, flat on the day.");
    EXPECT_EQ(asked, "https://query1.finance.yahoo.com/v8/finance/chart/BTC-USD?range=1d&interval=1d");
}

// --- Spotify -------------------------------------------------------------------------

TEST(Spotify, Parses) {
    using K = hc::SpotifyRequest::Kind;
    auto r = hc::ParseSpotifyRequest("play some jazz");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->kind, K::Any);
    EXPECT_EQ(r->query, "jazz");
    r = hc::ParseSpotifyRequest("play my Discover Weekly");
    EXPECT_EQ(r->kind, K::MyPlaylist);
    EXPECT_EQ(r->query, "discover weekly");
    r = hc::ParseSpotifyRequest("play so what by miles davis on spotify");
    EXPECT_EQ(r->kind, K::Track);
    EXPECT_EQ(r->query, "so what");
    EXPECT_EQ(r->artist, "miles davis");
    EXPECT_EQ(hc::ParseSpotifyRequest("play songs by taylor swift")->kind, K::Artist);
    EXPECT_EQ(hc::ParseSpotifyRequest("play the album kind of blue")->kind, K::Album);
    EXPECT_EQ(hc::ParseSpotifyRequest("play a chill playlist")->kind, K::Playlist);
    EXPECT_FALSE(hc::ParseSpotifyRequest("play"));
    EXPECT_FALSE(hc::ParseSpotifyRequest("play the music"));
    EXPECT_FALSE(hc::ParseSpotifyRequest("play the next song"));
    EXPECT_FALSE(hc::ParseSpotifyRequest("what's playing"));
}

TEST(Spotify, WithoutKeysOpensASearch) {
    FakeWeb web;
    auto desktop = std::make_shared<FakeDesktop>();
    hc::OAuthService s = Service("spotify", "https://token");
    s.refreshToken.clear();
    hc::SpotifySkill skill{hc::OAuthToken{s, web.Fn()}, web.Fn(), desktop};
    EXPECT_EQ(skill.Handle("play some jazz"), "I've searched Spotify for jazz. Sign me in to Spotify and I can play it directly.");
    EXPECT_EQ(desktop->Calls(), Strings{"open:spotify:search:jazz"});
    EXPECT_TRUE(web.seen.empty());
}

TEST(Spotify, PlaysThroughTheApi) {
    FakeWeb web;
    web.On("POST https://token", 200, R"({"access_token":"T","expires_in":3600})");
    web.On("https://api.spotify.com/v1/search", 200,
           R"({"artists":{"items":[{"name":"Jazz Cartel","uri":"spotify:artist:1"}]},
               "playlists":{"items":[null,{"name":"Jazz Classics","uri":"spotify:playlist:9"}]},
               "tracks":{"items":[{"name":"Jazz","uri":"spotify:track:3","artists":[{"name":"Someone"}]}]}})");
    web.On("PUT https://api.spotify.com/v1/me/player/play", 404, R"({"error":{"reason":"NO_ACTIVE_DEVICE"}})");
    web.On("https://api.spotify.com/v1/me/player/devices", 200, R"({"devices":[{"id":"pc1","type":"Computer"}]})");
    web.On("PUT https://api.spotify.com/v1/me/player/play?device_id=pc1", 204, "");
    auto desktop = std::make_shared<FakeDesktop>();
    hc::SpotifySkill skill{hc::OAuthToken{Service("spotify", "https://token"), web.Fn()}, web.Fn(), desktop,
                           [](std::chrono::milliseconds) {}};
    EXPECT_EQ(skill.Handle("play some jazz"), "Playing Jazz by Someone.");  // the exact title wins over a playlist
    const auto& play = web.seen.back();
    EXPECT_EQ(play.method, "PUT");
    EXPECT_EQ(play.body, R"({"uris":["spotify:track:3"]})");
    EXPECT_EQ(play.headers.front().value, "Bearer T");
}

// --- Home Assistant -------------------------------------------------------------------------

const char* kStates = R"([
  {"entity_id":"light.kitchen_1","state":"off","attributes":{"friendly_name":"Kitchen Light 1"}},
  {"entity_id":"light.kitchen_2","state":"off","attributes":{"friendly_name":"Kitchen Light 2"}},
  {"entity_id":"switch.kitchen_kettle","state":"off","attributes":{"friendly_name":"Kitchen Kettle"}},
  {"entity_id":"light.lounge_lamp","state":"on","attributes":{"friendly_name":"Lounge Lamp"}},
  {"entity_id":"scene.movie_night","state":"scening","attributes":{"friendly_name":"Movie Night"}},
  {"entity_id":"sensor.bedroom_temperature","state":"21.46","attributes":{"friendly_name":"Bedroom Temperature","unit_of_measurement":"°C"}},
  {"entity_id":"sun.sun","state":"above_horizon","attributes":{"friendly_name":"Sun"}}
])";

TEST(HomeAssistant, ParsesCommands) {
    using K = hc::HaCommand::Kind;
    auto c = hc::ParseHaCommand("turn on the kitchen lights");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->kind, K::On);
    EXPECT_EQ(c->target, "kitchen lights");
    EXPECT_EQ(hc::ParseHaCommand("turn the lounge lamp off")->kind, K::Off);
    c = hc::ParseHaCommand("dim the lounge lamp to 30 percent");
    EXPECT_EQ(c->kind, K::Brightness);
    EXPECT_EQ(c->percent, 30);
    EXPECT_EQ(c->target, "lounge lamp");
    EXPECT_EQ(hc::ParseHaCommand("dim the lounge lamp")->step, -30);
    EXPECT_EQ(hc::ParseHaCommand("activate movie night")->kind, K::Activate);
    c = hc::ParseHaCommand("what's the temperature in the bedroom");
    EXPECT_EQ(c->kind, K::Query);
    EXPECT_EQ(c->attribute, "temperature");
    EXPECT_EQ(c->target, "bedroom");
    EXPECT_FALSE(hc::ParseHaCommand("tell me a joke"));
}

TEST(HomeAssistant, MatchesEntities) {
    const auto all = hc::HomeAssistantSkill::ParseStates(kStates);
    ASSERT_EQ(all.size(), 7u);
    const Strings any;
    auto ids = [](const std::vector<hc::HaEntity>& v) {
        Strings out;
        for (const auto& e : v) out.push_back(e.id);
        return out;
    };
    EXPECT_EQ(ids(hc::MatchEntities(all, "kitchen lights", {"light", "switch"})), (Strings{"light.kitchen_1", "light.kitchen_2"}));
    EXPECT_EQ(ids(hc::MatchEntities(all, "kitchen light 2", {"light"})), Strings{"light.kitchen_2"});
    EXPECT_EQ(ids(hc::MatchEntities(all, "the lamp in the lounge", {"light"})), Strings{"light.lounge_lamp"});
    EXPECT_EQ(ids(hc::MatchEntities(all, "all the lights", {"light"})).size(), 3u);
    EXPECT_TRUE(hc::MatchEntities(all, "what's the sun made of", {}, false).empty());
}

TEST(HomeAssistant, CallsServices) {
    FakeWeb web;
    web.On("https://ha.local/api/states", 200, kStates);
    web.On("POST https://ha.local/api/services/", 200, "[]");
    hc::HomeAssistantSkill skill{"https://ha.local/", "tok", web.Fn()};
    EXPECT_EQ(skill.Handle("turn on the kitchen lights"), "Turned on Kitchen Light 1 and Kitchen Light 2.");
    const auto& call = web.seen.back();
    EXPECT_EQ(call.url, "https://ha.local/api/services/light/turn_on");
    EXPECT_EQ(call.body, R"({"entity_id":["light.kitchen_1","light.kitchen_2"]})");
    EXPECT_EQ(call.headers.front().value, "Bearer tok");
    EXPECT_EQ(skill.Handle("dim the lounge lamp to 30%"), "Lounge Lamp set to 30 percent.");
    EXPECT_EQ(web.seen.back().body, R"({"brightness_pct":30,"entity_id":["light.lounge_lamp"]})");
    EXPECT_EQ(skill.Handle("activate movie night"), "Movie Night activated.");
    EXPECT_EQ(skill.Handle("what's the bedroom temperature"), "Bedroom Temperature is 21.5 degrees.");
    EXPECT_EQ(skill.Handle("turn on the garage light"), "I couldn't find garage light in Home Assistant.");
    EXPECT_EQ(skill.Handle("turn on dark mode"), std::nullopt);
    EXPECT_EQ(skill.Handle("turn on the night light"), std::nullopt);
    EXPECT_EQ(skill.Handle("what's the sun made of"), std::nullopt);

    hc::HomeAssistantSkill unset{"", "", web.Fn()};
    EXPECT_NE(unset.Handle("turn on the lights")->find("isn't set up"), std::string::npos);
    EXPECT_EQ(unset.Handle("turn off the computer"), std::nullopt);
}

// --- calendar and email ----------------------------------------------------------------------

TEST(Calendar, ParsesIcsWithRepeats) {
    const std::string ics =
        "BEGIN:VCALENDAR\r\n"
        "BEGIN:VEVENT\r\nUID:a\r\nSUMMARY:Stand-up\r\nDTSTART;TZID=Australia/Melbourne:20261102T090000\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR\r\nEXDATE;TZID=Australia/Melbourne:20261130T090000\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:b\r\nSUMMARY:Lunch with\r\n  Sam\r\nDTSTART:20261201T013000Z\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:c\r\nSUMMARY:Birthday\r\nDTSTART;VALUE=DATE:20261201\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:d\r\nSUMMARY:Cancelled\r\nSTATUS:CANCELLED\r\nDTSTART:20261201T100000\r\nEND:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    const std::tm nov30{.tm_sec = 0, .tm_min = 0, .tm_hour = 0, .tm_mday = 30, .tm_mon = 10, .tm_year = 126,
                        .tm_wday = 1, .tm_yday = 0, .tm_isdst = 0};
    const std::int64_t from = hc::LocalMinutes(nov30);
    const auto plus11 = [](std::int64_t utc) { return utc + 11 * 60; };
    auto events = hc::ParseIcs(ics, from, from + 3 * 1440, plus11);
    Strings titles;
    for (const auto& e : events) titles.push_back(e.title);
    // Mon 30 Nov stand-up is excluded; Tue 1 Dec has lunch (12:30 local) and the birthday; Wed 2 Dec stand-up.
    EXPECT_EQ(titles, (Strings{"Birthday", "Lunch with Sam", "Stand-up"}));
    EXPECT_EQ(events[1].start - (from + 1440), 12 * 60 + 30);
    EXPECT_TRUE(events[0].allDay);
}

TEST(Calendar, QueriesAndDescribes) {
    using K = hc::CalendarQuery::Kind;
    EXPECT_EQ(hc::ParseCalendarQuery("what's on today", 0)->dayOffset, 0);
    EXPECT_EQ(hc::ParseCalendarQuery("what's on my calendar tomorrow", 0)->dayName, "tomorrow");
    EXPECT_EQ(hc::ParseCalendarQuery("do I have any meetings on Friday", 0)->dayOffset, 5);
    EXPECT_EQ(hc::ParseCalendarQuery("what's my next meeting", 0)->kind, K::Next);
    EXPECT_FALSE(hc::ParseCalendarQuery("what's on tv tonight", 0));
    EXPECT_FALSE(hc::ParseCalendarQuery("what's on the menu", 0));
    EXPECT_EQ(hc::CalendarSkill::Describe({}, "today"), "Nothing on your calendar today.");
    EXPECT_EQ(hc::CalendarSkill::Describe({{.title = "Gym", .start = 18 * 60, .allDay = false},
                                           {.title = "Stand-up", .start = 9 * 60, .allDay = false},
                                           {.title = "Payday", .start = 0, .allDay = true}},
                                          "tomorrow"),
              "You have 3 things tomorrow: Payday, all day, Stand-up at 9 AM, and Gym at 6 PM.");
}

TEST(Calendar, ReadsALink) {
    FakeWeb web;
    web.On("https://cal.example/basic.ics", 200,
           "BEGIN:VEVENT\nSUMMARY:Dentist\nDTSTART:20261129T143000\nEND:VEVENT\n"
           "BEGIN:VEVENT\nSUMMARY:Breakfast\nDTSTART:20261129T070000\nEND:VEVENT\n"
           "BEGIN:VEVENT\nSUMMARY:Footy\nDTSTART:20261130T190000\nEND:VEVENT\n");
    hc::OAuthService g = Service("google", "https://token");
    g.refreshToken.clear();
    const auto now = std::chrono::sys_days{std::chrono::year{2026} / 11 / 29} + 9h;  // Sunday 9 AM
    hc::CalendarSkill skill{hc::OAuthToken{g, web.Fn()}, {"webcal://cal.example/basic.ics"}, web.Fn(), UtcClock(now)};
    EXPECT_EQ(skill.Handle("what's on today"), "Today you have Dentist at 2:30 PM.");  // breakfast is over
    EXPECT_EQ(skill.Handle("what's on tomorrow"), "Tomorrow you have Footy at 7 PM.");
    EXPECT_EQ(skill.Handle("what's my next appointment"), "Your next event is Dentist, today at 2:30 PM.");
    EXPECT_EQ(web.seen.front().url, "https://cal.example/basic.ics");

    hc::CalendarSkill none{hc::OAuthToken{g, web.Fn()}, {}, web.Fn(), UtcClock(now)};
    EXPECT_NE(none.Handle("what's on today")->find("isn't set up"), std::string::npos);
}

TEST(Email, ReadsUnreadMail) {
    EXPECT_EQ(hc::EmailSkill::SenderName("\"Sam Smith\" <sam@example.com>"), "Sam Smith");
    EXPECT_EQ(hc::EmailSkill::SenderName("sam@example.com"), "sam");
    FakeWeb web;
    web.On("POST https://token", 200, R"({"access_token":"G","expires_in":3600})");
    web.On("https://gmail.googleapis.com/gmail/v1/users/me/messages?", 200,
           R"({"messages":[{"id":"m1"},{"id":"m2"}],"resultSizeEstimate":4})");
    web.On("https://gmail.googleapis.com/gmail/v1/users/me/messages/m1", 200,
           R"({"snippet":"See you at 7","payload":{"headers":[{"name":"From","value":"Sam Smith <sam@x.com>"},{"name":"Subject","value":"Dinner Friday"}]}})");
    web.On("https://gmail.googleapis.com/gmail/v1/users/me/messages/m2", 200,
           R"({"snippet":"Run failed","payload":{"headers":[{"name":"From","value":"GitHub <noreply@github.com>"},{"name":"Subject","value":"CI failed"}]}})");
    hc::EmailSkill skill{hc::OAuthToken{Service("google", "https://token"), web.Fn()}, web.Fn()};
    EXPECT_EQ(skill.Handle("do I have any new email"),
              "You have 4 new emails. From Sam Smith: Dinner Friday. From GitHub: CI failed.");
    EXPECT_NE(web.seen[1].url.find("q=in%3Ainbox+is%3Aunread"), std::string::npos);
    EXPECT_EQ(skill.Handle("send an email to Sam"), std::nullopt);
    EXPECT_EQ(skill.Handle("what is email"), std::nullopt);
}

}  // namespace
