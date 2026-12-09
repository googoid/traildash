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
    }

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environmentObject(link)
                .preferredColorScheme(.dark)
        }
        .modelContainer(carLog)
    }
}
