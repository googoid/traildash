import SwiftUI
import SwiftData
import MapKit

/// New or edited fill-up. Typed at the pump: litres and the total paid; the km come from
/// TrailDash's odometer (as last read) and can be corrected. A new fill-up records where the
/// phone is and names the station: from earlier fill-ups there, else from Apple Maps.
struct FillUpForm: View {
    let fill: FillUp?   // nil = new

    @Environment(\.dismiss) private var dismiss
    @Environment(\.modelContext) private var context
    @EnvironmentObject private var link: LinkManager
    @Query(sort: \FillUp.date, order: .reverse) private var fills: [FillUp]

    @State private var litresText = ""
    @State private var amdText = ""
    @State private var kmText = ""
    @State private var date = Date.now
    @State private var note = ""
    @State private var kmFromDash = false
    @State private var confirmDelete = false
    @State private var station = ""
    @State private var stationTyped = false      // the user's name: never overwritten
    @State private var coordinate: CLLocationCoordinate2D?
    @State private var accuracy: Double?
    @State private var locationRemoved = false
    @State private var saveFailure: SaveFailure?
    @StateObject private var locator = StationLocator()
    @FocusState private var focus: Field?

    private enum Field { case litres, amd, km, station }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    LabeledContent("Litres") {
                        TextField("0", text: $litresText)
                            .keyboardType(.decimalPad)
                            .multilineTextAlignment(.trailing)
                            .focused($focus, equals: .litres)
                    }
                    LabeledContent("Total Paid") {
                        HStack(spacing: 4) {
                            TextField("0", text: $amdText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                                .focused($focus, equals: .amd)
                            Text("AMD").foregroundStyle(.secondary)
                        }
                    }
                    if let l = litres, let a = amd, l > 0 {
                        LabeledContent("Price per Litre", value: Fmt.amd(Double(a) / l, digits: 1))
                    }
                    if (!litresText.isEmpty && litres == nil) || (!amdText.isEmpty && amd == nil) {
                        warning("Not a number.")
                    }
                    if let l = litres, l > 120 {
                        warning("More than an LPG tank usually holds. Check the litres.")
                    }
                }

                stationSection

