import QuickLook
import SwiftUI
import UniformTypeIdentifiers

enum FileTransferError: LocalizedError {
    /// The device refused or gave up; `code` is its files::Error.
    case device(String, code: UInt8 = 0), outOfOrder, incomplete, stalled, linkLost, nameNotAllowed

    var errorDescription: String? {
        switch self {
        case .device(let why, _): why
        case .outOfOrder, .incomplete: "The file arrived incomplete. Try again."
        case .stalled: "TrailDash stopped answering. Stay close to it and try again."
        case .linkLost: "The connection to TrailDash was lost."
        case .nameNotAllowed: "TrailDash's card can't take that name. Rename the file (no \\ / : * ? \" < > |, not ending in a dot or space) and try again."
        }
    }
}

/// Moves files between the phone and TrailDash's SD card (src/files.h), one request at a time.
///
/// Downloads and listings come as notifications that the device sends no further than a window
/// past what this side acknowledged. Uploads are a stream of unacknowledged writes, never more
/// than a window past what the device reports on its card, as in a firmware update.
@MainActor
final class FileTransfers: ObservableObject {
    static let shared = FileTransfers()

    /// A download, upload or delete under way, for the progress bar.
    struct Progress: Equatable {
        let title: String
        /// nil: no telling how far it is (one folder being deleted).
        let fraction: Double?
    }
    @Published private(set) var progress: Progress?
    /// A request is under way (or being called off): no other one until it's over.
    @Published private(set) var busy = false

    private enum Job {
        case listing(DownloadBuffer)
        case download(DownloadBuffer, title: String)
        case upload(Data, title: String)
        case deleting(Progress)
        case simple
    }

    private let link = LinkManager.shared
    private var job: Job?
    private var waiter: CheckedContinuation<(FileStatus, Data), Error>?
    private var total: Int?            // size the device announced
    private var sent = 0, acked = 0    // upload: next byte to send, what the device has on its card
    private var chunk = 20
    private var rewound: (offset: Int, at: Date)?
    private var lastHeard = Date()
    private var watchdog: Task<Void, Never>?

    private init() {
        // CoreBluetooth calls back on the main queue
        link.onFilesStatus = { [weak self] status in MainActor.assumeIsolated { self?.handle(status) } }
        link.onFilesData = { [weak self] data in MainActor.assumeIsolated { self?.handle(data) } }
        link.onFilesReady = { [weak self] in MainActor.assumeIsolated { self?.ready() } }
        link.onFilesLinkLost = { [weak self] in MainActor.assumeIsolated { self?.linkLost() } }
    }

    // MARK: requests

    func list(_ folder: String) async throws -> (entries: [FileEntry], truncated: Bool) {
        let (status, data) = try await run(FileProtocol.list(folder), .listing(DownloadBuffer()))
        return (FileEntry.parse(data), status.truncated)
    }

