// Dolo's data streams. A stream is a name, a set of schema versions, and a way to build its message. The hub knows
// nothing about any particular stream: adding one means defining it (see app/streams.*) and publishing to it.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <google/protobuf/message.h>

#include "server/outqueue.hpp"
#include "solodolo.pb.h"

namespace dolo {

/// Builds the payload message for one schema version of a stream, or returns nullptr if the stream has no such
/// version. Called at most once per version per publish, and only for versions some client was granted.
using StreamEncoder = std::function<std::shared_ptr<const google::protobuf::Message>(uint32_t version)>;

/// An encoder for a stream that has a single version. `msg` is copied into the encoder, so it outlives the caller.
template <class Msg>
StreamEncoder onlyVersion(uint32_t version, Msg msg) {
    auto shared = std::make_shared<const Msg>(std::move(msg));
    return [shared, version](uint32_t v) -> std::shared_ptr<const google::protobuf::Message> {
        return v == version ? shared : nullptr;
    };
}

struct StreamDefinition {
    std::string name;                 // stable identifier, see isValidStreamName()
    std::string description;          // shown in the catalog and the debug mirror
    std::vector<uint32_t> versions;   // every schema version this stream can encode, strictly ascending, each >= 1
    Delivery delivery = Delivery::Latest;
};

/// Lowercase letters, digits, '_' and '.', starting with a letter, at most 64 characters.
bool isValidStreamName(std::string_view name);

class StreamRegistry {
public:
    /// Throws std::invalid_argument for a bad name, bad versions, or a name that is already defined.
    void add(StreamDefinition def);
    const StreamDefinition* find(std::string_view name) const;
    const std::vector<StreamDefinition>& all() const { return defs_; }

private:
    std::vector<StreamDefinition> defs_;  // in definition order
};

/// For each requested stream that Dolo has, the highest schema version both sides support. Left out: streams Dolo
/// does not have, streams with no common version, a request with no versions, and repeats of a name (the first
/// wins). The result follows the order of the request.
std::vector<solodolo::v1::StreamGrant> negotiate(
    const StreamRegistry& registry, const google::protobuf::RepeatedPtrField<solodolo::v1::StreamRequest>& requests);

}  // namespace dolo
