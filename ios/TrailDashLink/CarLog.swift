import Foundation
import SwiftData

// The car log: LPG fill-ups, when the tank ran empty, other car costs and service reminders. Stored with SwiftData and
// synced through the user's private iCloud database (CloudKit).
//
// CloudKit rules for these models: every property has a default or is optional, no unique
// attributes, enums are stored as their raw String (a new case in a later version then reads
// as .other on an old app instead of failing). Schema changes must stay additive: new
// properties with defaults, never renamed or removed ones.
//
// Money is whole drams (AMD). Distances are TrailDash's odometer km (see DeviceConfig.odometerKm).

/// One gas fill-up: what the pump showed and what it cost.
@Model
final class FillUp {
    var date: Date = Date.now
    /// Odometer at the fill-up, km. Pre-filled from TrailDash, corrected by hand when needed.
    var odometerKm: Double = 0
    var litres: Double = 0
    var totalAMD: Int = 0
    var note: String = ""
    /// Gas station name: the user's own, or from Apple Maps.
    var station: String = ""
    /// Where the phone was when the fill-up was logged (nil: unknown or removed).
    var latitude: Double?
    var longitude: Double?

    init(date: Date = .now, odometerKm: Double, litres: Double, totalAMD: Int, note: String = "",
         station: String = "", latitude: Double? = nil, longitude: Double? = nil) {
        self.date = date
        self.odometerKm = odometerKm
        self.litres = litres
        self.totalAMD = totalAMD
        self.note = note
        self.station = station
        self.latitude = latitude
        self.longitude = longitude
    }

    /// AMD per litre, nil without litres.
    var pricePerLitre: Double? { litres > 0 ? Double(totalAMD) / litres : nil }
}

/// The LPG tank ran empty: logged with one tap, the car runs on petrol until the next fill-up.
@Model
final class TankEmpty {
    var date: Date = Date.now
    /// TrailDash's odometer at that moment, if it was known.
    var odometerKm: Double?

    init(date: Date = .now, odometerKm: Double?) {
        self.date = date
        self.odometerKm = odometerKm
    }
}

enum ExpenseCategory: String, CaseIterable, Identifiable {
    case service, lpgSystem, repair, parts, insurance, wash, other

    var id: String { rawValue }

    var title: String {
        switch self {
        case .service: "Service"
        case .lpgSystem: "LPG System"
        case .repair: "Repair"
        case .parts: "Parts"
        case .insurance: "Insurance"
        case .wash: "Wash"
        case .other: "Other"
        }
    }

    var systemImage: String {
        switch self {
        case .service: "wrench.and.screwdriver"
        case .lpgSystem: "flame"
        case .repair: "hammer"
        case .parts: "gearshape.2"
        case .insurance: "doc.text"
        case .wash: "drop"
        case .other: "ellipsis.circle"
        }
    }
}

/// A car cost other than fuel.
@Model
final class Expense {
    var date: Date = Date.now
    /// Odometer when it happened, if known.
    var odometerKm: Double?
    var categoryRaw: String = ExpenseCategory.other.rawValue
    var amountAMD: Int = 0
    var note: String = ""

    init(date: Date = .now, odometerKm: Double? = nil, category: ExpenseCategory, amountAMD: Int, note: String = "") {
        self.date = date
        self.odometerKm = odometerKm
        self.categoryRaw = category.rawValue
        self.amountAMD = amountAMD
        self.note = note
    }

    var category: ExpenseCategory {
        get { ExpenseCategory(rawValue: categoryRaw) ?? .other }
        set { categoryRaw = newValue.rawValue }
    }
}

/// Something done every so many km and/or months (oil, LPG filters, valve clearance...).
@Model
final class ServiceItem {
    var name: String = ""
    var categoryRaw: String = ExpenseCategory.service.rawValue
    var intervalKm: Double?
    var intervalMonths: Int?
    var lastDoneKm: Double?
    var lastDoneDate: Date?
    /// Names its scheduled notifications (persistent model IDs aren't stable strings).
    var reminderID: String = ""
    /// The due km a "due soon" notification was already sent for (once per due km, across devices).
    var notifiedDueKm: Double?

    init(name: String, category: ExpenseCategory = .service, intervalKm: Double? = nil, intervalMonths: Int? = nil,
         lastDoneKm: Double? = nil, lastDoneDate: Date? = nil) {
        self.name = name
        self.categoryRaw = category.rawValue
        self.intervalKm = intervalKm
        self.intervalMonths = intervalMonths
        self.lastDoneKm = lastDoneKm
        self.lastDoneDate = lastDoneDate
        self.reminderID = UUID().uuidString
    }

    var category: ExpenseCategory {
        get { ExpenseCategory(rawValue: categoryRaw) ?? .other }
        set { categoryRaw = newValue.rawValue }
    }

    /// Odometer km at which it is due next, if it has a km interval and was done before.
    var dueKm: Double? {
        guard let every = intervalKm, let last = lastDoneKm else { return nil }
        return last + every
    }

