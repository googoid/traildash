import Foundation

/// The decisions of the Bluetooth link that don't need Bluetooth to be made (LinkManager makes
/// the calls). tools/test/link_test.swift runs them on the Mac.

/// Counts connections. Whatever was started on one (a command, a read, pairing, Set Level)
/// keeps its number and must find it unchanged to count: a link that dropped and came back,
/// or another TrailDash, is a different connection even if it answers the same question.
struct LinkGeneration: Equatable {
    private(set) var current = 0
    /// A connection began, or ended.
    @discardableResult
    mutating func advance() -> Int {
        current += 1
        return current
    }
    func isCurrent(_ generation: Int) -> Bool { generation == current }
}

enum LinkPolicy {
    /// From connecting until the link is settled (usable, or known to be locked).
    static let setupDeadline: TimeInterval = 10
    /// Before connecting again after a set-up that failed.
    static let retryDelay: TimeInterval = 2

    /// Callbacks carry the peripheral they are about. One that isn't the current device (the one
    /// forgotten a moment ago, a connect that came through late) must change nothing here.
    static func isCurrent(_ id: UUID, current: UUID?) -> Bool { id == current }

    enum Restored: Equatable { case connect, drop, scan }
    /// Bluetooth came on. iOS may have handed a peripheral back (state restoration), also one
    /// from before the user switched the link off: that one is let go, not connected.
    static func poweredOn(enabled: Bool, hasPeripheral: Bool) -> Restored {
        if !enabled { return hasPeripheral ? .drop : .scan }   // (scanning itself checks `enabled`)
        return hasPeripheral ? .connect : .scan
    }

    enum Discovery: Equatable { case proceed, retry }
    /// After service and characteristic discovery. An error, or no TrailDash service or GPS
    /// characteristic, is a failed discovery - not old firmware, which has both. Proceeding
    /// would show a connected device that can do nothing.
    static func discovery(failed: Bool, serviceFound: Bool, navFound: Bool) -> Discovery {
        !failed && serviceFound && navFound ? .proceed : .retry
    }

    /// The set-up deadline fired for the connection numbered `generation`: connect again?
    /// Only if that connection is still the one, still up, and never settled - a callback that
    /// should have come (discovery, the pairing answer, the first settings read) did not.
    static func setupTimedOut(generation: Int, current: LinkGeneration, connected: Bool, settled: Bool) -> Bool {
        current.isCurrent(generation) && connected && !settled
    }
}
