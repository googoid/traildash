import Foundation
import CoreBluetooth
import CoreLocation

/// Streams GPS speed + course to TrailDash over BLE, also while the phone is locked.
///
/// Location services run ONLY while TrailDash is connected:
///  - `bluetooth-central` background mode + state restoration: iOS keeps a pending connect
///    to the remembered device. When the car powers TrailDash up, iOS wakes (or
///    relaunches) the app in the background and the connection completes.
///  - On connect, GPS starts (`location` background mode keeps the app running). Starting
///    it from the background needs "Always" permission. On disconnect, GPS stops and the
///    app is allowed to suspend — no location indicator while you're not in the car.
///  - Optional (`relaunchAfterSwipe`): significant-change monitoring, which also brings the
///    app back after the user swiped it away (iOS does not relaunch a swiped-away app for
///    Bluetooth alone). This keeps a location indicator on permanently.
/// Deliberately NOT using CLBackgroundActivitySession: iOS keeps such a session (and the blue
/// location pill) alive after the app is closed. Plain background updates end with the app.
/// The manager is created at process launch (`shared`), not by the UI, because a background
/// relaunch doesn't build any SwiftUI views.
///
/// Device settings (see DeviceConfig): read on every connect; a change updates `config` at once
/// (the UI never waits) and is written in the background, see ConfigSync.
///
/// Pairing (see PairingStatus): on firmware that has it, nothing else is used until the device
/// says this connection is authorized — at once if nobody paired with it, otherwise after the
/// app proved its key. Without the right key the link stays `.locked` until `pair()` succeeds.
///
/// Everything here runs on the main thread: the Bluetooth and location managers are created
/// there and call back there, and the UI reads the published state.
@MainActor
final class LinkManager: NSObject, ObservableObject {
    static let shared = LinkManager()

    enum BLEState: String {
        case off = "Bluetooth off"
        case unauthorized = "Bluetooth not allowed"
        case searching = "Searching…"
        case connecting = "Connecting…"
        case connected = "Connected"
    }

    @Published private(set) var bleState: BLEState = .off
    @Published private(set) var deviceName: String?
    @Published private(set) var lastLocation: CLLocation?
    @Published private(set) var locationAuth: CLAuthorizationStatus = .notDetermined
    @Published private(set) var packetsSent = 0
    /// The remembered device's total distance as last read, kept across launches: at the pump
    /// the ignition (and TrailDash) is off, but a fill-up still gets the km. See Odometer.swift.
    @Published private(set) var lastOdometer: (km: Double, at: Date)?
    /// Called with every fresh odometer reading, on the main queue (service km reminders).
    var onOdometer: ((Double) -> Void)?

    enum ConfigState {
        case unavailable   // not connected
        case loading       // connected, settings not read yet
        case ready
        case unsupported   // firmware without the settings characteristic
    }
    @Published private(set) var configState: ConfigState = .unavailable
    @Published private(set) var config = DeviceConfig()
    @Published private(set) var configSaving = false
    @Published var configError: String?

    enum PairingState {
        case unsupported   // not connected, or firmware without pairing
        case checking      // connected, proving the key
        case open          // nobody paired with the device: anyone nearby can use it
        case paired        // this phone holds the device's key
        case locked        // the device is paired with a key this phone doesn't have
    }
    @Published private(set) var pairingState: PairingState = .unsupported
    /// Which sensors the device remembers (it refuses others); nil when unknown.
    @Published private(set) var pairingStatus: PairingStatus?
    /// Air bag sensors: the firmware has them, and their state as last read (only while the
    /// calibration page asks for it).
    @Published private(set) var airSupported = false
    @Published private(set) var airStatus: AirStatus?
    /// The firmware can be updated over this link (FirmwareUpdater does it).
    @Published private(set) var otaSupported = false
    /// Firmware update, on the main queue: the device's status, room for more data, link lost.
    var onOtaStatus: ((OtaStatus) -> Void)?
    var onOtaReady: (() -> Void)?
    var onOtaLinkLost: (() -> Void)?
    /// The SD card's files can be read and written over this link (FileTransfers does it).
    @Published private(set) var filesSupported = false
    /// SD card files, on the main queue: the device's status, download data, room for more, link lost.
    var onFilesStatus: ((FileStatus) -> Void)?
    var onFilesData: ((Data) -> Void)?
    var onFilesReady: (() -> Void)?
    var onFilesLinkLost: (() -> Void)?
    @Published var enabled: Bool {
        didSet {
            UserDefaults.standard.set(enabled, forKey: Keys.enabled)
            enabled ? start() : stop()
        }
    }
    @Published var relaunchAfterSwipe: Bool {
        didSet {
            UserDefaults.standard.set(relaunchAfterSwipe, forKey: Keys.relaunch)
            updateRelaunchMonitoring()
        }
    }