    /// The file, in a temporary folder of the app's.
    func download(_ path: String) async throws -> URL {
        let name = String(path.split(separator: "/").last ?? "file")
        let (_, data) = try await run(FileProtocol.read(path), .download(DownloadBuffer(), title: "Downloading \(name)"))
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("TrailDash", isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let url = folder.appendingPathComponent(name)
        try data.write(to: url, options: .atomic)
        return url
    }

    /// Put `data` on the card at `path`, in place of a file that is there.
    func upload(_ data: Data, to path: String) async throws {
        guard FileProtocol.isValid(path: path) else { throw FileTransferError.nameNotAllowed }
        let name = path.split(separator: "/").last.map(String.init) ?? path
        _ = try await run(FileProtocol.write(path, size: data.count), .upload(data, title: "Uploading \(name)"))
    }

    func makeFolder(_ path: String) async throws {
        guard FileProtocol.isValid(path: path) else { throw FileTransferError.nameNotAllowed }
        _ = try await run(FileProtocol.makeFolder(path), .simple)
    }

    /// Remove the files and folders, a folder with everything in it, one after another. Stops at
    /// the first that fails (or on cancel): the ones before it are gone.
    func delete(_ items: [(path: String, isFolder: Bool)]) async throws {
        for (i, item) in items.enumerated() {
            let name = item.path.split(separator: "/").last.map(String.init) ?? item.path
            let job = Job.deleting(items.count == 1
                ? Progress(title: "Deleting \(name)", fraction: nil)
                : Progress(title: "Deleting \(i + 1) of \(items.count): \(name)", fraction: Double(i) / Double(items.count)))
            guard item.isFolder else {
                _ = try await run(FileProtocol.delete(item.path), job)
                continue
            }
            do {
                _ = try await run(FileProtocol.deleteAll(item.path), job)
            } catch FileTransferError.device(_, let code) where code == FileStatus.Failure.request.rawValue {
                _ = try await run(FileProtocol.delete(item.path), job)   // older firmware: empty folders only
            }
        }
    }

    func cancel() {
        guard waiter != nil else { return }
        end(.failure(CancellationError()), abort: true)
    }

    // MARK: transfer

    private func run(_ request: Data, _ job: Job) async throws -> (FileStatus, Data) {
        guard link.filesSupported else { throw DeviceLinkError.unsupported }
        guard !busy else { throw DeviceLinkError.busy }
        self.job = job
        busy = true
        total = nil
        sent = 0
        acked = 0
        rewound = nil
        chunk = link.filesChunkLength
        lastHeard = Date()
        switch job {
        case .download(_, let title), .upload(_, let title):
            progress = Progress(title: title, fraction: 0)
            UIApplication.shared.isIdleTimerDisabled = true   // a locked phone slows Bluetooth down
        case .deleting(let p):
            progress = p
        default:
            break
        }
        startWatchdog()
        return try await withCheckedThrowingContinuation { cont in
            waiter = cont   // before the request: its answer may come before the write's
            Task {
                do { try await link.filesControl(request) } catch { end(.failure(error), abort: false) }
            }
        }
    }

    private func handle(_ status: FileStatus) {
        guard waiter != nil, let job else { return }
        lastHeard = Date()
        switch status.state {
        case .idle, .working:
            break
        case .sending:
            total = status.size
        case .receiving:
            guard case .upload(let data, let title) = job, status.offset <= data.count else { return }
            total = status.size
            // a packet went missing: go back, once (the ones already on their way make it ask again)
            if status.resend, rewound?.offset != status.offset || -(rewound?.at.timeIntervalSinceNow ?? -9) > 1 {
                sent = status.offset
                rewound = (status.offset, Date())
            }
            acked = status.offset
            sent = max(sent, acked)
            progress = Progress(title: title, fraction: Double(acked) / Double(max(data.count, 1)))
            pump()
        case .done:
            switch job {
            case .listing(let buffer), .download(let buffer, _):
                // the data notifications all come before this one
                guard buffer.offset == status.size else { return end(.failure(FileTransferError.incomplete), abort: false) }
                end(.success((status, buffer.data)), abort: false)
            case .upload, .deleting, .simple:
                end(.success((status, Data())), abort: false)
            }
        case .failed:
            end(.failure(FileTransferError.device(status.failure, code: status.error)), abort: false)
        }
    }

    private func handle(_ packet: Data) {
        guard waiter != nil else { return }
        var buffer: DownloadBuffer
        switch job {
        case .listing(let b), .download(let b, _): buffer = b
        default: return
        }
        lastHeard = Date()
        if buffer.add(packet) == .gap { return end(.failure(FileTransferError.outOfOrder), abort: true) }
        acknowledge(&buffer, force: false)
        switch job {
        case .download(_, let title):
            job = .download(buffer, title: title)
            if let total, total > 0 { progress = Progress(title: title, fraction: Double(buffer.offset) / Double(total)) }
        default:
            job = .listing(buffer)
        }
    }

    /// Tell the device how far the download got: every few kilobytes, or `force`d.
    private func acknowledge(_ buffer: inout DownloadBuffer, force: Bool) {
        guard let at = force ? buffer.offset : buffer.ackDue(total: total) else { return }
        if link.filesSend(FileProtocol.ack(at), control: true) { buffer.acknowledged(at) }
    }

    private func pump() {
        guard waiter != nil, total != nil, case .upload(let data, _) = job else { return }
        while sent < data.count, sent - acked < FileProtocol.window {
            let n = min(chunk, data.count - sent)
            guard link.filesSend(FileProtocol.packet(data, offset: sent, length: n)) else { return }
            sent += n
        }
    }

    /// Room to send again.
    private func ready() {
        switch job {
        case .upload: pump()
        case .listing(var b):
            acknowledge(&b, force: false)
            job = .listing(b)
        case .download(var b, let title):
            acknowledge(&b, force: false)
            job = .download(b, title: title)
        default: break
        }
    }

    private func linkLost() {
        if waiter != nil { end(.failure(FileTransferError.linkLost), abort: false) }
        busy = false
    }

    /// Silence: an acknowledgement or upload packets were lost (send them again), or the device is gone.
    private func startWatchdog() {
        watchdog?.cancel()
        watchdog = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .seconds(1))
                guard let self, !Task.isCancelled, self.waiter != nil else { return }
                let quiet = -self.lastHeard.timeIntervalSinceNow
                if quiet > 25 { return self.end(.failure(FileTransferError.stalled), abort: true) }
                guard quiet > 2 else { continue }
                switch self.job {
                case .upload:
                    self.sent = self.acked
                    self.pump()
                case .listing(var b):
                    self.acknowledge(&b, force: true)
                    self.job = .listing(b)
                case .download(var b, let title):
                    self.acknowledge(&b, force: true)
                    self.job = .download(b, title: title)
                default:
                    break
                }
            }
        }
    }

    /// The request is over. `abort`: the device may still be at it, call it off (and stay busy
    /// until it has: what it says about the old request must not answer the next one).
    private func end(_ result: Result<(FileStatus, Data), Error>, abort: Bool) {
        guard let waiter else { return }
        self.waiter = nil
        watchdog?.cancel()
        job = nil
        progress = nil
        UIApplication.shared.isIdleTimerDisabled = false
        waiter.resume(with: result)
        guard abort, link.filesSupported else {
            busy = false
            return
        }
        Task {
            try? await link.filesControl(FileProtocol.abort)
            busy = false
        }
    }
}

