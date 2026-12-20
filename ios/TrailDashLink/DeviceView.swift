import SwiftUI
import CoreLocation

/// The TrailDash tab: one status card (is it connected, what is being sent, and the one thing
/// to fix if something is in the way), the brightness, and the settings pages (DevicePage).
struct DeviceView: View {
    @EnvironmentObject private var link: LinkManager
    @Environment(\.scenePhase) private var scenePhase
    @State private var path: [DevicePage] = DeviceView.launchPath
    @State private var pairing = false

    private typealias Key = DeviceConfig.Key

    var body: some View {
        NavigationStack(path: $path) {
            List {
                Section {
                    statusCard
                }

                if link.configState == .ready, link.config.has(Key.backlight), link.pairingState != .locked {
                    Section {
                        BrightnessRow(value: link.numberBinding(Key.backlight, 85))
                    }
                }

                Section {
                    ForEach(DevicePage.allCases) { page in
                        NavigationLink(value: page) {
                            Label {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(page.title)
                                    Text(subtitle(page)).font(.caption).foregroundStyle(.secondary)
                                }
                            } icon: {
                                Image(systemName: page.systemImage)
                            }
                        }
                    }
                } footer: {
                    Text("Changes apply on TrailDash at once.")
                }
            }
            .navigationTitle("TrailDash")
            .navigationDestination(for: DevicePage.self) { $0.destination }
            .onChange(of: scenePhase) { _, phase in
                if phase == .active { link.requestLocationIfNeeded() }
            }
        }
        .alert("TrailDash", isPresented: errorShown) {
            Button("OK", role: .cancel) {}
        } message: {
            Text(link.configError ?? "")
        }
    }

    private var errorShown: Binding<Bool> {
        Binding(get: { link.configError != nil }, set: { if !$0 { link.configError = nil } })
    }

    /// Debug builds: `-page trips` opens that page at launch (screenshots, UI work).
    private static var launchPath: [DevicePage] {
        #if DEBUG
        if let page = UserDefaults.standard.string(forKey: "page").flatMap(DevicePage.init) { return [page] }
        #endif
        return []
    }

    // MARK: Status card

    /// GPS is going to TrailDash right now.
    private var live: Bool {
        link.bleState == .connected && link.pairingState != .locked && link.pairingState != .checking
    }

    private var statusCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Circle().fill(stateColor).frame(width: 10, height: 10)
                Text(link.bleState == .connected || problem == nil ? link.bleState.rawValue : "Not connected")
                    .font(.headline)
                    .foregroundStyle(link.bleState == .connected ? Color.green : .primary)
                Spacer()
                if let name = link.deviceName, link.bleState == .connected {
                    Text(name).font(.subheadline).foregroundStyle(.secondary)
                }
            }
            .accessibilityElement(children: .combine)

            if live {
                speed
            } else if problem == nil {
                Text("Turn on the ignition. The phone reconnects by itself, also while it is locked.")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            if !live, let odo = link.lastOdometer {
                Text("Odometer \(Fmt.km(odo.km)), read \(odo.at.formatted(.relative(presentation: .named)))")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }

            if let problem {
                Divider()
                problemView(problem)
            }
        }
        .padding(.vertical, 6)
    }

    private var stateColor: Color {
        switch link.bleState {
        case .connected: .green
        case .searching, .connecting: Color(.systemGray)
        default: .orange
        }
    }

    private var speed: some View {
        let loc = link.lastLocation
        let kmh = loc.flatMap { $0.speed >= 0 ? $0.speed * 3.6 : nil }
        let course = loc.flatMap { $0.course >= 0 ? $0.course : nil }
        return VStack(alignment: .leading, spacing: 4) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(kmh.map { String(format: "%.0f", $0) } ?? "--")
                    .font(.system(size: 60, weight: .bold, design: .rounded))
                    .monospacedDigit()
                Text("km/h").font(.title3.weight(.semibold)).foregroundStyle(.secondary)
                Spacer()
                Text(course.map { String(format: "%@ %03.0f°", Self.compass($0), $0) } ?? "")
                    .font(.title3.weight(.semibold).monospacedDigit())
                    .foregroundStyle(.secondary)
            }
            .accessibilityElement(children: .combine)
            Text(details(loc)).font(.subheadline).foregroundStyle(.secondary)
        }
    }

    private func details(_ loc: CLLocation?) -> String {
        var parts: [String] = []
        if let loc {
            parts.append(String(format: "GPS ± %.0f m", loc.horizontalAccuracy))
        } else if link.enabled {
            parts.append("Waiting for GPS")
        }
        if let km = link.config.odometerKm ?? link.lastOdometer?.km { parts.append("odometer \(Fmt.km(km))") }
        return parts.joined(separator: " · ")
    }

    // MARK: Problems

    /// What stands between the phone's GPS and TrailDash, the most basic one first.
    private enum Problem {
        case linkOff, bluetoothOff, bluetoothDenied, locked, locationNotAsked, locationDenied, locationNotAlways
    }

    private var problem: Problem? {
        if !link.enabled { return .linkOff }
        switch link.bleState {
        case .off: return .bluetoothOff
        case .unauthorized: return .bluetoothDenied
        default: break
        }
        if link.pairingState == .locked { return .locked }
        switch link.locationAuth {
        case .notDetermined: return .locationNotAsked
        case .denied, .restricted: return .locationDenied
        case .authorizedWhenInUse: return .locationNotAlways
        default: return nil
        }
    }

    @ViewBuilder
    private func problemView(_ problem: Problem) -> some View {
        let (title, text): (String, String) = switch problem {
        case .linkOff:
            ("Sending is turned off", "The app doesn't look for TrailDash and sends it nothing.")
        case .bluetoothOff:
            ("Bluetooth is off", "Turn Bluetooth on so the phone can reach TrailDash.")
        case .bluetoothDenied:
            ("Bluetooth isn't allowed", "Allow Bluetooth for TrailDash Link in Settings.")
        case .locked:
            ("TrailDash ignores this phone", "It is paired with another phone. Hold its screen until the menu opens, then hold PAIRING until it shows PAIRING OPEN, then pair within a minute.")
        case .locationNotAsked:
            ("Location is needed", "The speed and heading TrailDash shows come from this phone's GPS.")
        case .locationDenied:
            ("Location isn't allowed", "TrailDash gets no speed from the phone. Allow Location in Settings and set it to Always.")
        case .locationNotAlways:
            ("Speed stops when the phone locks", "Set Location to Always so GPS can start when TrailDash connects.")
        }
        VStack(alignment: .leading, spacing: 8) {
            Label(title, systemImage: "exclamationmark.triangle.fill")
                .font(.headline)
                .foregroundStyle(.orange)
            Text(text).font(.subheadline).foregroundStyle(.secondary)
            switch problem {
            case .linkOff:
                fixButton("Turn On") { link.enabled = true }
            case .bluetoothOff:
                EmptyView()
            case .bluetoothDenied, .locationDenied, .locationNotAlways:
                fixButton("Open Settings") { Self.openSettings() }
            case .locationNotAsked:
                fixButton("Allow Location") { link.requestLocationIfNeeded() }
            case .locked:
                fixButton(pairing ? "Pairing…" : "Pair This Phone") { pair() }
                    .disabled(pairing)
            }
        }
    }

    private func fixButton(_ title: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).fontWeight(.semibold).frame(maxWidth: .infinity, minHeight: 32)
        }
        .buttonStyle(.borderedProminent)
        .padding(.top, 2)
    }

    private func pair() {
        pairing = true
        Task {
            do {
                try await link.pair()
            } catch {
                link.configError = error.localizedDescription
            }
            pairing = false
        }
    }

    // MARK: Page rows

    /// What the page holds; with TrailDash connected, its current values.
    private func subtitle(_ page: DevicePage) -> String {
        let config = link.config
        let ready = link.configState == .ready && link.pairingState != .locked
        switch page {
        case .display:
            guard ready, let rw = config.number(Key.rollWarn), let rd = config.number(Key.rollDanger),
                  let pw = config.number(Key.pitchWarn), let pd = config.number(Key.pitchDanger) else {
                return "Brightness, tilt warnings, rev gauge"
            }
            var parts = ["Roll \(Int(rw))° / \(Int(rd))°", "pitch \(Int(pw))° / \(Int(pd))°"]
            if config.has(Key.buzzer) { parts.append(config.bool(Key.buzzer) ? "alarm on" : "alarm off") }
            return parts.joined(separator: " · ")
        case .trips:
            return "Odometer, trip resets, peak angles"
        case .calibration:
            guard ready else { return "Level, speed correction, sensors" }
            var parts = [config.levelSet ? "Level set" : "Level not set"]
            if let c = config.number(Key.speedCorrection), c != 0 { parts.append(String(format: "speed %+.1f %%", c)) }
            if link.airSupported { parts.append("air bag sensors") }
            return parts.joined(separator: " · ")
        case .phone:
            var parts: [String] = []
            switch link.pairingState {
            case .paired: parts.append("Paired")
            case .open: parts.append("Not paired")
            case .locked: parts.append("Paired with another phone")
            case .checking, .unsupported: break
            }
            parts.append((parts.isEmpty ? "Location " : "location ") + Self.locationText(link.locationAuth))
            return parts.joined(separator: " · ")
        case .advanced:
            return "Fuel type, drive log, OBD data, firmware"
        }
    }

    // MARK: Shared

    static func locationText(_ auth: CLAuthorizationStatus) -> String {
        switch auth {
        case .authorizedAlways: "Always"
        case .authorizedWhenInUse: "While Using"
        case .denied: "Denied"
        case .restricted: "Restricted"
        default: "Not Asked"
        }
    }

    static func openSettings() {
        if let url = URL(string: UIApplication.openSettingsURLString) {
            UIApplication.shared.open(url)
        }
    }

    private static func compass(_ deg: Double) -> String {
        ["N", "NE", "E", "SE", "S", "SW", "W", "NW"][Int((deg + 22.5) / 45) % 8]
    }
}
