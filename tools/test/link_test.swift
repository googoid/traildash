import Foundation

// The Bluetooth link's decisions (ios/TrailDashLink/LinkPolicy.swift).
@main
struct LinkTest {
    static func main() {
        // ---- Bluetooth comes on, with or without a peripheral handed back by iOS
        precondition(LinkPolicy.poweredOn(enabled: true, hasPeripheral: true) == .connect)
        precondition(LinkPolicy.poweredOn(enabled: true, hasPeripheral: false) == .scan)
        // the link was switched off in the app: a restored connection is let go, never used
        precondition(LinkPolicy.poweredOn(enabled: false, hasPeripheral: true) == .drop)
        precondition(LinkPolicy.poweredOn(enabled: false, hasPeripheral: false) == .scan)

        // ---- discovery: anything short of the service and its GPS characteristic is a failure
        precondition(LinkPolicy.discovery(failed: false, serviceFound: true, navFound: true) == .proceed)
        precondition(LinkPolicy.discovery(failed: true, serviceFound: true, navFound: true) == .retry)
        precondition(LinkPolicy.discovery(failed: false, serviceFound: false, navFound: false) == .retry)
        precondition(LinkPolicy.discovery(failed: false, serviceFound: true, navFound: false) == .retry)

        // ---- callbacks from another device change nothing
        let car = UUID(), old = UUID()
        precondition(LinkPolicy.isCurrent(car, current: car))
        precondition(!LinkPolicy.isCurrent(old, current: car))   // forgotten a moment ago
        precondition(!LinkPolicy.isCurrent(car, current: nil))   // none remembered

        // ---- one connection's work never counts for another
        var link = LinkGeneration()
        let first = link.advance()                 // connected
        precondition(link.isCurrent(first))
        let command = first                        // a command starts on it
        link.advance()                             // the link drops ...
        precondition(!link.isCurrent(command))
        let second = link.advance()                // ... and comes back (or another TrailDash)
        precondition(!link.isCurrent(command) && link.isCurrent(second) && second != first)
        // forgetting the device without ever being connected is a change too
        var idle = LinkGeneration()
        let before = idle.current
        idle.advance()
        precondition(!idle.isCurrent(before))

        // ---- a callback that never comes: the set-up deadline connects again
        var g = LinkGeneration()
        let attempt = g.advance()
        precondition(LinkPolicy.setupTimedOut(generation: attempt, current: g, connected: true, settled: false))
        precondition(!LinkPolicy.setupTimedOut(generation: attempt, current: g, connected: true, settled: true))    // all came
        precondition(!LinkPolicy.setupTimedOut(generation: attempt, current: g, connected: false, settled: false))  // gone anyway
        g.advance()   // that connection ended and a later one is up: the old deadline is not its business
        g.advance()
        precondition(!LinkPolicy.setupTimedOut(generation: attempt, current: g, connected: true, settled: false))
        precondition(LinkPolicy.setupDeadline > 3 && LinkPolicy.retryDelay > 0)   // longer than one read's own timeout
        print("iOS link tests passed")
    }
}