    private enum Keys {
        static let enabled = "enabled"
        static let relaunch = "relaunchAfterSwipe"
        static let peripheral = "peripheralID"
        static let odoKm = "odometerKm", odoAt = "odometerAt", odoDevice = "odometerDevice"
        static let restore = "TrailDashLink.central"
    }

    private var central: CBCentralManager!
    private let location = CLLocationManager()
    private var peripheral: CBPeripheral?
    private var navChar: CBCharacteristic?
    private var configChar: CBCharacteristic?
    private var controlChar: CBCharacteristic?
    private var airChar: CBCharacteristic?
    private var pairChar: CBCharacteristic?
    private var otaChar: CBCharacteristic?
    private var otaDataChar: CBCharacteristic?
    private var filesChar: CBCharacteristic?
    private var filesDataChar: CBCharacteristic?
    private var odoChar: CBCharacteristic?   // the device sends its odometer by itself (newer firmware)
    private var odoTimer: Timer?             // ... else the settings are read again now and then
    private var odoSetByUser = false         // an odometer the user typed is on its way to the device
    private var generation = LinkGeneration()   // see LinkPolicy: one number per connection
    private var retryingSetup = false   // the disconnect under way is ours: wait before connecting again
    private var proofSent = false       // one try per connection
    private var provingKey = false      // the proof write is in flight
    private var linkStarted = false     // GPS and settings are running on this connection

    private var sync = ConfigSync()                     // settings changed here, on their way to the device
    private var lastPoll = Date.distantPast             // last settings re-read for the odometer
    private var commandWaiter: CheckedContinuation<Void, Error>?
    private var commandID = UUID()
    // callers waiting for a fresh read of the settings, the air bag sensors, the pairing status
    private let configReads = ReadWaiters<DeviceConfig>()
    private let airReads = ReadWaiters<AirStatus>()
    private let pairReads = ReadWaiters<PairingStatus>()

    private var savedPeripheralID: UUID? {
        get { UserDefaults.standard.string(forKey: Keys.peripheral).flatMap(UUID.init) }
        set {
            UserDefaults.standard.set(newValue?.uuidString, forKey: Keys.peripheral)
            hasRememberedDevice = newValue != nil
        }
    }

    /// The number of the connection now (it changes whenever the link drops or comes up). What
    /// spans several requests keeps it and stops when it changed.
    var connectionGeneration: Int { generation.current }

    /// The link is usable, or known not to be: nothing more has to arrive for its set-up.
    private var setupSettled: Bool {
        pairingState == .locked || (linkStarted && configState != .loading)
    }

    /// The set-up of this connection must finish in time. If a callback never comes (discovery,
    /// the pairing answer, the first settings read), connect again instead of showing a
    /// connected device that does nothing.
    private func armSetupDeadline() {
        let number = generation.current
        after(LinkPolicy.setupDeadline) { [weak self] in
            guard let self, let p = self.peripheral,
                  LinkPolicy.setupTimedOut(generation: number, current: self.generation,
                                           connected: p.state == .connected, settled: self.setupSettled) else { return }
            self.retrySetup(p, why: "set-up didn't finish")
        }
    }

    /// Later, on the main thread like everything here.
    private func after(_ seconds: TimeInterval, _ work: @escaping @MainActor () -> Void) {
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { MainActor.assumeIsolated(work) }
    }

    /// Drop this connection and come back after a moment (didDisconnect reconnects).
    private func retrySetup(_ p: CBPeripheral, why: String) {
        print("[link] \(why): connecting again")
        retryingSetup = true
        dropCharacteristics()
        stopLocation()
        central.cancelPeripheralConnection(p)
    }

    /// A TrailDash is remembered, also while it is off or out of range: Forget Device shows.
    @Published private(set) var hasRememberedDevice = false

