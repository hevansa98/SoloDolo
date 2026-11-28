// server/: length-prefixed framing, and the hub's handshake, stream negotiation, replay and debug mirror over real sockets.
#include <set>
#include <stdexcept>
#include <string>

#include "server/framing.hpp"
#include "server/hub.hpp"
#include "support.hpp"
#include "server/wire.hpp"

using namespace wire;

namespace {

// A stand-in stream with two versions of different payload types: v1 is a Ping, v2 is a Pong, both carrying `n`.
StreamEncoder echoEncoder(uint32_t n) {
    return [n](uint32_t version) -> std::shared_ptr<const google::protobuf::Message> {
        if (version == 1) {
            auto m = std::make_shared<pb::Ping>();
            m->set_seq(n);
            return m;
        }
        if (version == 2) {
            auto m = std::make_shared<pb::Pong>();
            m->set_seq(n);
            return m;
        }
        return nullptr;
    };
}

StreamDefinition define(std::string name, std::vector<uint32_t> versions, Delivery delivery = Delivery::Latest) {
    return StreamDefinition{.name = std::move(name), .description = "test stream", .versions = std::move(versions), .delivery = delivery};
}

constexpr int kManyStreams = 300;

std::set<std::string> catalogNames(const pb::ServerHello& hello) {
    std::set<std::string> names;
    for (const pb::StreamInfo& s : hello.streams()) names.insert(s.stream());
    return names;
}

std::string readLine(int fd) {
    std::string line;
    char c;
    while (recv(fd, &c, 1, 0) == 1) {
        if (c == '\n') break;
        line += c;
    }
    return line;
}

}  // namespace

TEST(Framing, EncodesAndExtractsFrames) {
    EXPECT_EQ(encodeFrame("abc"), std::string("\x00\x00\x00\x03" "abc", 7));
    EXPECT_THROW(encodeFrame(std::string(kMaxFrameBytes + 1, 'x')), std::length_error);

    std::string buf = encodeFrame("one") + encodeFrame("two") + std::string("\x00\x00", 2), out;
    EXPECT_EQ(extractFrame(buf, out), FrameStatus::Frame);
    EXPECT_EQ(out, "one");
    EXPECT_EQ(extractFrame(buf, out), FrameStatus::Frame);
    EXPECT_EQ(out, "two");
    EXPECT_EQ(extractFrame(buf, out), FrameStatus::NeedMore);  // a length prefix with no body yet
    std::string huge("\x00\x10\x00\x01", 4);  // 1 MiB + 1
    EXPECT_EQ(extractFrame(huge, out), FrameStatus::Bad);
}

