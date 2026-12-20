import SwiftUI

/// Updates TrailDash's firmware: asks the server what it has (only when told to), downloads the
/// image, sends it over Bluetooth, and waits for TrailDash to restart with it.
///
/// TrailDash collects the image, checks it, writes it to its SD card and restarts to install it
/// (src/ota.h). The transfer is a stream of unacknowledged writes; the device reports how far it
/// got every few kilobytes, and this side never runs more than `window` bytes ahead of that.
@MainActor
final class FirmwareUpdater: ObservableObject {
    static let shared = FirmwareUpdater()

    enum Phase: Equatable {
        case idle
        case checking
        case upToDate
        case available(FirmwareManifest)
        case downloading
        case sending(Double)   // 0...1 received by TrailDash
        case saving            // TrailDash checks it and writes it to its card
        case installing        // TrailDash restarts and installs it
        case done(String)
        case failed(String)
    }
    @Published private(set) var phase: Phase = .idle

    /// An update is on its way: leaving the page doesn't stop it.
    var busy: Bool {
        switch phase {
        case .downloading, .sending, .saving, .installing: true
        default: false
        }
    }

    private let link = LinkManager.shared
    private static let window = 24 * 1024

    private var manifest: FirmwareManifest?
    private var image = Data()
    private var chunk = 20
    private var sent = 0             // next byte to send
    private var acked = 0            // what the device has
    private var finishSent = false
    private var rewound: (offset: Int, at: Date)?
    private var lastStatus = Date()
    private var linkDropped = false
    private var watchdog: Task<Void, Never>?

    private init() {
        // CoreBluetooth calls back on the main queue
        link.onOtaStatus = { [weak self] status in MainActor.assumeIsolated { self?.handle(status) } }
        link.onOtaReady = { [weak self] in MainActor.assumeIsolated { self?.pump() } }
        link.onOtaLinkLost = { [weak self] in MainActor.assumeIsolated { self?.linkLost() } }
    }

    // MARK: actions

    /// Ask the server for its firmware and compare it with what TrailDash runs.
    func check(current: String?) async {
        guard !busy, phase != .checking else { return }
        phase = .checking
        do {
            let manifest = try await FirmwareServer.manifest()
            phase = manifest.version == current ? .upToDate : .available(manifest)
        } catch {
            phase = .failed(error.localizedDescription)
        }
    }

    func install(_ manifest: FirmwareManifest) async {
        guard !busy else { return }
        guard link.otaSupported, let checksum = manifest.checksum else {
            phase = .failed("TrailDash isn't connected.")
            return
        }
        phase = .downloading
        do {
            image = try await FirmwareServer.image(manifest)
            self.manifest = manifest
            sent = 0
            acked = 0
            finishSent = false
            rewound = nil
            linkDropped = false
            lastStatus = Date()
            chunk = link.otaChunkLength
            UIApplication.shared.isIdleTimerDisabled = true   // a locked phone slows Bluetooth down
            try await link.otaControl(OtaProtocol.begin(size: image.count, checksum: checksum))
            if phase == .downloading { phase = .sending(0) }   // unless the device already refused
            startWatchdog()
            pump()
        } catch {
            fail(error.localizedDescription)
        }
    }

    func cancel() {
        guard case .sending = phase else { return }
        finish(.idle)
        Task { try? await link.otaControl(OtaProtocol.abort) }
    }

    /// Forget the last result (the page shows the Check button again).
    func reset() {
        if !busy, phase != .checking { phase = .idle }
    }

    // MARK: transfer

    private func pump() {
        guard case .sending = phase else { return }
        while sent < image.count, sent - acked < Self.window {
            let n = min(chunk, image.count - sent)
            guard link.otaSend(OtaProtocol.packet(image, offset: sent, length: n)) else { return }
            sent += n
        }
    }

    private func handle(_ status: OtaStatus) {
        guard busy else { return }
        lastStatus = Date()
        switch status.state {
        case .receiving:
            guard case .sending = phase, status.offset <= image.count else { return }
            // A lost packet: go back, once (the packets already on their way make the device ask again).
            if status.resend, rewound?.offset != status.offset || -(rewound?.at.timeIntervalSinceNow ?? -9) > 1 {
                sent = status.offset
                rewound = (status.offset, Date())
            }
            acked = status.offset
            sent = max(sent, acked)
            phase = .sending(Double(acked) / Double(max(image.count, 1)))
            if acked == image.count {
                guard !finishSent else { return }
                finishSent = true
                Task {
                    do { try await link.otaControl(OtaProtocol.finish) } catch { fail(error.localizedDescription) }
                }
            } else {
                pump()
            }
        case .verifying, .saving:
            phase = .saving
        case .staged:
            phase = .installing
            awaitRestart()
        case .failed:
            fail(status.failure)
        case .idle:
            break
        }
    }

    private func linkLost() {
        switch phase {
        case .installing: linkDropped = true   // expected: it restarts
        case .downloading, .sending, .saving: fail("The connection to TrailDash was lost. Try again.")
        default: break
        }
    }