    override init() {
        enabled = UserDefaults.standard.object(forKey: Keys.enabled) as? Bool ?? true
        relaunchAfterSwipe = UserDefaults.standard.bool(forKey: Keys.relaunch)
        hasRememberedDevice = UserDefaults.standard.string(forKey: Keys.peripheral) != nil
        super.init()
        showSavedOdometer()
        location.delegate = self
        location.activityType = .automotiveNavigation
        location.desiredAccuracy = kCLLocationAccuracyBestForNavigation
        location.distanceFilter = kCLDistanceFilterNone
        location.pausesLocationUpdatesAutomatically = false
        location.showsBackgroundLocationIndicator = true
        locationAuth = location.authorizationStatus
        central = CBCentralManager(delegate: self, queue: nil,
                                   options: [CBCentralManagerOptionRestoreIdentifierKey: Keys.restore])
        location.stopUpdatingLocation()   // GPS starts only once TrailDash is connected
        if enabled { start() }
    }

    // MARK: control

    /// Ask for location permission if it hasn't been decided yet. iOS silently drops the
    /// request while another system alert (e.g. the Bluetooth prompt) is showing, so this is
    /// retried after Bluetooth settles and whenever the app becomes active.
    func requestLocationIfNeeded() {
        guard enabled else { return }
        switch location.authorizationStatus {
        case .notDetermined:
            location.requestWhenInUseAuthorization()
        case .authorizedWhenInUse:
            // iOS shows the "Change to Always Allow" prompt once; after that only Settings can change it.
            location.requestAlwaysAuthorization()
        default:
            break
        }
    }

    private func start() {
        requestLocationIfNeeded()
        updateRelaunchMonitoring()
        connectOrScan()
        if navChar != nil { startLocation() }
    }

    private var locationAllowed: Bool {
        let auth = location.authorizationStatus
        return auth == .authorizedWhenInUse || auth == .authorizedAlways
    }

    /// GPS on — only called while TrailDash is connected.
    private func startLocation() {
        guard enabled, locationAllowed else { return }
        location.allowsBackgroundLocationUpdates = true
        location.startUpdatingLocation()
    }

    /// GPS off — the app may now be suspended; the pending BLE connect wakes it again.
    private func stopLocation() {
        location.stopUpdatingLocation()
        location.allowsBackgroundLocationUpdates = false
        lastLocation = nil
    }

    private func updateRelaunchMonitoring() {
        if enabled, relaunchAfterSwipe, locationAllowed,
           CLLocationManager.significantLocationChangeMonitoringAvailable() {
            location.startMonitoringSignificantLocationChanges()
        } else {
            location.stopMonitoringSignificantLocationChanges()
        }
    }

    private func stop() {
        stopLocation()
        updateRelaunchMonitoring()
        if central.isScanning { central.stopScan() }
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        dropCharacteristics()
        if central.state == .poweredOn { bleState = .searching }
    }

    /// Forget the paired device and look for any TrailDash again.
    func forgetDevice() {
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        peripheral = nil
        dropCharacteristics()
        deviceName = nil
        savedPeripheralID = nil
        showSavedOdometer()   // its km go with it
        connectOrScan()
    }

    private func connectOrScan() {
        guard enabled, central.state == .poweredOn else { return }
        if let p = peripheral, p.state == .connected || p.state == .connecting { return }

        // Already connected to iOS (e.g. by another app instance before restoration)?
        if let p = central.retrieveConnectedPeripherals(withServices: [NavProtocol.service]).first {
            connect(p)
            return
        }
        // Remembered device: a pending connect never times out, so iOS reconnects
        // whenever TrailDash comes into range — even in the background.
        if let id = savedPeripheralID, let p = central.retrievePeripherals(withIdentifiers: [id]).first {
            connect(p)
            return
        }
        bleState = .searching
        central.scanForPeripherals(withServices: [NavProtocol.service])
    }

    private func connect(_ p: CBPeripheral) {
        peripheral = p
        savedPeripheralID = p.identifier   // also when iOS hands it over already connected
        showSavedOdometer()                // another TrailDash: not the last one's km
        p.delegate = self
        deviceName = p.name ?? deviceName
        bleState = p.state == .connected ? .connected : .connecting
        if p.state == .connected {
            generation.advance()
            armSetupDeadline()
            p.discoverServices([NavProtocol.service])
        } else {
            central.connect(p)
        }
    }

