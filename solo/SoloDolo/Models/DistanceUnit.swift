//
//  DistanceUnit.swift
//  SoloDolo
//
//  Units the traffic radius filter can be entered in.
//

import Foundation

enum DistanceUnit: String, CaseIterable, Identifiable {
    case nauticalMiles
    case kilometers
    case miles

    var id: Self { self }

    /// Short label for the unit picker, e.g. "nm".
    var abbreviation: String {
        switch self {
        case .nauticalMiles: "nm"
        case .kilometers: "km"
        case .miles: "mi"
        }
    }

    /// Converts a distance in this unit to nautical miles, the unit NearbyAircraft uses.
    func toNauticalMiles(_ value: Double) -> Double {
        Measurement(value: value, unit: unitLength).converted(to: .nauticalMiles).value
    }

    /// Converts a distance in this unit to meters, the unit MapKit uses.
    func toMeters(_ value: Double) -> Double {
        Measurement(value: value, unit: unitLength).converted(to: .meters).value
    }

    private var unitLength: UnitLength {
        switch self {
        case .nauticalMiles: .nauticalMiles
        case .kilometers: .kilometers
        case .miles: .miles
        }
    }
}
