import SwiftUI
import CoreLocation

/// The pages behind the TrailDash tab.
enum DevicePage: String, Hashable, CaseIterable, Identifiable {
    case display, trips, calibration, phone, advanced

    var id: Self { self }

    var title: String {
        switch self {
        case .display: "Display & Warnings"
        case .trips: "Trips"
        case .calibration: "Calibration"
        case .phone: "Phone Link"
        case .advanced: "Advanced"
        }
    }

    var systemImage: String {
        switch self {
        case .display: "exclamationmark.triangle"
        case .trips: "road.lanes"
        case .calibration: "level"
        case .phone: "iphone"
        case .advanced: "slider.horizontal.3"
        }
    }

    @ViewBuilder var destination: some View {
        switch self {
        case .display: DisplayWarningsPage()
        case .trips: TripsPage()
        case .calibration: CalibrationPage()
        case .phone: PhoneLinkPage()
        case .advanced: AdvancedPage()
        }
    }
}

/// Bindings that read from the device config and write changes straight back to it.
extension LinkManager {
    func numberBinding(_ key: String, _ fallback: Double) -> Binding<Double> {
        Binding(get: { self.config.number(key) ?? fallback },
                set: { self.setConfig(key, DeviceConfig.format($0)) })
    }

    func boolBinding(_ key: String) -> Binding<Bool> {
        Binding(get: { self.config.bool(key) }, set: { self.setConfig(key, DeviceConfig.format($0)) })
    }

    func stringBinding(_ key: String) -> Binding<String> {
        Binding(get: { self.config.string(key) }, set: { self.setConfig(key, $0) })
    }
}

/// A page of TrailDash's own settings, live over Bluetooth. Every change applies on the device
/// at once (no Save button, like iOS Settings) and is stored in config.txt on its SD card.
/// Errors are shown by the tab (DeviceView), whichever page is open.
struct DeviceSettingsPage<Content: View>: View {
    let page: DevicePage
    @ViewBuilder let content: () -> Content

    @EnvironmentObject private var link: LinkManager

    var body: some View {
        state
            .navigationTitle(page.title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                if link.configSaving {
                    ToolbarItem(placement: .topBarTrailing) { ProgressView() }
                }
            }
            // fresh status (sensor, SD card, pairing) each time the page opens
            .task {
                await link.reloadConfig()
                await link.reloadPairing()
            }
    }

    @ViewBuilder
    private var state: some View {
        if link.pairingState == .locked {
            Form {
                Section {
                    Label("This TrailDash is paired with another phone, so it ignores this one.", systemImage: "lock")
                    NavigationLink("Pair in Phone Link", value: DevicePage.phone)
                }
            }
        } else if link.pairingState == .checking {
            ProgressView("Checking pairing…")
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
            switch link.configState {
            case .unavailable:
                ContentUnavailableView {
                    Label("Not Connected", systemImage: "antenna.radiowaves.left.and.right.slash")
                } description: {
                    Text("Settings appear here as soon as TrailDash connects. Turn on the ignition and keep the phone nearby.")
                }
            case .loading:
                ProgressView("Reading settings…")
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            case .unsupported:
                ContentUnavailableView {
                    Label("Firmware Update Needed", systemImage: "arrow.down.circle")
                } description: {
                    Text("This TrailDash firmware can't be configured from the app. Flash the latest firmware, or edit config.txt on its SD card.")
                }
            case .ready:
                Form {
                    cardWarning
                    content()
                }
                .refreshable {
                    await link.reloadConfig()
                    await link.reloadPairing()
                }
            }
        }
    }

    @ViewBuilder
    private var cardWarning: some View {
        let config = link.config
        if !config.hasCard || config.hadCardError {
            Section {
                Label {
                    if !config.hasCard {
                        Text("No SD card in TrailDash. Changes work now but are lost when it powers off.")
                    } else {
                        Text("TrailDash reported an SD card error since startup. Some changes or logs may be missing. Check the card and available space.")
                    }
                } icon: {
                    Image(systemName: "sdcard").foregroundStyle(.orange)
                }
                .font(.subheadline)
            }
        }
    }
}

// MARK: - Pages

