#include "server/outqueue.hpp"

namespace dolo {

void OutQueue::push(const std::string& stream, Delivery delivery, std::string frame) {
    if (!stream.empty()) {
        if (delivery == Delivery::Latest) {
            for (size_t i = frames_.size(); i-- > 0;) {
                if (frames_[i].stream == stream && erasable(i)) frames_.erase(frames_.begin() + static_cast<long>(i));
            }
        } else {
            size_t count = 0;
            for (const Frame& f : frames_) count += f.stream == stream ? 1 : 0;
            while (count >= kPerStream && eraseOldest(&stream)) --count;
        }
    }
    while (frames_.size() >= kTotal && eraseOldest(nullptr)) {
    }
    frames_.push_back({stream, std::move(frame)});
}

bool OutQueue::eraseOldest(const std::string* stream) {
    for (size_t i = 0; i < frames_.size(); ++i) {
        if (erasable(i) && (!stream || frames_[i].stream == *stream)) {
            frames_.erase(frames_.begin() + static_cast<long>(i));
            return true;
        }
    }
    return false;
}

std::string_view OutQueue::pending() const {
    if (frames_.empty()) return {};
    return std::string_view(frames_.front().bytes).substr(frontSent_);
}

void OutQueue::consumed(size_t n) {
    frontSent_ += n;
    if (!frames_.empty() && frontSent_ >= frames_.front().bytes.size()) {
        frames_.pop_front();
        frontSent_ = 0;
    }
}

void OutQueue::clear() {
    frames_.clear();
    frontSent_ = 0;
}

}  // namespace dolo
