// app/streams: the streams Dolo actually offers, and that each one reaches a client in its own message type.
#include <memory>
#include <set>
#include <string>

#include "app/streams.hpp"
#include "support.hpp"
#include "server/wire.hpp"

using namespace wire;

namespace {

std::set<std::string> offered(const Hub& hub) {
    std::set<std::string> names;
    for (const StreamDefinition& d : hub.streams().all()) names.insert(d.name);
    return names;
}

}  // namespace

TEST(ProductionStreams, AreNamedAndVersionedAsDocumented) {
    EventLoop loop;
    Hub withGnss(loop);
    streams::defineAll(withGnss, true);
    EXPECT_EQ(offered(withGnss), (std::set<std::string>{"gnss", "traffic", "status"}));
    for (const StreamDefinition& d : withGnss.streams().all()) {
        EXPECT_EQ(d.versions, (std::vector<uint32_t>{1})) << d.name;
        EXPECT_FALSE(d.description.empty()) << d.name;
    }

    Hub withoutGnss(loop);
    streams::defineAll(withoutGnss, false);  // no receiver configured: don't advertise what can't be sent
    EXPECT_EQ(offered(withoutGnss), (std::set<std::string>{"traffic", "status"}));
}

TEST(ProductionStreams, ReachAClientAsTheirOwnMessageTypes) {
    runAgainstHub(
        [](Hub& hub, EventLoop& loop) {
            streams::defineAll(hub, true);
            loop.every(0.05, [&hub] {
                solodolo::v1::TrafficSnapshot traffic;
                traffic.set_messages_total(77);
                traffic.add_aircraft()->set_icao_address(0xA1B2C3);
                streams::publishTraffic(hub, traffic);

                GnssState state;
                state.mode = 3;
                state.lat = 33.0448;
                state.lon = -96.9884;
                state.used = 9;
                state.visible = 21;
                streams::publishGnss(hub, state);

                solodolo::v1::DoloStatus status;
                status.set_aircraft_tracked(1);
                status.set_gnss_receiver("test receiver");
                streams::publishStatus(hub, status);
            });
        },
        [](const Ports& ports) {
            const int fd = connectTo(ports.main);
            const auto hello = handshake(fd, {{"gnss", {1}}, {"traffic", {1}}, {"status", {1}}});
            ASSERT_TRUE(hello.has_value());
            EXPECT_EQ(hello->granted_size(), 3);

            bool gnss = false, traffic = false, status = false;
            for (const pb::StreamData& f : readStreamFrames(fd, 30)) {
                EXPECT_EQ(f.version(), 1u);
                if (f.stream() == "gnss") {
                    pb::GnssFix fix;
                    ASSERT_TRUE(fix.ParseFromString(f.payload()));
                    EXPECT_EQ(fix.fix_mode(), pb::FIX_MODE_3D);
                    EXPECT_EQ(fix.satellites_used(), 9u);
                    EXPECT_EQ(fix.satellites_visible(), 21u);
                    gnss = true;
                } else if (f.stream() == "traffic") {
                    pb::TrafficSnapshot snapshot;
                    ASSERT_TRUE(snapshot.ParseFromString(f.payload()));
                    EXPECT_EQ(snapshot.messages_total(), 77u);
                    ASSERT_EQ(snapshot.aircraft_size(), 1);
                    EXPECT_EQ(snapshot.aircraft(0).icao_address(), 0xA1B2C3u);
                    traffic = true;
                } else if (f.stream() == "status") {
                    pb::DoloStatus s;
                    ASSERT_TRUE(s.ParseFromString(f.payload()));
                    EXPECT_EQ(s.gnss_receiver(), "test receiver");
                    status = true;
                }
                if (gnss && traffic && status) break;
            }
            EXPECT_TRUE(gnss);
            EXPECT_TRUE(traffic);
            EXPECT_TRUE(status);
            close(fd);
        });
}
