import Foundation

// Car log figures (FuelStats, CostStats), typed numbers, the CSV export and service due dates.
@main
struct CarLogTest {
    static var utc: Calendar = {
        var c = Calendar(identifier: .gregorian)
        c.timeZone = TimeZone(identifier: "UTC")!
        return c
    }()

    static func day(_ y: Int, _ m: Int, _ d: Int, hour: Int = 12) -> Date {
        utc.date(from: DateComponents(year: y, month: m, day: d, hour: hour))!
    }

    static func near(_ a: Double?, _ b: Double, _ tol: Double = 1e-9) -> Bool {
        guard let a else { return false }
        return abs(a - b) <= tol
    }

    static func fuel() {
        typealias Fill = FuelStats.Fill
        let none = FuelStats([Fill]())
        precondition(none.fillCount == 0 && none.distanceKm == nil && none.litresPer100km == nil
            && none.averagePrice == nil && none.lastKm == nil)

        // one fill-up only marks the start
        let one = FuelStats([Fill(date: day(2026, 1, 1), km: 1000, litres: 60, amd: 12000)])
        precondition(one.fillCount == 1 && one.distanceKm == nil && one.litresPer100km == nil)
        precondition(one.totalAMD == 12000 && near(one.averagePrice, 200) && one.lastKm == 1000)

        // given out of order: 1000 km on the 50 + 75 L put in after the first fill-up
        let fills = [
            Fill(date: day(2026, 1, 20), km: 2000, litres: 75, amd: 15750),
            Fill(date: day(2026, 1, 1), km: 1000, litres: 60, amd: 12000),
            Fill(date: day(2026, 1, 10), km: 1400, litres: 50, amd: 10000),
        ]
        let s = FuelStats(fills)
        precondition(s.fillCount == 3 && s.distanceKm == 1000 && s.lastKm == 2000)
        precondition(s.litresBurnt == 125 && s.amdBurnt == 25750)
        precondition(near(s.litresPer100km, 12.5) && near(s.amdPerKm, 25.75))
        precondition(s.totalAMD == 37750 && s.totalLitres == 185 && near(s.averagePrice, 37750.0 / 185))

        // an odometer that doesn't go up gives no consumption instead of a wrong one
        let back = FuelStats([Fill(date: day(2026, 1, 1), km: 2000, litres: 60, amd: 1),
                              Fill(date: day(2026, 1, 2), km: 1500, litres: 60, amd: 1)])
        precondition(back.distanceKm == nil && back.litresPer100km == nil && back.amdPerKm == nil)
        let same = FuelStats([Fill(date: day(2026, 1, 1), km: 2000, litres: 60, amd: 1),
                              Fill(date: day(2026, 1, 2), km: 2000, litres: 60, amd: 1)])
        precondition(same.distanceKm == nil)

        // an odometer starting at zero is a baseline like any other
        let fresh = FuelStats([Fill(date: day(2026, 1, 1), km: 0, litres: 60, amd: 1),
                               Fill(date: day(2026, 1, 9), km: 400, litres: 100, amd: 1)])
        precondition(fresh.distanceKm == 400 && near(fresh.litresPer100km, 25) && fresh.outOfOrder == 0)
        // km that go down between two fill-ups are counted, wherever they are in the log
        precondition(s.outOfOrder == 0 && none.outOfOrder == 0 && one.outOfOrder == 0)
        precondition(back.outOfOrder == 1 && same.outOfOrder == 0)
        let typo = FuelStats([Fill(date: day(2026, 1, 1), km: 1000, litres: 60, amd: 1),
                              Fill(date: day(2026, 1, 5), km: 14000, litres: 50, amd: 1),   // 1400 typed with a zero too many
                              Fill(date: day(2026, 1, 9), km: 1800, litres: 50, amd: 1),
                              Fill(date: day(2026, 1, 12), km: 1700, litres: 50, amd: 1),
                              Fill(date: day(2026, 1, 20), km: 2200, litres: 50, amd: 1)])
        precondition(typo.outOfOrder == 2 && typo.distanceKm == 1200)

        // an empty tank: the km from there to the next fill-up were on petrol, not gas
        typealias Empty = FuelStats.Empty
        let ran = FuelStats(fills, empties: [Empty(date: day(2026, 1, 9), km: 1300), Empty(date: day(2026, 1, 19), km: 1900)])
        precondition(ran.petrolKm == 200 && ran.distanceKm == 1000 && ran.gasKm == 800)
        precondition(near(ran.litresPer100km, 15.625) && near(ran.amdPerKm, 25750.0 / 800))
        precondition(s.petrolKm == 0 && s.gasKm == 1000)
        // tapped twice on one tank: it ran out the first time
        precondition(FuelStats(fills, empties: [Empty(date: day(2026, 1, 9), km: 1350), Empty(date: day(2026, 1, 8), km: 1300)]).petrolKm == 100)
        // nothing to leave out: no km, km outside the two fill-ups, before the first fill-up, after the last one
        for e in [Empty(date: day(2026, 1, 9), km: nil), Empty(date: day(2026, 1, 9), km: 1401), Empty(date: day(2026, 1, 9), km: 999),
                  Empty(date: day(2025, 12, 30), km: 1000), Empty(date: day(2026, 1, 25), km: 2300)] {
            precondition(FuelStats(fills, empties: [e]).petrolKm == 0)
        }
        // a fill-up's km typed wrong don't turn into petrol km; no gas km at all gives no figure
        precondition(FuelStats([Fill(date: day(2026, 1, 1), km: 1000, litres: 60, amd: 1),
                                Fill(date: day(2026, 1, 5), km: 14000, litres: 50, amd: 1),
                                Fill(date: day(2026, 1, 9), km: 1800, litres: 50, amd: 1)],
                               empties: [Empty(date: day(2026, 1, 4), km: 1390)]).petrolKm == 0)
        let noGas = FuelStats(fills, empties: [Empty(date: day(2026, 1, 2), km: 1000), Empty(date: day(2026, 1, 11), km: 1400)])
        precondition(noGas.gasKm == nil && noGas.litresPer100km == nil && noGas.amdPerKm == nil)

        // a free fill-up (no litres logged) has no price
        precondition(FuelStats([Fill(date: day(2026, 1, 1), km: 1, litres: 0, amd: 0)]).averagePrice == nil)

        // costs: gas burnt plus what else was paid from the first fill-up on, per km
        typealias Cost = CostStats.Cost
        let costs = [
            Cost(date: day(2025, 12, 20), amd: 50000, series: "service"),   // before the log began
            Cost(date: day(2026, 1, 1), amd: 12000, series: CostStats.gas),
            Cost(date: day(2026, 1, 5), amd: 4250, series: "parts"),
            Cost(date: day(2026, 1, 10), amd: 10000, series: CostStats.gas),
            Cost(date: day(2026, 1, 20), amd: 15750, series: CostStats.gas),
        ]
        let c = CostStats(fuel: s, firstFill: day(2026, 1, 1), costs: costs, now: day(2026, 2, 1), calendar: utc)
        precondition(c.otherAMD == 54250 && c.thisYearAMD == 42000 && near(c.amdPerKm, 30))
        let noSpan = CostStats(fuel: one, firstFill: day(2026, 1, 1), costs: costs, now: day(2026, 2, 1), calendar: utc)
        precondition(noSpan.amdPerKm == nil && noSpan.otherAMD == 54250)

        // monthly chart: the last two months, oldest first, series in name order, nothing from the future
        let future = costs + [Cost(date: day(2026, 2, 20), amd: 999, series: "parts")]
        // the cost of everything is over all the km, on petrol too
        precondition(near(CostStats(fuel: ran, firstFill: day(2026, 1, 1), costs: costs, now: day(2026, 2, 1), calendar: utc).amdPerKm, 30))
        let m = CostStats.monthly(future, months: 2, now: day(2026, 2, 1), calendar: utc)
        precondition(m == [CostStats.MonthTotal(month: day(2026, 1, 1, hour: 0), series: CostStats.gas, amd: 37750),
                           CostStats.MonthTotal(month: day(2026, 1, 1, hour: 0), series: "parts", amd: 4250)])
        precondition(CostStats.monthly(future, months: 3, now: day(2026, 2, 1), calendar: utc).count == 3)
    }

