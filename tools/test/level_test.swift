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
        precondition(legacy.probeAvailable && DeviceConfig(data: Data("bench=1\n".utf8)).probeAvailable)
        precondition(!DeviceConfig(data: Data("bench=0\n".utf8)).probeAvailable)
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
        for (result, expected) in [("moving", LevelAttempt.Failure.moving), ("bad_axis", .badAxis)] {
            var attempt = LevelAttempt()
            _ = try attempt.finished(statusRunning, expired: false)
            do {
                _ = try attempt.finished(status(false, result), expired: false)
                fatalError("Expected a refused calibration")
            } catch let failure as LevelAttempt.Failure { precondition(failure == expected) }
        }
        try expectFailure(status(true, "running", sensor: false))
        try expectFailure(status(false, "applied"), expired: true)
        try expectFailure(status(false, "applied"), started: false)
        for legacy in [false, true] {
            var attempt = LevelAttempt()
            let running = try attempt.finished(legacy ? status(true) : statusRunning, expired: false)
            let done = try attempt.finished(status(false, legacy ? nil : "applied"), expired: false)
            precondition(!running && done)
        }

        // air bag sensors (text as air::formatStatus writes it)
        func air(_ result: String, live: Int = 1, left: String = "ok", steady: Int = 1) -> AirStatus? {
            AirStatus(data: Data("""
                live=\(live)\nsupply=4980\nresult=\(result)
                left=\(left)\nleft_psi=28.7\nleft_mv=1469\nleft_steady=\(steady)\nleft_zero=321.0\nleft_gain=1.0000
                right=wire\nright_psi=0.0\nright_mv=0\nright_steady=0\nright_zero=500.0\nright_gain=1.0000

                """.utf8))
        }
        let status1 = air("ok")!
        precondition(status1.live && status1.supplyVolts == 4.98 && status1[.left].psi == 28.7)
        precondition(status1.canCalibrate(.left) && !status1.canCalibrate(.right))
        precondition(status1[.left].isCalibrated && !status1[.right].isCalibrated)
        precondition(status1.problem(.left) == nil && status1.problem(.right) == "Check wire")
        precondition(!air("ok", live: 0)!.canCalibrate(.left) && !air("ok", steady: 0)!.canCalibrate(.left))
        precondition(AirStatus(data: Data()) == nil && AirStatus(data: Data("live=1\n".utf8)) == nil)
        precondition(AirCommand.zero(.left).data == Data("zero=left".utf8))
        precondition(AirCommand.gauge(.right, psi: 30.5).data == Data("gauge=right:30.5".utf8))
        precondition(AirCommand.reset(.right).data == Data("reset=right".utf8))
        precondition(AirCommand.parsePsi("30,5") == 30.5 && AirCommand.parsePsi(" 30.5 ") == 30.5)
        for bad in ["", "9.9", "101", "x", "nan", "inf", "-30"] { precondition(AirCommand.parsePsi(bad) == nil) }
        try AirCommand.zero(.left).confirm(status1)
        for bad in [nil, air("none"), air("unsteady"), air("out_of_range")] {
            do {
                try AirCommand.zero(.left).confirm(bad)
                fatalError("Expected a refused calibration")
            } catch is DeviceLinkError {} catch is AirCommand.Refused {}
        }
        print("iOS air bag calibration tests passed")
        print("iOS level and SD status tests passed")
    }
}
