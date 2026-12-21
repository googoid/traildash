// CAN wiring diagnostics, run by the OBD task (obd.cpp) on request from the serial console.
#include "obd_diag.h"
#include "config.h"
#include "obd_proto.h"
#include <Arduino.h>
#include <driver/twai.h>
#include <string.h>

namespace obddiag {

using obdproto::ID_FUNCTIONAL;
using obdproto::ID_REPLY_MIN;
using obdproto::ID_REPLY_MAX;

// ------------------------------------------------------------------ self-test
// Loopback through the transceiver: in no-ACK mode the controller sends frames to itself, out on
// TX -> transceiver D -> CAN-H/L -> transceiver R -> RX. Every frame that comes back intact proves
// the wiring, the module's power and the transceiver. Uses an OBD request ID: in the car it is a
// normal "which PIDs" question, so it is harmless there too.
#ifdef TRAILDASH_BENCH
bool selfTest(Log log, bool allowed) {
  if (!allowed) {   // the loopback test transmits: not on the car's bus while asked to stay silent
    log("[obd] self-test transmits - set can_listen = 0 first (and run it on the bench)\n");
    return false;
  }
  log("[obd] self-test: CAN loopback through the transceiver\n");
  log("[obd]   RX pin idle level %d (1 = recessive, transceiver powered)\n", gpio_get_level((gpio_num_t)PIN_CAN_RX));
  twai_stop();
  twai_driver_uninstall();
  // Pin level check first: pull TX low by hand (dominant) for ~20 us and watch RX follow it, then
  // time how long RX takes to go back to recessive. (On a live car bus this is one error frame.)
  {
    const gpio_num_t tx = (gpio_num_t)PIN_CAN_TX, rx = (gpio_num_t)PIN_CAN_RX;
    gpio_reset_pin(tx);
    gpio_reset_pin(rx);
    gpio_set_direction(rx, GPIO_MODE_INPUT);
    gpio_set_pull_mode(rx, GPIO_FLOATING);
    gpio_set_level(tx, 1);
    gpio_set_direction(tx, GPIO_MODE_OUTPUT);
    delayMicroseconds(50);
    const int idle = gpio_get_level(rx);
    portDISABLE_INTERRUPTS();
    // wait for a gap in the car's traffic: RX recessive for 30 us (bus idle)
    uint32_t q0 = esp_cpu_get_cycle_count(), w0 = q0;
    while (esp_cpu_get_cycle_count() - w0 < 240u * 20000) {
      if (!gpio_get_level(rx)) q0 = esp_cpu_get_cycle_count();
      else if (esp_cpu_get_cycle_count() - q0 > 240u * 30) break;
    }
    const uint32_t f0 = esp_cpu_get_cycle_count();
    gpio_set_level(tx, 0);
    uint32_t fall = 0;
    while ((fall = esp_cpu_get_cycle_count() - f0) < 240u * 20 && gpio_get_level(rx)) {}
    delayMicroseconds(4);
    const int dom = gpio_get_level(rx);
    const uint32_t c0 = esp_cpu_get_cycle_count();
    gpio_set_level(tx, 1);
    uint32_t back = 0;
    while ((back = esp_cpu_get_cycle_count() - c0) < 240u * 200 && !gpio_get_level(rx)) {}
    portENABLE_INTERRUPTS();
    const float us = back / 240.f;
    log("[obd]   pins: TX high -> RX %d, TX low -> RX %d (after %.0f ns), RX back high after %.0f ns\n", idle, dom,
         fall * 1000.f / 240.f, us * 1000.f);
    if (dom) log("[obd]   RX doesn't follow TX: CTX/CRX swapped, module not powered, or a wire open\n");
    else if (us >= 199) log("[obd]   RX stays low: CANH/CANL shorted together, or bus stuck dominant\n");
    else if (us > 0.5f) log("[obd]   slow return (normal CAN: < 0.3 us): no termination - put 120 ohm across CANH/CANL for bench tests\n");
    else log("[obd]   pins OK\n");
  }
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX, TWAI_MODE_NO_ACK);
  g.tx_queue_len = 2;
  g.rx_queue_len = 16;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  if (e != ESP_OK) {
    log("[obd]   FAIL: driver in test mode: %s\n", esp_err_to_name(e));
  } else {
    constexpr int N = 20;
    int good = 0;
    int replies = 0;
    for (int i = 0; i < N; i++) {
      twai_message_t m = {};
      m.identifier = ID_FUNCTIONAL;
      m.data_length_code = 8;
      m.self = 1;   // self-reception request
      m.data[0] = 2; m.data[1] = 0x01; m.data[2] = 0x00; m.data[7] = (uint8_t)i;
      if (twai_transmit(&m, pdMS_TO_TICKS(50)) != ESP_OK) continue;
      twai_message_t r;
      uint32_t t0 = millis();
      while (millis() - t0 < 50 && twai_receive(&r, pdMS_TO_TICKS(10)) == ESP_OK) {
        if (r.identifier >= ID_REPLY_MIN && r.identifier <= ID_REPLY_MAX && replies < 4) {
          replies++;
          log("[obd]   ECU reply %03lX: %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long)r.identifier,
               r.data[0], r.data[1], r.data[2], r.data[3], r.data[4], r.data[5], r.data[6], r.data[7]);
        }
        if (r.identifier == ID_FUNCTIONAL && !memcmp(r.data, m.data, 8)) { good++; break; }
      }
    }
    twai_status_info_t s = {};
    twai_get_status_info(&s);
    log("[obd]   %d of %d frames came back; bus errors %lu, tx errors %lu, rx errors %lu, state %d\n", good, N,
         (unsigned long)s.bus_error_count, (unsigned long)s.tx_error_counter, (unsigned long)s.rx_error_counter,
         (int)s.state);
    if (good == N && !s.bus_error_count) log("[obd]   PASS: ESP32 -> SN65HVD230 -> bus -> back works\n");
    else if (good) log("[obd]   PARTLY: some frames lost - loose wire? no 120 ohm on the bench bus?\n");
    else log("[obd]   FAIL: nothing came back - check 3V3/GND to the module, CTX on GPIO44, CRX on GPIO43\n");
    twai_stop();
    twai_driver_uninstall();
  }
  return true;
}
#else
// It transmits beyond what the display needs: the car firmware doesn't have it.
bool selfTest(Log log, bool) {
  log("[obd] self-test transmits: bench firmware only (pio run -e bench -t upload)\n");
  return false;
}
#endif