TEST(Hub, EachClientGetsTheHighestVersionItCanDecodeAndNothingElse) {
    runAgainstHub(
        [](Hub& hub, EventLoop& loop) {
            hub.defineStream(define("echo", {1, 2}));
            hub.defineStream(define("other", {1}));
            hub.defineStream(define("extra", {1, 2, 3}));  // a stream no client below knows about
            auto counter = std::make_shared<uint32_t>(0);
            loop.every(0.05, [&hub, counter] {
                ++*counter;
                hub.publish("echo", echoEncoder(*counter));
                hub.publish("other", echoEncoder(*counter));
                hub.publish("extra", echoEncoder(*counter));
            });
        },
        [](const Ports& ports) {
            // An older Solo: understands echo v1 only.
            const int a = connectTo(ports.main);
            const auto helloA = handshake(a, {{"echo", {1}}});
            ASSERT_TRUE(helloA.has_value());
            EXPECT_EQ(helloA->protocol_version(), 2u);
            EXPECT_FALSE(helloA->bridge_version().empty());
            EXPECT_EQ(catalogNames(*helloA), (std::set<std::string>{"echo", "other", "extra"}));  // the catalog lists everything
            ASSERT_EQ(helloA->granted_size(), 1);
            EXPECT_EQ(helloA->granted(0).stream(), "echo");
            EXPECT_EQ(helloA->granted(0).version(), 1u);

            // A newer Solo: understands echo v1 and v2, a stream this Dolo lacks, and a version of "other" it lacks.
            const int b = connectTo(ports.main);
            const auto helloB = handshake(b, {{"echo", {1, 2}}, {"nope", {1}}, {"other", {7}}});
            ASSERT_TRUE(helloB.has_value());
            ASSERT_EQ(helloB->granted_size(), 1);
            EXPECT_EQ(helloB->granted(0).stream(), "echo");
            EXPECT_EQ(helloB->granted(0).version(), 2u);

            // A Solo that asks for nothing.
            const int c = connectTo(ports.main);
            const auto helloC = handshake(c, {});
            ASSERT_TRUE(helloC.has_value());
            EXPECT_EQ(helloC->granted_size(), 0);
            EXPECT_EQ(helloC->streams_size(), 3);

            // Both versions of the same stream flow at the same time, each decodable by the client that asked.
            const auto framesA = readStreamFrames(a, 4);
            ASSERT_EQ(framesA.size(), 4u);
            for (const pb::StreamData& f : framesA) {
                EXPECT_EQ(f.stream(), "echo");  // never "other" or "extra"
                EXPECT_EQ(f.version(), 1u);
                pb::Ping ping;
                EXPECT_TRUE(ping.ParseFromString(f.payload()));
                EXPECT_GT(ping.seq(), 0u);
            }
            const auto framesB = readStreamFrames(b, 4);
            ASSERT_EQ(framesB.size(), 4u);
            for (const pb::StreamData& f : framesB) {
                EXPECT_EQ(f.stream(), "echo");
                EXPECT_EQ(f.version(), 2u);
                pb::Pong pong;
                EXPECT_TRUE(pong.ParseFromString(f.payload()));
                EXPECT_GT(pong.seq(), 0u);
            }
            EXPECT_TRUE(quietFor(c, 300));  // it asked for nothing, so it is sent nothing
            close(a);
            close(b);
            close(c);
        });
}

TEST(Hub, ReplaysTheLatestValueOfStateStreamsButNotEvents) {
    runAgainstHub(
        [](Hub& hub, EventLoop& loop) {
            hub.defineStream(define("echo", {1, 2}));
            hub.defineStream(define("events", {1}, Delivery::Queued));
            hub.publish("echo", echoEncoder(41));
            hub.publish("echo", echoEncoder(42));   // only the newest is kept
            hub.publish("events", echoEncoder(7));  // an event that happened before anyone was listening
            loop.after(0.6, [&hub] { hub.publish("events", echoEncoder(9)); });
        },
        [](const Ports& ports) {
            const int fd = connectTo(ports.main);
            ASSERT_TRUE(handshake(fd, {{"echo", {2}}, {"events", {1}}}).has_value());
            const auto first = readStreamFrames(fd, 1);
            ASSERT_EQ(first.size(), 1u);
            EXPECT_EQ(first[0].stream(), "echo");  // replayed on subscribe, so Solo has data immediately
            pb::Pong pong;
            EXPECT_TRUE(pong.ParseFromString(first[0].payload()));
            EXPECT_EQ(pong.seq(), 42u);
            EXPECT_TRUE(quietFor(fd, 300));  // the old event is gone: events are not replayed

            const auto live = readStreamFrames(fd, 1);  // but a new event is delivered
            ASSERT_EQ(live.size(), 1u);
            EXPECT_EQ(live[0].stream(), "events");
            pb::Ping ping;
            EXPECT_TRUE(ping.ParseFromString(live[0].payload()));
            EXPECT_EQ(ping.seq(), 9u);
            close(fd);
        });
}

