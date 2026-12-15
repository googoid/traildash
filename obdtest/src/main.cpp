// OBD-over-CAN tester: XIAO ESP32-C6 + SN65HVD230 at the car's OBD port, results on USB serial.
// A second, independent setup next to the display's CAN path (../src/obd.cpp): if this one gets
// answers, the car and the method are fine and the problem is in the other hookup.
//
// Wiring (keep CAN-H / CAN-L short, a few cm, twisted; the module sits at the OBD plug):
//   XIAO 3V3        -> module 3V3
//   XIAO GND        -> module GND -> OBD pin 5 (signal ground)
//   XIAO D3 (GPIO21) -> module CTX (D)     + 10 kOhm from CTX to 3V3 (quiet while the XIAO boots)
//   XIAO D2 (GPIO2)  <- module CRX (R)
//   module CANH -> OBD pin 6,  module CANL -> OBD pin 14
//   module: 120 Ohm terminator removed, Rs (chip pin 8) straight to GND
//
// What it does: 3 s listen-only first (never transmits: is the bus alive, wired right?), then
// asks "0100" (which PIDs) every second until an ECU answers, then reads rpm / speed / coolant.
// Each request is sent once (no automatic resend); after 5 failed sends in a row it transmits
// nothing for 30 s, so a bad hookup can't keep disturbing the car's bus.
//
// Serial: s = listen-only sniff again, m = 10 s listen-only dump of changed frames, q = stop / resume transmitting, n = controller status,
//         k = loopback self-test (XIAO -> module -> back; works on the bench without a car),
//         d = hold the bus dominant for 5 s to measure the driver (BENCH ONLY: refuses on a live bus).
#include <Arduino.h>
#include <driver/twai.h>

static constexpr gpio_num_t PIN_TX = GPIO_NUM_21;   // D3
static constexpr gpio_num_t PIN_RX = GPIO_NUM_2;    // D2
static constexpr int PIN_LED = 15;                  // user LED, active low
static constexpr uint32_t ID_FUNCTIONAL = 0x7DF;

static bool quiet = false;     // 'q': transmit nothing
static uint32_t ecu = 0;       // reply ID of the engine ECU once found
static int failsInRow = 0;

static bool start(twai_mode_t mode) {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(PIN_TX, PIN_RX, mode);
  g.tx_queue_len = 2;
  g.rx_queue_len = 64;
  g.alerts_enabled = TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED | TWAI_ALERT_BUS_ERROR | TWAI_ALERT_ERR_PASS |
                     TWAI_ALERT_BUS_OFF | TWAI_ALERT_ARB_LOST;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  if (e != ESP_OK) Serial.printf("CAN start failed: %s\n", esp_err_to_name(e));
  return e == ESP_OK;
}

static void stop() {
  twai_stop();
  twai_driver_uninstall();
}

static void status() {
  twai_status_info_t s = {};
  twai_get_status_info(&s);
  static const char* const st[] = {"stopped", "running", "BUS OFF", "recovering"};
  Serial.printf("  controller %s, tx err %lu, rx err %lu, bus errors %lu, tx failed %lu, arb lost %lu, rx missed %lu\n",
                st[s.state & 3], (unsigned long)s.tx_error_counter, (unsigned long)s.rx_error_counter,
                (unsigned long)s.bus_error_count, (unsigned long)s.tx_failed_count, (unsigned long)s.arb_lost_count,
                (unsigned long)s.rx_missed_count);
}

