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
///
/// Nothing here gives a reminder up on a failure: a fetch that fails leaves what is scheduled, a
/// request replaces the one before it only when it is accepted, and a km reminder counts as
/// sent only once the system took it (so one refused while notifications were off comes later).
enum ServiceReminders {
    private static let prefix = "service."

    static func requestPermission() {
        UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in }
    }

    // MARK: what should happen (no system calls: tools/test/carlog_test.swift)

    /// A date reminder to have scheduled.
    struct Planned: Equatable {
        let id: String
        let title: String
        let body: String
        let at: Date
    }

    /// The date reminders `items` should have from `now` on: two weeks ahead and on the day, at
    /// 10:00 (not in the middle of the night). None for what is past, or has no due date.
    static func plan(_ items: [ServiceItem], now: Date = .now, calendar cal: Calendar = .current) -> [Planned] {
        var planned: [Planned] = []
        for item in items {
            guard let due = item.dueDate, !item.reminderID.isEmpty else { continue }
            let name = item.name.isEmpty ? "Service" : item.name
            let onDay = cal.date(bySettingHour: 10, minute: 0, second: 0, of: due) ?? due
            let ahead = cal.date(byAdding: .day, value: -ServiceDue.soonDays, to: onDay) ?? onDay
            if ahead > now {
                planned.append(Planned(id: prefix + item.reminderID + ".soon", title: "\(name) due in 2 weeks",
                                       body: dueBody(item), at: ahead))
            }
            if onDay > now {
                planned.append(Planned(id: prefix + item.reminderID + ".day", title: "\(name) due today",
                                       body: dueBody(item), at: onDay))
            }
        }
        return planned
    }

    /// Of the requests the system holds, the ones to take away: ours that nothing asks for any
    /// more (the item was deleted, done, or changed on another device). The others are replaced
    /// in place by adding a request with the same identifier.
    static func stale(pending: [String], planned: [Planned]) -> [String] {
        let wanted = Set(planned.map(\.id))
        return pending.filter { $0.hasPrefix(prefix) && !wanted.contains($0) }
    }

    /// Whether an odometer reading calls for an item's km reminder: within reach of its due km,
    /// and not sent for that due km yet (on any device: the mark syncs with the item).
    static func kmReminderDue(dueKm: Double?, notifiedDueKm: Double?, km: Double) -> Bool {
        guard let due = dueKm, notifiedDueKm != due else { return false }
        return km >= due - ServiceDue.soonKm
    }

    /// Whether the system would show a notification now. If not, nothing is sent or marked.
    static func canDeliver(_ status: UNAuthorizationStatus) -> Bool {
        switch status {
        case .authorized, .provisional, .ephemeral: true
        default: false   // denied, or not asked yet
        }
    }

    // MARK: doing it

    /// Bring the scheduled date reminders in line with `items`.
    static func reschedule(_ items: [ServiceItem], now: Date = .now) {
        let planned = plan(items, now: now)
        let cal = Calendar.current
        let center = UNUserNotificationCenter.current()
        center.getPendingNotificationRequests { requests in
            center.removePendingNotificationRequests(withIdentifiers: stale(pending: requests.map(\.identifier), planned: planned))
            for p in planned {
                let content = UNMutableNotificationContent()
                content.title = p.title
                content.body = p.body
                content.sound = .default
                let comps = cal.dateComponents([.year, .month, .day, .hour, .minute], from: p.at)
                // the same identifier replaces the request there is, and only if this one is taken
                center.add(UNNotificationRequest(identifier: p.id, content: content,
                                                 trigger: UNCalendarNotificationTrigger(dateMatching: comps, repeats: false))) { error in
                    if let error { print("[service] reminder \(p.id) not scheduled: \(error.localizedDescription)") }
                }
            }
        }
    }

    @MainActor
    static func rescheduleAll(in context: ModelContext) {
        // a fetch that fails says nothing about the items: what is scheduled stays
        guard let items = try? context.fetch(FetchDescriptor<ServiceItem>()) else { return }
        reschedule(items)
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

    /// Reminders handed to the system and not answered yet: readings come every few seconds.
    @MainActor private static var sending = Set<String>()

    /// A new odometer reading: send a notification for every item that just came within reach
    /// of its due km (once per due km).
    @MainActor
    static func checkKm(_ km: Double, in context: ModelContext) {
        guard let items = try? context.fetch(FetchDescriptor<ServiceItem>()) else { return }
        let due = items.filter {
            kmReminderDue(dueKm: $0.dueKm, notifiedDueKm: $0.notifiedDueKm, km: km) && !sending.contains($0.reminderID)
        }
        guard !due.isEmpty else { return }
        let ids = due.map(\.persistentModelID)
        let center = UNUserNotificationCenter.current()
        Task { @MainActor in
            // Not allowed (or not asked yet): nothing is marked, so the reminder comes with the
            // first reading after notifications are turned on.
            guard canDeliver(await center.notificationSettings().authorizationStatus) else { return }
            for id in ids {
                guard let item = context.model(for: id) as? ServiceItem, let dueKm = item.dueKm,
                      kmReminderDue(dueKm: dueKm, notifiedDueKm: item.notifiedDueKm, km: km),
                      !sending.contains(item.reminderID) else { continue }
                let reminderID = item.reminderID
                let name = item.name.isEmpty ? "Service" : item.name
                let content = UNMutableNotificationContent()
                content.title = km >= dueKm ? "\(name) is overdue" : "\(name) due in \(Fmt.km(dueKm - km))"
                content.body = dueBody(item)
                content.sound = .default
                sending.insert(reminderID)
                let sent = (try? await center.add(UNNotificationRequest(identifier: prefix + reminderID + ".km",
                                                                        content: content, trigger: nil))) != nil
                sending.remove(reminderID)
                // sent: only now does it count (the mark syncs to the other devices)
                guard sent, let item = context.model(for: id) as? ServiceItem, item.dueKm == dueKm else { continue }
                item.notifiedDueKm = dueKm
                try? context.save()
            }
        }
    }

    private static func dueBody(_ item: ServiceItem) -> String {
        var parts: [String] = []
        if let k = item.dueKm { parts.append("at \(Fmt.km(k))") }
        if let d = item.dueDate { parts.append("by " + d.formatted(.dateTime.day().month(.abbreviated).year())) }
        return "Due " + parts.joined(separator: " or ") + (item.dueKm == nil ? "." : " (TrailDash's odometer).")
    }
}
