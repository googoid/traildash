import Foundation

/// TrailDash's SD card over Bluetooth: requests and what comes back — keep in sync with
/// src/files.h (tools/test/protocol_test.cpp compares the numbers).
enum FileProtocol {
    static let opList: UInt8 = 1
    static let opRead: UInt8 = 2
    static let opWrite: UInt8 = 3
    static let opMkdir: UInt8 = 4
    static let opDelete: UInt8 = 5
    static let opAck: UInt8 = 6
    static let opAbort: UInt8 = 7
    static let opDeleteAll: UInt8 = 8
    static let dataHeader = 4
    static let maxPath = 120
    /// Bytes either side may have on their way, and how often the receiver says how far it got.
    static let window = 24576   // 24 KB
    static let ackBytes = 4096

    static func list(_ path: String) -> Data { request(opList, path: path) }
    static func read(_ path: String, from offset: Int = 0) -> Data { request(opRead, number: offset, path: path) }
    static func write(_ path: String, size: Int) -> Data { request(opWrite, number: size, path: path) }
    static func makeFolder(_ path: String) -> Data { request(opMkdir, path: path) }
    /// A file or an empty folder.
    static func delete(_ path: String) -> Data { request(opDelete, path: path) }
    /// A file, or a folder with everything in it (newer firmware; an older one refuses it as a malformed request).
    static func deleteAll(_ path: String) -> Data { request(opDeleteAll, path: path) }
    static func ack(_ offset: Int) -> Data { Data([opAck]) + u32(offset) }
    static let abort = Data([opAbort])

    /// Upload bytes: u32 offset, then the bytes.
    static func packet(_ data: Data, offset: Int, length: Int) -> Data {
        u32(offset) + data.subdata(in: data.startIndex + offset ..< data.startIndex + offset + length)
    }

    /// A path the device takes: '/'-separated names, none empty, "." or "..", none ending in a
    /// dot or space, no characters FAT refuses, at most `maxPath` bytes. "" is the card's root.
    static func isValid(path: String) -> Bool {
        guard path.utf8.count <= maxPath else { return false }
        if path.isEmpty { return true }
        return path.split(separator: "/", omittingEmptySubsequences: false).allSatisfy(isValid(name:))
    }

    static func isValid(name: some StringProtocol) -> Bool {
        guard let last = name.last, last != ".", last != " " else { return false }
        return !name.unicodeScalars.contains { $0.value < 0x20 || $0.value == 0x7F || "\\/:*?\"<>|".unicodeScalars.contains($0) }
    }

    static func join(_ folder: String, _ name: String) -> String { folder.isEmpty ? name : folder + "/" + name }

    private static func request(_ op: UInt8, number: Int? = nil, path: String) -> Data {
        var d = Data([op])
        if let number { d += u32(number) }
        return d + Data(path.utf8)
    }

    private static func u32(_ v: Int) -> Data {
        let v = UInt32(truncatingIfNeeded: v)
        return Data([UInt8(v & 0xFF), UInt8(v >> 8 & 0xFF), UInt8(v >> 16 & 0xFF), UInt8(v >> 24)])
    }
}

/// The device's answer to a request (files::status).
struct FileStatus: Equatable {
    static let version: UInt8 = 1, length = 12
    static let flagResend: UInt8 = 1, flagTruncated: UInt8 = 2
    enum State: UInt8 { case idle = 0, working = 1, sending = 2, receiving = 3, done = 4, failed = 5 }
    /// Why it refused or gave up (files::Error); others are shown by number.
    enum Failure: UInt8 {
        case request = 1, notPaired = 2, noCard = 3, notFound = 4, isFolder = 5, notFolder = 6, inUse = 7
        case notEmpty = 8, exists = 9, full = 10, card = 11, memory = 12, stalled = 13, link = 14
    }

    let state: State
    let error: UInt8
    let flags: UInt8
    /// Download: bytes sent. Upload: bytes on the card.
    let offset: Int
    let size: Int