    // MARK: device settings

    /// Change settings on the device. `config` shows the new values immediately.
    func setConfig(_ changes: [String: String]) {
        guard configState == .ready else { return }
        for (k, v) in changes where config.values[k] != v {
            config.set(k, v)
            sync.change(k, v)
            if k == DeviceConfig.Key.odometer { odoSetByUser = true }   // even 0 is meant then
        }
        flushConfig()
    }

    func setConfig(_ key: String, _ value: String) { setConfig([key: value]) }

    /// Return only a fresh status. A failed read must never confirm an action from cached data.
    @discardableResult
    func reloadConfig() async -> DeviceConfig? {
        guard configChar != nil else { return nil }
        return await fresh(configReads) { self.readConfig() }
    }

    /// One fresh read: nil if it failed, timed out, or was answered by another connection than
    /// the one it was asked of.
    private func fresh<Value>(_ reads: ReadWaiters<Value>, start: () -> Void) async -> Value? {
        let number = generation.current
        let result = await reads.next(start: start)
        return generation.isCurrent(number) ? result : nil
    }

    /// Run an action on the device; returns once the device has accepted it.
    func perform(_ command: DeviceCommand) async throws {
        try await write(Data([command.rawValue]), to: controlChar)
    }

    /// Calibrate an air bag sensor. Throws unless the device says it was done.
    func perform(_ command: AirCommand) async throws {
        let number = generation.current
        try await write(command.data, to: airChar)
        let status = await reloadAir()
        guard generation.isCurrent(number) else { throw DeviceLinkError.notConnected }
        try command.confirm(status)
    }

    /// Fresh sensor values, nil if the read failed.
    @discardableResult
    func reloadAir() async -> AirStatus? {
        #if DEBUG
        if demo { return airStatus }
        #endif
        guard let p = peripheral, let c = airChar, p.state == .connected else { return nil }
        return await fresh(airReads) { p.readValue(for: c) }
    }

    /// Make this phone the device's paired phone. The device must be in pairing mode (PAIRING in
    /// its menu). Whichever phone was paired before is locked out.
    func pair() async throws {
        let key = PairingStatus.newKey()
        let number = generation.current
        try await write(PairingStatus.enroll(key: key), to: pairChar)
        let answer = await reloadPairing()
        // the key is only kept for the connection it was given to
        guard generation.isCurrent(number) else { throw DeviceLinkError.notConnected }
        guard let status = answer, status.paired, status.authorized else {
            throw PairingError.windowClosed
        }
        guard PairingKeyStore.save(key) else { throw PairingError.keyNotSaved }
        applyPairing(status)
    }

    /// Fresh pairing status, nil if the read failed.
    @discardableResult
    func reloadPairing() async -> PairingStatus? {
        guard let p = peripheral, let c = pairChar, p.state == .connected else { return nil }
        return await fresh(pairReads) { p.readValue(for: c) }
    }

    /// The device's answer to "may this connection use the link?".
    private func applyPairing(_ status: PairingStatus) {
        pairingStatus = status
        if status.authorized {
            pairingState = status.paired ? .paired : .open
            startLink()
        } else if !proofSent, let key = PairingKeyStore.load(), let p = peripheral, let c = pairChar {
            proofSent = true
            provingKey = true
            pairingState = .checking
            p.writeValue(status.proof(key: key), for: c, type: .withResponse)
        } else {
            pairingState = .locked   // no key, or not this device's
        }
    }

    /// GPS and settings, once the link may be used.
    private func startLink() {
        guard !linkStarted else { return }
        linkStarted = true
        if navChar != nil { startLocation() }
        if let odoChar, let p = peripheral {
            p.setNotifyValue(true, for: odoChar)   // wakes the app in the background, GPS or not
        } else {
            // older firmware: ask again now and then. A timer runs while the app does (in front,
            // or kept alive by GPS); pollOdometerIfDue() is also called with every GPS fix.
            odoTimer?.invalidate()
            odoTimer = Timer.scheduledTimer(withTimeInterval: OdometerRefresh.interval / 2, repeats: true) { [weak self] _ in
                MainActor.assumeIsolated { self?.pollOdometerIfDue() }   // scheduled on the main run loop
            }
        }
        if configChar != nil {
            if configState != .ready { configState = .loading }
            readConfig()
        } else {
            configState = .unsupported
        }
    }