/// Brightness, the tilt warning angles with their alarm, and the rev gauge's red zone.
struct DisplayWarningsPage: View {
    @EnvironmentObject private var link: LinkManager
    private typealias Key = DeviceConfig.Key

    var body: some View {
        DeviceSettingsPage(page: .display) {
            let config = link.config
            if config.has(Key.backlight) {
                Section("Display") {
                    BrightnessRow(value: link.numberBinding(Key.backlight, 85))
                }
            }

            if config.has(Key.rollWarn) {
                Section {
                    AngleZonesRow(title: "Roll", systemImage: "car.rear",
                                  warn: link.numberBinding(Key.rollWarn, 20), danger: link.numberBinding(Key.rollDanger, 30))
                    AngleZonesRow(title: "Pitch", systemImage: "car.side",
                                  warn: link.numberBinding(Key.pitchWarn, 25), danger: link.numberBinding(Key.pitchDanger, 35))
                    if config.has(Key.buzzer) {
                        Toggle(isOn: link.boolBinding(Key.buzzer)) {
                            Label("Alarm Sound", systemImage: "speaker.wave.2")
                        }
                    }
                } header: {
                    Text("Tilt Warnings")
                } footer: {
                    Text("The gauge turns amber at the warning angle, and red at the danger angle, where the alarm sounds.")
                }
            }

            if config.has(Key.redline) {
                Section {
                    Stepper(value: link.numberBinding(Key.redline, 5000), in: 2000...6000, step: 250) {
                        HStack {
                            Label("Red Zone", systemImage: "gauge.with.dots.needle.67percent")
                            Spacer()
                            Text("\(Int(config.number(Key.redline) ?? 0)) rpm")
                                .monospacedDigit()
                                .foregroundStyle(.secondary)
                        }
                        .accessibilityElement(children: .combine)
                    }
                } header: {
                    Text("Rev Gauge")
                }
            }
        }
    }
}

/// The odometer and what can be started again from zero.
struct TripsPage: View {
    @EnvironmentObject private var link: LinkManager

    var body: some View {
        DeviceSettingsPage(page: .trips) {
            if let km = link.config.odometerKm {
                OdometerSection(km: km)
            }
            ResetSection()
        }
    }
}

/// What is set up once: level, the car's speed correction, the air bag sensors, the sensor's axis.
struct CalibrationPage: View {
    @EnvironmentObject private var link: LinkManager
    private typealias Key = DeviceConfig.Key

    var body: some View {
        DeviceSettingsPage(page: .calibration) {
            let config = link.config
            LevelSection()

            if config.has(Key.speedCorrection) {
                SpeedCorrectionSection(percent: config.number(Key.speedCorrection) ?? 0)
            }

            if link.airSupported {
                Section {
                    NavigationLink {
                        AirCalibrationView()
                    } label: {
                        Label("Calibrate Sensors", systemImage: "gauge.with.needle")
                    }
                } header: {
                    Text("Air Bags")
                }
            }

            if config.has(Key.remoteForward) {
                SensorSection(forward: link.stringBinding(Key.remoteForward))
            }
        }
    }
}

/// Rarely touched: the fuel the engine runs on, logging, the SD card's files, firmware.
struct AdvancedPage: View {
    @EnvironmentObject private var link: LinkManager
    private typealias Key = DeviceConfig.Key

    var body: some View {
        DeviceSettingsPage(page: .advanced) {
            let config = link.config
            if config.has(Key.fuel) {
                Section {
                    Picker(selection: link.stringBinding(Key.fuel)) {
                        Text("LPG").tag("lpg")
                        Text("Petrol").tag("petrol")
                    } label: {
                        Label("Fuel", systemImage: "fuelpump")
                    }
                } header: {
                    Text("Fuel Use")
                } footer: {
                    Text("What the engine runs on. The fuel use on the engine screen is worked out from the airflow, and LPG burns more litres than petrol for the same air.")
                }
            }

            if config.has(Key.log) {
                DriveLogSection(enabled: link.boolBinding(Key.log), interval: link.numberBinding(Key.logInterval, 1))
            }

            if config.has(Key.obdProbe) {
                OBDSection(probe: config.probeAvailable ? link.boolBinding(Key.obdProbe) : nil,
                           elm: config.has(Key.obdElm) ? link.boolBinding(Key.obdElm) : nil,
                           name: config.string(Key.obdName))
            }

            if link.filesSupported {
                FilesSection()
            }

            if let firmware = config.firmware {
                FirmwareSection(current: firmware)
            }
        }
    }
}

