import Foundation

@main
struct LevelTest {
    static func main() throws {
        let legacy = DeviceConfig(data: Data("card=1\n".utf8))
        precondition(legacy.hasCard && !legacy.hadCardError)
        let healthy = DeviceConfig(data: Data("card=1\nsd_error=0\n".utf8))
        precondition(healthy.hasCard && !healthy.hadCardError)
        let failed = DeviceConfig(data: Data("card=1\nsd_error=1\n".utf8))
        precondition(failed.hasCard && failed.hadCardError)
        let absent = DeviceConfig(data: Data("card=0\nsd_error=0\n".utf8))
        precondition(!absent.hasCard && !absent.hadCardError)

        func status(_ busy: Bool, _ result: String? = nil, sensor: Bool = true) -> DeviceConfig {
            var s = DeviceConfig()
            s.set("sensor", sensor ? "1" : "0")
            s.set("level", "1")  // an old reference already exists
            s.set("leveling", busy ? "1" : "0")
            if let result { s.set("level_result", result) }
            return s
        }

        func expectFailure(_ status: DeviceConfig?, expired: Bool = false, started: Bool = true) throws {
            var attempt = LevelAttempt()
            if started { _ = try attempt.finished(statusRunning, expired: false) }
            do {
                _ = try attempt.finished(status, expired: expired)
                fatalError("Expected calibration failure")
            } catch is LevelAttempt.Failure {}
        }

        let statusRunning = status(true, "running")
        try expectFailure(nil)
        try expectFailure(status(false, "interrupted"))
        try expectFailure(status(false, "timeout"))
        try expectFailure(status(true, "running", sensor: false))
        try expectFailure(status(false, "applied"), expired: true)
        try expectFailure(status(false, "applied"), started: false)
        for legacy in [false, true] {
            var attempt = LevelAttempt()
            let running = try attempt.finished(legacy ? status(true) : statusRunning, expired: false)
            let done = try attempt.finished(status(false, legacy ? nil : "applied"), expired: false)
            precondition(!running && done)
        }
        print("iOS level and SD status tests passed")
    }
}
