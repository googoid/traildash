import SwiftUI
import SwiftData

/// New or edited service reminder: what, every how many km and/or months, and when it was last done.
struct ServiceForm: View {
    let item: ServiceItem?   // nil = new
    /// TrailDash's odometer as last known (pre-fills "last done" and "mark done").
    let currentKm: Double?

    @Environment(\.dismiss) private var dismiss
    @Environment(\.modelContext) private var context

    @State private var name = ""
    @State private var category = ExpenseCategory.service
    @State private var everyKmText = ""
    @State private var everyMonthsText = ""
    @State private var lastKmText = ""
    @State private var lastDateKnown = true
    @State private var lastDate = Date.now
    @State private var confirmDelete = false
    @State private var markingDone = false

    /// Typical intervals, a starting point: check the car's and the LPG installer's.
    private static let presets: [(name: String, category: ExpenseCategory, km: Int?, months: Int?)] = [
        ("Engine oil & filter", .service, 7_500, 12),
        ("LPG filters", .lpgSystem, 10_000, nil),
        ("LPG reducer service", .lpgSystem, 40_000, nil),
        ("Spark plugs", .service, 30_000, nil),
        ("Air filter", .service, 15_000, nil),
        ("Timing belt", .service, 150_000, 96),
        ("Insurance", .insurance, nil, 12),
    ]

    var body: some View {
        NavigationStack {
            Form {
                if let item {
                    Section {
                        let due = item.due(atKm: currentKm)
                        if due.status != .unknown {
                            LabeledContent("Due", value: due.text)
                                .foregroundStyle(due.status.color)
                        }
                        Button {
                            markingDone = true
                        } label: {
                            Label("Mark Done…", systemImage: "checkmark.circle")
                        }
                    }
                }

                Section {
                    HStack {
                        TextField("Name", text: $name)
                            .textInputAutocapitalization(.sentences)
                        if item == nil {
                            Menu {
                                ForEach(Self.presets, id: \.name) { p in
                                    Button(p.name) { apply(p) }
                                }
                            } label: {
                                Image(systemName: "list.bullet.circle")
                            }
                            .accessibilityLabel("Common items")
                        }
                    }
                    Picker("Category", selection: $category) {
                        ForEach(ExpenseCategory.allCases) { c in
                            Label(c.title, systemImage: c.systemImage).tag(c)
                        }
                    }
                }

                Section {
                    numberField("Every", text: $everyKmText, unit: "km")
                    numberField("Or Every", text: $everyMonthsText, unit: "months")
                } header: {
                    Text("Interval")
                } footer: {
                    Text("Whichever comes first. Leave one empty if it doesn't apply.")
                }

                Section {
                    numberField("Odometer", text: $lastKmText, unit: "km", placeholder: "unknown")
                    Toggle("Date Known", isOn: $lastDateKnown)
                    if lastDateKnown {
                        DatePicker("Date", selection: $lastDate, displayedComponents: .date)
                    }
                } header: {
                    Text("Last Done")
                } footer: {
                    Text("TrailDash's odometer. Reminders by km come when TrailDash's odometer is read, also on a drive with the phone locked.")
                }

                if item != nil {
                    Section {
                        Button("Delete Reminder", role: .destructive) { confirmDelete = true }
                    }
                }
            }
            .navigationTitle(item == nil ? "Service Reminder" : "Edit Reminder")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Save", action: save).disabled(!valid)
                }
            }
            .confirmationDialog("Delete this reminder?", isPresented: $confirmDelete, titleVisibility: .visible) {
                Button("Delete", role: .destructive) {
                    if let item { context.delete(item); try? context.save() }
                    ServiceReminders.rescheduleAll(in: context)
                    dismiss()
                }
            }
            .sheet(isPresented: $markingDone) {
                if let item { MarkDoneForm(item: item, currentKm: currentKm) { dismiss() } }
            }
            .onAppear(perform: load)
        }
    }

    private var everyKm: Double? { NumberInput.decimal(everyKmText).flatMap { $0 > 0 ? $0 : nil } }
    private var everyMonths: Int? { NumberInput.whole(everyMonthsText).flatMap { $0 > 0 ? $0 : nil } }
    private var lastKm: Double? { NumberInput.decimal(lastKmText).flatMap { $0 > 0 ? $0 : nil } }

    private var valid: Bool {
        !name.trimmingCharacters(in: .whitespaces).isEmpty && (everyKm != nil || everyMonths != nil)
    }

    private func apply(_ p: (name: String, category: ExpenseCategory, km: Int?, months: Int?)) {
        name = p.name
        category = p.category
        everyKmText = p.km.map(String.init) ?? ""
        everyMonthsText = p.months.map(String.init) ?? ""
    }

    private func load() {
        if let item {
            name = item.name
            category = item.category
            everyKmText = item.intervalKm.map { String(Int($0.rounded())) } ?? ""
            everyMonthsText = item.intervalMonths.map(String.init) ?? ""
            lastKmText = item.lastDoneKm.map { String(Int($0.rounded())) } ?? ""
            lastDateKnown = item.lastDoneDate != nil
            lastDate = item.lastDoneDate ?? .now
        } else if let km = currentKm {
            lastKmText = String(Int(km.rounded()))
        }
    }

    private func save() {
        guard valid else { return }
        let target = item ?? ServiceItem(name: "")
        target.name = name.trimmingCharacters(in: .whitespaces)
        target.category = category
        target.intervalKm = everyKm
        target.intervalMonths = everyMonths
        target.lastDoneKm = lastKm
        target.lastDoneDate = lastDateKnown ? lastDate : nil
        ServiceReminders.settle(target, currentKm: currentKm)
        if item == nil { context.insert(target) }
        try? context.save()
        ServiceReminders.requestPermission()
        ServiceReminders.rescheduleAll(in: context)
        dismiss()
    }

    private func numberField(_ title: String, text: Binding<String>, unit: String, placeholder: String = "") -> some View {
        LabeledContent(title) {
            HStack(spacing: 4) {
                TextField(placeholder, text: text)
                    .keyboardType(.numberPad)
                    .multilineTextAlignment(.trailing)
                Text(unit).foregroundStyle(.secondary)
            }
        }
    }
}

