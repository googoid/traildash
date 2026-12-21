import Foundation

/// Settings changed in the app, on their way to the device (LinkManager makes the writes).
///
/// A change shows in the app at once and is written in the background: one write in flight,
/// later changes merged into the next one, so a dragged slider doesn't queue up dozens of
/// writes. When the writes settle, the settings are read back, so the app shows what the device
/// really applied (it clamps values). Until then a read must not undo what the user just set.
/// tools/test/config_sync_test.swift runs this on the Mac.
struct ConfigSync: Equatable {
    /// Changed locally, not written yet.
    private(set) var pending: [String: String] = [:]
    /// The write in flight.
    private(set) var writing: [String: String]?

    /// Something is still on its way to the device.
    var busy: Bool { writing != nil || !pending.isEmpty }

    mutating func change(_ key: String, _ value: String) { pending[key] = value }

    /// What to write now: everything changed since the last write, once none is in flight.
    /// nil: nothing to send yet. Only ask when the write can go out.
    mutating func nextWrite() -> [String: String]? {
        guard writing == nil, !pending.isEmpty else { return nil }
        writing = pending
        pending = [:]
        return writing
    }

    enum Next: Equatable {
        case write      // more changed meanwhile: send it
        case readBack   // settled: read what the device applied
    }
    /// The device answered the write in flight. A refused one also drops what was waiting
    /// behind it: the read that follows shows the device's values again.
    mutating func finished(failed: Bool) -> Next {
        writing = nil
        if failed { pending = [:] }
        return pending.isEmpty ? .readBack : .write
    }

    /// What the device reports, with the local edits it hasn't confirmed yet on top.
    func merged(_ read: DeviceConfig) -> DeviceConfig {
        var merged = read
        for (key, value) in (writing ?? [:]).merging(pending, uniquingKeysWith: { $1 }) {
            merged.set(key, value)
        }
        return merged
    }

    /// The link is gone: nothing of it will arrive.
    mutating func reset() {
        pending = [:]
        writing = nil
    }
}