    static func numbers() {
        precondition(NumberInput.decimal("52,4") == 52.4 && NumberInput.decimal("52.4") == 52.4)
        precondition(NumberInput.decimal("1 234,5") == 1234.5 && NumberInput.decimal("1,234.5") == 1234.5)
        precondition(NumberInput.decimal("1.234,5") == 1234.5 && NumberInput.decimal("0") == 0)
        precondition(NumberInput.decimal("79 L") == 79 && NumberInput.decimal(",5") == 0.5)
        precondition(NumberInput.decimal("") == nil && NumberInput.decimal("abc") == nil)
        precondition(NumberInput.whole("12 500") == 12500 && NumberInput.whole("12,500 AMD") == 12500)
        precondition(NumberInput.whole("") == nil && NumberInput.whole("-") == nil)
        // an optional field: empty, a number (zero too), or not a number, which is not "empty"
        precondition(NumberInput.optionalDecimal("") == .empty && NumberInput.optionalDecimal("  ") == .empty)
        precondition(NumberInput.optionalDecimal("0") == .value(0) && NumberInput.optionalDecimal("0").value == 0)
        precondition(NumberInput.optionalDecimal("12x3") == .malformed && NumberInput.optionalDecimal("12x3").value == nil)
        precondition(NumberInput.optionalWhole("") == .empty && NumberInput.optionalWhole("7") == .value(7))
        precondition(NumberInput.optionalWhole("7.5").isMalformed && !NumberInput.optionalWhole("").isMalformed)
        // where the log is kept: a notice only when it stays on this phone
        precondition(CarLogStorage.resolve(cloudStoreOpened: true, signedIn: true) == .iCloud)
        precondition(CarLogStorage.resolve(cloudStoreOpened: true, signedIn: nil) == .iCloud)   // iCloud didn't say
        precondition(CarLogStorage.resolve(cloudStoreOpened: true, signedIn: false) == .signedOut)
        precondition(CarLogStorage.resolve(cloudStoreOpened: false, signedIn: true) == .localOnly)
        precondition(CarLogStorage.iCloud.notice == nil && CarLogStorage.memory.notice == nil)
        precondition(CarLogStorage.signedOut.notice != nil && CarLogStorage.localOnly.notice != nil)
        // a zero is a number (TrailDash's odometer starts there)
        precondition(NumberInput.decimal("0") == 0 && NumberInput.whole("0") == 0 && NumberInput.decimal("0,0") == 0)
        precondition(NumberInput.decimal(" 248 890 km ") == 248890 && NumberInput.decimal("52.") == 52)
        precondition(NumberInput.decimal("1,234,567") == 1234567 && NumberInput.decimal("1.234.567,25") == 1234567.25)
        precondition(NumberInput.decimal("6.5 L/100") == nil)   // digits after the unit
        // what isn't a number is refused, not read as some other number
        for bad in ["1.2.3", "12a5", "-5", "5-", "+5", "1,2,3", "1,23,4.5", "1.234.5", "1,234,5", ".", ",", " ", "L", "5 6x7",
                    "1e3", "12:30", "٣", "1..5", "1,.5"] {
            precondition(NumberInput.decimal(bad) == nil, "decimal accepted \(bad)")
        }
        precondition(NumberInput.whole("1 234 567") == 1234567 && NumberInput.whole("1.234.567") == 1234567)
        precondition(NumberInput.whole("12'500") == 12500 && NumberInput.whole("0012") == 12)
        for bad in ["12.5", "12,5", "1,2", "12a5", "-12", "1,2345", "12 AMD 5", "1.234,567", ""] {
            precondition(NumberInput.whole(bad) == nil, "whole accepted \(bad)")
        }
    }

