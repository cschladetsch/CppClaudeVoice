// Replies spoken while they are still being written: the HTTP stream, the
// NDJSON / server-sent-event parsers, the speech feed and the assistant.
#include "Anthropic.hpp"
#include "Assistant.hpp"
#include "Http.hpp"
#include "Ollama.hpp"
#include "StreamText.hpp"
#include "Tts.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

std::span<const char> Bytes(std::string_view s) { return {s.data(), s.size()}; }

}  // namespace

TEST(LineSplitter, JoinsLinesAcrossChunks) {
    hc::LineSplitter lines;
    std::vector<std::string> got;
    auto keep = [&](std::string_view line) {
        got.emplace_back(line);
        return true;
    };
    EXPECT_TRUE(lines.Feed(Bytes("{\"a\":"), keep));
    EXPECT_TRUE(got.empty());
    EXPECT_TRUE(lines.Feed(Bytes("1}\r\n{\"b\""), keep));
    EXPECT_TRUE(lines.Feed(Bytes(":2}\n\nlast"), keep));
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0], "{\"a\":1}");
    EXPECT_EQ(got[1], "{\"b\":2}");
    EXPECT_EQ(got[2], "");
    EXPECT_EQ(lines.Rest(), "last");
}

TEST(LineSplitter, StopsWhenAsked) {
    hc::LineSplitter lines;
    int seen = 0;
    EXPECT_FALSE(lines.Feed(Bytes("a\nb\nc\n"), [&](std::string_view) { return ++seen < 2; }));
    EXPECT_EQ(seen, 2);
}

TEST(ThinkFilter, DropsReasoningSplitAcrossPieces) {
    hc::ThinkFilter f;
    std::string out;
    for (std::string_view piece : {"<th", "ink>let me", " think</thi", "nk>The answer", " is 4.", " a < b"}) {
        out += f.Feed(piece);
    }
    out += f.Finish();
    EXPECT_EQ(out, "The answer is 4. a < b");
}

TEST(ThinkFilter, HoldsBackOnlyAPossibleTag) {
    hc::ThinkFilter f;
    EXPECT_EQ(f.Feed("Hello <"), "Hello ");
    EXPECT_EQ(f.Feed("b>"), "<b>");
    EXPECT_EQ(f.Feed("<think>unfinished"), "");
    EXPECT_EQ(f.Finish(), "");
}

TEST(SpeechFeed, SplitsAfterSentencesNotInsideMarkup) {
    using F = hc::SpeechFeed;
    EXPECT_EQ(F::SplitPoint("Hello there. How", 5), 12u);
    EXPECT_EQ(F::SplitPoint("Hi. Ok", 12), std::string_view::npos);  // too short yet
    EXPECT_EQ(F::SplitPoint("Pi is 3.14 and", 1), std::string_view::npos);
    EXPECT_EQ(F::SplitPoint("[[fr:Bonjour. Ca va|bon-jour]] then", 1), std::string_view::npos);
    EXPECT_EQ(F::SplitPoint("One line\nnext", 1), 9u);
}

TEST(SpeechFeed, PassesOnFinishedSentencesAsTheyCome) {
    hc::SpeechFeed feed;
    EXPECT_TRUE(feed.Add("The weather today"));
    EXPECT_TRUE(feed.Add(" is fine. Tomor"));
    EXPECT_EQ(feed.Next(), "The weather today is fine.");
    feed.Add("row it rains");
    feed.Finish();
    EXPECT_EQ(feed.Next(), " Tomorrow it rains");
    EXPECT_EQ(feed.Next(), std::nullopt);
}

TEST(SpeechFeed, CancelStopsTheWriter) {
    hc::SpeechFeed feed;
    feed.Cancel();
    EXPECT_FALSE(feed.Add("more"));
    EXPECT_EQ(feed.Next(), std::nullopt);
}

namespace {

class RecordingSpeech final : public hc::Speech {
public:
    std::vector<std::string> Rendered() {
        std::scoped_lock lock{mutex_};
        return rendered_;
    }

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const std::filesystem::path&) override {
        std::scoped_lock lock{mutex_};
        rendered_.push_back(sentence);
        return {};
    }

private:
    std::mutex mutex_;
    std::vector<std::string> rendered_;
};

bool WaitFor(const std::function<bool()>& done) {
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

}  // namespace

TEST(SayStreamed, FirstSentenceIsRenderedBeforeTheRestIsWritten) {
    RecordingSpeech speech;
    bool renderedEarly = false;
    ASSERT_TRUE(speech.SayStreamed([&](hc::SpeechFeed& feed) {
        feed.Add("The first sentence arrives quickly. And");
        renderedEarly = WaitFor([&] { return !speech.Rendered().empty(); });
        feed.Add(" the second one takes its time to be written.");
    }));
    EXPECT_TRUE(renderedEarly);
    const auto said = speech.Rendered();
    ASSERT_EQ(said.size(), 2u);
    EXPECT_EQ(said[0], "The first sentence arrives quickly.");
    EXPECT_EQ(said[1], "And the second one takes its time to be written.");
}

