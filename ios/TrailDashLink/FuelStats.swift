import Foundation

/// Long-term gas figures from the fill-ups.
///
/// The pumps don't stop at the same level every time, so a single fill-up says little: the
/// consumption is all the litres put in after the first fill-up, over the km from the first
/// to the last one. The first fill-up only marks the start (what it filled was burnt before
/// the log began).
struct FuelStats: Equatable {
    struct Fill {
        var date: Date
        var km: Double
        var litres: Double
        var amd: Int
    }

    private(set) var fillCount = 0
    /// km from the first to the last fill-up; nil with fewer than two, or if the km don't go up.
    private(set) var distanceKm: Double?
    /// Litres and AMD of every fill-up but the first: what was burnt over `distanceKm`.
    private(set) var litresBurnt = 0.0
    private(set) var amdBurnt = 0
    /// Everything ever paid and put in.
    private(set) var totalAMD = 0
    private(set) var totalLitres = 0.0
    /// The latest fill-up's odometer.
    private(set) var lastKm: Double?

    init(_ fills: [Fill]) {
        let s = fills.sorted { $0.date < $1.date }
        fillCount = s.count
        totalAMD = s.reduce(0) { $0 + $1.amd }
        totalLitres = s.reduce(0) { $0 + $1.litres }
        lastKm = s.last?.km
        guard let first = s.first, let last = s.last, s.count >= 2, last.km > first.km else { return }
        distanceKm = last.km - first.km
        litresBurnt = s.dropFirst().reduce(0) { $0 + $1.litres }
        amdBurnt = s.dropFirst().reduce(0) { $0 + $1.amd }
    }

    var litresPer100km: Double? { distanceKm.map { litresBurnt / $0 * 100 } }
    var amdPerKm: Double? { distanceKm.map { Double(amdBurnt) / $0 } }
    /// Average price paid per litre, over all fill-ups.
    var averagePrice: Double? { totalLitres > 0 ? Double(totalAMD) / totalLitres : nil }
}

extension FuelStats {
    init(_ fills: [FillUp]) {
        self.init(fills.map { Fill(date: $0.date, km: $0.odometerKm, litres: $0.litres, amd: $0.totalAMD) })
    }
}

/// Gas plus every other car cost.
struct CostStats: Equatable {
    struct Cost {
        var date: Date
        var amd: Int
        /// ExpenseCategory raw value; "gas" for fill-ups.
        var series: String
    }

    /// One bar segment of the monthly chart.
    struct MonthTotal: Hashable {
        var month: Date      // first day of the month
        var series: String
        var amd: Int
    }

    static let gas = "gas"

    /// Gas burnt over the logged km plus the other costs from the first fill-up on, per km.
    private(set) var amdPerKm: Double?
    /// Everything paid since 1 January.
    private(set) var thisYearAMD = 0
    /// All costs other than gas, ever.
    private(set) var otherAMD = 0

    init(fuel: FuelStats, firstFill: Date?, costs: [Cost], now: Date = .now, calendar: Calendar = .current) {
        let others = costs.filter { $0.series != CostStats.gas }
        otherAMD = others.reduce(0) { $0 + $1.amd }
        thisYearAMD = costs.filter { calendar.isDate($0.date, equalTo: now, toGranularity: .year) }
            .reduce(0) { $0 + $1.amd }
        if let d = fuel.distanceKm, let start = firstFill {
            let othersInSpan = others.filter { $0.date >= start }.reduce(0) { $0 + $1.amd }
            amdPerKm = Double(fuel.amdBurnt + othersInSpan) / d
        }
    }

    /// Totals per month and series for the last `months` months (this one included), oldest first.
    static func monthly(_ costs: [Cost], months: Int, now: Date = .now, calendar: Calendar = .current) -> [MonthTotal] {
        guard let thisMonth = calendar.dateInterval(of: .month, for: now)?.start,
              let start = calendar.date(byAdding: .month, value: -(months - 1), to: thisMonth) else { return [] }
        var sums: [Date: [String: Int]] = [:]
        for c in costs where c.date >= start && c.date <= now {
            guard let m = calendar.dateInterval(of: .month, for: c.date)?.start else { continue }
            sums[m, default: [:]][c.series, default: 0] += c.amd
        }
        return sums.keys.sorted().flatMap { m in
            sums[m]!.keys.sorted().map { MonthTotal(month: m, series: $0, amd: sums[m]![$0]!) }
        }
    }
}

extension CostStats {
    static func costs(fills: [FillUp], expenses: [Expense]) -> [Cost] {
        fills.map { Cost(date: $0.date, amd: $0.totalAMD, series: gas) }
            + expenses.map { Cost(date: $0.date, amd: $0.amountAMD, series: $0.categoryRaw) }
    }
}

/// Numbers typed on the phone: "52,4" and "52.4" both work, spaces and group separators are ignored.
enum NumberInput {
    static func decimal(_ text: String) -> Double? {
        var t = text.filter { $0.isNumber || $0 == "." || $0 == "," }
        // one separator: the decimal one, whichever it is; several: the last one is decimal
        if let i = t.lastIndex(where: { $0 == "." || $0 == "," }) {
            let head = t[..<i].filter(\.isNumber)
            let tail = t[t.index(after: i)...].filter(\.isNumber)
            t = head + "." + tail
        }
        return Double(t)
    }

    static func whole(_ text: String) -> Int? { Int(text.filter(\.isNumber)) }
}

enum Fmt {
    static func amd(_ v: Int) -> String { v.formatted(.number.grouping(.automatic)) + " AMD" }
    static func amd(_ v: Double, digits: Int = 0) -> String {
        v.formatted(.number.precision(.fractionLength(digits))) + " AMD"
    }
    static func km(_ v: Double) -> String { v.formatted(.number.precision(.fractionLength(0))) + " km" }
    static func litres(_ v: Double) -> String { v.formatted(.number.precision(.fractionLength(0...2))) + " L" }
}
