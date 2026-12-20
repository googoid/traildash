import SwiftUI
import SwiftData

/// A save that failed: its form stays open with what was typed, says why, and offers to try again.
struct SaveFailure: Identifiable {
    let id = UUID()
    let message: String
}

extension ModelContext {
    /// Saves; on failure the pending changes are taken back (the form still has them, so trying
    /// again applies them afresh, and Cancel leaves nothing half-written) and the reason returned.
    func saveOrRollback() -> SaveFailure? {
        do {
            try save()
            return nil
        } catch {
            rollback()
            return SaveFailure(message: error.localizedDescription)
        }
    }
}

extension View {
    /// The alert for a failed save. `retry` does the save again.
    func saveFailureAlert(_ failure: Binding<SaveFailure?>, retry: @escaping () -> Void) -> some View {
        alert("Couldn't Save", isPresented: Binding(get: { failure.wrappedValue != nil },
                                                    set: { if !$0 { failure.wrappedValue = nil } }),
              presenting: failure.wrappedValue) { _ in
            Button("Try Again", action: retry)
            Button("Cancel", role: .cancel) {}
        } message: { f in
            Text("\(f.message)\n\nNothing was changed. What you typed is still here.")
        }
    }
}