TEST(SayStreamed, InterruptStopsTheWriter) {
    RecordingSpeech speech;
    std::atomic<bool> refused{false};
    std::jthread stopper([&] {
        WaitFor([&] { return !speech.Rendered().empty(); });
        speech.Interrupt();
    });
    ASSERT_TRUE(speech.SayStreamed([&](hc::SpeechFeed& feed) {
        feed.Add("This is the first thing it says. ");
        for (int i = 0; i < 5000 && !refused; ++i) {
            if (!feed.Add("more words ")) refused = true;
            std::this_thread::sleep_for(1ms);
        }
    }));
    EXPECT_TRUE(refused);
}

TEST(OllamaStream, ParsesLines) {
    auto piece = hc::OllamaClient::ParseStreamLine(R"({"model":"m","message":{"role":"assistant","content":"Hi"},"done":false})");
    EXPECT_EQ(piece.text, "Hi");
    EXPECT_FALSE(piece.done);
    piece = hc::OllamaClient::ParseStreamLine(R"({"model":"m","message":{"content":""},"done":true,"done_reason":"stop"})");
    EXPECT_TRUE(piece.done);
    EXPECT_EQ(piece.doneReason, "stop");
    EXPECT_EQ(hc::OllamaClient::ParseStreamLine(R"({"error":"model not found"})").error, "model not found");
    EXPECT_FALSE(hc::OllamaClient::ParseStreamLine("nope").error.empty());
    EXPECT_EQ(hc::OllamaClient{{}}.BuildRequest(true)["stream"], true);
}

TEST(AnthropicStream, RebuildsTheMessage) {
    hc::AnthropicClient::StreamAssembler a;
    std::string heard;
    auto sink = [&](std::string_view d) {
        heard += d;
        return true;
    };
    const char* events[] = {
        R"({"type":"message_start","message":{"model":"m","role":"assistant","content":[]}})",
        R"({"type":"content_block_start","index":0,"content_block":{"type":"thinking","thinking":""}})",
        R"({"type":"content_block_delta","index":0,"delta":{"type":"thinking_delta","thinking":"hmm"}})",
        R"({"type":"content_block_delta","index":0,"delta":{"type":"signature_delta","signature":"sig"}})",
        R"({"type":"content_block_start","index":1,"content_block":{"type":"text","text":""}})",
        R"({"type":"content_block_delta","index":1,"delta":{"type":"text_delta","text":"Hello"}})",
        R"({"type":"content_block_delta","index":1,"delta":{"type":"text_delta","text":" world."}})",
        R"({"type":"message_delta","delta":{"stop_reason":"end_turn"}})",
    };
    for (const char* e : events) ASSERT_TRUE(a.OnEvent(json::parse(e), sink));
    EXPECT_EQ(heard, "Hello world.");
    const json m = a.Message();
    EXPECT_EQ(m["stop_reason"], "end_turn");
    EXPECT_EQ(m["content"][0]["thinking"], "hmm");
    EXPECT_EQ(m["content"][0]["signature"], "sig");
    auto reply = hc::AnthropicClient::ParseResponse(m);
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->text, "Hello world.");
}

TEST(AnthropicStream, ErrorsAndStops) {
    hc::AnthropicClient::StreamAssembler a;
    EXPECT_FALSE(a.OnEvent(json::parse(R"({"type":"error","error":{"type":"overloaded_error","message":"busy"}})"), {}));
    EXPECT_NE(a.Error().find("busy"), std::string::npos);

    hc::AnthropicClient::StreamAssembler b;
    b.OnEvent(json::parse(R"({"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}})"), {});
    EXPECT_FALSE(b.OnEvent(json::parse(R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"x"}})"),
                           [](std::string_view) { return false; }));
    EXPECT_TRUE(b.Error().empty());
    EXPECT_TRUE(b.SentText());
}

namespace {

/// A loopback server that answers a POST with a few NDJSON lines, slowly.
struct NdjsonServer {
    httplib::Server server;
    int port = 0;
    std::jthread thread;
    explicit NdjsonServer(int status = 200) {
        server.Post("/api/chat", [status](const httplib::Request&, httplib::Response& res) {
            if (status != 200) {
                res.status = status;
                res.set_content(R"({"error":"model not found"})", "application/json");
                return;
            }
            res.set_chunked_content_provider("application/x-ndjson", [](std::size_t, httplib::DataSink& sink) {
                for (std::string_view word : {"The ", "answer ", "is ", "four."}) {
                    const std::string line = json{{"message", {{"content", word}}}, {"done", false}}.dump() + "\n";
                    sink.write(line.data(), line.size());
                    std::this_thread::sleep_for(5ms);
                }
                const std::string last = json{{"message", {{"content", ""}}}, {"done", true}, {"done_reason", "stop"}}.dump() + "\n";
                sink.write(last.data(), last.size());
                sink.done();
                return true;
            });
        });
        port = server.bind_to_any_port("127.0.0.1");
        thread = std::jthread([this] { server.listen_after_bind(); });
        server.wait_until_ready();
    }
    ~NdjsonServer() { server.stop(); }
};

}  // namespace