// MARK: - Pages

/// Advanced page: the way into the card.
struct FilesSection: View {
    @EnvironmentObject private var link: LinkManager

    var body: some View {
        Section {
            NavigationLink {
                FolderView(path: "")
            } label: {
                Label("Files", systemImage: "sdcard")
            }
            .disabled(obstacle != nil)
        } header: {
            Text("SD Card")
        } footer: {
            Text(obstacle ?? "Browse TrailDash's card: download drive logs and other files, upload files, make and delete folders.")
        }
    }

    private var obstacle: String? {
        if link.pairingState != .paired {
            return "TrailDash shows its card only to its paired phone. Pair this phone on the Phone Link page first."
        }
        if !link.config.hasCard { return "TrailDash has no SD card." }
        return nil
    }
}

/// One folder of the card. A file opens in Quick Look once downloaded (Share saves it elsewhere).
/// Select picks several files and folders to delete at once.
struct FolderView: View {
    let path: String
    @EnvironmentObject private var link: LinkManager
    @ObservedObject private var transfers = FileTransfers.shared

    @State private var entries: [FileEntry]?
    @State private var truncated = false
    @State private var loadError: String?
    @State private var actionError: String?
    @State private var importing = false
    @State private var naming = false
    @State private var newName = ""
    @State private var toDelete: [FileEntry]?
    @State private var selection = Set<String>()
    @State private var editMode = EditMode.inactive
    @State private var toReplace: PendingUpload?
    @State private var preview: URL?

    private struct PendingUpload: Identifiable {
        let name: String
        let data: Data
        var id: String { name }
    }