/// The phone's side of the link: what it sends, its permissions, pairing, and the connection
/// itself. Works without TrailDash connected.
struct PhoneLinkPage: View {
    @EnvironmentObject private var link: LinkManager
    @State private var confirmForget = false

    var body: some View {
        Form {
            Section {
                Toggle("Send Speed to TrailDash", isOn: $link.sendSpeed)
            } footer: {
                Text("Sends the phone's GPS speed and heading. When this is off, the app stays connected for the settings, odometer, files and updates. GPS runs only while TrailDash is connected, also with the phone locked. When the car powers up, iOS wakes the app and it reconnects by itself.")
            }

            Section {
                Toggle("Restart After Swipe-away", isOn: $link.relaunchAfterSwipe)
            } footer: {
                Text("iOS won't reopen a swiped-away app for Bluetooth. This option lets it reopen after you drive a few hundred metres, using low-power location. The location arrow then stays on all the time.")
            }

            Section {
                LabeledContent("Permission") {
                    Text(authText).foregroundStyle(authOK ? Color.secondary : .orange)
                }
                if link.locationAuth == .notDetermined {
                    Button("Allow Location") { link.requestLocation() }
                }
                if link.locationAuth != .authorizedAlways && link.locationAuth != .notDetermined {
                    Button("Open Settings") { DeviceView.openSettings() }
                }
            } header: {
                Text("Location")
            } footer: {
                if link.locationAuth != .authorizedAlways {
                    Text("Set Location to **Always**: needed to start GPS when TrailDash connects while the phone is locked.")
                }
            }

            if link.pairingState != .unsupported {
                PairingSection()
            }

            Section {
                LabeledContent("Bluetooth", value: link.bleState.rawValue)
                if let name = link.deviceName { LabeledContent("Device", value: name) }
                LabeledContent("Packets Sent", value: "\(link.packetsSent)")
                if let loc = link.lastLocation {
                    LabeledContent("GPS Accuracy", value: String(format: "± %.0f m", loc.horizontalAccuracy))
                    if loc.speedAccuracy >= 0 {
                        LabeledContent("Speed Accuracy", value: String(format: "± %.1f km/h", loc.speedAccuracy * 3.6))
                    }
                }
                if link.hasRememberedDevice {
                    Button("Forget Device…", role: .destructive) { confirmForget = true }
                }
            } header: {
                Text("Connection")
            }
        }
        .navigationTitle(DevicePage.phone.title)
        .navigationBarTitleDisplayMode(.inline)
        .task { await link.reloadPairing() }
        .confirmationDialog("Forget this TrailDash?", isPresented: $confirmForget, titleVisibility: .visible) {
            Button("Forget Device", role: .destructive) { link.forgetDevice() }
        } message: {
            Text("The app disconnects and then connects to the first TrailDash it finds. The pairing is kept.")
        }
    }

    private var authOK: Bool {
        link.locationAuth == .authorizedWhenInUse || link.locationAuth == .authorizedAlways
    }

    private var authText: String { DeviceView.locationText(link.locationAuth) }
}

// MARK: - Tilt warnings

/// Warning and danger angle of one axis, with a bar that shows the resulting colour zones.
private struct AngleZonesRow: View {
    let title: String
    let systemImage: String
    @Binding var warn: Double
    @Binding var danger: Double

    private static let maxAngle = 60.0

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Label(title, systemImage: systemImage).font(.headline)
            ZoneBar(warn: warn, danger: danger, max: Self.maxAngle)
            // the ranges keep danger above warning, as the device requires
            Stepper(value: $warn, in: 1...max(1, danger - 1)) {
                zoneLabel("Warning", angle: warn, color: .orange)
            }
            Stepper(value: $danger, in: min(Self.maxAngle, warn + 1)...Self.maxAngle) {
                zoneLabel("Danger", angle: danger, color: .red)
            }
        }
        .padding(.vertical, 4)
    }

    private func zoneLabel(_ name: String, angle: Double, color: Color) -> some View {
        HStack {
            Circle().fill(color).frame(width: 8, height: 8)
            Text(name)
            Spacer()
            Text("\(Int(angle))°").monospacedDigit().foregroundStyle(.secondary)
        }
        .accessibilityElement(children: .combine)
    }
}

