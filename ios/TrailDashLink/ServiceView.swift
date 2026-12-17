import SwiftUI
import SwiftData

/// The Service tab: the reminders, the ones that need doing first, each with how far through
/// its interval it is and a Done button once it's near.
struct ServiceView: View {
    @EnvironmentObject private var link: LinkManager
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]
    @Query(sort: \ServiceItem.name) private var services: [ServiceItem]

    @State private var adding = false
    @State private var editing: ServiceItem?
    @State private var markingDone: ServiceItem?

    var body: some View {
        NavigationStack {
            List {
                if services.isEmpty {
                    ContentUnavailableView {
                        Label("No Reminders Yet", systemImage: "wrench.and.screwdriver")
                    } description: {
                        Text("Oil, LPG filters, plugs…: every so many km or months. A notification comes when one is near.")
                    } actions: {
                        Button("Add Reminder") { adding = true }
                            .buttonStyle(.borderedProminent)
                    }
                } else {
                    let km = currentKm
                    let sorted = sorted(atKm: km)
                    let due = sorted.filter { $0.due(atKm: km).status >= .soon }
                    let later = sorted.filter { $0.due(atKm: km).status < .soon }
                    if !due.isEmpty {
                        Section("Needs Attention") { rows(due, km: km) }
                    }
                    if !later.isEmpty {
                        Section {
                            rows(later, km: km)
                        } header: {
                            Text(due.isEmpty ? "All Good" : "Coming Up")
                        }
                    }
                    Section {
                    } footer: {
                        Text(odometerText(km) + "Tap a reminder to change it. A notification comes when one is near.")
                    }
                }
            }
            .navigationTitle("Service")
            .toolbar {
                Button { adding = true } label: { Label("Add Reminder", systemImage: "plus") }
            }
            .sheet(isPresented: $adding) { ServiceForm(item: nil, currentKm: currentKm) }
            .sheet(item: $editing) { ServiceForm(item: $0, currentKm: currentKm) }
            .sheet(item: $markingDone) { MarkDoneForm(item: $0, currentKm: currentKm) }
            #if DEBUG
            .onAppear {
                if ProcessInfo.processInfo.arguments.contains("-serviceForm") {
                    editing = services.first { $0.name == "LPG filters" }
                }
            }
            #endif
        }
    }

    /// TrailDash's odometer as last read, or the latest fill-up's km if that's later.
    private var currentKm: Double? { CarLog.currentKm(odometer: link.lastOdometer?.km, fills: fills) }

    /// Most urgent first; within a status, the one with the least km (then days) left.
    private func sorted(atKm km: Double?) -> [ServiceItem] {
        services.sorted { a, b in
            let da = a.due(atKm: km), db = b.due(atKm: km)
            if da.status != db.status { return da.status > db.status }
            return (da.kmLeft ?? .infinity, Double(da.daysLeft ?? .max)) < (db.kmLeft ?? .infinity, Double(db.daysLeft ?? .max))
        }
    }

    private func rows(_ items: [ServiceItem], km: Double?) -> some View {
        ForEach(items) { item in
            ServiceRow(item: item, due: item.due(atKm: km), progress: item.progress(atKm: km)) {
                markingDone = item
            }
            .contentShape(Rectangle())
            .onTapGesture { editing = item }
            .accessibilityAddTraits(.isButton)
            .accessibilityAction(named: "Edit") { editing = item }
            .swipeActions(edge: .leading) {
                Button { markingDone = item } label: { Label("Done", systemImage: "checkmark") }
                    .tint(.green)
            }
        }
    }

    private func odometerText(_ km: Double?) -> String {
        km.map { "Odometer \(Fmt.km($0)). " } ?? ""
    }
}

private struct ServiceRow: View {
    let item: ServiceItem
    let due: ServiceDue
    let progress: Double?
    let markDone: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .center, spacing: 12) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(item.name).font(.headline).lineLimit(1)
                    Label(dueText, systemImage: dueImage)
                        .labelStyle(DueLabelStyle(showIcon: due.status >= .soon))
                        .font(.subheadline)
                        .foregroundStyle(due.status.color)
                }
                Spacer(minLength: 0)
                if due.status >= .soon {
                    Button(action: markDone) {
                        Label("Done", systemImage: "checkmark").fontWeight(.semibold)
                    }
                    .buttonStyle(.bordered)
                    .buttonBorderShape(.capsule)
                    .accessibilityLabel("Mark \(item.name) done")
                }
            }
            if let progress {
                ProgressView(value: progress)
                    .tint(due.status >= .soon ? due.status.color : Color(.systemGray))
                    .accessibilityHidden(true)
            }
            if !caption.isEmpty {
                Text(caption).font(.caption).foregroundStyle(.secondary)
            }
        }
        .padding(.vertical, 4)
    }

    private var dueText: String {
        due.status == .unknown ? "Set when it was last done" : due.text.prefix(1).uppercased() + due.text.dropFirst()
    }

    private var dueImage: String {
        due.status == .overdue ? "exclamationmark.circle.fill" : "clock.fill"
    }

    /// "Every 10 000 km · last at 238 400 km"
    private var caption: String {
        var parts: [String] = []
        if !item.intervalText.isEmpty { parts.append(item.intervalText) }
        if let k = item.lastDoneKm {
            parts.append("last at \(Fmt.km(k))")
        } else if let d = item.lastDoneDate {
            parts.append("last on " + d.formatted(.dateTime.day().month(.abbreviated).year()))
        }
        return parts.joined(separator: " · ")
    }
}

/// The status icon only where it says something (due soon, overdue).
private struct DueLabelStyle: LabelStyle {
    let showIcon: Bool

    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 4) {
            if showIcon { configuration.icon }
            configuration.title
        }
    }
}