// Listen-only: the controller sends nothing at all, not even ACKs.
static void sniff(uint32_t ms) {
  stop();
  Serial.printf("\n== listen-only sniff, %lu s ==\n", (unsigned long)(ms / 1000));
  if (!start(TWAI_MODE_LISTEN_ONLY)) return;
  constexpr int MAXID = 32;
  uint32_t ids[MAXID], cnt[MAXID];
  int nIds = 0, frames = 0;
  twai_message_t m;
  const uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    if (twai_receive(&m, pdMS_TO_TICKS(20)) != ESP_OK) continue;
    frames++;
    int i = 0;
    while (i < nIds && ids[i] != m.identifier) i++;
    if (i == nIds && nIds < MAXID) { ids[nIds] = m.identifier; cnt[nIds++] = 0; }
    if (i < nIds) cnt[i]++;
  }
  twai_status_info_t s = {};
  twai_get_status_info(&s);
  Serial.printf("  %d frames, %d IDs, rx errors %lu, bus errors %lu\n  IDs:", frames, nIds,
                (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count);
  for (int i = 0; i < nIds; i++) Serial.printf(" %03lX(%lu)", (unsigned long)ids[i], (unsigned long)cnt[i]);
  Serial.println();
  if (frames && !s.bus_error_count) Serial.println("  -> bus alive, receiving clean: wiring and polarity OK");
  else if (s.bus_error_count) Serial.println("  -> receive errors: CAN-H / CAN-L swapped or a bad contact");
  else Serial.println("  -> silent: ignition off, or CAN-H / CAN-L not connected");
  stop();
  start(TWAI_MODE_NORMAL);
}

// 'm': listen-only for 10 s, every frame whose data changed since the last one of its ID, as
// "ms ID data" (the first frame of each ID too). Never transmits.
static void dump(uint32_t ms) {
  stop();
  Serial.printf("\n== listen-only dump of changed frames, %lu s ==\n", (unsigned long)(ms / 1000));
  if (!start(TWAI_MODE_LISTEN_ONLY)) return;
  constexpr int MAXID = 48;
  uint32_t ids[MAXID];
  uint8_t last[MAXID][9];   // [0] = length
  int nIds = 0, lines = 0, frames = 0;
  twai_message_t m;
  const uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    if (twai_receive(&m, pdMS_TO_TICKS(20)) != ESP_OK) continue;
    frames++;
    const uint8_t len = m.data_length_code > 8 ? 8 : m.data_length_code;
    int i = 0;
    while (i < nIds && ids[i] != m.identifier) i++;
    bool changed = true;
    if (i < nIds) changed = last[i][0] != len || memcmp(last[i] + 1, m.data, len) != 0;
    else if (nIds < MAXID) ids[nIds++] = m.identifier;
    else i = -1;
    if (i >= 0) { last[i][0] = len; memcpy(last[i] + 1, m.data, len); }
    if (!changed) continue;
    char l[64];
    int n = snprintf(l, sizeof l, "%6lu %03lX", (unsigned long)(millis() - t0), (unsigned long)m.identifier);
    for (int k = 0; k < len; k++) n += snprintf(l + n, sizeof l - n, " %02X", m.data[k]);
    Serial.println(l);
    lines++;
  }
  twai_status_info_t s = {};
  twai_get_status_info(&s);
  Serial.printf("== %d frames, %d changed, %d IDs, rx errors %lu, bus errors %lu, rx missed %lu ==\n", frames, lines,
                nIds, (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count,
                (unsigned long)s.rx_missed_count);
  stop();
  start(TWAI_MODE_NORMAL);
}

// Loopback: no-ACK mode, each frame is received back by the sender. 20 of 20 = XIAO <-> module
// wiring, module power and transceiver all fine. Sends standard "0100" requests (harmless in the car).
static void selfTest() {
  stop();
  Serial.println("\n== loopback self-test ==");
  if (!start(TWAI_MODE_NO_ACK)) return;
  int good = 0;
  for (int i = 0; i < 20; i++) {
    twai_message_t m = {};
    m.identifier = ID_FUNCTIONAL;
    m.data_length_code = 8;
    m.self = 1;
    m.data[0] = 2; m.data[1] = 0x01; m.data[2] = 0x00; m.data[7] = (uint8_t)i;
    if (twai_transmit(&m, pdMS_TO_TICKS(50)) != ESP_OK) continue;
    twai_message_t r;
    for (uint32_t t0 = millis(); millis() - t0 < 50;)
      if (twai_receive(&r, pdMS_TO_TICKS(10)) == ESP_OK && r.identifier == ID_FUNCTIONAL && !memcmp(r.data, m.data, 8)) {
        good++;
        break;
      }
  }
  Serial.printf("  %d of 20 frames came back\n", good);
  status();
  Serial.println(good == 20 ? "  -> PASS: XIAO -> module -> bus -> back works"
                 : good    ? "  -> PARTLY: loose wire?"
                           : "  -> FAIL: check 3V3/GND to the module, D3 -> CTX, D2 <- CRX");
  stop();
  start(TWAI_MODE_NORMAL);
}