private struct ZoneBar: View {
    let warn: Double
    let danger: Double
    let max: Double

    var body: some View {
        GeometryReader { geo in
            let w = geo.size.width
            HStack(spacing: 2) {
                Rectangle().fill(.green.opacity(0.7)).frame(width: w * warn / max)
                Rectangle().fill(.orange).frame(width: w * (danger - warn) / max)
                Rectangle().fill(.red)
            }
            .clipShape(Capsule())
        }
        .frame(height: 6)
        .animation(.snappy, value: warn)
        .animation(.snappy, value: danger)
        .accessibilityHidden(true)
    }
}

// MARK: - Display

struct BrightnessRow: View {
    @Binding var value: Double

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            LabeledContent("Brightness") {
                Text("\(Int(value)) %").monospacedDigit()
            }
            // the screen follows the slider live while dragging
            Slider(value: $value, in: 5...100, step: 1) {
                Text("Brightness")
            } minimumValueLabel: {
                Image(systemName: "sun.min")
            } maximumValueLabel: {
                Image(systemName: "sun.max")
            }
        }
    }
}

// MARK: - Drive log

private struct DriveLogSection: View {
    @Binding var enabled: Bool
    @Binding var interval: Double

    private static let intervals: [Double] = [0.2, 0.5, 1, 2, 5, 10, 30, 60]

    var body: some View {
        Section {
            Toggle(isOn: $enabled) {
                Label("Record Drive Log", systemImage: "list.bullet.rectangle")
            }
            if enabled {
                Picker("Interval", selection: $interval) {
                    // a value set in config.txt by hand stays selectable
                    ForEach(options, id: \.self) { Text(label($0)).tag($0) }
                }
            }
        } header: {
            Text("Drive Log")
        } footer: {
            Text("One CSV file per drive on the SD card: angles, speed, heading and engine values.")
        }
    }

    private var options: [Double] {
        Self.intervals.contains(interval) ? Self.intervals : (Self.intervals + [interval]).sorted()
    }

    private func label(_ s: Double) -> String {
        s < 1 ? "\(Int((s * 1000).rounded())) ms" : s == 1 ? "1 second" : "\(DeviceConfig.format(s)) seconds"
    }
}

// MARK: - Remote sensor

private struct SensorSection: View {
    @EnvironmentObject private var link: LinkManager
    @Binding var forward: String
    @State private var changed = false

    private static let axes = ["+x", "-x", "+y", "-y", "+z", "-z"]

    var body: some View {
        Section {
            Picker(selection: Binding(get: { forward }, set: { forward = $0; changed = true })) {
                ForEach(Self.axes, id: \.self) { Text(label($0)).tag($0) }
            } label: {
                Label("Forward Axis", systemImage: "arrow.up.forward.circle")
            }
            if changed && !link.config.leveling {
                Label("Set level again so the new axis is used.", systemImage: "exclamationmark.triangle.fill")
                    .font(.subheadline)
                    .foregroundStyle(.orange)
            }
        } header: {
            Text("Remote Sensor")
        } footer: {
            Text("The axis of the sensor board that points to the front of the car. \(link.config.sensorLive ? "The sensor is connected." : "The sensor is not connected.")")
        }
    }

    private func label(_ axis: String) -> String {
        let sign = axis.hasPrefix("-") ? "−" : "+"
        let name = axis.dropFirst().uppercased()
        return axis == "+x" ? "\(sign)\(name) (board arrow)" : "\(sign)\(name)"
    }
}

// MARK: - Odometer and speed correction

/// TrailDash's own odometer (the car's isn't used): counts from the car's (corrected) speed and
/// gives fill-ups their km. Settable, to add a drive it missed.
private struct OdometerSection: View {
    @EnvironmentObject private var link: LinkManager
    let km: Double

    @State private var asking = false
    @State private var draft = ""

