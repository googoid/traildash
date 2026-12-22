import Foundation
import CoreTransferable
import UniformTypeIdentifiers

/// The whole car log as one CSV, oldest first: fill-ups, empty tanks and costs in the same columns, so it opens
/// as one sheet (Numbers, Google Sheets, Excel). Numbers use a decimal point, dates are local time.
enum CarLogCSV {
    struct Row {
        var date: Date
        var type: String          // "fill-up", "empty" or "cost"
        var km: Double?
        var litres: Double?
        var amd: Int?             // nil: nothing was paid (an empty tank)
        var category: String
        var station: String
        var latitude: Double?
        var longitude: Double?
        var note: String
    }

    static let header = ["date", "type", "odometer_km", "litres", "amd", "amd_per_litre", "category",
                         "station", "latitude", "longitude", "note"]

    static func make(_ rows: [Row], timeZone: TimeZone = .current) -> String {
        let df = DateFormatter()
        df.locale = Locale(identifier: "en_US_POSIX")
        df.timeZone = timeZone
        df.dateFormat = "yyyy-MM-dd HH:mm"
        func num(_ v: Double?, _ digits: Int) -> String {
            guard let v else { return "" }
            return String(format: "%.\(digits)f", locale: Locale(identifier: "en_US_POSIX"), v)
        }
        var lines = [header.joined(separator: ",")]
        for r in rows.sorted(by: { $0.date < $1.date }) {
            var perLitre: Double?
            if let l = r.litres, let amd = r.amd, l > 0 { perLitre = Double(amd) / l }
            lines.append([df.string(from: r.date), r.type, num(r.km, 0), num(r.litres, 2), r.amd.map(String.init) ?? "",
                          num(perLitre, 1), r.category, r.station, num(r.latitude, 6), num(r.longitude, 6), r.note]
                .map(field).joined(separator: ","))
        }
        return lines.joined(separator: "\r\n") + "\r\n"
    }

    /// Quoted when it holds a comma, quote or line break (RFC 4180).
    static func field(_ s: String) -> String {
        guard s.contains(where: { $0 == "," || $0 == "\"" || $0 == "\n" || $0 == "\r" }) else { return s }
        return "\"" + s.replacingOccurrences(of: "\"", with: "\"\"") + "\""
    }
}

extension CarLogCSV {
    static func rows(fills: [FillUp], empties: [TankEmpty], expenses: [Expense]) -> [Row] {
        fills.map { Row(date: $0.date, type: "fill-up", km: $0.odometerKm, litres: $0.litres, amd: $0.totalAMD,
                        category: "LPG", station: $0.station, latitude: $0.latitude, longitude: $0.longitude,
                        note: $0.note) }
            + empties.map { Row(date: $0.date, type: "empty", km: $0.odometerKm, litres: nil, amd: nil,
                                category: "LPG", station: "", latitude: nil, longitude: nil, note: "") }
            + expenses.map { Row(date: $0.date, type: "cost", km: $0.odometerKm, litres: nil, amd: $0.amountAMD,
                                 category: $0.category.title, station: "", latitude: nil, longitude: nil,
                                 note: $0.note) }
    }
}

/// What the share sheet gets: a .csv file, written only when shared.
struct CarLogExport: Transferable {
    let csv: String

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(exportedContentType: .commaSeparatedText) { export in
            let name = "TrailDash car log " + Date.now.formatted(.iso8601.year().month().day()) + ".csv"
            let url = FileManager.default.temporaryDirectory.appendingPathComponent(name)
            try Data(export.csv.utf8).write(to: url, options: .atomic)
            return SentTransferredFile(url)
        }
    }
}
