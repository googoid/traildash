import SwiftUI

/// Two tabs: the TrailDash link (GPS, device settings) and the car log (fuel & costs).
struct RootView: View {
    enum Tab: String { case link, fuel }

    /// Opens on the tab last used: at the pump that's Fuel & Costs.
    @AppStorage("tab") private var tab = Tab.link

    var body: some View {
        TabView(selection: $tab) {
            ContentView()
                .tabItem { Label("Link", systemImage: "dot.radiowaves.left.and.right") }
                .tag(Tab.link)
            FuelView()
                .tabItem { Label("Fuel & Costs", systemImage: "fuelpump") }
                .tag(Tab.fuel)
        }
        #if DEBUG
        .onAppear {
            if ProcessInfo.processInfo.arguments.contains("-fuelTab") { tab = .fuel }
        }
        #endif
    }
}