    // MARK: firmware update (the transfer itself is in FirmwareUpdater)

    /// A request on the update's control characteristic; the answer comes through `onOtaStatus`.
    func otaControl(_ data: Data) async throws {
        try await write(data, to: otaChar)
    }

    /// Image bytes that fit in one data packet.
    var otaChunkLength: Int {
        max(20, (peripheral?.maximumWriteValueLength(for: .withoutResponse) ?? 24) - OtaProtocol.dataHeader)
    }

    /// Queue one data packet. False: no room right now, `onOtaReady` says when to go on.
    func otaSend(_ packet: Data) -> Bool {
        guard let p = peripheral, let c = otaDataChar, p.state == .connected, p.canSendWriteWithoutResponse else {
            return false
        }
        p.writeValue(packet, for: c, type: .withoutResponse)
        return true
    }

    // MARK: SD card files (the transfers themselves are in FileTransfers)

    /// A request to the card; the answer comes through `onFilesStatus`.
    func filesControl(_ data: Data) async throws {
        try await write(data, to: filesChar)
    }

    /// Upload bytes that fit in one data packet.
    var filesChunkLength: Int {
        max(20, (peripheral?.maximumWriteValueLength(for: .withoutResponse) ?? 24) - FileProtocol.dataHeader)
    }

    /// Queue an upload packet (or, `control`, an acknowledgement of download data). False: no
    /// room right now, `onFilesReady` says when to go on.
    func filesSend(_ packet: Data, control: Bool = false) -> Bool {
        guard let p = peripheral, let c = control ? filesChar : filesDataChar, p.state == .connected,
              p.canSendWriteWithoutResponse else { return false }
        p.writeValue(packet, for: c, type: .withoutResponse)
        return true
    }