    static func csv() {
        precondition(CarLogCSV.field("plain") == "plain" && CarLogCSV.field("a,b") == "\"a,b\"")
        precondition(CarLogCSV.field("say \"hi\"") == "\"say \"\"hi\"\"\"" && CarLogCSV.field("two\nlines") == "\"two\nlines\"")

        typealias Row = CarLogCSV.Row
        let rows = [
            Row(date: day(2026, 1, 10, hour: 9), type: "cost", km: nil, litres: nil, amd: 4250, category: "Parts",
                station: "", latitude: nil, longitude: nil, note: "belt, \"OEM\""),
            Row(date: day(2026, 1, 1, hour: 18), type: "fill-up", km: 1000.4, litres: 60, amd: 12000, category: "LPG",
                station: "Flash, Yerevan", latitude: 40.1811, longitude: 44.5136, note: ""),
        ]
        let emptyRow = Row(date: day(2026, 1, 9, hour: 8), type: "empty", km: 1300, litres: nil, amd: nil, category: "LPG",
                           station: "", latitude: nil, longitude: nil, note: "")
        precondition(CarLogCSV.make([emptyRow], timeZone: TimeZone(identifier: "UTC")!)
            .hasSuffix("2026-01-09 08:00,empty,1300,,,,LPG,,,,\r\n"))
        let text = CarLogCSV.make(rows, timeZone: TimeZone(identifier: "UTC")!)
        let expected = [
            "date,type,odometer_km,litres,amd,amd_per_litre,category,station,latitude,longitude,note",
            "2026-01-01 18:00,fill-up,1000,60.00,12000,200.0,LPG,\"Flash, Yerevan\",40.181100,44.513600,",
            "2026-01-10 09:00,cost,,,4250,,Parts,,,,\"belt, \"\"OEM\"\"\"",
            "",
        ].joined(separator: "\r\n")
        precondition(text == expected, text)
        precondition(CarLogCSV.make([]) == CarLogCSV.header.joined(separator: ",") + "\r\n")
    }

