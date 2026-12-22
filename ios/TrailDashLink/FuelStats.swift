import Foundation

/// Long-term gas figures from the fill-ups.
///
/// The pumps don't stop at the same level every time, so a single fill-up says little: the
/// consumption is all the litres put in after the first fill-up, over the km from the first
/// to the last one. The first fill-up only marks the start (what it filled was burnt before
/// the log began).
///
/// Once the tank is logged as empty the car runs on petrol until the next fill-up: those km
/// are left out of the gas figures.
struct FuelStats: Equatable {
    struct Fill {
        var date: Date
        var km: Double
        var litres: Double
        var amd: Int
    }
    /// The tank ran out of gas. `km` nil: the odometer wasn't known.
    struct Empty {
        var date: Date
        var km: Double?
    }

    private(set) var fillCount = 0
    /// km from the first to the last fill-up; nil with fewer than two, or if the km don't go up.
    private(set) var distanceKm: Double?
    /// Of `distanceKm`, the km driven on petrol: from each empty tank to the fill-up after it.
    private(set) var petrolKm = 0.0
    /// Litres and AMD of every fill-up but the first: what was burnt over `distanceKm`.
    private(set) var litresBurnt = 0.0
    private(set) var amdBurnt = 0
    /// Everything ever paid and put in.
    private(set) var totalAMD = 0
    private(set) var totalLitres = 0.0
    /// The latest fill-up's odometer.
    private(set) var lastKm: Double?
    /// Fill-ups whose odometer is lower than the fill-up before them (by date): a km or a date
    /// typed wrong. The long-term figures only use the first and the last one's km.
    private(set) var outOfOrder = 0

    init(_ fills: [Fill], empties: [Empty] = []) {
        let s = fills.sorted { $0.date < $1.date }
        fillCount = s.count
        totalAMD = s.reduce(0) { $0 + $1.amd }
        totalLitres = s.reduce(0) { $0 + $1.litres }
        lastKm = s.last?.km
        outOfOrder = zip(s, s.dropFirst()).filter { $1.km < $0.km }.count
        guard let first = s.first, let last = s.last, s.count >= 2, last.km > first.km else { return }
        distanceKm = last.km - first.km
        litresBurnt = s.dropFirst().reduce(0) { $0 + $1.litres }
        amdBurnt = s.dropFirst().reduce(0) { $0 + $1.amd }
        petrolKm = zip(s, s.dropFirst()).reduce(0) { sum, pair in
            let (before, after) = pair
            // km typed wrong in the middle of the log must not reach the long-term figures
            guard before.km >= first.km, after.km <= last.km else { return sum }
            // logged twice on one tank: it ran out the first time
            let ranOut = empties.filter { $0.date > before.date && $0.date <= after.date }
                .compactMap(\.km).filter { $0 >= before.km && $0 <= after.km }.min()
            return sum + (ranOut.map { after.km - $0 } ?? 0)
        }
    }

    /// The km driven on gas; nil without a distance, or if none of it was on gas.
    var gasKm: Double? { distanceKm.map { $0 - petrolKm }.flatMap { $0 > 0 ? $0 : nil } }
    var litresPer100km: Double? { gasKm.map { litresBurnt / $0 * 100 } }
    var amdPerKm: Double? { gasKm.map { Double(amdBurnt) / $0 } }
    /// Average price paid per litre, over all fill-ups.
    var averagePrice: Double? { totalLitres > 0 ? Double(totalAMD) / totalLitres : nil }
}

