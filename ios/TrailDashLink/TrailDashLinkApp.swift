import SwiftUI
import SwiftData

@main
struct TrailDashLinkApp: App {
    // Created at process start — also on background relaunches (BLE restore,
    // significant location change), where no UI is built.
    @StateObject private var link = LinkManager.shared
    /// Car log (fill-ups, costs, service reminders), synced with iCloud.
    private let carLog: ModelContainer

    init() {
        _ = LinkManager.shared
        #if DEBUG
        if ProcessInfo.processInfo.arguments.contains("-demoDevice") {
            LinkManager.shared.loadDemoDevice()
            carLog = CarLog.makeContainer(inMemory: true)
            MainActor.assumeIsolated { CarLog.insertDemoData(into: carLog.mainContext) }
            return
        }
        #endif
        carLog = CarLog.makeContainer()
        // Service reminders by km: checked on every odometer reading, also in the background
        // during a drive (this init runs on background relaunches too).
        let container = carLog
        LinkManager.shared.onOdometer = { km in
            MainActor.assumeIsolated { ServiceReminders.checkKm(km, in: container.mainContext) }
        }
    }

    var body: some Scene {
        WindowGroup {
            RootView()
                .environmentObject(link)
                .preferredColorScheme(.dark)
        }
        .modelContainer(carLog)
    }
}
