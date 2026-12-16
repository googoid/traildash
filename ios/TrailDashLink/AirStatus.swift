import Foundation

/// Air bag sensor state and calibration as TrailDash reports it — keep in sync with
/// src/air.cpp (formatStatus, phoneCommand). "key=value" lines, like the settings.
struct AirStatus: Equatable {
    enum Side: String, CaseIterable, Identifiable {
        case left, right
        var id: Self { self }
        var title: String { self == .left ? "Left" : "Right" }
    }

    struct Reading: Equatable {
        var state: String      // "ok" | "wire" | "no_supply" | "over"
        var psi: Double
        var millivolts: Double
        var steady: Bool
        var zeroMillivolts: Double
        var gain: Double

        var isCalibrated: Bool { zeroMillivolts != 500 || gain != 1 }
    }

    /// The sensor box is connected and sending.
    let live: Bool
    let supplyVolts: Double
    /// What the last command did.
    let result: String
    private let readings: [Side: Reading]

    init?(data: Data) {
        let v = DeviceConfig(data: data)
        guard v.has("live") else { return nil }
        live = v.bool("live")
        supplyVolts = (v.number("supply") ?? 0) / 1000
        result = v.string("result")
        var readings: [Side: Reading] = [:]
        for side in Side.allCases {
            let key = side.rawValue
            guard let psi = v.number(key + "_psi"), let mv = v.number(key + "_mv"),
                  let zero = v.number(key + "_zero"), let gain = v.number(key + "_gain") else { return nil }
            readings[side] = Reading(state: v.string(key), psi: psi, millivolts: mv,
                                     steady: v.bool(key + "_steady"), zeroMillivolts: zero, gain: gain)
        }
        self.readings = readings
    }

    subscript(side: Side) -> Reading { readings[side]! }

    /// Pressure can be read and has settled.
    func canCalibrate(_ side: Side) -> Bool { live && self[side].state == "ok" && self[side].steady }

    func problem(_ side: Side) -> String? {
        if !live { return "No sensor" }
        switch self[side].state {
        case "ok": return nil
        case "wire": return "Check wire"
        case "no_supply": return "No supply"
        case "over": return "Over range"
        default: return "Unknown state"
        }
    }
}

enum AirCommand: Equatable {
    case zero(AirStatus.Side)
    case gauge(AirStatus.Side, psi: Double)
    case reset(AirStatus.Side)

    /// The device refuses anything outside this.
    static let gaugeRange = 10.0...100.0

    var data: Data {
        switch self {
        case .zero(let side): Data("zero=\(side.rawValue)".utf8)
        case .gauge(let side, let psi):
            // not localized: the device needs a decimal point
            Data("gauge=\(side.rawValue):\(String(format: "%.1f", locale: Locale(identifier: "en_US_POSIX"), psi))".utf8)
        case .reset(let side): Data("reset=\(side.rawValue)".utf8)
        }
    }

    /// Gauge value as typed, with a decimal point or comma.
    static func parsePsi(_ text: String) -> Double? {
        let t = text.trimmingCharacters(in: .whitespaces).replacingOccurrences(of: ",", with: ".")
        guard let v = Double(t), gaugeRange.contains(v) else { return nil }
        return v
    }

    struct Refused: LocalizedError, Equatable {
        let command: AirCommand
        let result: String

        var errorDescription: String? {
            switch result {
            case "no_reading": return "The sensor has no valid reading. Check its wiring and power."
            case "unsteady": return "The pressure is still changing. Wait until it's steady and try again."
            case "out_of_range":
                if case .zero = command {
                    return "This sensor is too far from zero. Let all the air out of the bag. If it's already empty, the sensor may be faulty."
                }
                return "The gauge and the sensor differ by more than 15 %. Check the gauge value, and that zero was set with the bag empty."
            default: return "TrailDash didn't accept the calibration."
            }
        }
    }

    /// Throws unless the status read after the command says it was done.
    func confirm(_ status: AirStatus?) throws {
        guard let status else { throw DeviceLinkError.timeout }
        guard status.result == "ok" else { throw Refused(command: self, result: status.result) }
    }
}