    var body: some View {
        Section {
            LabeledContent {
                Text(km.formatted(.number.precision(.fractionLength(0))) + " km")
                    .monospacedDigit()
            } label: {
                Label("Odometer", systemImage: "road.lanes")
            }
            Button("Correct Odometer…") {
                draft = ""
                asking = true
            }
        } header: {
            Text("Distance")
        } footer: {
            Text("TrailDash's own odometer, counted from the car's speed (with the speed correction). Fill-ups take their km from it. Drives without TrailDash aren't counted: correct it to add one.")
        }
        .alert("Correct Odometer", isPresented: $asking) {
            TextField("km", text: $draft)
                .keyboardType(.numberPad)
            Button("Cancel", role: .cancel) {}
            Button("Set") {
                if let v = Double(draft.filter(\.isNumber)), v < 10_000_000 {
                    link.setConfig(DeviceConfig.Key.odometer, DeviceConfig.format(v))
                }
            }
        } message: {
            Text("TrailDash's total km from now on. It shows \(Fmt.km(km)).")
        }
    }
}

/// Car (OBD) speed correction in %, typed in: the speed check screen on the device shows the value
/// to enter ("SET SPEED CORRECTION +8.7 %").
private struct SpeedCorrectionSection: View {
    @EnvironmentObject private var link: LinkManager
    let percent: Double

    @State private var draft = ""
    @FocusState private var editing: Bool
    static let range = -20.0...20.0

    var body: some View {
        Section {
            LabeledContent {
                HStack(spacing: 4) {
                    TextField("0", text: $draft)
                        .multilineTextAlignment(.trailing)
                        .keyboardType(.numbersAndPunctuation)   // has the minus sign, unlike the decimal pad
                        .submitLabel(.done)
                        .focused($editing)
                        .onSubmit(commit)
                        .monospacedDigit()
                    Text("%").foregroundStyle(.secondary)
                }
            } label: {
                Label("Speed Correction", systemImage: "speedometer")
            }
        } header: {
            Text("Car Speed")
        } footer: {
            Text("Corrects the speed read from the car (wrong tyre size, speedometer error): +8 % makes it 8 % higher. Drive a few km above 20 km/h with the phone connected, then enter the value TrailDash's speed check screen suggests.")
        }
        .onAppear { draft = Self.text(percent) }
        .onChange(of: percent) { _, new in if !editing { draft = Self.text(new) } }
        .onChange(of: editing) { _, isEditing in if !isEditing { commit() } }
    }

    private static func text(_ v: Double) -> String { v == 0 ? "" : String(format: "%+.1f", v) }

    private func commit() {
        // accept "8.7", "+8,7", "-3" (comma or point, whatever the keyboard gave)
        let t = draft.trimmingCharacters(in: .whitespaces).replacingOccurrences(of: ",", with: ".")
        guard let v = t.isEmpty ? 0 : Double(t.replacingOccurrences(of: "+", with: "")) else {
            draft = Self.text(percent)   // not a number: show the device's value again
            return
        }
        let clamped = (min(max(v, Self.range.lowerBound), Self.range.upperBound) * 10).rounded() / 10
        draft = Self.text(clamped)
        if clamped != percent { link.setConfig(DeviceConfig.Key.speedCorrection, DeviceConfig.format(clamped)) }
    }
}

// MARK: - OBD

private struct OBDSection: View {
    @EnvironmentObject private var link: LinkManager
    /// nil: the car firmware, which leaves the maker data alone
    let probe: Binding<Bool>?
    /// nil: firmware without the ELM fallback
    let elm: Binding<Bool>?
    let name: String

    @State private var draft = ""
    @FocusState private var editing: Bool