/// The service was done: restart its interval from now, and log what it cost.
struct MarkDoneForm: View {
    let item: ServiceItem
    let currentKm: Double?
    /// Instead of dismissing itself (closes the form it was opened from too).
    var onDone: (() -> Void)?

    @Environment(\.dismiss) private var dismiss
    @Environment(\.modelContext) private var context

    @State private var kmText = ""
    @State private var date = Date.now
    @State private var amdText = ""
    @State private var note = ""

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    LabeledContent("Odometer") {
                        HStack(spacing: 4) {
                            TextField("unknown", text: $kmText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                            Text("km").foregroundStyle(.secondary)
                        }
                    }
                    DatePicker("Date", selection: $date, displayedComponents: .date)
                }
                Section {
                    LabeledContent("Cost") {
                        HStack(spacing: 4) {
                            TextField("optional", text: $amdText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                            Text("AMD").foregroundStyle(.secondary)
                        }
                    }
                    TextField("Note", text: $note, axis: .vertical)
                } footer: {
                    Text("With a cost, it's added to the costs as \(item.category.title): \(item.name).")
                }
            }
            .navigationTitle(item.name)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) { Button("Done", action: save) }
            }
            .onAppear {
                if let km = currentKm { kmText = String(Int(km.rounded())) }
            }
        }
    }

    private func save() {
        let km = NumberInput.decimal(kmText).flatMap { $0 > 0 ? $0 : nil }
        item.lastDoneKm = km
        item.lastDoneDate = date
        ServiceReminders.settle(item, currentKm: currentKm)
        if let amd = NumberInput.whole(amdText), amd > 0 {
            let n = note.trimmingCharacters(in: .whitespacesAndNewlines)
            context.insert(Expense(date: date, odometerKm: km, category: item.category, amountAMD: amd,
                                   note: n.isEmpty ? item.name : "\(item.name): \(n)"))
        }
        try? context.save()
        ServiceReminders.rescheduleAll(in: context)
        if let onDone { onDone() } else { dismiss() }
    }
}

extension ServiceDue.Status {
    var color: Color {
        switch self {
        case .overdue: .red
        case .soon: .orange
        case .ok, .unknown: .secondary
        }
    }
}
