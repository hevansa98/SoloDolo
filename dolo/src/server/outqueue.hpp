// One client's outgoing frames. Limits are per stream, so a busy stream can never crowd out the others, however
// many streams a client has subscribed to.
#pragma once

#include <deque>
#include <string>
#include <string_view>

namespace dolo {

/// What happens to a stream's unsent frames when the client is too slow to keep up.
enum class Delivery {
    Latest,  // state ("where am I now"): only the newest value matters. A newer frame replaces an unsent older one.
    Queued,  // events: every value matters. A short backlog is kept and the oldest is dropped first.
};

class OutQueue {
public:
    static constexpr size_t kPerStream = 8;  // backlog of one Queued stream
    static constexpr size_t kTotal = 512;    // safety net across all streams

    /// Adds a frame. `stream` is empty for control frames (hello, pong), which are never replaced or limited
    /// per stream. A frame already partly written to the socket is never dropped.
    void push(const std::string& stream, Delivery delivery, std::string frame);

    bool empty() const { return frames_.empty(); }
    size_t size() const { return frames_.size(); }
    std::string_view pending() const;  // the unsent part of the frame being written
    void consumed(size_t n);           // n bytes of pending() were written
    void clear();

private:
    struct Frame {
        std::string stream;
        std::string bytes;
    };
    bool erasable(size_t i) const { return i != 0 || frontSent_ == 0; }
    bool eraseOldest(const std::string* stream);  // false if nothing could be dropped

    std::deque<Frame> frames_;
    size_t frontSent_ = 0;
};

}  // namespace dolo
