import Foundation

// Settings on their way to the device (ios/TrailDashLink/ConfigSync.swift) and callers waiting
// for a read (ReadWaiters.swift).
@MainActor
final class Counter { var count = 0 }

@main
struct ConfigSyncTest {
    @MainActor
    static func main() async {
        // ---- one write in flight; what changes meanwhile goes out together afterwards
        var sync = ConfigSync()
        precondition(!sync.busy && sync.nextWrite() == nil)
        sync.change("backlight", "60")
        precondition(sync.busy)
        precondition(sync.nextWrite() == ["backlight": "60"])
        precondition(sync.nextWrite() == nil)             // still in flight
        sync.change("backlight", "55")                    // the slider is dragged on
        sync.change("backlight", "50")
        sync.change("buzzer", "0")
        precondition(sync.nextWrite() == nil)
        precondition(sync.finished(failed: false) == .write)
        precondition(sync.nextWrite() == ["backlight": "50", "buzzer": "0"])   // the last value only
        precondition(sync.finished(failed: false) == .readBack)
        precondition(!sync.busy && sync.nextWrite() == nil)

        // ---- a read in between doesn't undo what the user just set
        let device = DeviceConfig(data: Data("backlight=85\nbuzzer=1\nredline=5000\n".utf8))
        sync.change("backlight", "40")
        precondition(sync.merged(device).string("backlight") == "40")          // waiting
        _ = sync.nextWrite()
        sync.change("redline", "4500")
        let shown = sync.merged(device)
        precondition(shown.string("backlight") == "40")                        // in flight
        precondition(shown.string("redline") == "4500")                        // waiting behind it
        precondition(shown.string("buzzer") == "1")                            // untouched: the device's
        // changed again while its write is in flight: the newer value shows
        sync.change("backlight", "30")
        precondition(sync.merged(device).string("backlight") == "30")
        precondition(sync.finished(failed: false) == .write)
        precondition(sync.nextWrite() == ["backlight": "30", "redline": "4500"])
        precondition(sync.finished(failed: false) == .readBack)
        // settled: the device's own (clamped) values show
        precondition(sync.merged(device) == device)

        // ---- a refused write drops what waited behind it too: the device's values come back
        sync.change("speed_correction", "50")
        _ = sync.nextWrite()
        sync.change("fuel", "petrol")
        precondition(sync.finished(failed: true) == .readBack)
        precondition(!sync.busy && sync.merged(device) == device)

        // ---- the link dropped: nothing of it is sent on the next connection
        sync.change("log", "0")
        _ = sync.nextWrite()
        sync.change("buzzer", "0")
        sync.reset()
        precondition(!sync.busy && sync.nextWrite() == nil && sync == ConfigSync())

        // ---- waiting for a read: everyone gets the next answer
        let reads = ReadWaiters<Int>()
        let started = Counter()
        let first = Task { @MainActor in await reads.next { started.count += 1 } }
        let second = Task { @MainActor in await reads.next { started.count += 1 } }
        while started.count < 2 { await Task.yield() }
        reads.finish(7)
        let answers = [await first.value, await second.value]
        precondition(answers == [7, 7] && reads.isEmpty)
        // a failed read gives nil at once, and never an older answer
        let failed = await reads.next { reads.finish(nil) }
        precondition(failed == nil)
        // an answer that never comes: nil after the timeout
        let began = Date()
        let late = await reads.next(timeout: 0.2) {}
        precondition(late == nil && Date().timeIntervalSince(began) >= 0.15 && reads.isEmpty)
        // ... and the timeout of a read that was answered doesn't end a later one early
        let quick = await reads.next(timeout: 0.2) { reads.finish(1) }
        let slow = Task { @MainActor in await reads.next(timeout: 5) {} }
        try? await Task.sleep(nanoseconds: 400_000_000)
        reads.finish(2)
        let slowAnswer = await slow.value
        precondition(quick == 1 && slowAnswer == 2)

        print("iOS settings sync and read waiter tests passed")
    }
}