// ------------------------------------------------------------------ sniff
// Listen-only: the controller sends nothing at all, not even ACKs. Counts the car's own frames
// (any ID) and receive errors: traffic + no errors = bus alive and wired right; errors = CAN-H /
// CAN-L swapped or a bad contact; nothing at all = bus asleep (ignition off) or not connected.
bool sniff(Log log) {
  log("[obd] sniff: listen-only, 3 s\n");
  twai_stop();
  twai_driver_uninstall();
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX, TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 32;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  esp_err_t e = twai_driver_install(&g, &t, &f);
  if (e == ESP_OK) e = twai_start();
  if (e != ESP_OK) {
    log("[obd]   FAIL: driver in listen-only mode: %s\n", esp_err_to_name(e));
  } else {
    constexpr int MAXID = 24;
    uint32_t ids[MAXID], cnt[MAXID];
    uint8_t last[MAXID][8];
    int nIds = 0, frames = 0;
    const uint32_t t0 = millis();
    twai_message_t m;
    while (millis() - t0 < 3000) {
      if (twai_receive(&m, pdMS_TO_TICKS(50)) != ESP_OK) continue;
      frames++;
      int i = 0;
      while (i < nIds && ids[i] != m.identifier) i++;
      if (i == nIds && nIds < MAXID) { ids[nIds] = m.identifier; cnt[nIds] = 0; nIds++; }
      if (i < nIds) { cnt[i]++; memcpy(last[i], m.data, 8); }
    }
    twai_status_info_t s = {};
    twai_get_status_info(&s);
    log("[obd]   %d frames, %d IDs; rx errors %lu, bus errors %lu, rx missed %lu\n", frames, nIds,
         (unsigned long)s.rx_error_counter, (unsigned long)s.bus_error_count, (unsigned long)s.rx_missed_count);
    for (int i = 0; i < nIds; i++)
      log("[obd]   %03lX x%-4lu %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long)ids[i], (unsigned long)cnt[i],
           last[i][0], last[i][1], last[i][2], last[i][3], last[i][4], last[i][5], last[i][6], last[i][7]);
    if (frames && !s.bus_error_count) log("[obd]   bus alive, wiring OK\n");
    else if (s.bus_error_count) log("[obd]   errors: CAN-H / CAN-L swapped, a bad contact, or not 500 kbit/s\n");
    else log("[obd]   silent: ignition off (bus asleep), or CAN-H / CAN-L not connected\n");
    twai_stop();
    twai_driver_uninstall();
  }
  return true;
}

}  // namespace obddiag