// Driver strength check, on the bench with ~60 Ohm across CANH/CANL (like the car's bus):
// TX is held low (dominant) for 5 s so a multimeter can read CANH - CANL. SN65HVD230 at 3.3 V:
// 1.5 V minimum, ~2 V typical. Refuses if the bus has traffic: holding dominant blocks a car's bus.
static void holdDominant() {
  stop();
  Serial.println("\n== dominant hold (bench only) ==");
  if (!start(TWAI_MODE_LISTEN_ONLY)) return;
  twai_message_t m;
  int frames = 0;
  for (uint32_t t0 = millis(); millis() - t0 < 1000;)
    if (twai_receive(&m, pdMS_TO_TICKS(20)) == ESP_OK) frames++;
  stop();
  if (frames) {
    Serial.printf("  REFUSED: %d frames seen - this is a live bus (car?). Disconnect it first.\n", frames);
    start(TWAI_MODE_NORMAL);
    return;
  }
  // Pulsed, not a plain hold: many transceivers release the bus after ~1 ms of continuous dominant
  // (dominant time-out). 5 kHz, 98 % low: the time-out restarts every 200 us, the meter averages
  // to ~98 % of the real dominant level.
  gpio_reset_pin(PIN_TX);
  if (!ledcAttach(PIN_TX, 5000, 8)) { Serial.println("  PWM setup failed"); start(TWAI_MODE_NORMAL); return; }
  ledcWrite(PIN_TX, 5);   // high (recessive) 5/256 of the time
  pinMode(PIN_RX, INPUT);
  Serial.println("  TX pulsed 98 % dominant: measure CANH - CANL (and CANH, CANL to GND) now, 15 s...");
  // the module's own view: how often CRX says dominant (and does TX really toggle?)
  uint32_t txLow = 0, rxLow = 0, n = 0;
  for (uint32_t t0 = millis(); millis() - t0 < 15000; n++) {
    txLow += !digitalRead(PIN_TX);
    rxLow += !digitalRead(PIN_RX);
    delayMicroseconds(37);   // not a multiple of the 200 us PWM period
    if (n % 2000 == 0) delay(1);   // let the idle task run (watchdog)
  }
  ledcDetach(PIN_TX);
  gpio_reset_pin(PIN_TX);
  Serial.printf("  samples %lu: TX pin low %.1f %%, CRX (module's receiver) dominant %.1f %%\n", (unsigned long)n,
                100.f * txLow / n, 100.f * rxLow / n);
  Serial.println(rxLow * 2 > n ? "  -> the module sees its own dominant: if the meter reads 0 V, check the probe points / chip-to-terminal solder"
                 : txLow * 2 > n ? "  -> TX goes low but the module never sees dominant: its driver isn't driving"
                                 : "  -> TX pin didn't go low: test problem, not the module");
  Serial.println("  released. Expect CANH - CANL ~2 V with 60-100 Ohm (>= 1.5 V); idle ~0 V.");
  start(TWAI_MODE_NORMAL);
}

// Send one single-frame request and report how the send went (from the controller's alerts).
static bool send(uint32_t id, const uint8_t* req, int n) {
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;
  m.ss = 1;   // single shot
  m.data[0] = (uint8_t)n;
  memcpy(m.data + 1, req, n);
  uint32_t a;
  while (twai_read_alerts(&a, 0) == ESP_OK) {}   // clear old alerts
  if (twai_transmit(&m, pdMS_TO_TICKS(20)) != ESP_OK) { Serial.println("  send: queue full"); return false; }
  uint32_t all = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < 30 && !(all & (TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED)))
    if (twai_read_alerts(&a, pdMS_TO_TICKS(5)) == ESP_OK) all |= a;
  const bool ok = all & TWAI_ALERT_TX_SUCCESS;
  if (!ok) {
    Serial.printf("  send %03lX FAILED:%s%s%s%s%s\n", (unsigned long)id, all & TWAI_ALERT_TX_FAILED ? " tx-failed" : " no-result",
                  all & TWAI_ALERT_BUS_ERROR ? " bus-error" : "", all & TWAI_ALERT_ARB_LOST ? " arb-lost" : "",
                  all & TWAI_ALERT_ERR_PASS ? " error-passive" : "", all & TWAI_ALERT_BUS_OFF ? " BUS-OFF" : "");
    status();
  }
  failsInRow = ok ? 0 : failsInRow + 1;
  return ok;
}

