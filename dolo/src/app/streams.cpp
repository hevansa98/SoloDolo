#include "app/streams.hpp"

namespace dolo::streams {

void defineAll(Hub& hub, bool gnssEnabled) {
    if (gnssEnabled) {
        hub.defineStream({.name = kGnss, .description = "Ownship position and GNSS health", .versions = {1}});
    }
    hub.defineStream({.name = kTraffic, .description = "ADS-B aircraft with range and bearing from ownship", .versions = {1}});
    hub.defineStream({.name = kStatus, .description = "Dolo's own health", .versions = {1}});
}

void publishGnss(Hub& hub, const GnssState& state) { hub.publish(kGnss, onlyVersion(1, state.toProto())); }

void publishTraffic(Hub& hub, solodolo::v1::TrafficSnapshot snapshot) {
    hub.publish(kTraffic, onlyVersion(1, std::move(snapshot)));
}

void publishStatus(Hub& hub, solodolo::v1::DoloStatus status) { hub.publish(kStatus, onlyVersion(1, std::move(status))); }

}  // namespace dolo::streams
