#include "server/streams.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace dolo {
namespace pb = solodolo::v1;

bool isValidStreamName(std::string_view name) {
    if (name.empty() || name.size() > 64 || name.front() < 'a' || name.front() > 'z') return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
    });
}

void StreamRegistry::add(StreamDefinition def) {
    if (!isValidStreamName(def.name)) throw std::invalid_argument("invalid stream name '" + def.name + "'");
    if (find(def.name)) throw std::invalid_argument("stream '" + def.name + "' is already defined");
    if (def.versions.empty() || def.versions.front() == 0 || !std::is_sorted(def.versions.begin(), def.versions.end()) ||
        std::adjacent_find(def.versions.begin(), def.versions.end()) != def.versions.end()) {
        throw std::invalid_argument("stream '" + def.name + "': versions must be strictly ascending and start at 1 or more");
    }
    defs_.push_back(std::move(def));
}

const StreamDefinition* StreamRegistry::find(std::string_view name) const {
    for (const StreamDefinition& d : defs_) {
        if (d.name == name) return &d;
    }
    return nullptr;
}

std::vector<pb::StreamGrant> negotiate(const StreamRegistry& registry,
                                       const google::protobuf::RepeatedPtrField<pb::StreamRequest>& requests) {
    std::vector<pb::StreamGrant> granted;
    std::set<std::string> seen;
    for (const pb::StreamRequest& req : requests) {
        if (!seen.insert(req.stream()).second) continue;
        const StreamDefinition* def = registry.find(req.stream());
        if (!def) continue;
        uint32_t best = 0;
        for (const uint32_t v : req.versions()) {
            if (v > best && std::binary_search(def->versions.begin(), def->versions.end(), v)) best = v;
        }
        if (best == 0) continue;
        pb::StreamGrant g;
        g.set_stream(req.stream());
        g.set_version(best);
        granted.push_back(std::move(g));
    }
    return granted;
}

}  // namespace dolo
