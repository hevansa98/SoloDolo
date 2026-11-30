//
//  TrafficMap.swift
//  SoloDolo
//
//  Author: photon
//
//  Dashboard map: ownship (colored by HDOP quality like the GPS panel, gray
//  for a last known position; hidden until Dolo reports one) and every ADS-B
//  aircraft with a position, drawn pointing along its track.
//

import SwiftUI
import MapKit

struct TrafficMap: View {
    let aircraft: [NearbyAircraft]
    let ownship: Ownship?
    /// Traffic filter radius, drawn as a circle around ownship.
    let radiusMeters: Double
    @State private var camera: MapCameraPosition

    init(aircraft: [NearbyAircraft], ownship: Ownship?, radiusMeters: Double) {
        self.aircraft = aircraft
        self.ownship = ownship
        self.radiusMeters = radiusMeters
        _camera = State(initialValue: Self.region(around: ownship?.coordinate ?? Ownship.defaultMapCenter,
                                                  radiusMeters: radiusMeters))
    }

    /// Frames the whole radius circle with a little margin around it.
    private static func region(around center: CLLocationCoordinate2D, radiusMeters: Double) -> MapCameraPosition {
        let span = radiusMeters * 2.2
        return .region(MKCoordinateRegion(center: center, latitudinalMeters: span, longitudinalMeters: span))
    }

    private func recenter() {
        guard let ownship else { return }
        withAnimation { camera = Self.region(around: ownship.coordinate, radiusMeters: radiusMeters) }
    }

    var body: some View {
        Map(position: $camera) {
            if let ownship {
                MapCircle(center: ownship.coordinate, radius: radiusMeters)
                    .foregroundStyle(ownship.quality.color.opacity(0.08))
                    .stroke(ownship.quality.color, lineWidth: 1.5)

                Annotation(ownship.isCurrent ? "Ownship" : "Ownship (last known)", coordinate: ownship.coordinate) {
                    Circle()
                        .fill(ownship.quality.color)
                        .stroke(.white, lineWidth: 2)
                        .frame(width: 14, height: 14)
                        .shadow(radius: 1)
                }
            }

            ForEach(aircraft) { plane in
                Annotation(plane.displayName, coordinate: plane.coordinate) {
                    AircraftSymbol(trackDeg: plane.trackDeg, onGround: plane.onGround)
                }
            }
        }
        .mapStyle(.standard(pointsOfInterest: .excludingAll))
        .overlay(alignment: .topTrailing) {
            Button("Recenter on Ownship", systemImage: "location.fill", action: recenter)
                .labelStyle(.iconOnly)
                .buttonStyle(.glass)
                .disabled(ownship == nil)
                .padding()
        }
        // Jump to ownship when the first position arrives. Later fixes don't move the
        // camera, so panning around isn't undone every second.
        .onChange(of: ownship == nil, recenter)
        // Refit when the radius changes so the whole circle stays in view.
        .onChange(of: radiusMeters, recenter)
    }
}

/// Plane glyph rotated to the aircraft's track. Gray when on the ground.
private struct AircraftSymbol: View {
    let trackDeg: Float?
    let onGround: Bool

    var body: some View {
        Image(systemName: "airplane")
            .font(.system(size: 18, weight: .semibold))
            .foregroundStyle(onGround ? .gray : .orange)
            // The SF Symbol points east (090°), so subtract 90 to align it with true track
            .rotationEffect(.degrees(Double(trackDeg ?? 90) - 90))
            .shadow(color: .black.opacity(0.4), radius: 1)
    }
}

#Preview {
    TrafficMap(aircraft: NearbyAircraft.all(in: .previewSample, from: Ownship.defaultMapCenter),
               ownship: Ownship(gps: GPSStatus(), lastKnown: Ownship.defaultMapCenter),
               radiusMeters: 25 * 1852)
        .frame(width: 400, height: 400)
}
