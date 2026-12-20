import Foundation

/// TrailDash's odometer as last read, and which TrailDash it was read from. Kept across
/// launches: at the pump the ignition (and TrailDash) is off, but a fill-up still gets the km.
struct OdometerReading: Equatable {
    var km: Double
    var at: Date
    /// The device's identifier; nil for a reading saved before the app kept it.
    var device: String?
}

enum OdometerCache {
    /// The saved reading, if it belongs to the TrailDash remembered now. A reading without a
    /// device (saved by an older app) goes to that one; another device's km are not shown.
    static func load(_ saved: OdometerReading?, for device: String?) -> OdometerReading? {
        guard var saved, let device else { return nil }
        if saved.device == nil { saved.device = device }
        return saved.device == device ? saved : nil
    }

    /// A value the device just sent: the reading to keep, or nil to keep the one there is.
    /// Refused: what is no distance, and a 0 from a device that was further before. A
    /// TrailDash answers 0 until it has read its card, and counts from 0 without one; the km
    /// never go back to 0 by themselves. (`userSet`: the user typed this value in the app.)
    static func accept(km: Double, at: Date, from device: String, current: OdometerReading?,
                       userSet: Bool = false) -> OdometerReading? {
        guard km.isFinite, km >= 0 else { return nil }
        if km == 0, !userSet, let current, current.device == device, current.km > 0 { return nil }
        return OdometerReading(km: km, at: at, device: device)
    }
}

enum OdometerRefresh {
    static let interval: TimeInterval = 60

    /// Whether to read the settings again now, for the odometer. Not on firmware that sends
    /// the odometer by itself, not while settings are loading or being written, and at most
    /// once per `interval`. Asked on every GPS fix and by a timer, so it works with location
    /// denied too.
    static func pollDue(now: Date, lastPoll: Date, notifies: Bool, ready: Bool, busy: Bool) -> Bool {
        !notifies && ready && !busy && now.timeIntervalSince(lastPoll) > interval
    }
}
