import SwiftUI
import SwiftData

/// New or edited car cost other than gas: what for, how much, when, and optionally the km.
struct ExpenseForm: View {
    let expense: Expense?   // nil = new

    @Environment(\.dismiss) private var dismiss
    @Environment(\.modelContext) private var context
    @EnvironmentObject private var link: LinkManager

    @State private var category = ExpenseCategory.service
    @State private var amdText = ""
    @State private var kmText = ""
    @State private var date = Date.now
    @State private var note = ""
    @State private var confirmDelete = false
    @State private var saveFailure: SaveFailure?
    @FocusState private var focus: Field?

    private enum Field { case amd, km }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Picker("Category", selection: $category) {
                        ForEach(ExpenseCategory.allCases) { c in
                            Label(c.title, systemImage: c.systemImage).tag(c)
                        }
                    }
                    LabeledContent("Amount") {
                        HStack(spacing: 4) {
                            TextField("0", text: $amdText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                                .focused($focus, equals: .amd)
                            Text("AMD").foregroundStyle(.secondary)
                        }
                    }
                    TextField("What was it?", text: $note, axis: .vertical)
                }

                Section {
                    DatePicker("Date", selection: $date)
                    LabeledContent("Odometer") {
                        HStack(spacing: 4) {
                            TextField("optional", text: $kmText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                                .focused($focus, equals: .km)
                            Text("km").foregroundStyle(.secondary)
                        }
                    }
                } footer: {
                    Text(km.isMalformed ? "The odometer isn't a number: correct it or leave it empty."
                         : "TrailDash's odometer, if it matters (a service, a repair).")
                }

                if expense != nil {
                    Section {
                        Button("Delete Cost", role: .destructive) { confirmDelete = true }
                    }
                }
            }
            .navigationTitle(expense == nil ? "Cost" : "Edit Cost")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Save", action: save).disabled(!valid)
                }
            }
            .confirmationDialog("Delete this cost?", isPresented: $confirmDelete, titleVisibility: .visible) {
                Button("Delete", role: .destructive, action: delete)
            }
            .saveFailureAlert($saveFailure, retry: save)
            .onAppear(perform: load)
        }
    }

    private var amd: Int? { NumberInput.whole(amdText) }
    /// Optional, and 0 is a reading like any other; text that is no number blocks the save.
    private var km: NumberInput.Typed<Double> { NumberInput.optionalDecimal(kmText) }
    private var valid: Bool { (amd ?? 0) > 0 && !km.isMalformed }

    private func load() {
        if let expense {
            category = expense.category
            amdText = String(expense.amountAMD)
            kmText = expense.odometerKm.map { String(Int($0.rounded())) } ?? ""
            date = expense.date
            note = expense.note
        } else {
            if let odo = link.lastOdometer { kmText = String(Int(odo.km.rounded())) }
            focus = .amd
        }
    }

    private func save() {
        guard valid, let a = amd else { return }
        let k = km.value
        let n = note.trimmingCharacters(in: .whitespacesAndNewlines)
        if let expense {
            expense.category = category
            expense.amountAMD = a
            expense.odometerKm = k
            expense.date = date
            expense.note = n
        } else {
            context.insert(Expense(date: date, odometerKm: k, category: category, amountAMD: a, note: n))
        }
        if let failed = context.saveOrRollback() { saveFailure = failed; return }   // the form stays open
        dismiss()
    }

    private func delete() {
        guard let expense else { return }
        context.delete(expense)
        if let failed = context.saveOrRollback() { saveFailure = failed; return }
        dismiss()
    }
}
