import SwiftUI
import SwiftData

/// New or edited fill-up. Typed at the pump: litres and the total paid; the km come from
/// TrailDash's odometer (as last read) and can be corrected.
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
    @FocusState private var focus: Field?

    private enum Field { case litres, amd, km }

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
                    if let l = litres, l > 120 {
                        warning("More than an LPG tank usually holds. Check the litres.")
                    }
                }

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
                    if let k = km, let p = previous {
                        if k < p.odometerKm {
                            warning("Lower than the fill-up before (\(Fmt.km(p.odometerKm))).")
                        } else if k - p.odometerKm > 1500 {
                            warning("\(Fmt.km(k - p.odometerKm)) since the fill-up before. Check the km.")
                        }
                    }
                    DatePicker("Date", selection: $date)
                } footer: {
                    Text(kmFooter)
                }

                Section {
                    TextField("Note (station, …)", text: $note, axis: .vertical)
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
                Button("Delete", role: .destructive) {
                    if let fill { context.delete(fill); try? context.save() }
                    dismiss()
                }
            }
            .onAppear(perform: load)
            .onChange(of: kmText) { _, _ in if focus == .km { kmFromDash = false } }
        }
    }

    // MARK: Values

    private var litres: Double? { NumberInput.decimal(litresText) }
    private var amd: Int? { NumberInput.whole(amdText) }
    private var km: Double? { NumberInput.decimal(kmText) }

    private var valid: Bool {
        guard let l = litres, let a = amd, let k = km else { return false }
        return l > 0 && a > 0 && k > 0
    }

    /// The fill-up before this one (by date).
    private var previous: FillUp? {
        fills.first { $0.date < date && $0.persistentModelID != fill?.persistentModelID }
    }

    private var kmFooter: String {
        if kmFromDash, let odo = link.lastOdometer {
            let ago = RelativeDateTimeFormatter().localizedString(for: odo.at, relativeTo: .now)
            return "From TrailDash, read \(ago). Correct it if TrailDash missed a drive."
        }
        if fill == nil && link.lastOdometer == nil {
            return "TrailDash's odometer hasn't been read yet: type the car's odometer, and set TrailDash to it in Device Settings."
        }
        return "The car's odometer."
    }

    private func load() {
        if let fill {
            litresText = fill.litres.formatted(.number.precision(.fractionLength(0...2)).grouping(.never))
            amdText = String(fill.totalAMD)
            kmText = String(Int(fill.odometerKm.rounded()))
            date = fill.date
            note = fill.note
        } else {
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
        } else {
            context.insert(FillUp(date: date, odometerKm: k, litres: l, totalAMD: a, note: note))
        }
        try? context.save()
        dismiss()
    }

    private func warning(_ text: String) -> some View {
        Label(text, systemImage: "exclamationmark.triangle.fill")
            .font(.subheadline)
            .foregroundStyle(.orange)
    }
}
