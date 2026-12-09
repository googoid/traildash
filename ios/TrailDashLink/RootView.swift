import SwiftUI
import SwiftData

/// Two tabs: the TrailDash link (GPS, device settings) and the car log (fuel & costs).
struct RootView: View {
    enum Tab: String { case link, fuel }

    /// Opens on the tab last used: at the pump that's Fuel & Costs.
    @AppStorage("tab") private var tab = Tab.link
    @EnvironmentObject private var link: LinkManager
    @Environment(\.modelContext) private var context
    @Query private var services: [ServiceItem]
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]

    /// Service items due soon or overdue: the tab's badge.
    private var dueCount: Int {
        let km = CarLog.currentKm(odometer: link.lastOdometer?.km, fills: fills)
        return services.filter { $0.due(atKm: km).status >= .soon }.count
    }

    var body: some View {
        TabView(selection: $tab) {
            ContentView()
                .tabItem { Label("Link", systemImage: "dot.radiowaves.left.and.right") }
                .tag(Tab.link)
            FuelView()
                .tabItem { Label("Fuel & Costs", systemImage: "fuelpump") }
                .tag(Tab.fuel)
                .badge(dueCount)
        }
        // Date reminders follow edits made on another device (iCloud) once the app opens here.
        .task { ServiceReminders.rescheduleAll(in: context) }
        #if DEBUG
        .onAppear {
            if ProcessInfo.processInfo.arguments.contains("-fuelTab") { tab = .fuel }
        }
        #endif
    }
}