    var body: some View {
        Section {
            if let probe { Toggle("Log Maker Data", isOn: probe) }
            if let elm {
                Toggle("Bluetooth Adapter", isOn: elm)
                if elm.wrappedValue {
                    LabeledContent {
                        TextField("Automatic", text: $draft)
                            .multilineTextAlignment(.trailing)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .submitLabel(.done)
                            .focused($editing)
                            .onSubmit(commit)
                    } label: {
                        Label("Adapter Name", systemImage: "car.badge.gearshape")
                    }
                }
            }
        } header: {
            Text("OBD")
        } footer: {
            Text(probe == nil
                 ? "Bluetooth Adapter reads the car through an ELM327 adapter in the OBD port instead of the CAN wiring; the adapter name, part of its Bluetooth name, is only needed if it isn't found automatically. Takes effect the next time TrailDash starts. Logging maker data needs the bench firmware."
                 : elm == nil
                 ? "Logs the car's maker-specific data blocks to probe.txt. Takes effect the next time TrailDash starts and slows the engine values a little."
                 : "Logging maker data writes the car's maker-specific data blocks to probe.txt and slows the engine values a little. Bluetooth Adapter reads the car through an ELM327 adapter in the OBD port instead of the CAN wiring; the adapter name, part of its Bluetooth name, is only needed if it isn't found automatically. Both take effect the next time TrailDash starts.")
        }
        .onAppear { draft = name }
        .onChange(of: name) { _, new in if !editing { draft = new } }
        .onChange(of: editing) { _, isEditing in if !isEditing { commit() } }
    }

    private func commit() {
        // the device stores at most 23 characters, lower case
        let clean = String(draft.trimmingCharacters(in: .whitespaces).lowercased()
            .filter { $0 != "#" && $0 != "=" && !$0.isNewline }.prefix(23))
        draft = clean
        if clean != name { link.setConfig(DeviceConfig.Key.obdName, clean) }
    }
}

// MARK: - Pairing

/// Who may use the device's Bluetooth link (see PairingStatus).
private struct PairingSection: View {
    @EnvironmentObject private var link: LinkManager
    @State private var pairing = false
    @State private var successes = 0

    var body: some View {
        Section {
            LabeledContent {
                Text(state).foregroundStyle(link.pairingState == .paired ? Color.secondary : .orange)
            } label: {
                Label("This Phone", systemImage: link.pairingState == .paired ? "lock" : "lock.open")
            }
            if let status = link.pairingStatus, link.pairingState != .locked {
                LabeledContent("Tilt Sensor", value: status.tiltSensorPaired ? "Paired" : "Any")
                LabeledContent("Air Pressure Sensor", value: status.airSensorPaired ? "Paired" : "Any")
            }
            Button {
                pair()
            } label: {
                HStack {
                    Text(link.pairingState == .paired ? "Pair Again" : "Pair This Phone")
                    if pairing {
                        Spacer()
                        ProgressView()
                    }
                }
            }
            .disabled(pairing)
        } header: {
            Text("Pairing")
        } footer: {
            Text("Hold TrailDash's screen until the menu opens, then hold PAIRING until it shows PAIRING OPEN, then tap Pair within a minute. The sensors that are sending at that moment are paired too. Afterwards TrailDash ignores other phones and sensors. To start over, delete link_a.txt and link_b.txt from its SD card.")
        }
        .sensoryFeedback(.success, trigger: successes)
    }

    private var state: String {
        switch link.pairingState {
        case .paired: "Paired"
        case .open: "Not paired: open to anyone nearby"
        case .locked: "Not paired"
        case .checking, .unsupported: "…"
        }
    }

    private func pair() {
        pairing = true
        Task {
            do {
                try await link.pair()
                successes += 1
            } catch {
                link.configError = error.localizedDescription
            }
            pairing = false
        }
    }
}

// MARK: - Level

/// Set Level: tells the device "this is flat", then follows it until it has finished.
private struct LevelSection: View {
    @EnvironmentObject private var link: LinkManager

    private enum Phase { case idle, leveling, done }

    @State private var confirm = false
    @State private var phase = Phase.idle
    @State private var successes = 0   // drives the success haptic

    var body: some View {
        Section {
            Button { confirm = true } label: {
                HStack {
                    Label("Set Level", systemImage: "level")
                    Spacer()
                    status
                }
            }
            .disabled(phase == .leveling || link.config.leveling || !link.config.sensorLive)
        } header: {
            Text("Level")
        } footer: {
            if !link.config.sensorLive {
                Text("Set Level needs the remote sensor connected.")
            } else if !link.config.levelSet {
                Text("Level isn't set yet: park on flat ground and tap Set Level.")
            } else {
                Text("The angles TrailDash shows are measured from the level set here.")
            }
        }
        .confirmationDialog("Set level now?", isPresented: $confirm, titleVisibility: .visible) {
            Button("Set Level") { setLevel() }
        } message: {
            Text("Park on flat, level ground. The car must stay still for a few seconds.")
        }
        .sensoryFeedback(.success, trigger: successes)
    }