// Mode-01 request; prints every OBD reply (7E8..7EF) for 150 ms. Returns the data bytes of the
// first matching reply in `out` (A, B, ...), count or 0.
static int ask(uint8_t pid, uint8_t* out, bool print) {
  twai_message_t r;
  while (twai_receive(&r, 0) == ESP_OK) {}
  const uint8_t req[2] = {0x01, pid};
  if (!send(ecu ? ecu - 8 : ID_FUNCTIONAL, req, 2)) return 0;
  int got = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < 150) {
    if (twai_receive(&r, pdMS_TO_TICKS(10)) != ESP_OK) continue;
    if (r.identifier < 0x7E8 || r.identifier > 0x7EF) continue;
    if (print)
      Serial.printf("  reply %03lX: %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long)r.identifier, r.data[0],
                    r.data[1], r.data[2], r.data[3], r.data[4], r.data[5], r.data[6], r.data[7]);
    if (!got && r.data[1] == 0x41 && r.data[2] == pid) {
      got = r.data[0] - 2;
      memcpy(out, r.data + 3, got > 0 && got <= 5 ? got : 0);
      if (!ecu) ecu = r.identifier;
    }
  }
  return got;
}

void setup() {
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);
  Serial.begin(115200);
  for (uint32_t t0 = millis(); !Serial && millis() - t0 < 3000;) delay(10);
  Serial.println("\nOBD CAN tester (XIAO ESP32-C6): TX D3/GPIO21, RX D2/GPIO2, 500 kbit/s");
  start(TWAI_MODE_NORMAL);
  sniff(3000);
}

void loop() {
  int c = Serial.read();
  if (c == 's') sniff(3000);
  else if (c == 'm') dump(10000);
  else if (c == 'k') selfTest();
  else if (c == 'd') holdDominant();
  else if (c == 'n') status();
  else if (c == 'q') { quiet = !quiet; Serial.println(quiet ? "== transmitting stopped (q to resume) ==" : "== transmitting again =="); }

  twai_status_info_t s;
  if (twai_get_status_info(&s) == ESP_OK && s.state == TWAI_STATE_BUS_OFF) {
    Serial.println("BUS OFF - recovering");
    twai_initiate_recovery();
    delay(500);
    return;
  }
  if (s.state == TWAI_STATE_STOPPED) { twai_start(); return; }
  if (quiet) { delay(50); return; }

  if (failsInRow >= 5) {
    Serial.println("== 5 sends in a row failed: transmitting nothing for 30 s (s = sniff, q = stop) ==");
    failsInRow = 0;
    for (int i = 0; i < 300 && !Serial.available(); i++) delay(100);
    return;
  }

  uint8_t b[5];
  if (!ecu) {
    Serial.println("0100 (who answers?)");
    if (ask(0x00, b, true)) Serial.printf("-> engine ECU %03lX answers, reading live data\n", (unsigned long)ecu);
    delay(1000);
    return;
  }
  digitalWrite(PIN_LED, LOW);
  float rpm = -1, kmh = -1, cool = -99;
  if (ask(0x0C, b, false) >= 2) rpm = (b[0] * 256 + b[1]) / 4.f;
  if (ask(0x0D, b, false) >= 1) kmh = b[0];
  if (ask(0x05, b, false) >= 1) cool = b[0] - 40.f;
  digitalWrite(PIN_LED, HIGH);
  if (rpm < 0 && kmh < 0) { Serial.println("no answer - searching again"); ecu = 0; return; }
  Serial.printf("rpm %5.0f   speed %3.0f km/h   coolant %3.0f C\n", rpm, kmh, cool);
  delay(500);
}
