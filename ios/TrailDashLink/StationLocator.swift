import Foundation
import CoreLocation
import MapKit

/// Where a fill-up happens: one good GPS fix while the fill-up form is open, and the gas stations
/// Apple Maps knows around it. Separate from LinkManager's location manager, which only runs while
/// TrailDash is connected (at the pump the ignition is off).
final class StationLocator: NSObject, ObservableObject, CLLocationManagerDelegate {
    enum State: Equatable { case idle, locating, located, unavailable }

    @Published private(set) var state = State.idle
    @Published private(set) var location: CLLocation?
    /// Gas stations from Apple Maps near `location`, nearest first.
    @Published private(set) var mapStations: [Candidate] = []

    struct Candidate: Hashable {
        let name: String
        let distance: Double   // m from the fix
    }

    static let goodAccuracy = 25.0   // m: stop here
    static let searchRadius = 300.0  // m: Apple Maps stations considered

    private let manager = CLLocationManager()
    private var deadline: DispatchWorkItem?
    private var searched = false

    func start() {
        guard state == .idle else { return }
        manager.delegate = self
        manager.desiredAccuracy = kCLLocationAccuracyBest
        switch manager.authorizationStatus {
        case .authorizedAlways, .authorizedWhenInUse: begin()
        case .notDetermined: manager.requestWhenInUseAuthorization()   // continues in the delegate
        default: state = .unavailable
        }
    }

    func stop() {
        manager.stopUpdatingLocation()
        deadline?.cancel()
    }

    private func begin() {
        state = .locating
        manager.startUpdatingLocation()
        // keep the best fix for up to 20 s, then settle for it
        let work = DispatchWorkItem { [weak self] in self?.finish() }
        deadline = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 20, execute: work)
    }

    private func finish() {
        stop()
        state = location == nil ? .unavailable : .located
    }

    func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        guard state == .idle || state == .unavailable else { return }
        switch manager.authorizationStatus {
        case .authorizedAlways, .authorizedWhenInUse: begin()
        case .notDetermined: break
        default: state = .unavailable
        }
    }

    func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        guard let fix = locations.last, fix.horizontalAccuracy >= 0, -fix.timestamp.timeIntervalSinceNow < 10 else { return }
        if let best = location, best.horizontalAccuracy <= fix.horizontalAccuracy { return }
        location = fix
        if fix.horizontalAccuracy <= 100 { searchStations(around: fix) }
        if fix.horizontalAccuracy <= Self.goodAccuracy { finish() }
    }

    func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
        if (error as? CLError)?.code == .denied { finish() }
    }

    private func searchStations(around fix: CLLocation) {
        guard !searched else { return }
        searched = true
        let request = MKLocalPointsOfInterestRequest(center: fix.coordinate, radius: Self.searchRadius)
        request.pointOfInterestFilter = MKPointOfInterestFilter(including: [.gasStation])
        MKLocalSearch(request: request).start { [weak self] response, _ in
            guard let self, let items = response?.mapItems else { return }
            var seen = Set<String>()
            self.mapStations = items.compactMap { item -> Candidate? in
                guard let name = item.name, !name.isEmpty, let loc = item.placemark.location else { return nil }
                return Candidate(name: name, distance: loc.distance(from: fix))
            }
            .filter { $0.distance <= Self.searchRadius }
            .sorted { $0.distance < $1.distance }
            .filter { seen.insert($0.name).inserted }
        }
    }
}

extension FillUp {
    var location: CLLocation? {
        guard let latitude, let longitude else { return nil }
        return CLLocation(latitude: latitude, longitude: longitude)
    }

    /// Names given to earlier fill-ups near `here`, nearest first: the user's own names win over
    /// Apple Maps (which knows few stations in some countries).
    static func ownStationNames(near here: CLLocation, in fills: [FillUp], within radius: Double = 150) -> [String] {
        var seen = Set<String>()
        return fills.compactMap { f -> (String, Double)? in
            guard !f.station.isEmpty, let loc = f.location else { return nil }
            let d = loc.distance(from: here)
            return d <= radius ? (f.station, d) : nil
        }
        .sorted { $0.1 < $1.1 }
        .map(\.0)
        .filter { seen.insert($0).inserted }
    }
}