    @ViewBuilder
    private var status: some View {
        switch phase {
        case .leveling:
            HStack(spacing: 6) {
                ProgressView()
                Text("Keep still…").foregroundStyle(.secondary)
            }
        case .done:
            Label("Done", systemImage: "checkmark.circle.fill")
                .labelStyle(.iconOnly)
                .foregroundStyle(.green)
                .transition(.scale.combined(with: .opacity))
        case .idle:
            EmptyView()
        }
    }

    /// Start levelling, then follow it through the device status until it's finished
    /// (it averages the sensor for about a second).
    private func setLevel() {
        Task {
            do {
                withAnimation { phase = .leveling }
                let connection = link.connectionGeneration
                try await link.perform(.setLevel)
                var attempt = LevelAttempt()
                let deadline = ContinuousClock.now + .seconds(10)
                while true {
                    try await Task.sleep(for: .milliseconds(300))
                    // the link dropped and came back (or it's another TrailDash): its status says
                    // nothing about the request made before
                    guard link.connectionGeneration == connection else { throw LevelAttempt.Failure.interrupted }
                    let status = await link.reloadConfig()
                    if try attempt.finished(status, expired: ContinuousClock.now >= deadline) { break }
                }
                withAnimation { phase = .done }
                successes += 1
                try await Task.sleep(for: .seconds(3))
                withAnimation { phase = .idle }
            } catch {
                withAnimation { phase = .idle }
                if !(error is CancellationError) { link.configError = error.localizedDescription }
            }
        }
    }
}

// MARK: - Resets

/// What starts again from zero. Each asks first.
private struct ResetSection: View {
    @EnvironmentObject private var link: LinkManager

    private enum Confirm: Identifiable {
        case peaks, trip, tripB
        var id: Self { self }
    }

    @State private var confirm: Confirm?
    @State private var successes = 0   // drives the success haptic

    var body: some View {
        Section {
            Button { confirm = .trip } label: {
                Label("Reset Trip and Max Speed", systemImage: "arrow.counterclockwise")
            }
            Button { confirm = .tripB } label: {
                Label("Reset Trip B and Average Fuel", systemImage: "fuelpump")
            }
            Button { confirm = .peaks } label: {
                Label("Reset Peak Angles", systemImage: "angle")
            }
        } header: {
            Text("Reset")
        } footer: {
            Text("Each one asks before it resets.")
        }
        .confirmationDialog(title, isPresented: Binding(get: { confirm != nil }, set: { if !$0 { confirm = nil } }),
                            titleVisibility: .visible, presenting: confirm) { what in
            switch what {
            case .peaks: Button("Reset Peaks", role: .destructive) { run(.resetPeaks) }
            case .trip: Button("Reset Trip", role: .destructive) { run(.resetTrip) }
            case .tripB: Button("Reset Trip B", role: .destructive) { run(.resetTripB) }
            }
        } message: { what in
            switch what {
            case .peaks: Text("The highest roll and pitch angles are cleared.")
            case .trip: Text("Trip distance and max speed start again from zero. Trip B is kept.")
            case .tripB: Text("Trip B and the average fuel use start again from zero.")
            }
        }
        .sensoryFeedback(.success, trigger: successes)
    }

    private var title: String {
        switch confirm {
        case .peaks: "Reset peak angles?"
        case .trip: "Reset trip?"
        case .tripB: "Reset trip B?"
        case nil: ""
        }
    }

    private func run(_ command: DeviceCommand) {
        Task {
            do {
                try await link.perform(command)
                successes += 1
            } catch {
                link.configError = error.localizedDescription
            }
        }
    }
}

#if DEBUG
#Preview {
    LinkManager.shared.loadDemoDevice()
    return DeviceView()
        .environmentObject(LinkManager.shared)
        .preferredColorScheme(.dark)
}
#endif