TEST(Hub, RefusesClientsThatCannotSpeakTheProtocol) {
    runAgainstHub(
        [](Hub&, EventLoop&) {},
        [](const Ports& ports) {
            // An older protocol: told which protocol Dolo speaks (so the app can say why), then hung up on.
            int bad = connectTo(ports.main);
            EXPECT_GE(bad, 0);
            sendEnvelope(bad, helloWith(1));
            const auto refusal = readEnvelope(bad);
            ASSERT_TRUE(refusal.has_value());
            ASSERT_EQ(refusal->payload_case(), pb::Envelope::kServerHello);
            EXPECT_EQ(refusal->server_hello().protocol_version(), 2u);
            EXPECT_EQ(refusal->server_hello().streams_size(), 0);  // it is not offered anything
            EXPECT_EQ(refusal->server_hello().granted_size(), 0);
            EXPECT_FALSE(readEnvelope(bad));                       // and then the connection is closed
            close(bad);

            // Something other than a hello first.
            bad = connectTo(ports.main);
            auto ping = makeEnvelope();
            ping.mutable_ping()->set_seq(1);
            sendEnvelope(bad, ping);
            EXPECT_FALSE(readEnvelope(bad));
            close(bad);

            // An oversized frame.
            bad = connectTo(ports.main);
            const unsigned char huge[4] = {0x00, 0x10, 0x00, 0x01};
            send(bad, huge, 4, 0);
            EXPECT_FALSE(readEnvelope(bad));
            close(bad);

            // The right protocol works, and a Ping is answered.
            const int ok = connectTo(ports.main);
            ASSERT_TRUE(handshake(ok, {}).has_value());
            auto p = makeEnvelope();
            p.mutable_ping()->set_seq(42);
            sendEnvelope(ok, p);
            const auto pong = readEnvelope(ok);
            ASSERT_TRUE(pong.has_value());
            EXPECT_EQ(pong->payload_case(), pb::Envelope::kPong);
            EXPECT_EQ(pong->pong().seq(), 42u);
            close(ok);
        });
}

TEST(Hub, TheNumberOfStreamsIsNotALimit) {
    runAgainstHub(
        [](Hub& hub, EventLoop& loop) {
            for (int i = 0; i < kManyStreams; ++i) hub.defineStream(define(numbered("s", i), {1}));
            auto counter = std::make_shared<uint32_t>(0);
            loop.every(0.05, [&hub, counter] {
                ++*counter;
                for (int i = 0; i < kManyStreams; ++i) hub.publish(numbered("s", i), echoEncoder(*counter));
            });
        },
        [](const Ports& ports) {
            const int fd = connectTo(ports.main);
            const auto hello = handshake(fd, {{"s7", {1}}, {"s250", {1}}, {"s9999", {1}}});
            ASSERT_TRUE(hello.has_value());
            EXPECT_EQ(hello->streams_size(), kManyStreams);  // the whole catalog fits in the hello
            EXPECT_EQ(hello->granted_size(), 2);
            for (const pb::StreamData& f : readStreamFrames(fd, 8)) EXPECT_TRUE(f.stream() == "s7" || f.stream() == "s250") << f.stream();
            close(fd);
        });
}

TEST(Hub, DebugMirrorShowsEveryStreamAsReadableJson) {
    runAgainstHub(
        [](Hub& hub, EventLoop& loop) {
            hub.defineStream(define("echo", {1, 2}));
            auto counter = std::make_shared<uint32_t>(0);
            loop.every(0.05, [&hub, counter] { hub.publish("echo", echoEncoder(++*counter)); });
        },
        [](const Ports& ports) {
            const int fd = connectTo(ports.debug);
            const std::string hello = readLine(fd);
            EXPECT_NE(hello.find("\"serverHello\""), std::string::npos) << hello;
            EXPECT_NE(hello.find("\"stream\":\"echo\""), std::string::npos) << hello;  // the catalog
            std::string data;
            for (int i = 0; i < 20 && data.find("\"data\"") == std::string::npos; ++i) data = readLine(fd);
            EXPECT_NE(data.find("\"stream\":\"echo\",\"version\":2,\"data\":{\"seq\":"), std::string::npos) << data;  // newest version
            close(fd);
        });
}
