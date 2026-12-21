import Foundation

/// Callers waiting for one fresh read of a characteristic (LinkManager: settings, air bag
/// sensors, pairing).
///
/// A Bluetooth read answer carries no request ID, so everyone waiting gets the next answer.
/// One that never comes ends as nil after `timeout`: a failed read must never confirm an
/// action from old data. tools/test/config_sync_test.swift runs this on the Mac.
@MainActor
final class ReadWaiters<Value> {
    private var waiting: [UUID: CheckedContinuation<Value?, Never>] = [:]

    var isEmpty: Bool { waiting.isEmpty }

    /// Wait for the next answer. `start` asks for the read once this caller is registered
    /// (it may call `finish` itself, when the read can't even be started).
    func next(timeout: TimeInterval = 3, start: () -> Void) async -> Value? {
        await withCheckedContinuation { continuation in
            let id = UUID()
            waiting[id] = continuation
            Task { [weak self] in
                try? await Task.sleep(nanoseconds: UInt64(timeout * 1_000_000_000))
                self?.waiting.removeValue(forKey: id)?.resume(returning: nil)
            }
            start()
        }
    }

    /// The answer came (nil: the read failed, or the link is gone).
    func finish(_ value: Value?) {
        let waiters = waiting
        waiting.removeAll()
        for waiter in waiters.values { waiter.resume(returning: value) }
    }
}
