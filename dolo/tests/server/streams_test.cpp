// server/streams: stream names, the registry's rules, and version negotiation.
#include <string>
#include <vector>

#include "server/streams.hpp"
#include "support.hpp"

namespace {

StreamDefinition def(const std::string& name, std::vector<uint32_t> versions) {
    return StreamDefinition{.name = name, .description = "test", .versions = std::move(versions)};
}

using Wanted = std::vector<std::pair<std::string, std::vector<uint32_t>>>;

// What the hub would grant a client that asked for `wanted`, as "stream:version" strings in grant order.
std::vector<std::string> grants(const StreamRegistry& registry, const Wanted& wanted) {
    pb::ClientHello hello;
    for (const auto& [name, versions] : wanted) {
        pb::StreamRequest* r = hello.add_streams();
        r->set_stream(name);
        for (const uint32_t v : versions) r->add_versions(v);
    }
    std::vector<std::string> out;
    for (const pb::StreamGrant& g : negotiate(registry, hello.streams())) out.push_back(g.stream() + ":" + std::to_string(g.version()));
    return out;
}

}  // namespace

TEST(StreamNames, AcceptsLowercaseIdentifiersOnly) {
    for (const char* ok : {"gnss", "traffic", "status", "a", "radio.rssi", "imu_raw", "ads_b2"}) EXPECT_TRUE(isValidStreamName(ok)) << ok;
    for (const char* bad : {"", "GNSS", "9lives", "_x", ".x", "has space", "dash-ed", "slash/ed", "ünï"}) EXPECT_FALSE(isValidStreamName(bad)) << bad;
    EXPECT_TRUE(isValidStreamName(std::string(64, 'a')));
    EXPECT_FALSE(isValidStreamName(std::string(65, 'a')));
}

TEST(StreamRegistry, RejectsBadDefinitions) {
    StreamRegistry r;
    EXPECT_NO_THROW(r.add(def("gnss", {1})));
    EXPECT_NO_THROW(r.add(def("traffic", {1, 3, 5})));  // versions need not be consecutive
    EXPECT_THROW(r.add(def("gnss", {2})), std::invalid_argument);       // already defined
    EXPECT_THROW(r.add(def("Bad Name", {1})), std::invalid_argument);
    EXPECT_THROW(r.add(def("none", {})), std::invalid_argument);        // no versions
    EXPECT_THROW(r.add(def("zero", {0, 1})), std::invalid_argument);    // 0 is the proto default, never a version
    EXPECT_THROW(r.add(def("unsorted", {2, 1})), std::invalid_argument);
    EXPECT_THROW(r.add(def("repeated", {1, 1})), std::invalid_argument);
    ASSERT_NE(r.find("traffic"), nullptr);
    EXPECT_EQ(r.find("traffic")->versions, (std::vector<uint32_t>{1, 3, 5}));
    EXPECT_EQ(r.find("missing"), nullptr);
    EXPECT_EQ(r.all().size(), 2u);  // the rejected ones were not added
}

TEST(Negotiate, GrantsTheHighestVersionBothSidesSupport) {
    StreamRegistry r;
    r.add(def("gnss", {1, 2, 3}));
    EXPECT_EQ(grants(r, {{"gnss", {1}}}), (std::vector<std::string>{"gnss:1"}));          // an older client
    EXPECT_EQ(grants(r, {{"gnss", {1, 2, 3}}}), (std::vector<std::string>{"gnss:3"}));    // a current client
    EXPECT_EQ(grants(r, {{"gnss", {3, 1, 2}}}), (std::vector<std::string>{"gnss:3"}));    // order does not matter
    EXPECT_EQ(grants(r, {{"gnss", {2, 7, 9}}}), (std::vector<std::string>{"gnss:2"}));    // a NEWER client: use what both know
}

TEST(Negotiate, LeavesOutWhatCannotBeServed) {
    StreamRegistry r;
    r.add(def("gnss", {1, 2}));
    r.add(def("traffic", {1}));
    EXPECT_TRUE(grants(r, {}).empty());                                // asked for nothing
    EXPECT_TRUE(grants(r, {{"radar", {1}}}).empty());                  // Dolo does not have it (an older Dolo)
    EXPECT_TRUE(grants(r, {{"gnss", {7, 8}}}).empty());                // no version in common (a Dolo that dropped v1)
    EXPECT_TRUE(grants(r, {{"gnss", {}}}).empty());                    // no versions = nothing it can decode
    EXPECT_EQ(grants(r, {{"radar", {1}}, {"traffic", {1}}, {"gnss", {2}}}),
              (std::vector<std::string>{"traffic:1", "gnss:2"}));      // the rest still work, in the client's order
}

TEST(Negotiate, ARepeatedStreamNameUsesTheFirstRequest) {
    StreamRegistry r;
    r.add(def("gnss", {1, 2}));
    EXPECT_EQ(grants(r, {{"gnss", {1}}, {"gnss", {2}}}), (std::vector<std::string>{"gnss:1"}));
}

TEST(Negotiate, ScalesToManyStreams) {
    StreamRegistry r;
    Wanted wanted;
    for (int i = 0; i < 1000; ++i) {
        r.add(def(numbered("stream", i), {1, 2}));
        if (i % 2 == 0) wanted.push_back({numbered("stream", i), {1}});
    }
    EXPECT_EQ(grants(r, wanted).size(), 500u);
}
