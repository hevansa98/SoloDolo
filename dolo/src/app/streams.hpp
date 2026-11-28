// The streams Dolo offers to Solo, and the one place to add another:
//   1. Define the payload message in proto/solodolo/v1/streams/<name>.proto.
//   2. Add one definition to defineAll() and one publish function below.
//   3. Call the publish function where the data is produced (main.cpp).
// Nothing in server/, the Envelope or the handshake changes, and a Solo that does not know the stream ignores it.
// Rules for versions and names: docs/streams.md.
#pragma once

#include "gnss/state.hpp"
#include "server/hub.hpp"
#include "streams/gnss.pb.h"
#include "streams/status.pb.h"
#include "streams/traffic.pb.h"

namespace dolo::streams {

inline constexpr const char* kGnss = "gnss";        // v1: GnssFix
inline constexpr const char* kTraffic = "traffic";  // v1: TrafficSnapshot
inline constexpr const char* kStatus = "status";    // v1: DoloStatus

/// Defines every stream. "gnss" is only offered when a GNSS receiver is configured.
void defineAll(Hub& hub, bool gnssEnabled);

void publishGnss(Hub& hub, const GnssState& state);
void publishTraffic(Hub& hub, solodolo::v1::TrafficSnapshot snapshot);
void publishStatus(Hub& hub, solodolo::v1::DoloStatus status);

}  // namespace dolo::streams
