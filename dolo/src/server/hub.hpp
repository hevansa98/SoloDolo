// Accepts Solo clients (protobuf, :5555) and debug viewers (NDJSON, :5556), and fans Dolo's data streams out to
// them. The hub knows nothing about any particular stream: streams are defined and published by name.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/event_loop.hpp"
#include "server/outqueue.hpp"
#include "server/streams.hpp"
#include "solodolo.pb.h"

namespace dolo {

constexpr uint32_t kProtocolVersion = 2;

solodolo::v1::Envelope makeEnvelope();  // stamped with the current time

class Hub {
public:
    explicit Hub(EventLoop& loop);
    ~Hub();

    // Both return the port actually bound, which differs from `port` only when it is 0 (the OS picks a free one).
    int listen(const std::string& host, int port);       // protobuf clients
    int listenDebug(const std::string& host, int port);  // read-only JSON mirror

    /// Makes a stream available. Throws std::invalid_argument (see StreamRegistry::add).
    void defineStream(StreamDefinition def);

    /// Sends the newest value of a stream to every client subscribed to it. A Latest stream's value is also kept
    /// and replayed to clients that subscribe later. The encoder must stay valid after this call returns.
    void publish(const std::string& stream, StreamEncoder encoder);

    const StreamRegistry& streams() const { return streams_; }  // what this hub offers
    size_t clientCount() const;

private:
    struct Conn {
        int fd;
        bool debug;
        bool helloed = false;
        bool dead = false;  // write failed; closed on the next loop turn so callers' references stay valid
        bool closeWhenDrained = false;  // refused: close as soon as the explanation has been written
        double acceptedAt;
        std::string in;
        OutQueue out;
        std::map<std::string, uint32_t> subscribed;  // stream -> the version granted to this client
    };
    struct Outgoing;  // one published value, encoded at most once per form however many clients receive it

    void accept(int listenFd, bool debug);
    void onEvents(int fd, uint32_t events);
    bool readFrames(Conn& c);  // false if the connection was closed
    bool handleEnvelope(Conn& c, const solodolo::v1::Envelope& env);
    void deliver(Conn& c, Outgoing& value);
    void queue(Conn& c, const std::string& stream, Delivery delivery, std::string data);
    void flush(Conn& c);
    void close(int fd);
    void markDead(Conn& c);
    solodolo::v1::Envelope serverHello(const Conn* client) const;
    static std::string toFrame(const solodolo::v1::Envelope& env);
    static std::string toJsonLine(const solodolo::v1::Envelope& env);

    EventLoop& loop_;
    StreamRegistry streams_;
    std::map<std::string, StreamEncoder> latest_;  // Latest streams only; replayed to a client after its hello
    std::vector<int> listenFds_;
    std::unordered_map<int, std::unique_ptr<Conn>> conns_;
    EventLoop::TimerId sweepTimer_;
};

}  // namespace dolo
