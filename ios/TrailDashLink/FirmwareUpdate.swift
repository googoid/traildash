import CryptoKit
import Foundation

/// What the firmware server offers: `manifest.json`, written by tools/publish_firmware.sh.
struct FirmwareManifest: Decodable, Equatable {
    /// The git revision the image was built from: what the device reports as `fw` once it runs it.
    let version: String
    let size: Int
    /// SHA-256 of the image, hex.
    let sha256: String
    /// File name of the image, next to the manifest.
    let file: String
    /// When it was built (ISO 8601).
    let date: String?
    /// What changed.
    let notes: String?

    var built: Date? { date.flatMap { ISO8601DateFormatter().date(from: $0) } }

    /// The checksum as bytes; nil if the manifest's isn't one.
    var checksum: Data? {
        guard sha256.count == 64 else { return nil }
        var out = Data()
        var rest = Substring(sha256)
        while !rest.isEmpty {
            guard let byte = UInt8(rest.prefix(2), radix: 16) else { return nil }
            out.append(byte)
            rest = rest.dropFirst(2)
        }
        return out
    }
}

enum FirmwareError: LocalizedError, Equatable {
    case noServer, server(String), badManifest, damaged

    var errorDescription: String? {
        switch self {
        case .noServer: "No firmware server is set for this app."
        case .server(let why): "Couldn't reach the firmware server: \(why)"
        case .badManifest: "The firmware server's answer isn't a firmware list."
        case .damaged: "The downloaded firmware is damaged. Try again."
        }
    }
}

/// The server firmware is fetched from: https://<host>/traildash/display/. The host comes from the
/// build settings (FIRMWARE_HOST in Local.xcconfig), so it isn't part of the public source.
enum FirmwareServer {
    static var host: String? {
        let host = (Bundle.main.object(forInfoDictionaryKey: "TDFirmwareHost") as? String ?? "")
            .trimmingCharacters(in: .whitespaces)
        return host.isEmpty ? nil : host
    }

    private static func fetch(_ file: String) async throws -> Data {
        // a plain file name only: the manifest can't point anywhere else
        guard let host, !file.isEmpty, !file.contains("/"), !file.hasPrefix("."),
              let url = URL(string: "https://\(host)/traildash/display/")?.appendingPathComponent(file) else {
            throw file.isEmpty || file.contains("/") || file.hasPrefix(".") ? FirmwareError.badManifest : .noServer
        }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalAndRemoteCacheData, timeoutInterval: 30)
        request.setValue("no-cache", forHTTPHeaderField: "Cache-Control")
        do {
            let (data, response) = try await URLSession.shared.data(for: request)
            guard let http = response as? HTTPURLResponse, http.statusCode == 200 else {
                throw FirmwareError.server("status \((response as? HTTPURLResponse)?.statusCode ?? 0)")
            }
            return data
        } catch let error as FirmwareError {
            throw error
        } catch {
            throw FirmwareError.server(error.localizedDescription)
        }
    }

    static func manifest() async throws -> FirmwareManifest {
        let data = try await fetch("manifest.json")
        guard let manifest = try? JSONDecoder().decode(FirmwareManifest.self, from: data),
              manifest.size > 0, manifest.checksum != nil, !manifest.version.isEmpty else {
            throw FirmwareError.badManifest
        }
        return manifest
    }

    /// The image, checked against the manifest's size and checksum.
    static func image(_ manifest: FirmwareManifest) async throws -> Data {
        let data = try await fetch(manifest.file)
        guard data.count == manifest.size, Data(SHA256.hash(data: data)) == manifest.checksum else {
            throw FirmwareError.damaged
        }
        return data
    }
}

/// The device's side of an update — keep in sync with src/ota.h
/// (tools/test/protocol_test.cpp compares the numbers).
struct OtaStatus: Equatable {
    static let version: UInt8 = 1, length = 12
    enum State: UInt8 { case idle = 0, receiving = 1, verifying = 2, saving = 3, staged = 4, failed = 5 }
    /// Why the device refused or gave up (ota::Error); others are shown by number.
    enum Failure: UInt8 {
        case notPaired = 2, noCard = 3, size = 4, memory = 5, moving = 6, stalled = 7
        case checksum = 8, image = 9, card = 10, aborted = 11, link = 12
    }

    let state: State
    let error: UInt8
    /// The device wants the data again from `offset` (a packet was lost).
    let resend: Bool
    /// Image bytes the device has taken.
    let offset: Int
    let size: Int

    init?(data: Data) {
        let b = [UInt8](data)
        guard b.count >= Self.length, b[0] == Self.version, let state = State(rawValue: b[1]) else { return nil }
        func u32(_ i: Int) -> Int { Int(b[i]) | Int(b[i + 1]) << 8 | Int(b[i + 2]) << 16 | Int(b[i + 3]) << 24 }
        self.state = state
        error = b[2]
        resend = b[3] & 1 != 0
        offset = u32(4)
        size = u32(8)
    }

    var failure: String {
        switch Failure(rawValue: error) {
        case .notPaired: "TrailDash takes updates only from its paired phone. Pair this phone first."
        case .noCard: "TrailDash has no SD card. It needs one to install an update."
        case .size: "The firmware doesn't fit on TrailDash."
        case .memory: "TrailDash is out of memory. Restart it and try again."
        case .moving: "Stop the car first: the screen goes dark while the update installs."
        case .stalled: "TrailDash stopped receiving the update. Stay close to it and try again."
        case .checksum: "The update arrived damaged. Try again."
        case .image: "This file isn't TrailDash firmware."
        case .card: "TrailDash couldn't write the update to its SD card."
        case .aborted: "The update was cancelled."
        case .link: "The connection was lost during the update."
        case nil: "TrailDash refused the update (error \(error))."
        }
    }
}

enum OtaProtocol {
    static let dataHeader = 4
    private static let opBegin: UInt8 = 1, opFinish: UInt8 = 2, opAbort: UInt8 = 3

    private static func u32(_ v: Int) -> Data {
        Data((0..<4).map { UInt8(truncatingIfNeeded: v >> (8 * $0)) })
    }

    static func begin(size: Int, checksum: Data) -> Data { Data([opBegin]) + u32(size) + checksum }
    static let finish = Data([opFinish])
    static let abort = Data([opAbort])
    /// One data packet: the bytes of `image` from `offset`.
    static func packet(_ image: Data, offset: Int, length: Int) -> Data {
        let start = image.startIndex + offset
        return u32(offset) + image[start..<start + length]
    }
}