                Section {
                    LabeledContent("Odometer") {
                        HStack(spacing: 4) {
                            TextField("0", text: $kmText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                                .focused($focus, equals: .km)
                            Text("km").foregroundStyle(.secondary)
                        }
                    }
                    if !kmText.isEmpty && km == nil {
                        warning("Not a number.")
                    }
                    if let k = km, let p = previous {
                        if k < p.odometerKm {
                            warning("Lower than the fill-up before (\(Fmt.km(p.odometerKm))).")
                        } else if k - p.odometerKm > 1500 {
                            warning("\(Fmt.km(k - p.odometerKm)) since the fill-up before. Check the km.")
                        }
                    }
                    if let k = km, let n = next, k > n.odometerKm {
                        warning("Higher than the fill-up after (\(Fmt.km(n.odometerKm))).")
                    }
                    DatePicker("Date", selection: $date)
                } footer: {
                    Text(kmFooter)
                }

                Section {
                    TextField("Note", text: $note, axis: .vertical)
                }

                if fill != nil {
                    Section {
                        Button("Delete Fill-up", role: .destructive) { confirmDelete = true }
                    }
                }
            }
            .navigationTitle(fill == nil ? "Fill-up" : "Edit Fill-up")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Save", action: save).disabled(!valid)
                }
            }
            .confirmationDialog("Delete this fill-up?", isPresented: $confirmDelete, titleVisibility: .visible) {
                Button("Delete", role: .destructive, action: delete)
            }
            .saveFailureAlert($saveFailure, retry: save)
            .onAppear(perform: load)
            .onDisappear { locator.stop() }
            .onChange(of: kmText) { _, _ in if focus == .km { kmFromDash = false } }
            .onChange(of: station) { _, _ in if focus == .station { stationTyped = true } }
            .onChange(of: locator.location) { _, loc in
                guard let loc, !locationRemoved else { return }
                coordinate = loc.coordinate
                accuracy = loc.horizontalAccuracy
                suggestStation()
            }
            .onChange(of: locator.mapStations) { _, _ in suggestStation() }
        }
    }

    // MARK: Station

    private var stationSection: some View {
        Section {
            HStack {
                TextField("Gas Station", text: $station)
                    .focused($focus, equals: .station)
                    .textInputAutocapitalization(.words)
                if !suggestions.isEmpty {
                    Menu {
                        ForEach(suggestions, id: \.self) { name in
                            Button(name) {
                                station = name
                                stationTyped = true
                            }
                        }
                    } label: {
                        Image(systemName: "list.bullet.circle")
                    }
                    .accessibilityLabel("Nearby stations")
                }
            }
            if let c = coordinate {
                Map(initialPosition: .camera(MapCamera(centerCoordinate: c, distance: 700)),
                    interactionModes: []) {
                    Marker(station.isEmpty ? "Fill-up" : station, systemImage: "fuelpump.fill", coordinate: c)
                }
                .id("\(c.latitude),\(c.longitude)")   // follows a better fix
                .frame(height: 150)
                .listRowInsets(EdgeInsets())
                Button("Remove Location", role: .destructive) {
                    coordinate = nil
                    accuracy = nil
                    locationRemoved = true
                    locator.stop()
                }
            }
        } header: {
            Text("Where")
        } footer: {
            Text(stationFooter)
        }
    }

    /// The user's own names for stations here first, then Apple Maps', nearest first.
    private var suggestions: [String] {
        var names: [String] = []
        if let c = coordinate {
            let here = CLLocation(latitude: c.latitude, longitude: c.longitude)
            names += FillUp.ownStationNames(near: here, in: fills.filter { $0.persistentModelID != fill?.persistentModelID })
        }
        names += locator.mapStations.map(\.name)
        var seen = Set<String>()
        return names.filter { seen.insert($0).inserted }
    }

    private func suggestStation() {
        guard !stationTyped, fill == nil, let first = suggestions.first else { return }
        station = first
    }

    private var stationFooter: String {
        if coordinate != nil {
            var t = accuracy.map { "Location ± \(Int($0.rounded())) m." } ?? "Location recorded."
            if fill == nil && date < Date.now.addingTimeInterval(-3600) {
                t += " That's where you are now; remove it if the fill-up was somewhere else."
            } else if fill == nil && suggestions.isEmpty && locator.state != .locating {
                t += " No station known here: type its name, and the next fill-up here gets it."
            }
            return t
        }
        if fill != nil || locationRemoved { return "No location." }
        switch locator.state {
        case .idle, .locating: return "Finding where you are…"
        case .located: return ""
        case .unavailable: return "No location. Allow Location for TrailDash Link in Settings to record the station."
        }
    }

    // MARK: Values

    private var litres: Double? { NumberInput.decimal(litresText) }
    private var amd: Int? { NumberInput.whole(amdText) }
    private var km: Double? { NumberInput.decimal(kmText) }

    private var valid: Bool {
        guard let l = litres, let a = amd, let k = km else { return false }
        return l > 0 && a > 0 && k >= 0   // TrailDash's odometer starts at 0: a fine first fill-up
    }

    /// The fill-up before this one (by date).
    private var previous: FillUp? {
        fills.first { $0.date < date && $0.persistentModelID != fill?.persistentModelID }
    }

    /// The fill-up after this one (by date), when an older one is edited or added late.
    private var next: FillUp? {
        fills.last { $0.date > date && $0.persistentModelID != fill?.persistentModelID }
    }

    private var kmFooter: String {
        if kmFromDash, let odo = link.lastOdometer {
            let ago = RelativeDateTimeFormatter().localizedString(for: odo.at, relativeTo: .now)
            return "From TrailDash, read \(ago). Correct it if TrailDash missed a drive."
        }
        if fill == nil && link.lastOdometer == nil {
            return "TrailDash's odometer hasn't been read yet: connect to TrailDash once, or type its km."
        }
        return "TrailDash's odometer."
    }

    private func load() {
        if let fill {
            litresText = fill.litres.formatted(.number.precision(.fractionLength(0...2)).grouping(.never))
            amdText = String(fill.totalAMD)
            kmText = String(Int(fill.odometerKm.rounded()))
            date = fill.date
            note = fill.note
            station = fill.station
            stationTyped = true
            coordinate = fill.location?.coordinate
        } else {
            locator.start()
            if let odo = link.lastOdometer {
                kmText = String(Int(odo.km.rounded()))
                kmFromDash = true
            }
            focus = .litres
        }
    }

    private func save() {
        guard valid, let l = litres, let a = amd, let k = km else { return }
        if let fill {
            fill.litres = l
            fill.totalAMD = a
            fill.odometerKm = k
            fill.date = date
            fill.note = note
            fill.station = station.trimmingCharacters(in: .whitespaces)
            fill.latitude = coordinate?.latitude
            fill.longitude = coordinate?.longitude
        } else {
            context.insert(FillUp(date: date, odometerKm: k, litres: l, totalAMD: a, note: note,
                                  station: station.trimmingCharacters(in: .whitespaces),
                                  latitude: coordinate?.latitude, longitude: coordinate?.longitude))
        }
        if let failed = context.saveOrRollback() { saveFailure = failed; return }   // the form stays open
        dismiss()
    }

    private func delete() {
        guard let fill else { return }
        context.delete(fill)
        if let failed = context.saveOrRollback() { saveFailure = failed; return }
        dismiss()
    }

    private func warning(_ text: String) -> some View {
        Label(text, systemImage: "exclamationmark.triangle.fill")
            .font(.subheadline)
            .foregroundStyle(.orange)
    }
}