    var body: some View {
        dialogs(page)
            .quickLookPreview($preview)
            .onChange(of: link.filesSupported) { _, supported in
                if supported, entries == nil { Task { await load() } }
            }
    }

    private var page: some View {
        listing
            .navigationTitle(path.isEmpty ? "SD Card" : String(path.split(separator: "/").last ?? ""))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { toolbar }
            .refreshable { await load() }
            .task { if entries == nil { await load() } }
            .safeAreaInset(edge: .bottom) {
                if let progress = transfers.progress { progressBar(progress) }
            }
    }

    private var listing: some View {
        List(selection: $selection) {
            if let entries {
                Section {
                    if entries.isEmpty {
                        Text("This folder is empty.").foregroundStyle(.secondary)
                    }
                    ForEach(entries) { row($0) }
                } footer: {
                    if truncated { Text("The folder has more files than TrailDash can list at once.") }
                }
            } else if let loadError {
                ContentUnavailableView {
                    Label("Can't Read the Card", systemImage: "sdcard")
                } description: {
                    Text(loadError)
                } actions: {
                    Button("Try Again") { Task { await load() } }
                }
            } else {
                HStack(spacing: 10) {
                    ProgressView()
                    Text("Reading the card…").foregroundStyle(.secondary)
                }
            }
        }
        .environment(\.editMode, $editMode)
    }

    private var selecting: Bool { editMode.isEditing }

    @ToolbarContentBuilder
    private var toolbar: some ToolbarContent {
        ToolbarItemGroup(placement: .primaryAction) {
            if selecting {
                Button("Done") { stopSelecting() }.bold()
            } else {
                Button("Select") { editMode = .active }
                    .disabled(transfers.busy || entries?.isEmpty != false)
                addMenu
            }
        }
        if selecting {
            ToolbarItemGroup(placement: .bottomBar) {
                let all = Set(entries?.map(\.id) ?? [])
                Button(selection == all ? "Deselect All" : "Select All") { selection = selection == all ? [] : all }
                    .disabled(all.isEmpty)
                Spacer()
                Button("Delete", role: .destructive) {
                    toDelete = entries?.filter { selection.contains($0.id) }
                }
                .disabled(selection.isEmpty || transfers.busy)
            }
        }
    }

    private func stopSelecting() {
        editMode = .inactive
        selection = []
    }

    private var addMenu: some View {
        Menu {
            Button { importing = true } label: { Label("Upload File", systemImage: "square.and.arrow.up") }
            Button {
                newName = ""
                naming = true
            } label: {
                Label("New Folder", systemImage: "folder.badge.plus")
            }
        } label: {
            Image(systemName: "plus")
        }
        .disabled(transfers.busy || entries == nil)
    }

    private func dialogs(_ content: some View) -> some View {
        content
            .fileImporter(isPresented: $importing, allowedContentTypes: [.item]) { picked($0) }
            .alert("New Folder", isPresented: $naming) {
                TextField("Name", text: $newName)
                Button("Create") { act { try await transfers.makeFolder(FileProtocol.join(path, newName)) } }
                Button("Cancel", role: .cancel) {}
            }
            .confirmationDialog(deleteTitle, isPresented: present($toDelete),
                                titleVisibility: .visible, presenting: toDelete) { items in
                Button("Delete", role: .destructive) { delete(items) }
            } message: { items in
                Text(items.contains(where: \.isFolder)
                     ? "Folders are removed with everything in them. This can't be undone."
                     : "Removed from TrailDash's SD card. This can't be undone.")
            }
            .confirmationDialog("Replace \(toReplace?.name ?? "")?", isPresented: present($toReplace),
                                titleVisibility: .visible, presenting: toReplace) { upload in
                Button("Replace", role: .destructive) { send(upload) }
            } message: { _ in
                Text("A file of that name is already in this folder.")
            }
            .alert("Couldn't Do That", isPresented: present($actionError), presenting: actionError) { _ in
                Button("OK") {}
            } message: { Text($0) }
    }