extension FuelStats {
    init(_ fills: [FillUp], empties: [TankEmpty]) {
        self.init(fills.map { Fill(date: $0.date, km: $0.odometerKm, litres: $0.litres, amd: $0.totalAMD) },
                  empties: empties.map { Empty(date: $0.date, km: $0.odometerKm) })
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

/// Numbers typed (or pasted) on the phone. "52,4" and "52.4" both work, spaces and group
/// separators are fine, and so is a unit after the number ("79 L"). Anything else is no number
/// at all (nil), never a guess: "1.2.3", "12a5", "-5", or "12.5" where a whole number is asked.
enum NumberInput {
    static func decimal(_ text: String) -> Double? {
        guard let digits = numberPart(text) else { return nil }
        let marks = digits.indices.filter { digits[$0] == "." || digits[$0] == "," }
        guard let last = marks.last else { return Double(String(digits)) }
        let kinds = Set(marks.map { digits[$0] })
        if marks.count > 1 && kinds.count == 1 {   // "1,234,567": all group separators
            return grouped(digits).map(Double.init)
        }
        // the last separator is the decimal one; before it, groups of the other kind (or none)
        let head = Array(digits[..<last]), tail = digits[(last + 1)...]
        guard tail.allSatisfy(\.isWholeNumber) else { return nil }
        let whole: String
        if head.contains(where: { $0 == "." || $0 == "," }) {
            guard head.allSatisfy({ $0 != digits[last] }), let g = grouped(head) else { return nil }
            whole = String(g)
        } else {
            whole = String(head)
        }
        return Double((whole.isEmpty ? "0" : whole) + "." + String(tail))
    }

    /// A field that may be left empty: empty, a number, or something that isn't one (which
    /// must not be saved as "no value").
    enum Typed<T: Equatable>: Equatable {
        case empty, value(T), malformed
        var value: T? { if case .value(let v) = self { v } else { nil } }
        var isMalformed: Bool { self == .malformed }
    }
    static func optionalDecimal(_ text: String) -> Typed<Double> {
        if text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return .empty }
        return decimal(text).map(Typed.value) ?? .malformed
    }
    static func optionalWhole(_ text: String) -> Typed<Int> {
        if text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return .empty }
        return whole(text).map(Typed.value) ?? .malformed
    }

    static func whole(_ text: String) -> Int? {
        guard let digits = numberPart(text) else { return nil }
        if digits.allSatisfy(\.isWholeNumber) { return Int(String(digits)) }
        return grouped(digits)
    }

    /// The number's characters (ASCII digits, "." and ","), without spaces; nil if there is no
    /// digit, or anything but a unit of letters follows it.
    private static func numberPart(_ text: String) -> [Character]? {
        let t = text.trimmingCharacters(in: .whitespacesAndNewlines)
        let isSpace: (Character) -> Bool = { $0 == " " || $0 == "\u{A0}" || $0 == "\u{202F}" || $0 == "'" || $0 == "\u{2019}" }
        let isNumeric: (Character) -> Bool = { ($0.isASCII && $0.isWholeNumber) || $0 == "." || $0 == "," }
        let end = t.firstIndex { !isNumeric($0) && !isSpace($0) } ?? t.endIndex
        let unit = t[end...]
        guard unit.allSatisfy({ $0.isLetter || $0 == " " || $0 == "/" }) else { return nil }
        let digits = t[..<end].filter { !isSpace($0) }
        return digits.contains(where: \.isWholeNumber) ? Array(digits) : nil
    }

    /// "12,500" or "1.234.567": one kind of separator, three digits after each, one to three before.
    private static func grouped(_ digits: [Character]) -> Int? {
        let parts = String(digits).split(omittingEmptySubsequences: false) { $0 == "." || $0 == "," }
        guard Set(digits.filter { $0 == "." || $0 == "," }).count == 1, let first = parts.first,
              (1...3).contains(first.count), parts.dropFirst().allSatisfy({ $0.count == 3 }) else { return nil }
        return Int(parts.joined())
    }
}

enum Fmt {
    static func amd(_ v: Int) -> String { v.formatted(.number.grouping(.automatic)) + " AMD" }
    static func amd(_ v: Double, digits: Int = 0) -> String {
        v.formatted(.number.precision(.fractionLength(digits))) + " AMD"
    }
    static func km(_ v: Double) -> String { v.formatted(.number.precision(.fractionLength(0))) + " km" }
    static func litres(_ v: Double) -> String { v.formatted(.number.precision(.fractionLength(0...2))) + " L" }
}