    static func service() {
        typealias Due = ServiceDue
        precondition(Due(kmLeft: nil, daysLeft: nil).status == .unknown && Due(kmLeft: nil, daysLeft: nil).text == "")
        precondition(Due(kmLeft: 501, daysLeft: nil).status == .ok && Due(kmLeft: 500, daysLeft: nil).status == .soon)
        precondition(Due(kmLeft: 0, daysLeft: nil).status == .overdue && Due(kmLeft: -1, daysLeft: nil).status == .overdue)
        precondition(Due(kmLeft: nil, daysLeft: 15).status == .ok && Due(kmLeft: nil, daysLeft: 14).status == .soon)
        precondition(Due(kmLeft: nil, daysLeft: 0).status == .overdue)
        // whichever comes first decides
        precondition(Due(kmLeft: 5000, daysLeft: 3).status == .soon && Due(kmLeft: -10, daysLeft: 300).status == .overdue)

        let now = day(2026, 3, 1, hour: 23)
        let d = Due(dueKm: 10000, dueDate: day(2026, 3, 3, hour: 1), currentKm: 9700, now: now, calendar: utc)
        precondition(d.kmLeft == 300 && d.daysLeft == 2 && d.status == .soon)   // whole days, whatever the hour
        precondition(Due(dueKm: 10000, dueDate: nil, currentKm: nil, now: now, calendar: utc).kmLeft == nil)
        precondition(Due(dueKm: nil, dueDate: day(2026, 2, 27), currentKm: 1, now: now, calendar: utc).daysLeft == -2)

        precondition(Due.days(1) == "1 day" && Due.days(13) == "13 days" && Due.days(14) == "2 weeks")
        precondition(Due.days(59) == "8 weeks" && Due.days(61) == "2 months" && Due.days(365) == "12 months")
        precondition(Due(kmLeft: nil, daysLeft: 0).text == "today" && Due(kmLeft: nil, daysLeft: -3).text == "3 days overdue")
        precondition(Due(kmLeft: nil, daysLeft: 21).text == "in 3 weeks")
        let both = Due(kmLeft: -300, daysLeft: 5).text
        precondition(both.hasSuffix("km overdue · in 5 days") && both.hasPrefix("300"), both)

        // how far through the interval: the further along of km and time, kept within 0...1
        precondition(Due.progress(lastKm: nil, intervalKm: nil, currentKm: 1, lastDate: nil, dueDate: nil) == nil)
        precondition(Due.progress(lastKm: 1000, intervalKm: 10000, currentKm: nil, lastDate: nil, dueDate: nil) == nil)
        precondition(near(Due.progress(lastKm: 1000, intervalKm: 10000, currentKm: 3500, lastDate: nil, dueDate: nil), 0.25))
        precondition(Due.progress(lastKm: 1000, intervalKm: 10000, currentKm: 12000, lastDate: nil, dueDate: nil) == 1)
        precondition(Due.progress(lastKm: 1000, intervalKm: 10000, currentKm: 500, lastDate: nil, dueDate: nil) == 0)
        precondition(near(Due.progress(lastKm: 1000, intervalKm: 10000, currentKm: 2000, lastDate: day(2026, 1, 1),
                                       dueDate: day(2026, 1, 11), now: day(2026, 1, 6)), 0.5))

        // the km "now": the device's odometer, or a later one typed in at the last fill-up
        precondition(CarLog.currentKm(odometer: nil, fills: []) == nil)
        precondition(CarLog.currentKm(odometer: 1200, fills: []) == 1200)
        let fills = [FillUp(odometerKm: 1500, litres: 1, totalAMD: 1), FillUp(odometerKm: 900, litres: 1, totalAMD: 1)]
        precondition(CarLog.currentKm(odometer: 1200, fills: fills) == 1500)
        precondition(CarLog.currentKm(odometer: 1600, fills: fills) == 1600)
        precondition(CarLog.currentKm(odometer: nil, fills: fills) == 1500)

        // empty now: until a fill-up is logged after it (both newest first)
        let early = TankEmpty(date: day(2026, 1, 5), odometerKm: 1200), late = TankEmpty(date: day(2026, 1, 15), odometerKm: nil)
        let filled = FillUp(date: day(2026, 1, 10), odometerKm: 1300, litres: 1, totalAMD: 1)
        precondition(CarLog.emptyNow(empties: [], fills: [filled]) == nil && CarLog.emptyNow(empties: [early], fills: [filled]) == nil)
        precondition(CarLog.emptyNow(empties: [early], fills: []) === early)
        precondition(CarLog.emptyNow(empties: [late, early], fills: [filled]) === late)

        let item = ServiceItem(name: "Oil", intervalKm: 10000, intervalMonths: 12, lastDoneKm: 95000, lastDoneDate: day(2025, 6, 1))
        precondition(item.dueKm == 105000 && item.dueDate != nil)
        precondition(item.due(atKm: 104600, now: day(2026, 1, 1)).status == .soon)
        precondition(ServiceItem(name: "New").dueKm == nil && ServiceItem(name: "New").due(atKm: 1).status == .unknown)

        // ---- reminders: what should be scheduled (item: due 1 June 2026, or at 105 000 km)
        typealias R = ServiceReminders
        let cal = Calendar.current
        let far = R.plan([item], now: day(2026, 1, 1))
        precondition(far.count == 2 && far[0].id == "service.\(item.reminderID).soon" && far[1].id == "service.\(item.reminderID).day")
        precondition(far[0].at < far[1].at && cal.component(.hour, from: far[1].at) == 10 && cal.component(.minute, from: far[1].at) == 0)
        precondition(cal.dateComponents([.day], from: far[0].at, to: far[1].at).day == ServiceDue.soonDays)
        precondition(far[0].title == "Oil due in 2 weeks" && far[1].title == "Oil due today" && far[1].body.contains("105"))
        let close = R.plan([item], now: far[0].at.addingTimeInterval(60))   // inside the two weeks: only the day itself
        precondition(close.count == 1 && close[0].id.hasSuffix(".day"))
        precondition(R.plan([item], now: far[1].at.addingTimeInterval(60)).isEmpty)   // past: nothing
        let byKmOnly = ServiceItem(name: "Filters", intervalKm: 10000, lastDoneKm: 1000)
        let unnamed = ServiceItem(name: "", intervalMonths: 6, lastDoneDate: day(2026, 1, 1))
        precondition(R.plan([byKmOnly], now: day(2026, 1, 1)).isEmpty && R.plan([], now: day(2026, 1, 1)).isEmpty)
        precondition(R.plan([unnamed], now: day(2026, 1, 2)).first?.title == "Service due in 2 weeks")
        let two = R.plan([item, unnamed], now: day(2026, 1, 1))
        precondition(two.count == 4 && Set(two.map(\.id)).count == 4)

        // what is taken away: only ours that nothing asks for any more; the rest is replaced in place
        let held = [far[0].id, far[1].id, "service.deleted-item.soon", "service.deleted-item.day", "another.app.thing"]
        precondition(R.stale(pending: held, planned: far) == ["service.deleted-item.soon", "service.deleted-item.day"])
        precondition(R.stale(pending: held, planned: close) == [far[0].id, "service.deleted-item.soon", "service.deleted-item.day"])
        precondition(R.stale(pending: [], planned: far).isEmpty && R.stale(pending: ["another.app.thing"], planned: []).isEmpty)

        // km reminders: within 500 km of the due km, once per due km
        precondition(!R.kmReminderDue(dueKm: 105000, notifiedDueKm: nil, km: 104499))
        precondition(R.kmReminderDue(dueKm: 105000, notifiedDueKm: nil, km: 104500))
        precondition(R.kmReminderDue(dueKm: 105000, notifiedDueKm: nil, km: 106000))       // overdue
        precondition(!R.kmReminderDue(dueKm: 105000, notifiedDueKm: 105000, km: 104900))   // sent (here or on another device)
        precondition(!R.kmReminderDue(dueKm: nil, notifiedDueKm: nil, km: 1))
        // done on another device: the due km moved on, the old mark no longer counts
        precondition(!R.kmReminderDue(dueKm: 115000, notifiedDueKm: 105000, km: 105200))
        precondition(R.kmReminderDue(dueKm: 115000, notifiedDueKm: 105000, km: 114600))
        // a service done at km 0 has a due km like any other
        precondition(ServiceItem(name: "First", intervalKm: 7500, lastDoneKm: 0).dueKm == 7500)

        // nothing is sent, or marked as sent, unless the system would show it
        precondition(R.canDeliver(.authorized) && R.canDeliver(.provisional))
        precondition(!R.canDeliver(.denied) && !R.canDeliver(.notDetermined))
    }

    static func main() {
        fuel()
        numbers()
        csv()
        service()
        print("iOS car log tests passed")
    }
}
