import SwiftUI
import SwiftData
import Charts

/// A chart series: gas, or one of the expense categories. Colours follow the series (never
/// its rank), from a categorical palette checked for colour-blind separation on the dark surface.
enum CostSeries {
    static let order: [String] = [CostStats.gas] + ExpenseCategory.allCases.map(\.rawValue)

    static func title(_ raw: String) -> String {
        raw == CostStats.gas ? "Gas" : (ExpenseCategory(rawValue: raw) ?? .other).title
    }

    private static let palette: [Color] = [
        0x338ced, 0xe76624, 0x00a888, 0xd28e05, 0xe24d8b, 0x0aac23, 0x9887ef, 0xeb6263,
    ].map { Color(red: Double($0 >> 16 & 0xff) / 255, green: Double($0 >> 8 & 0xff) / 255, blue: Double($0 & 0xff) / 255) }

    static func color(_ raw: String) -> Color {
        let i = order.firstIndex(of: raw) ?? order.firstIndex(of: ExpenseCategory.other.rawValue)!
        return palette[i % palette.count]
    }
}

/// Last six months of car costs, stacked by series. Tap a month for its breakdown.
struct CostChart: View {
    let totals: [CostStats.MonthTotal]
    @State private var selected: Date?

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            header
            Chart(totals, id: \.self) { t in
                BarMark(x: .value("Month", t.month, unit: .month),
                        y: .value("AMD", t.amd), width: .ratio(0.6))
                    .foregroundStyle(by: .value("Series", CostSeries.title(t.series)))
                    .cornerRadius(2)
                    .opacity(selectedMonth == nil || selectedMonth == t.month ? 1 : 0.4)
            }
            .chartForegroundStyleScale(domain: seriesPresent.map(CostSeries.title),
                                       range: seriesPresent.map(CostSeries.color))
            .chartXAxis {
                AxisMarks(values: .stride(by: .month)) { _ in
                    AxisValueLabel(format: .dateTime.month(.abbreviated), centered: true)
                }
            }
            .chartYAxis {
                AxisMarks(position: .leading, values: .automatic(desiredCount: 3)) { v in
                    AxisGridLine().foregroundStyle(.quaternary)
                    AxisValueLabel { if let a = v.as(Int.self) { Text(Self.short(a)) } }
                }
            }
            .chartLegend(position: .bottom, spacing: 8)
            .chartXSelection(value: $selected)
            .frame(height: 180)
        }
        .padding(12)
        .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 12))
    }

    private var seriesPresent: [String] {
        let present = Set(totals.map(\.series))
        return CostSeries.order.filter(present.contains)
    }

    private var selectedMonth: Date? {
        guard let s = selected else { return nil }
        return Calendar.current.dateInterval(of: .month, for: s)?.start
    }

    @ViewBuilder private var header: some View {
        if let m = selectedMonth {
            let parts = totals.filter { $0.month == m }.sorted { $0.amd > $1.amd }
            VStack(alignment: .leading, spacing: 2) {
                Text(m, format: .dateTime.month(.wide).year()).font(.subheadline).foregroundStyle(.secondary)
                Text(Fmt.amd(parts.reduce(0) { $0 + $1.amd })).font(.headline).monospacedDigit()
                Text(parts.map { "\(CostSeries.title($0.series)) \(Fmt.amd($0.amd))" }.joined(separator: " · "))
                    .font(.caption).foregroundStyle(.secondary).lineLimit(2)
            }
        } else {
            VStack(alignment: .leading, spacing: 2) {
                Text("Last 6 months").font(.subheadline).foregroundStyle(.secondary)
                Text("Tap a month for its breakdown.").font(.caption).foregroundStyle(.secondary)
            }
        }
    }

    /// 125 000 → "125k"
    static func short(_ amd: Int) -> String {
        amd >= 1_000_000 ? (Double(amd) / 1_000_000).formatted(.number.precision(.fractionLength(0...1))) + "M"
            : amd >= 1_000 ? "\(amd / 1_000)k" : "\(amd)"
    }
}


/// Every cost other than gas, newest first.
struct CostsListView: View {
    @Environment(\.modelContext) private var context
    @Query(sort: \Expense.date, order: .reverse) private var expenses: [Expense]
    @State private var adding = false
    @State private var editing: Expense?

    var body: some View {
        List {
            if expenses.isEmpty {
                ContentUnavailableView("No Costs Yet", systemImage: "wrench.and.screwdriver",
                                       description: Text("Services, repairs, parts, insurance, washes: anything but gas."))
            }
            ForEach(expenses) { e in
                Button { editing = e } label: { ExpenseRow(expense: e) }
                    .foregroundStyle(.primary)
            }
            .onDelete { offsets in
                for i in offsets { context.delete(expenses[i]) }
                try? context.save()
            }
        }
        .navigationTitle("Costs")
        .toolbar {
            Button { adding = true } label: { Label("Add Cost", systemImage: "plus") }
        }
        .sheet(isPresented: $adding) { ExpenseForm(expense: nil) }
        .sheet(item: $editing) { ExpenseForm(expense: $0) }
    }
}

struct ExpenseRow: View {
    let expense: Expense

    var body: some View {
        HStack(alignment: .firstTextBaseline) {
            Image(systemName: expense.category.systemImage)
                .foregroundStyle(CostSeries.color(expense.categoryRaw))
                .frame(width: 24)
            VStack(alignment: .leading, spacing: 2) {
                Text(expense.note.isEmpty ? expense.category.title : expense.note).lineLimit(1)
                Text(details).font(.caption).foregroundStyle(.secondary)
            }
            Spacer()
            Text(Fmt.amd(expense.amountAMD)).monospacedDigit()
        }
        .contentShape(Rectangle())
    }

    private var details: String {
        var parts = [expense.date.formatted(.dateTime.day().month(.abbreviated).year())]
        if !expense.note.isEmpty { parts.append(expense.category.title) }
        if let k = expense.odometerKm { parts.append(Fmt.km(k)) }
        return parts.joined(separator: " · ")
    }
}
