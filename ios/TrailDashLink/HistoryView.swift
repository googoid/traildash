import SwiftUI
import SwiftData

/// One line of the car log: a fill-up, an empty tank or another cost.
enum LogEntry: Identifiable {
    case fill(FillUp, kmSincePrevious: Double?)
    case empty(TankEmpty)
    case cost(Expense)

    var id: PersistentIdentifier {
        switch self {
        case .fill(let f, _): f.persistentModelID
        case .empty(let e): e.persistentModelID
        case .cost(let e): e.persistentModelID
        }
    }

    var date: Date {
        switch self {
        case .fill(let f, _): f.date
        case .empty(let e): e.date
        case .cost(let e): e.date
        }
    }

    var amd: Int {
        switch self {
        case .fill(let f, _): f.totalAMD
        case .empty: 0
        case .cost(let e): e.amountAMD
        }
    }

    /// Fill-ups (given newest first), empty tanks and costs as one timeline, newest first.
    static func merged(fills: [FillUp], empties: [TankEmpty], expenses: [Expense]) -> [LogEntry] {
        let f = fills.enumerated().map { i, fill in
            LogEntry.fill(fill, kmSincePrevious: i + 1 < fills.count ? fill.odometerKm - fills[i + 1].odometerKm : nil)
        }
        return (f + empties.map(LogEntry.empty) + expenses.map(LogEntry.cost)).sorted { $0.date > $1.date }
    }
}

/// A log line that opens its form when tapped.
struct LogEntryRow: View {
    let entry: LogEntry
    let edit: (LogEntry) -> Void

    var body: some View {
        Button {
            edit(entry)
        } label: {
            switch entry {
            case .fill(let fill, let km): FillUpRow(fill: fill, kmSincePrevious: km)
            case .empty(let empty): TankEmptyRow(empty: empty)
            case .cost(let expense): ExpenseRow(expense: expense)
            }
        }
        .foregroundStyle(.primary)
    }
}

/// The whole car log, newest first, month by month: fill-ups (with the empty tanks) and costs together or apart.
struct HistoryView: View {
    enum Filter: String, CaseIterable, Identifiable {
        case all = "All", fills = "Fill-ups", costs = "Costs"
        var id: Self { self }
    }

    private struct Month: Identifiable {
        let id: Date   // first day of the month
        var entries: [LogEntry]
        var total: Int { entries.reduce(0) { $0 + $1.amd } }
    }

