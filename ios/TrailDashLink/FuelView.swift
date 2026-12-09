import SwiftUI
import SwiftData

/// The Fuel & Costs tab: log a fill-up or a cost, service reminders, the long-term LPG and
/// running-cost figures, and the fill-up history.
struct FuelView: View {
    @Environment(\.modelContext) private var context
    @EnvironmentObject private var link: LinkManager
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]
    @Query(sort: \Expense.date, order: .reverse) private var expenses: [Expense]
    @Query(sort: \ServiceItem.name) private var services: [ServiceItem]

    @State private var adding = false
    @State private var editing: FillUp?
    @State private var addingCost = false
    @State private var addingService = false
    @State private var editingService: ServiceItem?
    @State private var markingDone: ServiceItem?

    var body: some View {
        NavigationStack {
            List {
                Section {
                    HStack(spacing: 12) {
                        Button {
                            adding = true
                        } label: {
                            Label("Fill-up", systemImage: "fuelpump.fill")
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

                serviceSection

                if fills.isEmpty {
                    ContentUnavailableView("No Fill-ups Yet", systemImage: "fuelpump",
                                           description: Text("Log each LPG fill-up: litres and the total paid. The km come from TrailDash."))
                } else {
                    summary
                }
                costsSection
                if !fills.isEmpty { history }
            }
            .navigationTitle("Fuel & Costs")
            .toolbar {
                if !fills.isEmpty || !expenses.isEmpty {
                    ShareLink(item: CarLogExport(csv: CarLogCSV.make(CarLogCSV.rows(fills: fills, expenses: expenses))),
                              preview: SharePreview("TrailDash car log (CSV)")) {
                        Label("Export CSV", systemImage: "square.and.arrow.up")
                    }
                }
            }
            .sheet(isPresented: $adding) { FillUpForm(fill: nil) }
            .sheet(item: $editing) { FillUpForm(fill: $0) }
            .sheet(isPresented: $addingCost) { ExpenseForm(expense: nil) }
            .sheet(isPresented: $addingService) { ServiceForm(item: nil, currentKm: currentKm) }
            .sheet(item: $editingService) { ServiceForm(item: $0, currentKm: currentKm) }
            .sheet(item: $markingDone) { MarkDoneForm(item: $0, currentKm: currentKm) }
            #if DEBUG
            .onAppear {
                let args = ProcessInfo.processInfo.arguments
                if args.contains("-fillUpForm") { adding = true }
                if args.contains("-costForm") { addingCost = true }
                if args.contains("-serviceForm") { editingService = services.first { $0.name == "LPG filters" } }
            }
            #endif
        }
    }

    private var stats: FuelStats { FuelStats(fills) }

    /// TrailDash's odometer as last read, or the latest fill-up's km if that's later.
    private var currentKm: Double? { CarLog.currentKm(odometer: link.lastOdometer?.km, fills: fills) }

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
            if let d = s.distanceKm {
                Text("Over \(Fmt.km(d)) and \(s.fillCount) fill-ups. The pumps don't stop at the same level every time, so only the long-term figure is reliable; the first fill-up is the starting point.")
            }
        }
    }

    // MARK: Service

    private var serviceSection: some View {
        let km = currentKm
        let sorted = services.sorted { a, b in
            let da = a.due(atKm: km), db = b.due(atKm: km)
            if da.status != db.status { return da.status > db.status }
            return (da.kmLeft ?? .infinity, Double(da.daysLeft ?? .max)) < (db.kmLeft ?? .infinity, Double(db.daysLeft ?? .max))
        }
        return Section {
            ForEach(sorted) { item in
                Button { editingService = item } label: { ServiceRow(item: item, due: item.due(atKm: km)) }
                    .foregroundStyle(.primary)
                    .swipeActions(edge: .leading) {
                        Button { markingDone = item } label: { Label("Done", systemImage: "checkmark") }
                            .tint(.green)
                    }
            }
            Button { addingService = true } label: {
                Label(services.isEmpty ? "Add Service Reminder" : "Add Reminder", systemImage: "plus")
            }
        } header: {
            Text("Service")
        } footer: {
            if services.isEmpty {
                Text("Oil, LPG filters, plugs…: every so many km or months. A notification comes when one is near.")
            } else {
                Text("Swipe right when one is done.")
            }
        }
    }

    // MARK: Costs

    private var costsSection: some View {
        let all = CostStats.costs(fills: fills, expenses: expenses)
        let cs = CostStats(fuel: stats, firstFill: fills.last?.date, costs: all)
        let monthly = CostStats.monthly(all, months: 6)
        return Section {
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 12), GridItem(.flexible())], spacing: 12) {
                StatCard(title: "All costs per km",
                         value: cs.amdPerKm.map { Fmt.amd($0, digits: 1) } ?? "–",
                         caption: cs.amdPerKm == nil ? "needs 2 fill-ups" : "gas + the rest")
                StatCard(title: "This year", value: Fmt.amd(cs.thisYearAMD), caption: "everything")
            }
            .listRowBackground(Color.clear)
            .listRowInsets(EdgeInsets())
            if !monthly.isEmpty {
                CostChart(totals: monthly)
                    .listRowBackground(Color.clear)
                    .listRowInsets(EdgeInsets())
            }
            NavigationLink {
                CostsListView()
            } label: {
                LabeledContent("Other Costs", value: expenses.isEmpty ? "none yet" : "\(expenses.count) · \(Fmt.amd(cs.otherAMD))")
            }
        } header: {
            Text("All Costs")
        } footer: {
            if cs.amdPerKm != nil {
                Text("Per km: the gas burnt plus every other cost since the first fill-up, over the km logged.")
            }
        }
    }

    // MARK: History

    private var history: some View {
        Section("Fill-ups") {
            ForEach(Array(fills.enumerated()), id: \.element.id) { i, fill in
                let previous = i + 1 < fills.count ? fills[i + 1] : nil
                Button {
                    editing = fill
                } label: {
                    FillUpRow(fill: fill, kmSincePrevious: previous.map { fill.odometerKm - $0.odometerKm })
                }
                .foregroundStyle(.primary)
            }
            .onDelete { offsets in
                for i in offsets { context.delete(fills[i]) }
                try? context.save()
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

private struct FillUpRow: View {
    let fill: FillUp
    let kmSincePrevious: Double?

    var body: some View {
        HStack(alignment: .firstTextBaseline) {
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
        if let d = kmSincePrevious { parts.append("+" + Fmt.km(d)) }
        if let p = fill.pricePerLitre { parts.append(Fmt.amd(p, digits: 0) + "/L") }
        return parts.joined(separator: " · ")
    }
}

private struct ServiceRow: View {
    let item: ServiceItem
    let due: ServiceDue

    var body: some View {
        HStack(alignment: .firstTextBaseline) {
            Image(systemName: item.category.systemImage)
                .foregroundStyle(.secondary)
                .frame(width: 24)
            VStack(alignment: .leading, spacing: 2) {
                Text(item.name).lineLimit(1)
                Text(due.status == .unknown ? "Set when it was last done" : due.text)
                    .font(.caption)
                    .foregroundStyle(due.status.color)
            }
            Spacer()
            switch due.status {
            case .overdue: Image(systemName: "exclamationmark.circle.fill").foregroundStyle(.red)
                .accessibilityLabel("Overdue")
            case .soon: Image(systemName: "clock.fill").foregroundStyle(.orange).accessibilityLabel("Due soon")
            case .ok, .unknown: EmptyView()
            }
        }
        .contentShape(Rectangle())
    }
}
