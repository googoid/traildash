import Foundation

// The phone's side of pairing (Pairing.swift) against the firmware's (tools/test/pairing_test.cpp).
@main
struct PairingTest {
    static func main() {
        let nonce = Data((0..<16).map { UInt8(10 + 7 * $0) })
        let key = Data((1...16).map { UInt8($0) })

        // flags: paired, window, authorized, tilt sensor, air sensor
        let s = PairingStatus(data: Data([1, 0b10101]) + nonce)!
        precondition(s.paired && !s.windowOpen && s.authorized && !s.tiltSensorPaired && s.airSensorPaired)
        precondition(s.nonce == nonce)
        let open = PairingStatus(data: Data([1, 0b01110]) + nonce)!
        precondition(!open.paired && open.windowOpen && open.authorized && open.tiltSensorPaired && !open.airSensorPaired)
        let locked = PairingStatus(data: Data([1, 1]) + nonce)!
        precondition(locked.paired && !locked.authorized)

        // anything else is not a status: never read as "open"
        precondition(PairingStatus(data: Data()) == nil)
        precondition(PairingStatus(data: Data([1, 4]) + nonce.dropLast()) == nil)
        precondition(PairingStatus(data: Data([1, 4]) + nonce + Data([0])) == nil)
        precondition(PairingStatus(data: Data([2, 4]) + nonce) == nil)

        // the proof the firmware expects for this key and nonce
        let proof = s.proof(key: key)
        precondition(proof.count == 33 && proof[0] == 2)
        precondition(proof.dropFirst().map { String(format: "%02x", $0) }.joined() == "c884faca880185aee07e98edbe51f1b9e6d44ddc10aab750802e1e397919bd28")
        precondition(s.proof(key: Data(key.reversed())) != proof)

        let enroll = PairingStatus.enroll(key: key)
        precondition(enroll.count == 17 && enroll[0] == 1 && enroll.dropFirst().elementsEqual(key))
        let a = PairingStatus.newKey(), b = PairingStatus.newKey()
        precondition(a.count == 16 && b.count == 16 && a != b)
        print("iOS pairing tests passed")
    }
}
