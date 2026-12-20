// OBD-II through a BLE ELM327 adapter (e.g. Vgate iOS-Vlink), the fallback to the CAN transceiver
// (config.txt: obd_elm = 1). The ESP32 is the BLE central here (the iPhone link in ble.cpp stays a
// peripheral): it scans for the adapter, finds its notify/write characteristics and sets the ELM327
// up with automatic protocol search.
//
// It is only a transport: request() hands back the same reply bytes ("SID + 0x40, PID, data...")
// as the CAN path in obd.cpp, so the PIDs and the Toyota blocks are decoded the same way.
#pragma once
#include <stdint.h>
#include <stddef.h>

class NimBLEAdvertisedDevice;

namespace obdelm {

using Log = void (*)(const char* fmt, ...);

void begin(Log log);
// From the shared scan callback (NimBLE host task, see ecoflow.cpp).
void onAdvert(const NimBLEAdvertisedDevice* d);

// Scan up to ~5 s for an adapter whose name matches (OBD_ELM_NAME_KEYS or cfg.obdName).
bool find();
// Connect to the adapter find() saw, find its characteristics and reset it. False: try again.
bool connect();
bool connected();
void disconnect();

// One request (service ID, then PID or block number), the reply payload into out. `single`: the
// reply fits one CAN frame, so the adapter may stop waiting after the first answer. Returns the
// payload length, 0 = no answer (NO DATA, refused, timeout).
int request(const uint8_t* req, int n, uint8_t* out, int cap, bool single = true,
            uint32_t timeoutMs = 0 /* 0 = OBD_ELM_CMD_TIMEOUT_MS */);
// Before asking 0100 again (the car stopped answering): back to all ECUs, protocol not known.
void newSearch();
// The protocol the adapter found (ATDPN): 6..9 = CAN, 1..5 = J1850 / K-line; 0 = unknown.
uint8_t protocol();
// Send to one ECU (ATSH 7E0 -> answers from 7E8) or to all (7DF). CAN protocols only.
bool setHeader(uint16_t id);
// Battery voltage the adapter measures on the OBD port (ATRV).
bool volts(float& v);
// Protocol name and voltage into the diagnostics log.
void describe();

}  // namespace obdelm
