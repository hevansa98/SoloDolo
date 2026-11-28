// server/outqueue: how a slow client's backlog is bounded without letting one stream crowd out another.
#include <string>
#include <vector>

#include "server/outqueue.hpp"
#include "support.hpp"

namespace {

// Writes every frame out completely, in order, and returns what was sent.
std::vector<std::string> drain(OutQueue& q) {
    std::vector<std::string> sent;
    while (!q.empty()) {
        const std::string_view p = q.pending();
        sent.emplace_back(p);
        q.consumed(p.size());
    }
    return sent;
}

}  // namespace

TEST(OutQueue, LatestKeepsOnlyTheNewestUnsentFrameOfAStream) {
    OutQueue q;
    q.push("a", Delivery::Latest, "a1");
    q.push("b", Delivery::Latest, "b1");
    q.push("a", Delivery::Latest, "a2");
    EXPECT_EQ(drain(q), (std::vector<std::string>{"b1", "a2"}));
}

TEST(OutQueue, AFramePartlyWrittenIsNeverDropped) {
    OutQueue q;
    q.push("a", Delivery::Latest, "a1");
    q.consumed(1);  // one byte of "a1" is already on the wire
    q.push("a", Delivery::Latest, "a2");
    EXPECT_EQ(q.size(), 2u);
    EXPECT_EQ(q.pending(), "1");  // the rest of a1 still goes out, so the receiver sees a whole frame
    EXPECT_EQ(drain(q), (std::vector<std::string>{"1", "a2"}));
}

TEST(OutQueue, QueuedStreamsKeepABoundedBacklogAndDropTheOldest) {
    OutQueue q;
    for (int i = 0; i < 12; ++i) q.push("e", Delivery::Queued, numbered("e", i));
    EXPECT_EQ(q.size(), OutQueue::kPerStream);
    const auto sent = drain(q);
    EXPECT_EQ(sent.front(), "e4");
    EXPECT_EQ(sent.back(), "e11");
}

TEST(OutQueue, OneBusyStreamCannotCrowdOutAnother) {
    OutQueue q;
    q.push("state", Delivery::Latest, "state1");
    for (int i = 0; i < 1000; ++i) q.push("events", Delivery::Queued, numbered("e", i));
    const auto sent = drain(q);
    EXPECT_EQ(sent.size(), 1 + OutQueue::kPerStream);
    EXPECT_EQ(sent.front(), "state1");  // survived a thousand frames from another stream
}

TEST(OutQueue, ControlFramesAreNeverReplaced) {
    OutQueue q;
    q.push("", Delivery::Latest, "hello");
    q.push("", Delivery::Latest, "pong1");
    q.push("", Delivery::Latest, "pong2");
    EXPECT_EQ(drain(q), (std::vector<std::string>{"hello", "pong1", "pong2"}));
}

TEST(OutQueue, TotalSizeIsBoundedEvenAcrossManyStreams) {
    OutQueue q;
    const size_t extra = 50;
    for (size_t i = 0; i < OutQueue::kTotal + extra; ++i) q.push(numbered("s", static_cast<int>(i)), Delivery::Latest, numbered("f", static_cast<int>(i)));
    EXPECT_EQ(q.size(), OutQueue::kTotal);
    EXPECT_EQ(drain(q).front(), numbered("f", static_cast<int>(extra)));  // the oldest were dropped first
}
