import Foundation
import SwiftData
import UserNotifications

/// How far a service item is from being due.
struct ServiceDue: Equatable {
    enum Status: Int, Comparable {
        case unknown, ok, soon, overdue
        static func < (a: Status, b: Status) -> Bool { a.rawValue < b.rawValue }
    }

    /// km until due (negative: overdue), nil without a km interval, a last-done km or a current km.
    var kmLeft: Double?
    /// Days until due (negative: overdue), nil without a month interval or a last-done date.
    var daysLeft: Int?

    /// Whichever of km and time comes first decides.
    var status: Status {
        let byKm: Status? = kmLeft.map { $0 <= 0 ? .overdue : $0 <= ServiceDue.soonKm ? .soon : .ok }
        let byDays: Status? = daysLeft.map { $0 <= 0 ? .overdue : $0 <= ServiceDue.soonDays ? .soon : .ok }
        return [byKm, byDays].compactMap { $0 }.max() ?? .unknown
    }

    /// Warn this many km / days ahead.
    static let soonKm = 500.0
    static let soonDays = 14

    init(kmLeft: Double?, daysLeft: Int?) {
        self.kmLeft = kmLeft
        self.daysLeft = daysLeft
    }

    init(dueKm: Double?, dueDate: Date?, currentKm: Double?, now: Date = .now, calendar: Calendar = .current) {
        if let due = dueKm, let km = currentKm { kmLeft = due - km }
        if let due = dueDate {
            daysLeft = calendar.dateComponents([.day], from: calendar.startOfDay(for: now),
                                               to: calendar.startOfDay(for: due)).day
        }
    }

    /// "in 1 200 km · in 3 months", "300 km overdue", ...
    var text: String {
        var parts: [String] = []
        if let k = kmLeft {
            parts.append(k <= 0 ? "\(Fmt.km(-k)) overdue" : "in \(Fmt.km(k))")
        }
        if let d = daysLeft {
            parts.append(d < 0 ? "\(ServiceDue.days(-d)) overdue" : d == 0 ? "today" : "in \(ServiceDue.days(d))")
        }
        return parts.joined(separator: " · ")
    }

    static func days(_ d: Int) -> String {
        if d >= 60 { return "\(Int((Double(d) / 30.4).rounded())) months" }
        if d >= 14 { return "\(Int((Double(d) / 7).rounded())) weeks" }
        return d == 1 ? "1 day" : "\(d) days"
    }
}

extension ServiceDue {
    /// How much of the interval is used up, 0...1 (1: due or overdue): the further along of km and
    /// time, as whichever comes first decides. nil when neither can be told.
    static func progress(lastKm: Double?, intervalKm: Double?, currentKm: Double?,
                         lastDate: Date?, dueDate: Date?, now: Date = .now) -> Double? {
        var parts: [Double] = []
        if let last = lastKm, let every = intervalKm, every > 0, let km = currentKm {
            parts.append((km - last) / every)
        }
        if let last = lastDate, let due = dueDate, due > last {
            parts.append(now.timeIntervalSince(last) / due.timeIntervalSince(last))
        }
        return parts.max().map { min(max($0, 0), 1) }
    }
}

extension ServiceItem {
    func due(atKm km: Double?, now: Date = .now) -> ServiceDue {
        ServiceDue(dueKm: dueKm, dueDate: dueDate, currentKm: km, now: now)
    }

    func progress(atKm km: Double?, now: Date = .now) -> Double? {
        ServiceDue.progress(lastKm: lastDoneKm, intervalKm: intervalKm, currentKm: km,
                            lastDate: lastDoneDate, dueDate: dueDate, now: now)
    }

    /// "Every 7 500 km or 12 months"
    var intervalText: String {
        var parts: [String] = []
        if let k = intervalKm { parts.append(Fmt.km(k)) }
        if let m = intervalMonths { parts.append(m == 1 ? "month" : "\(m) months") }
        return parts.isEmpty ? "" : "Every " + parts.joined(separator: " or ")
    }
}

