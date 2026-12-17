import SwiftUI
import SwiftData

/// Three tabs: the car log (fuel & costs), the service reminders, and the TrailDash itself
/// (link status, GPS, device settings).
struct RootView: View {
    enum Tab: String { case fuel, service, link }

    /// Opens on the tab last used: at the pump that's Fuel.
    @AppStorage("tab") private var tab = Tab.fuel
    @EnvironmentObject private var link: LinkManager
    @Environment(\.modelContext) private var context
    @Query private var services: [ServiceItem]
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]

    /// Service items due soon or overdue: the Service tab's badge.
    private var dueCount: Int {
        let km = CarLog.currentKm(odometer: link.lastOdometer?.km, fills: fills)
        return services.filter { $0.due(atKm: km).status >= .soon }.count
    }

    var body: some View {
        TabView(selection: $tab) {
            FuelView()
                .tabItem { Label("Fuel", systemImage: "fuelpump") }
                .tag(Tab.fuel)
            ServiceView()
                .tabItem { Label("Service", systemImage: "wrench.and.screwdriver") }
                .tag(Tab.service)
                .badge(dueCount)
            DeviceView()
                .tabItem { Label("TrailDash", systemImage: "gauge.with.needle") }
                .tag(Tab.link)
        }
        // Date reminders follow edits made on another device (iCloud) once the app opens here.
        .task { ServiceReminders.rescheduleAll(in: context) }
        #if DEBUG
        .onAppear {
            let args = ProcessInfo.processInfo.arguments
            if args.contains("-fuelTab") { tab = .fuel }
            if args.contains("-serviceTab") { tab = .service }
            if args.contains("-deviceTab") { tab = .link }
        }
        #endif
    }
}