    /// The device answers every few kilobytes. Silence means the last packets were lost (send
    /// them again) or it is gone.
    private func startWatchdog() {
        watchdog?.cancel()
        watchdog = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .seconds(1))
                guard let self, !Task.isCancelled else { return }
                let quiet = -self.lastStatus.timeIntervalSinceNow
                switch self.phase {
                case .sending where quiet > 15, .saving where quiet > 30:
                    self.fail("TrailDash stopped answering. Try again.")
                case .sending where quiet > 2 && !self.finishSent:
                    self.sent = self.acked
                    self.pump()
                case .sending, .saving:
                    break
                default:
                    return
                }
            }
        }
    }

    /// TrailDash restarts, installs the image (the screen stays dark meanwhile) and starts it.
    private func awaitRestart() {
        watchdog?.cancel()
        guard let version = manifest?.version else { return }
        Task {
            let deadline = Date().addingTimeInterval(180)
            let since = Date()
            while Date() < deadline, phase == .installing {
                try? await Task.sleep(for: .seconds(1))
                // it restarts within seconds; don't take the old firmware's last answer for the result
                guard linkDropped || -since.timeIntervalSinceNow > 20 else { continue }
                guard link.configState == .ready, let fw = await link.reloadConfig()?.firmware else { continue }
                if fw == version {
                    finish(.done("TrailDash now runs \(fw)."))
                } else {
                    finish(.failed("TrailDash restarted with \(fw): the update wasn't installed."))
                }
                return
            }
            if phase == .installing {
                finish(.failed("TrailDash didn't come back after the update. Turn the ignition off and on, then check the firmware here."))
            }
        }
    }

    private func fail(_ message: String) {
        guard busy else { return }
        finish(.failed(message))
    }

    private func finish(_ result: Phase) {
        watchdog?.cancel()
        UIApplication.shared.isIdleTimerDisabled = false
        image = Data()
        phase = result
    }
}

/// Advanced page: the firmware TrailDash runs, and its update.
struct FirmwareSection: View {
    let current: String
    @EnvironmentObject private var link: LinkManager
    @ObservedObject private var updater = FirmwareUpdater.shared

    var body: some View {
        Section {
            LabeledContent("Firmware", value: current)
            if FirmwareServer.host != nil { controls }
        } footer: {
            if let footer { Text(footer) }
        }
    }

    /// What stands in the way of an update, if anything.
    private var obstacle: String? {
        if !link.otaSupported { return "This firmware can't be updated from the app yet. Flash the latest one over USB once." }
        if link.pairingState != .paired { return "TrailDash takes updates only from its paired phone. Pair this phone on the Phone & Link page first." }
        if !link.config.hasCard { return "TrailDash needs its SD card to install an update." }
        return nil
    }

    private var footer: String? {
        guard FirmwareServer.host != nil else { return nil }
        switch updater.phase {
        case .upToDate: return "TrailDash is up to date."
        case .done(let message), .failed(let message): return message
        case .sending: return "Keep the phone near TrailDash and the ignition on. A few minutes."
        case .saving: return "TrailDash is checking the update and saving it to its SD card."
        case .installing: return "TrailDash is restarting to install the update. Its screen stays dark for about half a minute."
        case .available: return obstacle ?? "Stop the car first: the screen goes dark while the update installs."
        default: return obstacle
        }
    }

    @ViewBuilder
    private var controls: some View {
        switch updater.phase {
        case .idle, .upToDate, .done, .failed:
            Button("Check for Update") { Task { await updater.check(current: current) } }
        case .checking:
            working("Checking…")
        case .available(let manifest):
            VStack(alignment: .leading, spacing: 4) {
                Text("Update available: \(manifest.version)").font(.headline)
                Text(details(manifest)).font(.subheadline).foregroundStyle(.secondary)
                if let notes = manifest.notes, !notes.isEmpty {
                    Text(notes).font(.subheadline)
                }
            }
            .padding(.vertical, 2)
            Button("Install") { Task { await updater.install(manifest) } }
                .fontWeight(.semibold)
                .disabled(obstacle != nil)
        case .downloading:
            working("Downloading…")
        case .sending(let progress):
            ProgressView(value: progress) {
                Text("Sending to TrailDash")
            } currentValueLabel: {
                Text(progress.formatted(.percent.precision(.fractionLength(0)))).monospacedDigit()
            }
            .padding(.vertical, 2)
            Button("Cancel", role: .destructive) { updater.cancel() }
        case .saving:
            working("Saving on TrailDash…")
        case .installing:
            working("Installing…")
        }
    }

    private func working(_ title: String) -> some View {
        HStack(spacing: 10) {
            ProgressView()
            Text(title).foregroundStyle(.secondary)
        }
    }

    private func details(_ manifest: FirmwareManifest) -> String {
        var parts: [String] = []
        if let built = manifest.built { parts.append(built.formatted(date: .abbreviated, time: .shortened)) }
        parts.append(ByteCountFormatter.string(fromByteCount: Int64(manifest.size), countStyle: .file))
        return parts.joined(separator: " · ")
    }
}
