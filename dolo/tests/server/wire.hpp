// A blocking test client for Dolo's wire protocol, plus a harness that runs it against a hub.
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/event_loop.hpp"
#include "server/framing.hpp"
#include "server/hub.hpp"
#include "support.hpp"

namespace wire {

inline void setTimeoutMs(int fd, int ms) {
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
}

inline int connectTo(int port, int timeoutMs = 3000) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0) {
        close(fd);
        return -1;
    }
    setTimeoutMs(fd, timeoutMs);
    return fd;
}

inline bool readExactly(int fd, void* p, size_t n) {
    auto* b = static_cast<char*>(p);
    while (n) {
        const ssize_t r = recv(fd, b, n, 0);
        if (r <= 0) return false;
        b += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

/// One frame, or nullopt on timeout, a closed connection, or an unparsable frame.
inline std::optional<pb::Envelope> readEnvelope(int fd) {
    unsigned char hdr[4];
    if (!readExactly(fd, hdr, 4)) return std::nullopt;
    std::string body((hdr[0] << 24) | (hdr[1] << 16) | (hdr[2] << 8) | hdr[3], '\0');
    if (!readExactly(fd, body.data(), body.size())) return std::nullopt;
    pb::Envelope env;
    if (!env.ParseFromString(body)) return std::nullopt;
    return env;
}

inline void sendEnvelope(int fd, const pb::Envelope& env) {
    const std::string f = dolo::encodeFrame(env.SerializeAsString());
    send(fd, f.data(), f.size(), 0);
}

using Wanted = std::vector<std::pair<std::string, std::vector<uint32_t>>>;  // stream name -> versions we can decode

inline pb::Envelope helloWith(uint32_t protocolVersion, const Wanted& streams = {}) {
    auto env = dolo::makeEnvelope();
    pb::ClientHello* h = env.mutable_client_hello();
    h->set_protocol_version(protocolVersion);
    h->set_app_version("test");
    for (const auto& [name, versions] : streams) {
        pb::StreamRequest* r = h->add_streams();
        r->set_stream(name);
        for (const uint32_t v : versions) r->add_versions(v);
    }
    return env;
}

/// Connects, says hello, and returns the ServerHello (nullopt if the connection closed or answered otherwise).
inline std::optional<pb::ServerHello> handshake(int fd, const Wanted& streams, uint32_t protocolVersion = dolo::kProtocolVersion) {
    sendEnvelope(fd, helloWith(protocolVersion, streams));
    const auto env = readEnvelope(fd);
    if (!env || env->payload_case() != pb::Envelope::kServerHello) return std::nullopt;
    return env->server_hello();
}

/// The next `count` StreamData frames (skipping anything else), or fewer if the connection stalls.
inline std::vector<pb::StreamData> readStreamFrames(int fd, size_t count) {
    std::vector<pb::StreamData> out;
    for (int guard = 0; out.size() < count && guard < 200; ++guard) {
        const auto env = readEnvelope(fd);
        if (!env) break;
        if (env->payload_case() == pb::Envelope::kStream) out.push_back(env->stream());
    }
    return out;
}

/// True if no frame at all arrives within `ms`.
inline bool quietFor(int fd, int ms) {
    setTimeoutMs(fd, ms);
    const bool quiet = !readEnvelope(fd).has_value();
    setTimeoutMs(fd, 3000);
    return quiet;
}

/// The ports a test hub is listening on, chosen by the OS so tests never collide with each other or with other
/// programs (fixed ports can land in the range Linux hands out to outgoing connections).
struct Ports {
    int main;   // protobuf
    int debug;  // JSON mirror
};

/// Runs `client(ports)` on a thread against a hub whose loop runs on this thread. The client must never touch the hub.
/// EXPECT_* and ASSERT_* both work in it: a guard always stops the loop when the client returns, and a 20 s timeout
/// ends a hung test.
template <class Setup, class Client>
void runAgainstHub(Setup&& setup, Client&& client) {
    dolo::EventLoop loop;
    dolo::Hub hub(loop);
    const Ports ports{hub.listen("127.0.0.1", 0), hub.listenDebug("127.0.0.1", 0)};
    setup(hub, loop);
    loop.after(20.0, [&] {
        ADD_FAILURE() << "hub test timed out";
        loop.stop();
    });
    std::thread thread([&] {
        struct StopLoop {
            dolo::EventLoop& loop;
            ~StopLoop() { loop.stop(); }
        } stopLoop{loop};
        client(ports);
    });
    loop.run();
    thread.join();
}

}  // namespace wire
