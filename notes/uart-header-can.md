---
name: uart-header-can
description: "CAN transceiver sits on the 4-pin UART header (GPIO43/44); that header is cut off while the UART USB-C port is plugged in"
metadata:
  type: project
---

The SN65HVD230 (OBD over CAN, since 2026-12-02) is wired to the Waveshare 2.8C's 4-pin UART header: GND, 3V3, TXD = GPIO43, RXD = GPIO44 (from docs.waveshare.com/ESP32-S3-Touch-LCD-2.8C). An FSUSB42 switch routes GPIO43/44 to the on-board CH343P instead of the header whenever the "USB TO UART" Type-C port is connected.

CAN TX is on GPIO44 and CAN RX on GPIO43 (through 1 kΩ, 10 kΩ pull-up on TX), because the boot ROM prints its log on GPIO43 at every reset and must not reach the car's bus.

**Why:** OBD silently dead ("IGNITION OFF?") when the board is powered or monitored through the UART USB-C port.
**How to apply:** power / serial through the native USB-C port (the firmware uses USB CDC anyway); check that first when CAN shows nothing.
