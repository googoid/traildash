import SwiftUI

/// Calibrates the air bag pressure sensors. TrailDash does the maths and keeps the result; this
/// page shows its live readings and tells it "this is zero" or "the gauge says 30".
struct AirCalibrationView: View {
    @EnvironmentObject private var link: LinkManager

    private enum Confirm: Identifiable {
        case zero, reset
        var id: Self { self }
    }

    @State private var side = AirStatus.Side.left
    @State private var gauge = ""
    @State private var confirm: Confirm?
    @State private var working = false
    @State private var error: String?
    @State private var done: String?
    @State private var successes = 0
    @FocusState private var editingGauge: Bool

    var body: some View {
        Group {
            if let status = link.airStatus {
                form(status)
            } else if link.airSupported {
                ProgressView("Reading sensors…").frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                ContentUnavailableView("Not Connected", systemImage: "antenna.radiowaves.left.and.right.slash",
                                       description: Text("Turn on the ignition and keep the phone near TrailDash."))
            }
        }
        .navigationTitle("Air Bag Sensors")
        .navigationBarTitleDisplayMode(.inline)
        .task {   // live while the page is open
            while !Task.isCancelled {
                await link.reloadAir()
                try? await Task.sleep(for: .milliseconds(500))
            }
        }
        .sensoryFeedback(.success, trigger: successes)
    }

    private func form(_ status: AirStatus) -> some View {
        Form {
            Section {
                HStack(spacing: 12) {
                    ForEach(AirStatus.Side.allCases) { s in
                        Button { side = s } label: { ReadingCard(side: s, status: status, selected: s == side) }
                            .buttonStyle(.plain)
                            .accessibilityAddTraits(s == side ? .isSelected : [])
                    }
                }
                .disabled(working)
                .listRowInsets(EdgeInsets())
                .listRowBackground(Color.clear)
            } footer: {
                Text(status.live ? "Tap the side to calibrate."
                                 : "The sensor box isn't connected to TrailDash. It starts with the ignition.")
            }

            if !link.config.hasCard {
                Section {
                    Label("No SD card in TrailDash. The calibration works now but is lost when it powers off.",
                          systemImage: "sdcard")
                        .font(.subheadline)
                        .foregroundStyle(.orange)
                }
            }

            Section {
                Button { confirm = .zero } label: {
                    actionLabel("Set \(side.title) to Zero", "0.circle", enabled: ready(status))
                }
                .disabled(!ready(status))
            } header: {
                Text("1. Zero")
            } footer: {
                Text("Let all the air out of the \(side.rawValue) bag and leave its valve open.")
            }

            Section {
                LabeledContent {
                    HStack(spacing: 4) {
                        TextField("30", text: $gauge)
                            .keyboardType(.decimalPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .focused($editingGauge)
                        Text("psi").foregroundStyle(.secondary)
                    }
                } label: {
                    Label("Gauge Shows", systemImage: "gauge.with.needle")
                }
                Button {
                    if let psi = AirCommand.parsePsi(gauge) { run(.gauge(side, psi: psi)) }
                } label: {
                    actionLabel("Match \(side.title) to Gauge", "equal.circle", enabled: canMatch(status))
                }
                .disabled(!canMatch(status))
            } header: {
                Text("2. Gauge")
            } footer: {
                Text("Inflate the \(side.rawValue) bag to about 30 psi, measure it with a gauge you trust, then type what the gauge shows (10 to 100 psi).")
            }

            Section {
                Button("Reset \(side.title) Calibration", role: .destructive) { confirm = .reset }
                    .disabled(working || !status[side].isCalibrated)
            } footer: {
                Text(details(status))
            }
        }
        .onChange(of: side) { gauge = ""; done = nil }
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                if working { ProgressView() } else if let done {
                    Label(done, systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                }
            }
            ToolbarItemGroup(placement: .keyboard) {
                Spacer()
                Button("Done") { editingGauge = false }
            }
        }
        .confirmationDialog(confirm == .zero ? "Is the \(side.rawValue) bag empty?" : "Reset \(side.rawValue) calibration?",
                            isPresented: Binding(get: { confirm != nil }, set: { if !$0 { confirm = nil } }),
                            titleVisibility: .visible, presenting: confirm) { what in
            switch what {
            case .zero: Button("Set to Zero") { run(.zero(side)) }
            case .reset: Button("Reset", role: .destructive) { run(.reset(side)) }
            }
        } message: { what in
            switch what {
            case .zero: Text("The pressure the sensor feels now becomes 0 psi. With air still in the bag, all readings would be too low.")
            case .reset: Text("The sensor goes back to its nominal values.")
            }
        }
        .alert("Not Calibrated", isPresented: Binding(get: { error != nil }, set: { if !$0 { error = nil } })) {
            Button("OK", role: .cancel) {}
        } message: {
            Text(error ?? "")
        }
    }

    private func ready(_ status: AirStatus) -> Bool { !working && status.canCalibrate(side) }

    private func canMatch(_ status: AirStatus) -> Bool { ready(status) && AirCommand.parsePsi(gauge) != nil }

    private func actionLabel(_ title: String, _ image: String, enabled: Bool) -> some View {
        Label { Text(title) } icon: { Image(systemName: image) }
            .foregroundStyle(enabled ? AnyShapeStyle(.tint) : AnyShapeStyle(.tertiary))
    }

    private func details(_ status: AirStatus) -> String {
        let r = status[side]
        return String(format: "Sensor %.0f mV, zero at %.0f mV, gain %.3f. Supply %.2f V.",
                      r.millivolts, r.zeroMillivolts, r.gain, status.supplyVolts)
    }

    private func run(_ command: AirCommand) {
        editingGauge = false
        working = true
        done = nil
        Task {
            defer { working = false }
            do {
                try await link.perform(command)
                done = "Saved"
                successes += 1
            } catch {
                self.error = error.localizedDescription
            }
        }
    }
}

private struct ReadingCard: View {
    let side: AirStatus.Side
    let status: AirStatus
    let selected: Bool

    var body: some View {
        let problem = status.problem(side)
        VStack(spacing: 4) {
            Text(side.title).font(.subheadline).foregroundStyle(.secondary)
            Text(problem == nil ? String(format: "%.1f", status[side].psi) : "--")
                .font(.system(size: 44, weight: .bold, design: .rounded))
                .monospacedDigit()
                .foregroundStyle(problem == nil ? .primary : .tertiary)
            Text(problem ?? (status[side].steady ? "psi, steady" : "psi, settling…"))
                .font(.footnote)
                .foregroundStyle(problem != nil ? AnyShapeStyle(.orange)
                                 : status[side].steady ? AnyShapeStyle(.green) : AnyShapeStyle(.secondary))
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 14)
        .background(Color(.secondarySystemGroupedBackground), in: .rect(cornerRadius: 26))
        .overlay {
            if selected { RoundedRectangle(cornerRadius: 26).strokeBorder(.tint, lineWidth: 2) }
        }
        .accessibilityElement(children: .combine)
    }
}

#if DEBUG
#Preview {
    LinkManager.shared.loadDemoDevice()
    return NavigationStack { AirCalibrationView() }
        .environmentObject(LinkManager.shared)
        .preferredColorScheme(.dark)
}
#endif
