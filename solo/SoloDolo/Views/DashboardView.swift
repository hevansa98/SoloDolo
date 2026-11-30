//
//  DashboardView.swift
//  SoloDolo
//
//  Author: photon
//
//  Main dashboard, shown once connected. The connection indicator in the
//  top-left returns to the connect screen when tapped.
//

import SwiftUI
import MapKit

struct DashboardView: View {
    let bridge: BridgeConnection
    @Environment(\.dismiss) private var dismiss
    @AppStorage("trafficRadius") private var radius = 25
    @AppStorage("trafficRadiusUnit") private var radiusUnit = DistanceUnit.nauticalMiles

    private var ownship: Ownship? { Ownship(gps: bridge.gps, lastKnown: bridge.lastKnownPosition) }

    /// Aircraft within the selected radius, nearest first. Aircraft with no known
    /// distance are left out, since they can't be shown to be inside the radius.
    private var aircraftInRange: [NearbyAircraft] {
        let radiusNm = radiusUnit.toNauticalMiles(Double(radius))
        return NearbyAircraft.all(in: bridge.traffic, from: ownship?.coordinate)
            .filter { ($0.distanceNm ?? .infinity) <= radiusNm }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            // Tapping the indicator returns to the connect screen
            Button {
                dismiss()
            } label: {
                ConnectionIndicator(label: "D", status: bridge.status)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityHint("Shows connection settings")
            
            Spacer()

            let inRange = aircraftInRange

            HStack(spacing: 16) {
                TrafficMap(aircraft: inRange, ownship: ownship,
                           radiusMeters: radiusUnit.toMeters(Double(radius)))
                    .dashboardPanel()

                RadiusControl(radius: $radius, unit: $radiusUnit)

                GPSStatusPanel(gps: bridge.gps)
                    .dashboardPanel()
            }

            TrafficPanel(aircraft: Array(inRange.prefix(5)), totalCount: inRange.count)

            Spacer(minLength: 0)
        }
        .padding()
    }
}

private extension View {
    /// Square tile with rounded corners, sized to share its row equally.
    func dashboardPanel() -> some View {
        self
            .aspectRatio(1, contentMode: .fit)
            .clipShape(RoundedRectangle(cornerRadius: 12))
    }
}

#Preview {
    DashboardView(bridge: BridgeConnection())
}
