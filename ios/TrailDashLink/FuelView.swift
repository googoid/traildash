import SwiftUI
import SwiftData

/// The Fuel & Costs tab: log a fill-up, the long-term LPG figures, and the fill-up history.
struct FuelView: View {
    @Environment(\.modelContext) private var context
    @EnvironmentObject private var link: LinkManager
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]

    @State private var adding = false
    @State private var editing: FillUp?

    var body: some View {
        NavigationStack {
            List {
                Section {
                    Button {
                        adding = true
                    } label: {
                        Label("Fill-up", systemImage: "fuelpump.fill")
                            .font(.title3.weight(.semibold))
                            .frame(maxWidth: .infinity, minHeight: 44)
                    }
                    .buttonStyle(.borderedProminent)
                    .listRowBackground(Color.clear)
                    .listRowInsets(EdgeInsets())
                } footer: {
                    if let since = kmSinceLastFill {
                        Text("\(Fmt.km(since)) since the last fill-up.")
                    }
                }

                if fills.isEmpty {
                    ContentUnavailableView("No Fill-ups Yet", systemImage: "fuelpump",
                                           description: Text("Log each LPG fill-up: litres and the total paid. The km come from TrailDash."))
                } else {
                    summary
                    history
                }
            }
            .navigationTitle("Fuel & Costs")
            .sheet(isPresented: $adding) { FillUpForm(fill: nil) }
            .sheet(item: $editing) { FillUpForm(fill: $0) }
            #if DEBUG
            .onAppear { if ProcessInfo.processInfo.arguments.contains("-fillUpForm") { adding = true } }
            #endif
        }
    }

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
            if let d = s.distanceKm {
                Text("Over \(Fmt.km(d)) and \(s.fillCount) fill-ups. The pumps don't stop at the same level every time, so only the long-term figure is reliable; the first fill-up is the starting point.")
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