/// Notifications for service items: by date they are scheduled ahead (heads-up two weeks before,
/// and on the day); by km they are sent when a new TrailDash odometer reading comes within
/// 500 km of the due km — also while the app runs in the background on a drive.
enum ServiceReminders {
    private static let prefix = "service."

    static func requestPermission() {
        UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in }
    }

    /// Replace all scheduled date reminders with ones for `items`.
    static func reschedule(_ items: [ServiceItem], now: Date = .now) {
        struct Pending { let id: String; let title: String; let body: String; let at: Date }
        var pending: [Pending] = []
        let cal = Calendar.current
        for item in items {
            guard let due = item.dueDate, !item.reminderID.isEmpty else { continue }
            let name = item.name.isEmpty ? "Service" : item.name
            // 10:00 on the day: not in the middle of the night
            let onDay = cal.date(bySettingHour: 10, minute: 0, second: 0, of: due) ?? due
            let ahead = cal.date(byAdding: .day, value: -ServiceDue.soonDays, to: onDay) ?? onDay
            if ahead > now {
                pending.append(Pending(id: prefix + item.reminderID + ".soon", title: "\(name) due in 2 weeks",
                                       body: dueBody(item), at: ahead))
            }
            if onDay > now {
                pending.append(Pending(id: prefix + item.reminderID + ".day", title: "\(name) due today",
                                       body: dueBody(item), at: onDay))
            }
        }
        let center = UNUserNotificationCenter.current()
        center.getPendingNotificationRequests { requests in
            center.removePendingNotificationRequests(withIdentifiers: requests.map(\.identifier).filter { $0.hasPrefix(prefix) })
            for p in pending {
                let content = UNMutableNotificationContent()
                content.title = p.title
                content.body = p.body
                content.sound = .default
                let comps = cal.dateComponents([.year, .month, .day, .hour, .minute], from: p.at)
                center.add(UNNotificationRequest(identifier: p.id, content: content,
                                                 trigger: UNCalendarNotificationTrigger(dateMatching: comps, repeats: false)))
            }
        }
    }

    @MainActor
    static func rescheduleAll(in context: ModelContext) {
        reschedule((try? context.fetch(FetchDescriptor<ServiceItem>())) ?? [])
    }

    /// After the user set an item's interval or last-done: if it's already within reach of its
    /// due km they can see that in the app, no need for a notification; otherwise notify again.
    static func settle(_ item: ServiceItem, currentKm: Double?) {
        if let due = item.dueKm, let km = currentKm, km >= due - ServiceDue.soonKm {
            item.notifiedDueKm = due
        } else {
            item.notifiedDueKm = nil
        }
    }

    /// A new odometer reading: send a notification for every item that just came within reach
    /// of its due km (once per due km).
    @MainActor
    static func checkKm(_ km: Double, in context: ModelContext) {
        guard let items = try? context.fetch(FetchDescriptor<ServiceItem>()) else { return }
        var changed = false
        for item in items {
            guard let due = item.dueKm, item.notifiedDueKm != due, km >= due - ServiceDue.soonKm else { continue }
            item.notifiedDueKm = due
            changed = true
            let name = item.name.isEmpty ? "Service" : item.name
            let content = UNMutableNotificationContent()
            content.title = km >= due ? "\(name) is overdue" : "\(name) due in \(Fmt.km(due - km))"
            content.body = dueBody(item)
            content.sound = .default
            UNUserNotificationCenter.current().add(
                UNNotificationRequest(identifier: prefix + item.reminderID + ".km", content: content, trigger: nil))
        }
        if changed { try? context.save() }
    }

    private static func dueBody(_ item: ServiceItem) -> String {
        var parts: [String] = []
        if let k = item.dueKm { parts.append("at \(Fmt.km(k))") }
        if let d = item.dueDate { parts.append("by " + d.formatted(.dateTime.day().month(.abbreviated).year())) }
        return "Due " + parts.joined(separator: " or ") + (item.dueKm == nil ? "." : " (TrailDash's odometer).")
    }
}
