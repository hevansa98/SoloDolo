#include "server/hub.hpp"

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include <google/protobuf/util/json_util.h>

#include "core/clock.hpp"
#include "core/log.hpp"
#include "io/net.hpp"
#include "server/framing.hpp"

namespace dolo {
namespace pb = solodolo::v1;
namespace {

constexpr double kHelloTimeoutS = 10.0;

}  // namespace

pb::Envelope makeEnvelope() {
    pb::Envelope env;
    env.set_sent_unix_ms(unixMs());
    return env;
}

// One published value. Each form it can take (a StreamData frame per schema version, the debug JSON line) is built
// the first time a client needs it and reused for every other client.
struct Hub::Outgoing {
    const StreamDefinition& def;
    const StreamEncoder& encoder;
    std::map<uint32_t, std::string> frames;  // StreamData frame by version; empty if the stream has no such version
    std::string jsonLine;
    bool jsonBuilt = false;

    const std::string& frame(uint32_t version) {
        const auto it = frames.find(version);
        if (it != frames.end()) return it->second;
        std::string& out = frames[version];
        if (const auto msg = encoder(version)) {
            pb::Envelope env = makeEnvelope();
            pb::StreamData* data = env.mutable_stream();
            data->set_stream(def.name);
            data->set_version(version);
            data->set_payload(msg->SerializeAsString());
            out = Hub::toFrame(env);
        }
        return out;
    }

