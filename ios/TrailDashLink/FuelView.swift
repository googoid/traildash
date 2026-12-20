import SwiftUI
import SwiftData

/// The Fuel tab: log a fill-up or a cost, the long-term LPG and running-cost figures, and the
/// latest entries (the whole log is in HistoryView).
struct FuelView: View {
    @EnvironmentObject private var link: LinkManager
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]
    @Query(sort: \Expense.date, order: .reverse) private var expenses: [Expense]

    @State private var adding = false
    @State private var addingCost = false
    @State private var editing: FillUp?
    @State private var editingCost: Expense?

    private static let recentCount = 3

    var body: some View {
        NavigationStack {
            List {
                Section {
                    HStack(spacing: 12) {
                        Button {
                            adding = true
                        } label: {
                            // an explicit stack: as a Label the icon is dropped in the wide button
                            HStack(spacing: 8) {
                                Image(systemName: "fuelpump.fill")
                                Text("Fill-up")
                            }
                            .font(.title3.weight(.semibold))
                            .frame(maxWidth: .infinity, minHeight: 44)
                        }
                        .buttonStyle(.borderedProminent)
                        Button {
                            addingCost = true
                        } label: {
                            Label("Cost", systemImage: "plus")
                                .font(.title3.weight(.semibold))
                                .frame(minHeight: 44)
                                .padding(.horizontal, 8)
                        }
                        .buttonStyle(.bordered)
                    }
                    .listRowBackground(Color.clear)
                    .listRowInsets(EdgeInsets())
                } footer: {
                    if let since = kmSinceLastFill {
                        Text("\(Fmt.km(since)) since the last fill-up.")
                    }
                }

                CarLogStorageNotice()

                if fills.isEmpty {
                    ContentUnavailableView("No Fill-ups Yet", systemImage: "fuelpump",
                                           description: Text("Log each LPG fill-up: litres and the total paid. The km come from TrailDash."))
                } else {
                    summary
                }
                if !fills.isEmpty || !expenses.isEmpty {
                    costsSection
                    recent
                }
            }
            .navigationTitle("Fuel")
            .sheet(isPresented: $adding) { FillUpForm(fill: nil) }
            .sheet(item: $editing) { FillUpForm(fill: $0) }
            .sheet(isPresented: $addingCost) { ExpenseForm(expense: nil) }
            .sheet(item: $editingCost) { ExpenseForm(expense: $0) }
            #if DEBUG
            .navigationDestination(isPresented: $showHistory) { HistoryView() }
            .onAppear {
                let args = ProcessInfo.processInfo.arguments
                if args.contains("-fillUpForm") { adding = true }
                if args.contains("-costForm") { addingCost = true }
            }
            #endif
        }
    }

    #if DEBUG
    @State private var showHistory = ProcessInfo.processInfo.arguments.contains("-history")
    #endif

    private var stats: FuelStats { FuelStats(fills) }

    /// From the latest fill-up to TrailDash's odometer as last read.
    private var kmSinceLastFill: Double? {
        guard let last = fills.first, let odo = link.lastOdometer, odo.at > last.date else { return nil }
        let d = odo.km - last.odometerKm
        return d >= 0 ? d : nil
    }

    private var thisMonth: (amd: Int, count: Int) {
        let cal = Calendar.current
        let month = fills.filter { cal.isDate($0.date, equalTo: .now, toGranularity: .month) }
        return (month.reduce(0) { $0 + $1.totalAMD }, month.count)
    }

    // MARK: Summary

    private var summary: some View {
        let s = stats
        let m = thisMonth
        return Section {
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 12), GridItem(.flexible())], spacing: 12) {
                StatCard(title: "L/100 km",
                         value: s.litresPer100km.map { $0.formatted(.number.precision(.fractionLength(1))) } ?? "–",
                         caption: s.distanceKm == nil ? "needs 2 fill-ups" : "long-term")
                StatCard(title: "Gas per km",
                         value: s.amdPerKm.map { Fmt.amd($0, digits: 1) } ?? "–",
                         caption: "long-term")
                StatCard(title: "This month", value: Fmt.amd(m.amd),
                         caption: m.count == 1 ? "1 fill-up" : "\(m.count) fill-ups")
                StatCard(title: "Average price",
                         value: s.averagePrice.map { Fmt.amd($0, digits: 1) } ?? "–",
                         caption: "per litre")
            }
            .listRowBackground(Color.clear)
            .listRowInsets(EdgeInsets())
        } header: {
            Text("LPG")
        } footer: {
            if s.outOfOrder > 0 {
                Text("\(s.outOfOrder == 1 ? "One fill-up has" : "\(s.outOfOrder) fill-ups have") a lower odometer than the fill-up before: check the km and dates in the history, the figures here may be off.")
                    .foregroundStyle(.orange)
            } else if let d = s.distanceKm {
                Text("Over \(Fmt.km(d)) and \(s.fillCount) fill-ups. The pumps don't stop at the same level every time, so only the long-term figure is reliable; the first fill-up is the starting point.")
            }
        }
    }

    // MARK: Costs

    /// One card: this year's total and the running cost per km, over the six-month chart.
    private var costsSection: some View {
        let all = CostStats.costs(fills: fills, expenses: expenses)
        let cs = CostStats(fuel: stats, firstFill: fills.last?.date, costs: all)
        let monthly = CostStats.monthly(all, months: 6)
        return Section {
            VStack(alignment: .leading, spacing: 14) {
                HStack(alignment: .top) {
                    figure("This year", Fmt.amd(cs.thisYearAMD), alignment: .leading)
                    Spacer()
                    figure("Per km, everything", cs.amdPerKm.map { Fmt.amd($0, digits: 1) } ?? "–", alignment: .trailing)
                }
                if !monthly.isEmpty {
                    Divider()
                    CostChart(totals: monthly, embedded: true)
                }
            }
            .padding(12)
            .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 12))
            .listRowBackground(Color.clear)
            .listRowInsets(EdgeInsets())
        } header: {
            Text("All Costs")
        } footer: {
            if cs.amdPerKm != nil {
                Text("Per km: the gas burnt plus every other cost since the first fill-up, over the km logged.")
            } else {
                Text("The cost per km needs 2 fill-ups.")
            }
        }
    }

    private func figure(_ title: String, _ value: String, alignment: HorizontalAlignment) -> some View {
        VStack(alignment: alignment, spacing: 2) {
            Text(title).font(.subheadline).foregroundStyle(.secondary)
            Text(value)
                .font(.title3.weight(.semibold))
                .monospacedDigit()
                .lineLimit(1)
                .minimumScaleFactor(0.6)
        }
        .accessibilityElement(children: .combine)
    }

    // MARK: Recent

    private var recent: some View {
        let entries = LogEntry.merged(fills: fills, expenses: expenses)
        return Section("Recent") {
            ForEach(entries.prefix(Self.recentCount)) { entry in
                LogEntryRow(entry: entry) { entry in
                    switch entry {
                    case .fill(let f, _): editing = f
                    case .cost(let e): editingCost = e
                    }
                }
            }
            NavigationLink {
                HistoryView()
            } label: {
                LabeledContent("See All", value: "\(entries.count)")
            }
        }
    }
}

private struct StatCard: View {
    let title: String
    let value: String
    let caption: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title).font(.subheadline).foregroundStyle(.secondary)
            Text(value)
                .font(.title2.weight(.semibold))
                .monospacedDigit()
                .lineLimit(1)
                .minimumScaleFactor(0.6)
            Text(caption).font(.caption).foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(12)
        .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 12))
        .accessibilityElement(children: .combine)
    }
}
