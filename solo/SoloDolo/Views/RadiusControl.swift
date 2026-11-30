//
//  RadiusControl.swift
//  SoloDolo
//
//  Dashboard row that sets how far from ownship ADS-B traffic is shown:
//  a stepper for the radius and a menu for its unit.
//

import SwiftUI

struct RadiusControl: View {
    @Binding var radius: Int
    @Binding var unit: DistanceUnit

    static let range = 5...500
    static let step = 5

    var body: some View {
        // Narrow column so it fits between the map and GPS tiles
        VStack(spacing: 12) {
            Text("Traffic radius")
                .font(.headline)
                .multilineTextAlignment(.center)

            Text(radius, format: .number)
                .font(.title.weight(.semibold))
                .monospacedDigit()
                .accessibilityHidden(true)

            Stepper("Radius", value: $radius, in: Self.range, step: Self.step)
                .labelsHidden()
                .accessibilityValue("\(radius) \(unit.abbreviation)")

            Picker("Unit", selection: $unit) {
                ForEach(DistanceUnit.allCases) { unit in
                    Text(unit.abbreviation).tag(unit)
                }
            }
            .pickerStyle(.menu)
        }
        .fixedSize(horizontal: true, vertical: false)
        .padding()
        .background(Color(.secondarySystemBackground), in: RoundedRectangle(cornerRadius: 12))
    }
}

#Preview {
    @Previewable @State var radius = 25
    @Previewable @State var unit = DistanceUnit.nauticalMiles
    RadiusControl(radius: $radius, unit: $unit)
        .padding()
}