    var resend: Bool { flags & Self.flagResend != 0 }
    var truncated: Bool { flags & Self.flagTruncated != 0 }

    init?(data: Data) {
        let b = [UInt8](data)
        guard b.count >= Self.length, b[0] == Self.version, let state = State(rawValue: b[1]) else { return nil }
        func u32(_ i: Int) -> Int { Int(b[i]) | Int(b[i + 1]) << 8 | Int(b[i + 2]) << 16 | Int(b[i + 3]) << 24 }
        self.state = state
        error = b[2]
        flags = b[3]
        offset = u32(4)
        size = u32(8)
    }

    var failure: String {
        switch Failure(rawValue: error) {
        case .request: "TrailDash didn't take that name. Use letters, digits and simple punctuation."
        case .notPaired: "TrailDash shows its card only to its paired phone. Pair this phone on the Phone Link page first."
        case .noCard: "TrailDash has no SD card."
        case .notFound: "It isn't on the card (any more)."
        case .isFolder: "There's a folder of that name."
        case .notFolder: "That's a file, not a folder."
        case .inUse: "TrailDash is writing the drive log to this file, or to one in this folder. Switch the drive log off first, or wait for the next drive."
        case .notEmpty: "This TrailDash deletes only empty folders. Update its firmware to delete a folder with everything in it."
        case .exists: "There's already something of that name."
        case .full: "The SD card is full."
        case .card: "TrailDash couldn't read or write its SD card."
        case .memory: "TrailDash is out of memory. Restart it and try again."
        case .stalled: "The transfer stopped. Stay close to TrailDash and try again."
        case .link: "The connection was lost."
        case nil: "TrailDash refused (error \(error))."
        }
    }
}

/// One line of a folder listing: "d\t0\t<name>" or "f\t<bytes>\t<name>".
struct FileEntry: Identifiable, Hashable {
    let name: String
    let isFolder: Bool
    let size: Int
    var id: String { name }

    /// Folders first, then by name as Finder sorts it (numbers by value).
    static func parse(_ data: Data) -> [FileEntry] {
        let text = String(decoding: data, as: UTF8.self)
        let entries = text.split(separator: "\n").compactMap { line -> FileEntry? in
            let parts = line.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false)
            guard parts.count == 3, parts[0] == "d" || parts[0] == "f", let size = Int(parts[1]), !parts[2].isEmpty else {
                return nil
            }
            return FileEntry(name: String(parts[2]), isFolder: parts[0] == "d", size: size)
        }
        return entries.sorted {
            $0.isFolder != $1.isFolder ? $0.isFolder : $0.name.localizedStandardCompare($1.name) == .orderedAscending
        }
    }
}

/// A download as the notifications bring it: in order, from `start`.
struct DownloadBuffer {
    let start: Int
    private(set) var data = Data()
    private(set) var acked: Int

    init(start: Int = 0) {
        self.start = start
        acked = start
    }

    /// The bytes up to here have arrived.
    var offset: Int { start + data.count }

    enum Outcome: Equatable { case taken, duplicate, gap }

    mutating func add(_ packet: Data) -> Outcome {
        let b = [UInt8](packet.prefix(FileProtocol.dataHeader))
        guard b.count == FileProtocol.dataHeader else { return .gap }
        let at = Int(b[0]) | Int(b[1]) << 8 | Int(b[2]) << 16 | Int(b[3]) << 24
        if at < offset { return .duplicate }
        if at > offset { return .gap }
        data.append(packet.dropFirst(FileProtocol.dataHeader))
        return .taken
    }

    /// Where to acknowledge now, if it is time to (every `ackBytes`, and at the end).
    func ackDue(total: Int?) -> Int? {
        offset - acked >= FileProtocol.ackBytes || (offset == total && offset > acked) ? offset : nil
    }

    /// The acknowledgement up to `at` went out.
    mutating func acknowledged(_ at: Int) { acked = max(acked, at) }
}
