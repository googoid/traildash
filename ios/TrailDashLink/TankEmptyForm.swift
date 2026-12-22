import SwiftUI
import SwiftData

/// Corrects a logged empty tank (it is logged with one tap on the Fuel tab), or deletes it.
struct TankEmptyForm: View {
    let empty: TankEmpty

    @Environment(\.dismiss) private var dismiss
    @Environment(\.modelContext) private var context

    @State private var kmText = ""
    @State private var date = Date.now
    @State private var confirmDelete = false
    @State private var saveFailure: SaveFailure?

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    DatePicker("Date", selection: $date)
                    LabeledContent("Odometer") {
                        HStack(spacing: 4) {
                            TextField("unknown", text: $kmText)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                            Text("km").foregroundStyle(.secondary)
                        }
                    }
                } footer: {
                    Text(km.isMalformed ? "The odometer isn't a number: correct it or leave it empty."
                         : "TrailDash's odometer when the gas ran out. Without it, or if it isn't between the fill-ups before and after, the km on petrol still count as gas.")
                }
                Section {
                    Button("Delete", role: .destructive) { confirmDelete = true }
                }
            }
            .navigationTitle("LPG Empty")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Save", action: save).disabled(km.isMalformed)
                }
            }
            .confirmationDialog("Delete this empty tank?", isPresented: $confirmDelete, titleVisibility: .visible) {
                Button("Delete", role: .destructive, action: delete)
            }
            .saveFailureAlert($saveFailure, retry: save)
            .onAppear {
                kmText = empty.odometerKm.map { String(Int($0.rounded())) } ?? ""
                date = empty.date
            }
        }
    }

    private var km: NumberInput.Typed<Double> { NumberInput.optionalDecimal(kmText) }

    private func save() {
        guard !km.isMalformed else { return }
        empty.odometerKm = km.value
        empty.date = date
        if let failed = context.saveOrRollback() { saveFailure = failed; return }   // the form stays open
        dismiss()
    }

    private func delete() {
        context.delete(empty)
        if let failed = context.saveOrRollback() { saveFailure = failed; return }
        dismiss()
    }
}
