import Foundation

// The app's side of the SD card files (ios/TrailDashLink/FileTransfer.swift): requests, the
// device's status, listings, and downloads put together from notifications.
@main
struct FilesSwiftTest {
    static func packet(_ offset: Int, _ bytes: [UInt8]) -> Data {
        Data([UInt8(offset & 0xFF), UInt8(offset >> 8 & 0xFF), UInt8(offset >> 16 & 0xFF), UInt8(offset >> 24)] + bytes)
    }

    static func main() {
        // ---- requests
        precondition(FileProtocol.list("") == Data([1]))
        precondition(FileProtocol.list("incl") == Data([1]) + Data("incl".utf8))
        precondition(FileProtocol.read("a", from: 0x0102_0304) == Data([2, 4, 3, 2, 1, UInt8(ascii: "a")]))
        precondition(FileProtocol.write("a/b", size: 70000) == Data([3, 0x70, 0x11, 0x01, 0]) + Data("a/b".utf8))
        precondition(FileProtocol.ack(4096) == Data([6, 0, 0x10, 0, 0]))
        precondition(FileProtocol.abort == Data([7]))
        precondition(FileProtocol.delete("a") == Data([5, UInt8(ascii: "a")]))
        precondition(FileProtocol.deleteAll("a/b") == Data([8]) + Data("a/b".utf8))
        let data = Data(0..<10)
        precondition(FileProtocol.packet(data, offset: 3, length: 4) == Data([3, 0, 0, 0, 3, 4, 5, 6]))
        precondition(FileProtocol.packet(data.dropFirst(2), offset: 1, length: 2) == Data([1, 0, 0, 0, 3, 4]))   // a slice
        precondition(FileProtocol.join("", "x") == "x" && FileProtocol.join("incl/logs", "x") == "incl/logs/x")

        // ---- names the device takes (src/files.cpp validPath)
        for good in ["", "incl", "incl/logs/00012.csv", "My Map.gpx", "ünï"] { precondition(FileProtocol.isValid(path: good), good) }
        for bad in ["/incl", "incl/", "a//b", ".", "..", "a/../b", "x.", "x ", "a:b", "a\\b", "a\nb", "a*", String(repeating: "a", count: 121)] {
            precondition(!FileProtocol.isValid(path: bad), bad)
        }

        // ---- status
        let raw = Data([1, 3, 0, 1, 0x00, 0x10, 0, 0, 0xA0, 0x86, 0x01, 0])
        let s = FileStatus(data: raw)!
        precondition(s.state == .receiving && s.resend && !s.truncated && s.offset == 4096 && s.size == 100_000)
        precondition(FileStatus(data: Data([2] + raw.dropFirst())) == nil)   // another version
        precondition(FileStatus(data: raw.prefix(11)) == nil)
        precondition(FileStatus(data: Data([1, 9] + raw.dropFirst(2))) == nil)
        let failed = FileStatus(data: Data([1, 5, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0]))!
        precondition(failed.state == .failed && failed.failure.contains("drive log"))
        precondition(FileStatus(data: Data([1, 5, 99, 0, 0, 0, 0, 0, 0, 0, 0, 0]))!.failure.contains("99"))

        // ---- listing: folders first, numbers by value, broken lines skipped
        let text = "f\t300\tconfig.txt\nd\t0\tlogs\nf\t12\tlog10.csv\nf\t9\tlog9.csv\nx\t1\tbad\nf\tx\tbad\nf\t1\t\nd\t0\tA b\n"
        let list = FileEntry.parse(Data(text.utf8))
        precondition(list.map(\.name) == ["A b", "logs", "config.txt", "log9.csv", "log10.csv"], "\(list.map(\.name))")
        precondition(list[0].isFolder && !list[2].isFolder && list[2].size == 300)
        precondition(FileEntry.parse(Data()).isEmpty)
        precondition(FileEntry.parse(Data("f\t5\ta\tb\n".utf8)).first?.name == "a\tb")   // a tab in a name stays

        // ---- download: in order only, acknowledged every few KB and at the end
        var b = DownloadBuffer()
        precondition(b.add(packet(0, [1, 2, 3])) == .taken && b.offset == 3)
        precondition(b.add(packet(0, [1, 2, 3])) == .duplicate && b.offset == 3)
        precondition(b.add(packet(5, [9])) == .gap && b.offset == 3)
        precondition(b.add(Data([0, 0])) == .gap)
        precondition(b.ackDue(total: 10_000) == nil)
        precondition(b.add(packet(3, [UInt8](repeating: 7, count: 4093))) == .taken && b.offset == 4096)
        precondition(b.ackDue(total: 10_000) == 4096)
        precondition(b.ackDue(total: 10_000) == 4096)   // not sent yet (no room): still due
        b.acknowledged(4096)
        precondition(b.ackDue(total: 10_000) == nil)
        precondition(b.add(packet(4096, [1])) == .taken && b.ackDue(total: 4097) == 4097)
        precondition(b.data.count == 4097 && b.data.prefix(3) == Data([1, 2, 3]))
        var resumed = DownloadBuffer(start: 1000)
        precondition(resumed.add(packet(0, [1])) == .duplicate && resumed.add(packet(1000, [5])) == .taken && resumed.offset == 1001)

        print("files (app) tests passed")
    }
}