    /// One acknowledged write at a time (control, air bag and pairing characteristics).
    private func write(_ data: Data, to characteristic: CBCharacteristic?) async throws {
        guard let p = peripheral, p.state == .connected else { throw DeviceLinkError.notConnected }
        guard let c = characteristic else { throw DeviceLinkError.unsupported }
        guard commandWaiter == nil else { throw DeviceLinkError.busy }
        let number = generation.current
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            let id = UUID()
            commandID = id
            commandWaiter = cont
            after(3) { [weak self] in
                guard let self, self.commandID == id, let waiter = self.commandWaiter else { return }
                self.commandWaiter = nil
                waiter.resume(throwing: DeviceLinkError.timeout)
                // A late write reply carries no request ID. Reconnect before accepting another command.
                self.controlChar = nil
                self.airChar = nil
                self.pairChar = nil
                self.otaChar = nil
                self.filesChar = nil
                self.central.cancelPeripheralConnection(p)
            }
            p.writeValue(data, for: c, type: .withResponse)
        }
        // accepted, but by a connection that is gone: not by the device there is now
        guard generation.isCurrent(number) else { throw DeviceLinkError.notConnected }
    }

    private func readConfig() {
        guard let p = peripheral, let c = configChar, p.state == .connected else {
            configReads.finish(nil)
            return
        }
        p.readValue(for: c)
    }

    private func flushConfig() {
        guard let p = peripheral, let c = configChar, p.state == .connected,
              let changes = sync.nextWrite() else { return }
        configSaving = true
        p.writeValue(DeviceConfig.encode(changes), for: c, type: .withResponse)
    }

    #if DEBUG
    /// A pretend TrailDash for SwiftUI previews and the simulator (launch argument
    /// `-demoDevice`): settings can be edited, nothing is sent.
    private var demo = false

    func loadDemoDevice() {
        demo = true
        configState = .ready
        bleState = .connected
        deviceName = "TrailDash"
        pairingState = .paired
        lastLocation = CLLocation(coordinate: CLLocationCoordinate2D(latitude: 40.18, longitude: 44.51), altitude: 1000,
                                  horizontalAccuracy: 4, verticalAccuracy: 6, course: 48, courseAccuracy: 2,
                                  speed: 62 / 3.6, speedAccuracy: 0.3, timestamp: .now)
        lastOdometer = (248_890.4, Date().addingTimeInterval(-2 * 3600))   // not saved: demo only
        config = DeviceConfig(data: Data("""
            v=1\ncard=1\nsensor=1\nlevel=1\nleveling=0\nroll_warn=20\nroll_danger=30\npitch_warn=25
            pitch_danger=35\nbuzzer=1\nbacklight=85\nlog=1\nlog_interval=1\nremote_forward=+x
            redline=5000\nobd_probe=1\nspeed_correction=0\nfuel=lpg\nodo=248890.4
            """.utf8))
        airSupported = true
        airStatus = AirStatus(data: Data("""
            live=1\nsupply=5020\nresult=none
            left=ok\nleft_psi=28.7\nleft_mv=1469\nleft_steady=1\nleft_zero=321.0\nleft_gain=1.0000
            right=ok\nright_psi=24.2\nright_mv=1468\nright_steady=0\nright_zero=500.0\nright_gain=1.0000
            """.utf8))
    }
    #endif

    /// The link is gone: forget the characteristics and fail whatever was waiting on them.
    private func dropCharacteristics() {
        #if DEBUG
        if demo { return }
        #endif
        generation.advance()   // whatever was under way belongs to a connection that is gone
        navChar = nil
        configChar = nil
        controlChar = nil
        airChar = nil
        pairChar = nil
        otaChar = nil
        otaDataChar = nil
        filesChar = nil
        filesDataChar = nil
        filesSupported = false
        onFilesLinkLost?()
        odoChar = nil
        odoTimer?.invalidate()
        odoTimer = nil
        odoSetByUser = false
        otaSupported = false
        onOtaLinkLost?()
        proofSent = false
        provingKey = false
        linkStarted = false
        pairingState = .unsupported
        pairingStatus = nil
        pairReads.finish(nil)
        airSupported = false
        airStatus = nil
        configState = .unavailable
        sync.reset()
        configSaving = false
        configReads.finish(nil)
        airReads.finish(nil)
        commandWaiter?.resume(throwing: DeviceLinkError.notConnected)
        commandWaiter = nil
    }

    private func send(_ loc: CLLocation) {
        guard let p = peripheral, let c = navChar, p.state == .connected else { return }
        // CoreLocation can hand out a cached fix first; never forward stale data.
        guard -loc.timestamp.timeIntervalSinceNow < 2 else { return }
        guard p.canSendWriteWithoutResponse else { return }
        p.writeValue(NavProtocol.packet(for: loc), for: c, type: .withoutResponse)
        packetsSent += 1
        pollOdometerIfDue()
    }

    /// Re-read the settings now and then, for the odometer: at the pump TrailDash is off, and
    /// the fill-up should get the km from the end of the drive, not from when it connected.
    /// Only for firmware that doesn't send the odometer by itself.
    private func pollOdometerIfDue() {
        guard OdometerRefresh.pollDue(now: Date(), lastPoll: lastPoll, notifies: odoChar != nil,
                                      ready: configState == .ready && linkStarted,
                                      busy: sync.busy) else { return }
        lastPoll = Date()
        readConfig()
    }

    // MARK: odometer cache

    private var savedOdometer: OdometerReading? {
        let d = UserDefaults.standard
        guard let at = d.object(forKey: Keys.odoAt) as? Date else { return nil }
        return OdometerReading(km: d.double(forKey: Keys.odoKm), at: at, device: d.string(forKey: Keys.odoDevice))
    }

    /// The saved reading, if it is the remembered TrailDash's.
    private func showSavedOdometer() {
        #if DEBUG
        if demo { return }
        #endif
        let mine = OdometerCache.load(savedOdometer, for: savedPeripheralID?.uuidString)
        if mine?.km != lastOdometer?.km || mine?.at != lastOdometer?.at { lastOdometer = mine.map { ($0.km, $0.at) } }
    }
}

// MARK: - CoreBluetooth

// (@preconcurrency: these protocols don't say which thread they call back on. The central
// manager is created with the main queue, so it is this class's.)
extension LinkManager: @preconcurrency CBCentralManagerDelegate, @preconcurrency CBPeripheralDelegate {
    func centralManager(_ central: CBCentralManager, willRestoreState dict: [String: Any]) {
        if let p = (dict[CBCentralManagerRestoredStatePeripheralsKey] as? [CBPeripheral])?.first {
            peripheral = p
            p.delegate = self
            savedPeripheralID = p.identifier
        }
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        #if DEBUG
        if demo { return }   // the simulator has no Bluetooth: keep the pretend connection
        #endif
        // The Bluetooth prompt (if any) is answered by now — safe to ask for location.
        requestLocationIfNeeded()
        switch central.state {
        case .poweredOn:
            switch LinkPolicy.poweredOn(enabled: enabled, hasPeripheral: peripheral != nil) {
            case .connect: connect(peripheral!)
            case .scan: connectOrScan()
            case .drop:   // handed back by iOS although the link is switched off in the app
                central.cancelPeripheralConnection(peripheral!)
                dropCharacteristics()
                bleState = .searching
            }
        default:   // off, not allowed, resetting: whatever was connected is gone
            bleState = central.state == .unauthorized ? .unauthorized : .off
            dropCharacteristics()
            stopLocation()
        }
    }

