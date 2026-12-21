import CryptoKit
import Foundation
import Security

/// Who may use TrailDash's Bluetooth link — keep in sync with src/pairing.h
/// (tools/test/protocol_test.cpp compares the numbers).
///
/// The link is unencrypted, so the device only accepts a phone that holds its pairing key.
/// Pairing needs a physical action on the device (PAIRING in its menu): for a minute
/// it then takes a new key from the app. On every later connection the app proves it holds
/// the key (HMAC-SHA256 of a nonce the device made up for that connection); the key itself is
/// never sent again. A device nobody paired with yet is open to everyone.
struct PairingStatus: Equatable {
    static let version: UInt8 = 1
    static let nonceLength = 16, keyLength = 16

    private static let flagPaired: UInt8 = 1, flagWindow: UInt8 = 2, flagAuthorized: UInt8 = 4
    private static let flagIMU: UInt8 = 8, flagAir: UInt8 = 16
    private static let opEnroll: UInt8 = 1, opProve: UInt8 = 2

    /// A phone is paired: connections that can't prove the key are refused.
    var paired: Bool
    /// The device accepts a new key right now.
    var windowOpen: Bool
    /// This connection may use the link.
    var authorized: Bool
    /// The tilt sensor and the air pressure board are remembered (others are refused).
    var tiltSensorPaired: Bool
    var airSensorPaired: Bool
    var nonce: Data

    /// nil for anything but a complete version-1 status.
    init?(data: Data) {
        let bytes = [UInt8](data)
        guard bytes.count == 2 + Self.nonceLength, bytes[0] == Self.version else { return nil }
        let flags = bytes[1]
        paired = flags & Self.flagPaired != 0
        windowOpen = flags & Self.flagWindow != 0
        authorized = flags & Self.flagAuthorized != 0
        tiltSensorPaired = flags & Self.flagIMU != 0
        airSensorPaired = flags & Self.flagAir != 0
        nonce = Data(bytes[2...])
    }

    /// Write this to prove the key on this connection.
    func proof(key: Data) -> Data {
        Data([Self.opProve]) + Data(HMAC<SHA256>.authenticationCode(for: nonce, using: SymmetricKey(data: key)))
    }

    /// Write this to make `key` the device's pairing key (accepted while its window is open).
    static func enroll(key: Data) -> Data { Data([opEnroll]) + key }

    static func newKey() -> Data {
        var g = SystemRandomNumberGenerator()
        return Data((0..<keyLength).map { _ in UInt8.random(in: .min ... .max, using: &g) })
    }
}

enum PairingError: LocalizedError {
    case windowClosed, keyNotSaved

    var errorDescription: String? {
        switch self {
        case .windowClosed:
            "TrailDash isn't in pairing mode. Hold its screen until the menu opens, then hold PAIRING until it shows PAIRING OPEN, then tap Pair within a minute."
        case .keyNotSaved:
            "The pairing key couldn't be stored on this phone. Put TrailDash in pairing mode and pair again."
        }
    }
}

/// The pairing key, in the keychain: readable in the background once the phone was unlocked
/// after a restart (the app reconnects while locked), never synced or restored to another phone.
enum PairingKeyStore {
    private static let query: [String: Any] = [
        kSecClass as String: kSecClassGenericPassword,
        kSecAttrService as String: "TrailDashLink.pairing",
        kSecAttrAccount as String: "key",
    ]

    static func load() -> Data? {
        var q = query
        q[kSecReturnData as String] = true
        q[kSecMatchLimit as String] = kSecMatchLimitOne
        var out: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &out) == errSecSuccess, let key = out as? Data,
              key.count == PairingStatus.keyLength else { return nil }
        return key
    }

    static func save(_ key: Data) -> Bool {
        SecItemDelete(query as CFDictionary)
        var q = query
        q[kSecValueData as String] = key
        q[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        return SecItemAdd(q as CFDictionary, nil) == errSecSuccess
    }
}
