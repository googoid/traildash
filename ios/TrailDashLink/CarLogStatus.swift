import CloudKit
import SwiftUI

/// Where the car log is kept right now, for the notice on the Fuel tab.
@MainActor
final class CarLogStatus: ObservableObject {
    static let shared = CarLogStatus()

    @Published private(set) var storage = CarLog.storage

    /// Asks iCloud whether someone is signed in. Only with the iCloud store open: that proves
    /// the app has its CloudKit entitlement, without which the question itself would crash.
    func refresh() async {
        guard CarLog.storage == .iCloud else {
            storage = CarLog.storage
            return
        }
        let status = try? await CKContainer.default().accountStatus()
        storage = CarLogStorage.resolve(cloudStoreOpened: true, signedIn: status.map { $0 == .available })
    }
}

/// The notice itself; nothing while the log syncs.
struct CarLogStorageNotice: View {
    @ObservedObject private var status = CarLogStatus.shared
    @Environment(\.scenePhase) private var phase

    var body: some View {
        Group {
            if let notice = status.storage.notice {
                Section {
                    Label(notice, systemImage: "icloud.slash")
                        .font(.subheadline)
                        .foregroundStyle(.orange)
                }
            }
        }
        .task(id: phase) { if phase == .active { await status.refresh() } }
    }
}