    func centralManager(_ central: CBCentralManager, didDiscover p: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        central.stopScan()
        savedPeripheralID = p.identifier
        deviceName = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? p.name
        connect(p)
    }

    func centralManager(_ central: CBCentralManager, didConnect p: CBPeripheral) {
        guard enabled, LinkPolicy.isCurrent(p.identifier, current: peripheral?.identifier) else {
            central.cancelPeripheralConnection(p)   // a connect that came through late: not our device (any more)
            return
        }
        bleState = .connected
        deviceName = p.name ?? deviceName
        generation.advance()
        armSetupDeadline()
        p.discoverServices([NavProtocol.service])
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        // the device forgotten a moment ago going away must not take the new one's link with it
        guard LinkPolicy.isCurrent(p.identifier, current: peripheral?.identifier) else { return }
        dropCharacteristics()
        stopLocation()
        guard enabled else { return }
        bleState = .connecting
        if retryingSetup {   // our own retry: not at once, or a device that keeps failing is hammered
            retryingSetup = false
            after(LinkPolicy.retryDelay) { [weak self] in
                guard let self, self.enabled, p == self.peripheral, p.state == .disconnected,
                      self.central.state == .poweredOn else { return }
                self.central.connect(p)
            }
        } else {
            central.connect(p)   // pending: completes when the device is back
        }
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        guard enabled, p == peripheral else { return }
        bleState = .connecting
        central.connect(p)
    }

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard p == peripheral else { return }
        let found = p.services?.first(where: { $0.uuid == NavProtocol.service })
        guard let s = found, error == nil else {
            retrySetup(p, why: "service discovery failed")
            return
        }
        p.discoverCharacteristics([NavProtocol.characteristic, NavProtocol.config, NavProtocol.control,
                                   NavProtocol.air, NavProtocol.pairing, NavProtocol.ota, NavProtocol.otaData,
                                   NavProtocol.files, NavProtocol.filesData, NavProtocol.odometer], for: s)
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        guard p == peripheral else { return }
        let chars = s.characteristics ?? []
        // a failed discovery is not "old firmware without settings": try again instead
        guard LinkPolicy.discovery(failed: error != nil, serviceFound: true,
                                   navFound: chars.contains { $0.uuid == NavProtocol.characteristic }) == .proceed else {
            retrySetup(p, why: "characteristic discovery failed")
            return
        }
        navChar = chars.first { $0.uuid == NavProtocol.characteristic }
        configChar = chars.first { $0.uuid == NavProtocol.config }
        controlChar = chars.first { $0.uuid == NavProtocol.control }
        airChar = chars.first { $0.uuid == NavProtocol.air }
        airSupported = airChar != nil
        pairChar = chars.first { $0.uuid == NavProtocol.pairing }
        otaChar = chars.first { $0.uuid == NavProtocol.ota }
        otaDataChar = chars.first { $0.uuid == NavProtocol.otaData }
        otaSupported = otaChar != nil && otaDataChar != nil
        odoChar = chars.first { $0.uuid == NavProtocol.odometer }
        if let otaChar, otaSupported { p.setNotifyValue(true, for: otaChar) }
        filesChar = chars.first { $0.uuid == NavProtocol.files }
        filesDataChar = chars.first { $0.uuid == NavProtocol.filesData }
        filesSupported = filesChar != nil && filesDataChar != nil
        if let filesChar, let filesDataChar, filesSupported {
            p.setNotifyValue(true, for: filesChar)
            p.setNotifyValue(true, for: filesDataChar)
        }
        proofSent = false
        provingKey = false
        linkStarted = false
        if let pairChar {   // the device decides first whether this phone may use it
            pairingState = .checking
            p.readValue(for: pairChar)
        } else {
            pairingState = .unsupported
            startLink()
        }
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        guard p == peripheral else { return }
        if c == otaChar {
            if error == nil, let status = c.value.flatMap({ OtaStatus(data: $0) }) { onOtaStatus?(status) }
            return
        }
        if c == filesDataChar {
            if error == nil, let data = c.value { onFilesData?(data) }
            return
        }
        if c == filesChar {
            if error == nil, let status = c.value.flatMap({ FileStatus(data: $0) }) { onFilesStatus?(status) }
            return
        }
        if c == odoChar {   // sent by the device when its odometer moved
            if error == nil, let km = c.value.flatMap({ DeviceConfig(data: $0).odometerKm }) { rememberOdometer(km) }
            return
        }
        if c == airChar {
            let status = error == nil ? c.value.flatMap { AirStatus(data: $0) } : nil
            if let status { airStatus = status }
            airReads.finish(status)
            return
        }
        if c == pairChar {
            let status = error == nil ? c.value.flatMap { PairingStatus(data: $0) } : nil
            if let status {
                applyPairing(status)
            } else if pairingState == .checking {
                pairingState = .locked   // unreadable: never assume the link is open
            }
            pairReads.finish(status)
            return
        }
        guard c == configChar else { return }
        if error == nil, let data = c.value {
            let merged = sync.merged(DeviceConfig(data: data))   // local edits it hasn't confirmed yet stay
            config = merged
            configState = .ready
            if let km = merged.odometerKm { rememberOdometer(km) }
        } else if configState == .loading {
            configError = error?.localizedDescription ?? "Couldn't read the settings."
        }
        configReads.finish(error == nil && c.value != nil ? config : nil)
    }

    func peripheralIsReady(toSendWriteWithoutResponse p: CBPeripheral) {
        guard p == peripheral else { return }
        onOtaReady?()
        onFilesReady?()
    }

    /// A value from the connected device: kept unless it is a placeholder (see OdometerCache).
    private func rememberOdometer(_ km: Double) {
        guard let device = peripheral?.identifier.uuidString else { return }
        let current = OdometerCache.load(savedOdometer, for: device)
        guard let reading = OdometerCache.accept(km: km, at: Date(), from: device, current: current,
                                                 userSet: odoSetByUser) else { return }
        if !sync.busy { odoSetByUser = false }   // the device has it now
        lastOdometer = (reading.km, reading.at)
        UserDefaults.standard.set(reading.km, forKey: Keys.odoKm)
        UserDefaults.standard.set(reading.at, forKey: Keys.odoAt)
        UserDefaults.standard.set(device, forKey: Keys.odoDevice)
        onOdometer?(reading.km)
    }

    func peripheral(_ p: CBPeripheral, didWriteValueFor c: CBCharacteristic, error: Error?) {
        guard p == peripheral,
              c == configChar || c == controlChar || c == airChar || c == pairChar || c == otaChar || c == filesChar
        else { return }
        if c == pairChar, provingKey {   // the proof went out: ask what the device made of it
            provingKey = false
            p.readValue(for: c)
            return
        }
        switch c.uuid {
        case NavProtocol.config:
            if let error { configError = "The setting wasn't changed: \(error.localizedDescription)" }
            switch sync.finished(failed: error != nil) {
            case .readBack:
                configSaving = false
                readConfig()   // show what the device applied (values are clamped there)
            case .write:
                flushConfig()
            }
        case NavProtocol.control, NavProtocol.air, NavProtocol.pairing, NavProtocol.ota, NavProtocol.files:
            let waiter = commandWaiter
            commandWaiter = nil
            if let error { waiter?.resume(throwing: error) } else { waiter?.resume() }
        default:
            break
        }
    }
}

// MARK: - CoreLocation

extension LinkManager: @preconcurrency CLLocationManagerDelegate {
    func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        locationAuth = manager.authorizationStatus
        guard enabled else { return }
        if navChar != nil { startLocation() }
        updateRelaunchMonitoring()
        if locationAuth == .authorizedWhenInUse { requestLocationIfNeeded() }   // offer the Always upgrade
    }

    func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        guard let loc = locations.last else { return }
        lastLocation = loc
        send(loc)
    }

    func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
        // kCLErrorLocationUnknown is transient; CoreLocation keeps trying.
    }
}
