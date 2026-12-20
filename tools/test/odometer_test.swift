import Foundation

// The cached odometer (Odometer.swift): whose it is, what replaces it, when it is read again.
@main
struct OdometerTest {
    static func main() {
        let t0 = Date(timeIntervalSince1970: 1_800_000_000)
        let car = "A1", other = "B2"
        let saved = OdometerReading(km: 248_890.4, at: t0, device: car)

        // launch: only the remembered TrailDash's own reading is shown
        precondition(OdometerCache.load(saved, for: car) == saved)
        precondition(OdometerCache.load(saved, for: other) == nil)       // paired with another one since
        precondition(OdometerCache.load(saved, for: nil) == nil)         // device forgotten
        precondition(OdometerCache.load(nil, for: car) == nil)
        let legacy = OdometerReading(km: 1000, at: t0, device: nil)      // saved by an older app
        precondition(OdometerCache.load(legacy, for: car) == OdometerReading(km: 1000, at: t0, device: car))
        precondition(OdometerCache.load(legacy, for: nil) == nil)

        // a drive: every reading replaces the last
        let t1 = t0.addingTimeInterval(3600)
        var now = OdometerCache.accept(km: 248_950.1, at: t1, from: car, current: saved)
        precondition(now == OdometerReading(km: 248_950.1, at: t1, device: car))
        // reconnect at start-up: the device says 0 before it has read its card - the km stay
        precondition(OdometerCache.accept(km: 0, at: t1, from: car, current: now) == nil)
        // ... and the real value follows
        now = OdometerCache.accept(km: 248_950.1, at: t1.addingTimeInterval(1), from: car, current: now)
        precondition(now?.km == 248_950.1 && now?.at == t1.addingTimeInterval(1))
        // a new TrailDash really starts at 0, and so does the first reading ever
        precondition(OdometerCache.accept(km: 0, at: t1, from: other, current: now)?.device == other)
        precondition(OdometerCache.accept(km: 0, at: t1, from: car, current: nil)?.km == 0)
        precondition(OdometerCache.accept(km: 0, at: t1, from: car, current: OdometerReading(km: 0, at: t0, device: car)) != nil)
        // the user set it to 0 in the app: that is no placeholder
        precondition(OdometerCache.accept(km: 0, at: t1, from: car, current: now, userSet: true)?.km == 0)
        // a correction downwards (not to 0) is taken as it comes
        precondition(OdometerCache.accept(km: 248_000, at: t1, from: car, current: now)?.km == 248_000)
        // no distance at all
        for bad in [-1.0, .nan, .infinity] {
            precondition(OdometerCache.accept(km: bad, at: t1, from: car, current: now) == nil)
        }

        // reading the settings again for the odometer: by time, not by GPS
        func due(_ seconds: TimeInterval, notifies: Bool = false, ready: Bool = true, busy: Bool = false) -> Bool {
            OdometerRefresh.pollDue(now: t0.addingTimeInterval(seconds), lastPoll: t0, notifies: notifies, ready: ready, busy: busy)
        }
        precondition(!due(59) && !due(60) && due(61))
        precondition(!due(600, notifies: true))    // the firmware sends it by itself
        precondition(!due(600, ready: false))      // settings not read yet (or the link is locked)
        precondition(!due(600, busy: true))        // a settings write is in flight
        precondition(OdometerRefresh.pollDue(now: t0, lastPoll: .distantPast, notifies: false, ready: true, busy: false))
        print("iOS odometer tests passed")
    }
}