    /// Date it is due next, if it has a month interval and was done before.
    var dueDate: Date? {
        guard let months = intervalMonths, let last = lastDoneDate else { return nil }
        return Calendar.current.date(byAdding: .month, value: months, to: last)
    }
}

/// Where the log is kept. Entries are saved on the phone in every case; the question is
/// whether they also reach iCloud (and the user's other devices, and a new phone).
enum CarLogStorage: Equatable {
    case iCloud      // synced, or will be once the phone is online
    case signedOut   // nobody is signed in to iCloud: on this phone only until someone is
    case localOnly   // the iCloud store couldn't be opened: on this phone only
    case memory      // demo data, gone when the app closes

    /// signedIn nil: iCloud didn't say (offline, or asked too early) - no notice for that.
    static func resolve(cloudStoreOpened: Bool, signedIn: Bool?) -> CarLogStorage {
        if !cloudStoreOpened { return .localOnly }
        return signedIn == false ? .signedOut : .iCloud
    }

    var notice: String? {
        switch self {
        case .iCloud, .memory: nil
        case .signedOut: "Not signed in to iCloud: the log is kept on this phone only. Sign in under Settings and it syncs."
        case .localOnly: "iCloud sync isn't available in this build: the log is kept on this phone only."
        }
    }
}

enum CarLog {
    static let models: [any PersistentModel.Type] = [FillUp.self, TankEmpty.self, Expense.self, ServiceItem.self]
    /// How makeContainer() opened the store (CarLogStatus adds whether iCloud has a user).
    private(set) static var storage = CarLogStorage.iCloud

    /// The km "now": TrailDash's odometer as last read, or the latest fill-up's if that's later
    /// (typed in by hand). Fills are newest first.
    static func currentKm(odometer: Double?, fills: [FillUp]) -> Double? {
        [odometer, fills.first?.odometerKm].compactMap { $0 }.max()
    }

    /// The tank is empty now: the latest time it ran out, if no fill-up came after it.
    /// Both are newest first.
    static func emptyNow(empties: [TankEmpty], fills: [FillUp]) -> TankEmpty? {
        guard let empty = empties.first else { return nil }
        if let fill = fills.first, fill.date >= empty.date { return nil }
        return empty
    }

    /// The store, synced with iCloud when the app has the entitlement and the user is signed in
    /// (otherwise local; CloudKit catches up once iCloud is available). Falls back to a local
    /// store if CloudKit setup fails, so a signing/entitlement problem never loses the log.
    static func makeContainer(inMemory: Bool = false) -> ModelContainer {
        let schema = Schema(models)
        if inMemory {
            storage = .memory
            return try! ModelContainer(for: schema, configurations: ModelConfiguration(isStoredInMemoryOnly: true))
        }
        do {
            return try ModelContainer(for: schema, configurations: ModelConfiguration(cloudKitDatabase: .automatic))
        } catch {
            print("[carlog] iCloud store failed (\(error)); using a local store")
            storage = .localOnly
        }
        do {
            return try ModelContainer(for: schema, configurations: ModelConfiguration(cloudKitDatabase: .none))
        } catch {
            fatalError("[carlog] can't open the store: \(error)")
        }
    }

    #if DEBUG
    /// Pretend log for the -demoDevice launch argument (screenshots, UI work).
    @MainActor
    static func insertDemoData(into context: ModelContext) {
        let cal = Calendar.current
        func daysAgo(_ d: Int) -> Date { cal.date(byAdding: .day, value: -d, to: .now)! }
        var km = 246_900.0
        let stations = [("Station North", 40.2050, 44.5300), ("Station Centre", 40.1776, 44.5126)]
        for i in 0..<8 {
            let litres = [52.4, 48.9, 55.1, 50.2, 47.8, 53.6, 51.0, 49.3][i]
            let s = stations[i % 2]
            context.insert(FillUp(date: daysAgo(70 - i * 9), odometerKm: km, litres: litres,
                                  totalAMD: Int((litres * 235).rounded()), station: s.0, latitude: s.1, longitude: s.2))
            km += [260, 248, 281, 255, 239, 270, 262, 0][i]
        }
        context.insert(TankEmpty(date: daysAgo(26), odometerKm: 248_172))   // 11 km before the fill-up after it
        context.insert(Expense(date: daysAgo(40), odometerKm: 247_350, category: .service, amountAMD: 38_000,
                               note: "Oil + filter"))
        context.insert(Expense(date: daysAgo(12), odometerKm: 248_100, category: .lpgSystem, amountAMD: 9_000,
                               note: "Gas filters"))
        context.insert(Expense(date: daysAgo(3), category: .wash, amountAMD: 3_000))
        context.insert(ServiceItem(name: "Engine oil", intervalKm: 7_500, intervalMonths: 12,
                                   lastDoneKm: 247_350, lastDoneDate: daysAgo(40)))
        context.insert(ServiceItem(name: "LPG filters", category: .lpgSystem, intervalKm: 10_000,
                                   lastDoneKm: 238_400, lastDoneDate: daysAgo(200)))
    }
    #endif
}