    // {"sentUnixMs":"...","stream":"gnss","version":1,"data":{...}} for the newest version Dolo can produce.
    const std::string& json() {
        if (jsonBuilt) return jsonLine;
        jsonBuilt = true;
        const uint32_t version = def.versions.back();
        if (const auto msg = encoder(version)) {
            google::protobuf::util::JsonPrintOptions opts;
            opts.add_whitespace = false;
            std::string data;
            if (google::protobuf::util::MessageToJsonString(*msg, &data, opts).ok()) {
                jsonLine = "{\"sentUnixMs\":\"" + std::to_string(unixMs()) + "\",\"stream\":\"" + def.name +
                           "\",\"version\":" + std::to_string(version) + ",\"data\":" + data + "}\n";
            }
        }
        return jsonLine;
    }
};

Hub::Hub(EventLoop& loop) : loop_(loop) {
    // Clients that connect but never send ClientHello are dropped.
    sweepTimer_ = loop_.every(1.0, [this] {
        const double now = monotonicS();
        std::vector<int> stale;
        for (const auto& [fd, c] : conns_) {
            if (!c->debug && !c->helloed && now - c->acceptedAt > kHelloTimeoutS) stale.push_back(fd);
        }
        for (const int fd : stale) {
            LOG_INFO("client fd %d: no ClientHello; closing", fd);
            close(fd);
        }
    });
}

Hub::~Hub() {
    loop_.cancel(sweepTimer_);
    for (const int fd : listenFds_) {
        loop_.remove(fd);
        ::close(fd);
    }
    for (auto& [fd, c] : conns_) {
        loop_.remove(fd);
        ::close(fd);
    }
}

int Hub::listen(const std::string& host, int port) {
    const int fd = listenTcp(host, port);
    listenFds_.push_back(fd);
    loop_.add(fd, EPOLLIN, [this, fd](uint32_t) { accept(fd, false); });
    return boundPort(fd);
}

int Hub::listenDebug(const std::string& host, int port) {
    const int fd = listenTcp(host, port);
    listenFds_.push_back(fd);
    loop_.add(fd, EPOLLIN, [this, fd](uint32_t) { accept(fd, true); });
    return boundPort(fd);
}

void Hub::defineStream(StreamDefinition def) { streams_.add(std::move(def)); }

void Hub::publish(const std::string& stream, StreamEncoder encoder) {
    const StreamDefinition* def = streams_.find(stream);
    if (!def) {
        LOG_WARN("publish to undefined stream '%s' ignored", stream.c_str());
        return;
    }
    if (def->delivery == Delivery::Latest) latest_[stream] = encoder;
    Outgoing value{*def, encoder, {}, {}, false};
    for (auto& [fd, c] : conns_) deliver(*c, value);
}

size_t Hub::clientCount() const {
    size_t n = 0;
    for (const auto& [fd, c] : conns_) n += (!c->debug && c->helloed) ? 1 : 0;
    return n;
}

void Hub::accept(int listenFd, bool debug) {
    for (;;) {
        const int fd = ::accept4(listenFd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) return;  // EAGAIN (drained) or a transient error; level-triggered, so we'll be called again
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        auto c = std::make_unique<Conn>();
        c->fd = fd;
        c->debug = debug;
        c->acceptedAt = monotonicS();
        Conn& ref = *c;
        conns_[fd] = std::move(c);
        loop_.add(fd, EPOLLIN, [this, fd](uint32_t ev) { onEvents(fd, ev); });
        if (debug) {
            LOG_INFO("debug viewer connected (fd %d)", fd);
            queue(ref, "", Delivery::Latest, toJsonLine(serverHello(nullptr)));
            ref.helloed = true;  // debug viewers need no handshake
            for (const StreamDefinition& def : streams_.all()) {
                const auto it = latest_.find(def.name);
                if (it == latest_.end()) continue;
                Outgoing value{def, it->second, {}, {}, false};
                deliver(ref, value);
            }
        }
    }
}

void Hub::onEvents(int fd, uint32_t events) {
    const auto it = conns_.find(fd);
    if (it == conns_.end()) return;
    Conn& c = *it->second;
    if (events & EPOLLOUT) {
        flush(c);
        if (!conns_.count(fd)) return;
    }
    if (events & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
        char buf[8192];
        for (;;) {
            const ssize_t n = recv(fd, buf, sizeof buf, 0);
            if (n > 0) {
                if (!c.debug) c.in.append(buf, static_cast<size_t>(n));  // debug viewers' input is discarded
                continue;
            }
            if (n == 0) {
                LOG_INFO("client fd %d disconnected", fd);
                close(fd);
                return;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            LOG_INFO("client fd %d: %s", fd, std::strerror(errno));
            close(fd);
            return;
        }
        if (!c.debug) readFrames(c);
    }
}

bool Hub::readFrames(Conn& c) {
    const int fd = c.fd;
    std::string payload;
    for (;;) {
        const FrameStatus st = extractFrame(c.in, payload);
        if (st == FrameStatus::NeedMore) return true;
        if (st == FrameStatus::Bad) {
            LOG_WARN("client fd %d: oversized frame; closing", fd);
            close(fd);
            return false;
        }
        pb::Envelope env;
        if (!env.ParseFromString(payload) || !handleEnvelope(c, env)) {
            if (conns_.count(fd)) close(fd);
            return false;
        }
    }
}

bool Hub::handleEnvelope(Conn& c, const pb::Envelope& env) {
    if (c.closeWhenDrained) return true;  // refused; ignore whatever else arrives while the explanation is written
    if (!c.helloed) {
        if (env.payload_case() != pb::Envelope::kClientHello) {
            LOG_WARN("client fd %d: first frame was not ClientHello", c.fd);
            return false;
        }
        const pb::ClientHello& hello = env.client_hello();
        if (hello.protocol_version() != kProtocolVersion) {
            LOG_WARN("client fd %d: unsupported protocol version %u (this Dolo speaks %u)", c.fd, hello.protocol_version(),
                     kProtocolVersion);
            // Say which protocol Dolo speaks before hanging up, so the app can show a reason instead of a dropped link.
            pb::Envelope refusal = makeEnvelope();
            refusal.mutable_server_hello()->set_protocol_version(kProtocolVersion);
            refusal.mutable_server_hello()->set_bridge_version(DOLO_VERSION);
            c.closeWhenDrained = true;
            queue(c, "", Delivery::Latest, toFrame(refusal));
            return true;
        }
        for (const pb::StreamGrant& g : negotiate(streams_, hello.streams())) c.subscribed[g.stream()] = g.version();
        std::string granted;  // "gnss:1 traffic:1": which versions are in use, so old ones can be retired with confidence
        for (const auto& [name, version] : c.subscribed) granted += (granted.empty() ? "" : " ") + name + ":" + std::to_string(version);
        LOG_INFO("client fd %d connected (%s): granted %s (Dolo offers %zu streams)", c.fd, hello.app_version().c_str(),
                 granted.empty() ? "nothing" : granted.c_str(), streams_.all().size());
        queue(c, "", Delivery::Latest, toFrame(serverHello(&c)));
        c.helloed = true;
        // Replay the newest value of each granted stream, so a new client has data immediately.
        for (const StreamDefinition& def : streams_.all()) {
            const auto it = latest_.find(def.name);
            if (it == latest_.end()) continue;
            Outgoing value{def, it->second, {}, {}, false};
            deliver(c, value);
        }
        return true;
    }
    if (env.payload_case() == pb::Envelope::kPing) {
        pb::Envelope pong = makeEnvelope();
        pong.mutable_pong()->set_seq(env.ping().seq());
        queue(c, "", Delivery::Latest, toFrame(pong));
    }
    return true;
}

pb::Envelope Hub::serverHello(const Conn* client) const {
    pb::Envelope env = makeEnvelope();
    pb::ServerHello* h = env.mutable_server_hello();
    h->set_protocol_version(kProtocolVersion);
    h->set_bridge_version(DOLO_VERSION);
    h->set_pps_locked(false);  // no PPS discipline yet
    for (const StreamDefinition& def : streams_.all()) {
        pb::StreamInfo* info = h->add_streams();
        info->set_stream(def.name);
        info->set_description(def.description);
        for (const uint32_t v : def.versions) info->add_versions(v);
    }
    if (client) {
        for (const auto& [name, version] : client->subscribed) {
            pb::StreamGrant* g = h->add_granted();
            g->set_stream(name);
            g->set_version(version);
        }
    }
    return env;
}

void Hub::deliver(Conn& c, Outgoing& value) {
    if (c.dead || !c.helloed) return;
    if (c.debug) {
        const std::string& line = value.json();
        if (!line.empty()) queue(c, value.def.name, value.def.delivery, line);
        return;
    }
    const auto sub = c.subscribed.find(value.def.name);
    if (sub == c.subscribed.end()) return;
    const std::string& frame = value.frame(sub->second);
    if (!frame.empty()) queue(c, value.def.name, value.def.delivery, frame);
}

void Hub::queue(Conn& c, const std::string& stream, Delivery delivery, std::string data) {
    if (c.dead) return;
    c.out.push(stream, delivery, std::move(data));
    flush(c);
}

void Hub::flush(Conn& c) {
    const int fd = c.fd;
    while (!c.out.empty()) {
        const std::string_view pending = c.out.pending();
        const ssize_t n = ::send(fd, pending.data(), pending.size(), MSG_NOSIGNAL);
        if (n > 0) {
            c.out.consumed(static_cast<size_t>(n));
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            loop_.modify(fd, EPOLLIN | EPOLLOUT);
            return;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            markDead(c);
            return;
        }
    }
    loop_.modify(fd, EPOLLIN);
    if (c.closeWhenDrained) markDead(c);  // the explanation is on the wire
}

void Hub::markDead(Conn& c) {
    if (c.dead) return;
    c.dead = true;
    c.out.clear();
    const int fd = c.fd;
    loop_.after(0, [this, fd] { close(fd); });
}

void Hub::close(int fd) {
    if (conns_.erase(fd) == 0) return;
    loop_.remove(fd);
    ::close(fd);
}

std::string Hub::toFrame(const pb::Envelope& env) { return encodeFrame(env.SerializeAsString()); }

std::string Hub::toJsonLine(const pb::Envelope& env) {
    google::protobuf::util::JsonPrintOptions opts;
    opts.add_whitespace = false;
    std::string json;
    (void)google::protobuf::util::MessageToJsonString(env, &json, opts);
    return json + "\n";
}

}  // namespace dolo