    @ViewBuilder
    private func row(_ entry: FileEntry) -> some View {
        Group {
            if entry.isFolder {
                NavigationLink {
                    FolderView(path: FileProtocol.join(path, entry.name))
                } label: {
                    Label(entry.name, systemImage: "folder")
                }
            } else {
                Button {
                    if !selecting { open(entry) }
                } label: {
                    HStack {
                        Label(entry.name, systemImage: icon(entry.name))
                        Spacer()
                        Text(ByteCountFormatter.string(fromByteCount: Int64(entry.size), countStyle: .file))
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                            .monospacedDigit()
                    }
                }
                .tint(.primary)
            }
        }
        .disabled(transfers.busy)
        .swipeActions {
            Button(role: .destructive) { toDelete = [entry] } label: { Label("Delete", systemImage: "trash") }
        }
    }

    private func progressBar(_ progress: FileTransfers.Progress) -> some View {
        HStack(spacing: 12) {
            if let fraction = progress.fraction {
                ProgressView(value: fraction) {
                    Text(progress.title).font(.subheadline).lineLimit(1)
                } currentValueLabel: {
                    Text(fraction.formatted(.percent.precision(.fractionLength(0)))).monospacedDigit()
                }
            } else {
                ProgressView()
                Text(progress.title).font(.subheadline).lineLimit(1)
                Spacer()
            }
            Button("Cancel", role: .destructive) { transfers.cancel() }
        }
        .padding()
        .background(.bar)
    }

    private func icon(_ name: String) -> String {
        switch (name as NSString).pathExtension.lowercased() {
        case "csv": "tablecells"
        case "txt", "log": "doc.text"
        case "bin": "doc.zipper"
        default: "doc"
        }
    }

    private func load() async {
        do {
            let (list, cut) = try await transfers.list(path)
            entries = list
            truncated = cut
            selection.formIntersection(list.map(\.id))   // what's gone can't stay selected
            loadError = nil
        } catch is CancellationError {
        } catch {
            if entries == nil { loadError = error.localizedDescription } else { actionError = error.localizedDescription }
        }
    }

    private func open(_ entry: FileEntry) {
        Task {
            do {
                preview = try await transfers.download(FileProtocol.join(path, entry.name))
            } catch is CancellationError {
            } catch {
                actionError = error.localizedDescription
            }
        }
    }

    private func picked(_ result: Result<URL, Error>) {
        do {
            let url = try result.get()
            let scoped = url.startAccessingSecurityScopedResource()
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            let upload = PendingUpload(name: url.lastPathComponent, data: try Data(contentsOf: url))
            if let existing = entries?.first(where: { $0.name.caseInsensitiveCompare(upload.name) == .orderedSame }) {
                if existing.isFolder { throw FileTransferError.device("There's a folder of that name in this folder.") }
                toReplace = upload   // FAT ignores case: it would replace that one
            } else {
                send(upload)
            }
        } catch {
            actionError = error.localizedDescription
        }
    }

    private var deleteTitle: String {
        guard let toDelete else { return "" }
        return toDelete.count == 1 ? "Delete \(toDelete[0].name)?" : "Delete \(toDelete.count) Items?"
    }

    private func delete(_ items: [FileEntry]) {
        stopSelecting()
        act { try await transfers.delete(items.map { (FileProtocol.join(path, $0.name), $0.isFolder) }) }
    }

    private func send(_ upload: PendingUpload) {
        act { try await transfers.upload(upload.data, to: FileProtocol.join(path, upload.name)) }
    }

    /// Run a change on the card, then show the folder as it is now.
    private func act(_ change: @escaping () async throws -> Void) {
        Task {
            do {
                try await change()
            } catch is CancellationError {
            } catch {
                actionError = error.localizedDescription
            }
            await load()
        }
    }

    private func present<T>(_ item: Binding<T?>) -> Binding<Bool> {
        Binding(get: { item.wrappedValue != nil }, set: { if !$0 { item.wrappedValue = nil } })
    }
}