TEST(OllamaStream, StreamsOverHttp) {
    NdjsonServer srv;
    hc::OllamaClient client{{.baseUrl = std::format("http://127.0.0.1:{}", srv.port), .model = "m"}};
    std::vector<std::string> pieces;
    auto reply = client.AskStreaming("what is 2+2", [&](std::string_view d) {
        pieces.emplace_back(d);
        return true;
    });
    ASSERT_TRUE(reply) << reply.error();
    EXPECT_EQ(reply->text, "The answer is four.");
    EXPECT_EQ(reply->stopReason, "stop");
    EXPECT_EQ(pieces.size(), 4u);
    EXPECT_EQ(client.Turns(), 1u);
}

TEST(OllamaStream, StoppingEarlyKeepsWhatCame) {
    NdjsonServer srv;
    hc::OllamaClient client{{.baseUrl = std::format("http://127.0.0.1:{}", srv.port), .model = "m"}};
    int n = 0;
    auto reply = client.AskStreaming("q", [&](std::string_view) { return ++n < 2; });
    ASSERT_TRUE(reply) << reply.error();
    EXPECT_EQ(reply->text, "The answer");
    EXPECT_EQ(reply->stopReason, "interrupted");
}

TEST(OllamaStream, HttpErrorsAreReported) {
    NdjsonServer srv{404};
    hc::OllamaClient client{{.baseUrl = std::format("http://127.0.0.1:{}", srv.port), .model = "m"}};
    auto reply = client.AskStreaming("q", [](std::string_view) { return true; });
    ASSERT_FALSE(reply);
    EXPECT_NE(reply.error().find("model not found"), std::string::npos);
    EXPECT_EQ(client.Turns(), 0u);
}

namespace {

class StreamingLlm final : public hc::ChatBackend {
public:
    std::expected<hc::ChatReply, std::string> Ask(std::string_view) override {
        return hc::ChatReply{.text = "Whole reply.", .stopReason = "end", .model = "fake"};
    }
    std::expected<hc::ChatReply, std::string> AskStreaming(std::string_view, const hc::TextSink& onText) override {
        std::string text;
        for (std::string_view d : {"Streaming works fine. ", "Every word ", "arrives in turn."}) {
            text += d;
            if (!onText(d)) break;
        }
        return hc::ChatReply{.text = text, .stopReason = "end", .model = "fake"};
    }
    void Remember(std::string_view, std::string_view) override {}
    void Reset() override {}
    [[nodiscard]] std::size_t Turns() const override { return 0; }
    [[nodiscard]] std::string Name() const override { return "Fake"; }
};

}  // namespace

TEST(AssistantStreaming, WebQuestionsShowTheReplyAsItIsWritten) {
    hc::Config config;
    config.skills = false;
    StreamingLlm llm;
    hc::SkillSet skills;
    RecordingSpeech speech;
    hc::Assistant assistant{config, llm, skills, speech, std::nullopt};
    std::mutex m;
    std::vector<std::string> partials;
    assistant.SetEventSink([&](const hc::Assistant::Event& e) {
        std::scoped_lock lock{m};
        if (e.type == "partial") partials.push_back(e.text);
    });
    auto r = assistant.Ask("tell me something", true);
    EXPECT_TRUE(r.streamed);
    EXPECT_EQ(r.text, "Streaming works fine. Every word arrives in turn.");
    EXPECT_EQ(partials.size(), 3u);
    const auto said = speech.Rendered();
    ASSERT_EQ(said.size(), 2u);
    EXPECT_EQ(said[0], "Streaming works fine.");
    EXPECT_EQ(said[1], "Every word arrives in turn.");
}

TEST(AssistantStreaming, SkillAnswersAreSpokenWhole) {
    hc::Config config;
    config.skills = false;
    StreamingLlm llm;
    hc::SkillSet skills;
    RecordingSpeech speech;
    hc::Assistant assistant{config, llm, skills, speech, std::nullopt};
    auto r = assistant.Ask("new conversation", true);
    EXPECT_EQ(r.kind, hc::Assistant::Response::Kind::Reset);
    EXPECT_FALSE(r.streamed);
    EXPECT_EQ(speech.Rendered().size(), 1u);
}