    @Environment(\.modelContext) private var context
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]
    @Query(sort: \TankEmpty.date, order: .reverse) private var empties: [TankEmpty]
    @Query(sort: \Expense.date, order: .reverse) private var expenses: [Expense]

    @State private var filter = Filter.all
    @State private var editingFill: FillUp?
    @State private var editingEmpty: TankEmpty?
    @State private var editingCost: Expense?
    @State private var saveFailure: SaveFailure?

    var body: some View {
        List {
            Section {
                Picker("Show", selection: $filter) {
                    ForEach(Filter.allCases) { Text($0.rawValue).tag($0) }
                }
                .pickerStyle(.segmented)
                .listRowBackground(Color.clear)
                .listRowInsets(EdgeInsets())
            }

            if months.isEmpty {
                ContentUnavailableView(emptyTitle, systemImage: filter == .costs ? "wrench.and.screwdriver" : "fuelpump",
                                       description: Text(emptyText))
            }

            ForEach(months) { month in
                Section {
                    ForEach(month.entries) { entry in
                        LogEntryRow(entry: entry) { open($0) }
                    }
                    .onDelete { offsets in
                        for i in offsets { delete(month.entries[i]) }
                        saveFailure = context.saveOrRollback()   // on failure the rows come back
                    }
                } header: {
                    HStack {
                        Text(month.id, format: .dateTime.month(.wide).year())
                        Spacer()
                        Text(Fmt.amd(month.total)).monospacedDigit()
                    }
                }
            }
        }
        .navigationTitle("History")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            if !fills.isEmpty || !empties.isEmpty || !expenses.isEmpty {
                ShareLink(item: CarLogExport(csv: CarLogCSV.make(CarLogCSV.rows(fills: fills, empties: empties, expenses: expenses))),
                          preview: SharePreview("TrailDash car log (CSV)")) {
                    Label("Export CSV", systemImage: "square.and.arrow.up")
                }
            }
        }
        .sheet(item: $editingFill) { FillUpForm(fill: $0) }
        .sheet(item: $editingEmpty) { TankEmptyForm(empty: $0) }
        .sheet(item: $editingCost) { ExpenseForm(expense: $0) }
        .alert("Couldn't Delete", isPresented: Binding(get: { saveFailure != nil }, set: { if !$0 { saveFailure = nil } }),
               presenting: saveFailure) { _ in
            Button("OK", role: .cancel) {}
        } message: { f in
            Text("\(f.message)\n\nNothing was deleted.")
        }
    }

    private var months: [Month] {
        let all = LogEntry.merged(fills: fills, empties: empties, expenses: expenses).filter { entry in
            switch (filter, entry) {
            case (.all, _), (.fills, .fill), (.fills, .empty), (.costs, .cost): true
            default: false
            }
        }
        let cal = Calendar.current
        let groups = Dictionary(grouping: all) { cal.dateInterval(of: .month, for: $0.date)?.start ?? $0.date }
        return groups.map { Month(id: $0.key, entries: $0.value) }.sorted { $0.id > $1.id }
    }

    private var emptyTitle: String {
        switch filter {
        case .all: "Nothing Logged Yet"
        case .fills: "No Fill-ups Yet"
        case .costs: "No Costs Yet"
        }
    }

    private var emptyText: String {
        switch filter {
        case .costs: "Services, repairs, parts, insurance, washes: anything but gas."
        default: "Log each LPG fill-up: litres and the total paid. The km come from TrailDash."
        }
    }

    private func open(_ entry: LogEntry) {
        switch entry {
        case .fill(let f, _): editingFill = f
        case .empty(let e): editingEmpty = e
        case .cost(let e): editingCost = e
        }
    }

    private func delete(_ entry: LogEntry) {
        switch entry {
        case .fill(let f, _): context.delete(f)
        case .empty(let e): context.delete(e)
        case .cost(let e): context.delete(e)
        }
    }
}

struct FillUpRow: View {
    let fill: FillUp
    let kmSincePrevious: Double?

    var body: some View {
        HStack(alignment: .firstTextBaseline) {
            Image(systemName: "fuelpump.fill")
                .foregroundStyle(CostSeries.color(CostStats.gas))
                .frame(width: 24)
            VStack(alignment: .leading, spacing: 2) {
                if fill.station.isEmpty {
                    Text(fill.date, format: .dateTime.day().month(.abbreviated).year())
                } else {
                    Text(fill.station).lineLimit(1)
                    Text(fill.date, format: .dateTime.day().month(.abbreviated).year())
                        .font(.caption).foregroundStyle(.secondary)
                }
                Text(details).font(.caption).foregroundStyle(.secondary)
                if !fill.note.isEmpty {
                    Text(fill.note).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                }
            }
            Spacer()
            VStack(alignment: .trailing, spacing: 2) {
                Text(Fmt.amd(fill.totalAMD)).monospacedDigit()
                Text(Fmt.litres(fill.litres)).font(.caption).foregroundStyle(.secondary).monospacedDigit()
            }
        }
        .contentShape(Rectangle())
    }

    private var details: String {
        var parts = [Fmt.km(fill.odometerKm)]
        if let d = kmSincePrevious { parts.append(d < 0 ? "⚠ " + Fmt.km(-d) + " less than the fill-up before" : "+" + Fmt.km(d)) }
        if let p = fill.pricePerLitre { parts.append(Fmt.amd(p, digits: 0) + "/L") }
        return parts.joined(separator: " · ")
    }
}

struct TankEmptyRow: View {
    let empty: TankEmpty

    var body: some View {
        HStack(alignment: .firstTextBaseline) {
            Image(systemName: "exclamationmark.circle")
                .foregroundStyle(CostSeries.color(CostStats.gas))
                .frame(width: 24)
            VStack(alignment: .leading, spacing: 2) {
                Text("LPG Empty")
                Text(details).font(.caption).foregroundStyle(.secondary)
            }
            Spacer()
        }
        .contentShape(Rectangle())
    }

    private var details: String {
        [empty.date.formatted(.dateTime.day().month(.abbreviated).year()),
         empty.odometerKm.map(Fmt.km) ?? "no km"].joined(separator: " · ")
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
