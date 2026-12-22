#pragma once
// ============================================================================
//  TrailDash car dash display — Waveshare ESP32-S3-Touch-LCD-2.8C
// ============================================================================

// ---------------- user settings ----------------
// These are defaults: /incl/config.txt on the SD card overrides them (see settings.cpp).
#define ROLL_WARN_DEG        20.0f   // amber from here
#define ROLL_DANGER_DEG      30.0f   // red + alarm from here
#define PITCH_WARN_DEG       25.0f
#define PITCH_DANGER_DEG     35.0f

#define BUZZER_ALARM         1       // 1 = chirp while any angle is in the red zone
#define BACKLIGHT_PERCENT    85      // 0..100

#define LONG_PRESS_MS        1300    // hold a menu button this long to do its action
#define MENU_HOLD_MS         500     // hold the screen this long to open the menu; shorter = a tap
#define MENU_TIMEOUT_MS      10000   // the menu closes by itself when left alone

// SD card
#define LOG_ENABLED          1       // drive log CSV, one file per power-up
#define LOG_INTERVAL_S       1.0f    // seconds between log rows
#define LOG_SYNC_S           10      // rows reach the card at least this often (lost on power cut otherwise)
#define STATE_SAVE_S         30      // trip/max speed saved at most this often (peaks: within 2 s)

// GPS speed screen (data from the iPhone app over BLE)
#define BLE_DEVICE_NAME      "TrailDash"
#define NAV_STALE_MS         3000    // no packet for this long -> show "--"
#define TRIP_MIN_KMH         2.0f    // below this, speed counts as 0 (GPS jitter when parked)
#define MAX_SPEED_ACC_KMH    5.0f    // max speed only from fixes with speed accuracy better than this

// OBD-II on the car's CAN bus through an SN65HVD230 transceiver (500 kbit/s, 11-bit IDs)
#define OBD_REPLY_TIMEOUT_MS 150     // an ECU answers within 50 ms (ISO 15765-4 P2)
#define OBD_RETRY_MS         3000    // pause between requests while the car doesn't answer
#define OBD_ROUND_MS         100     // speed / rpm / airflow are read this often
#define OBD_CLEAR_TIMEOUT_MS 2000    // clearing the codes: the ECU erases memory before it answers
// Probe: log the Toyota gear / selector data blocks to /incl/probe.txt when they change
#define OBD_PROBE            1       // config.txt: obd_probe
// (bench build only: it asks the car for more than the display needs, see obdproto::canPlan)
// Listen-only: never transmit (not even ACKs); speed, rpm and gear only from the car's own frames.
// For transceivers that only receive (the GY-230 boards) (config.txt: can_listen)
#define CAN_LISTEN           1
// While listening, also log the car's bus traffic to /incl/can.txt (config.txt: can_log)
#define CAN_LOG              0
#define CAN_LOG_MAX_BYTES    (64u << 20)   // can.txt is renamed to can.txt.old above this
// Fallback: a BLE ELM327 adapter in the OBD port instead of the transceiver (config.txt: obd_elm).
// Its advertised name contains one of these (lower case), or config.txt's obd_name.
#define OBD_ELM              0
#define OBD_ELM_NAME_KEYS    {"vlink", "obd", "icar", "elm327"}
#define OBD_ELM_CMD_TIMEOUT_MS    1500    // one request (K-line can take ~300 ms)
#define OBD_ELM_SEARCH_TIMEOUT_MS 15000   // first 0100: the adapter tries every protocol

// EcoFlow Delta 2 power station over BLE (power screen). It allows one BLE connection:
// close the EcoFlow app (or turn the phone's Bluetooth off) for TrailDash to connect.
#define EF_STALE_MS          5000    // no heartbeat for this long -> values show "--"
#define EF_SWITCH_MS         8000    // an output that hasn't switched this long after a tap: show its real state again
#define EF_NO_DATA_MS        15000   // connected but no readable frame this long -> reconnect

// Speed comparison screen: car (OBD) vs GPS
#define CMP_MIN_KMH          20.f    // average only above this (GPS speed is noisy when slow)
#define SPEED_CORRECTION_PCT 0.f     // car (OBD) speed correction, % (config.txt: speed_correction)

// Engine screen
#define ENGINE_REDLINE_RPM   5000    // red zone of the rev gauge (config.txt: redline)
#define ENGINE_GAUGE_RPM     6000    // full scale
#define COOLANT_COLD_C       60      // blue below (engine still cold)
#define COOLANT_HOT_C        105     // amber from here
#define COOLANT_DANGER_C     110     // red from here
// Fuel use from the mass airflow sensor: fuel = air / AFR. Exact at cruise (closed loop);
// reads low under full throttle, when the engine runs rich. The LPG controller only swaps the
// petrol injectors for gas ones, so the measured air still tells the fuel burnt.
#define FUEL_DEFAULT         FUEL_LPG   // config.txt: fuel = lpg | petrol
#define FUEL_AFR             14.7f   // stoichiometric air/fuel ratio of petrol
#define FUEL_G_PER_L         745.f   // density of petrol
#define FUEL_LPG_AFR         15.5f   // LPG (propane 15.7, butane 15.4)
#define FUEL_LPG_G_PER_L     530.f   // liquid LPG as pumped (propane ~505, butane ~575 g/L at 15 °C)
#define FUEL_SMOOTH_S        2.0f    // smoothing of the instant consumption

// Remote IMU (remote/: XIAO ESP32-C6 + MPU-6050) — the only tilt sensor
#define REMOTE_FORWARD       "+x"    // remote sensor axis pointing (roughly) forward: +x -x +y -y +z -z
#define REMOTE_STALE_MS      500     // no samples this long -> "NO SENSOR"
#define REMOTE_GAP_MS        100     // a packet this late (they come every 40 ms) is counted (serial 'i')
#define IMU_LOG              0       // record the tilt filter's input to /incl/imu.bin (config.txt: imu_log)

// Air bag pressure (air/: XIAO ESP32-C6 + two 0-100 psi sensors)
#define AIR_LOW_PSI          5       // AIR screen: red below / above these limits (config.txt: air_low, air_high)
#define AIR_HIGH_PSI         35
#define AIR_NEAR_PSI         3       // amber this close to a limit
// 1 = the sensor output is a fraction of its supply, so readings are scaled to a 5 V supply.
// UNDECIDED: open to the air, the first sensor gave 0.321 V at 5 V and 0.385 V at 6 V (follows the
// supply), the second 0.418 V and 0.428 V (nearly fixed). See docs/air-pressure-plan.md.
#define AIR_RATIOMETRIC      true    // config.txt: air_ratiometric
#define AIR_STALE_MS         3000    // no packet this long -> "NO SENSOR"

// Tilt filter. Accelerating/braking is taken out of the pitch using the car's speed (OBD, else GPS).
#define TILT_GYRO_CARRY      1       // 1 = gyro turns the reading instantly, accel keeps it true (recommended)
                                     // 0 = accel only; gyro just tells the filter when to follow faster
#if TILT_GYRO_CARRY
#define TILT_SMOOTH_S        2.5f    // accel smoothing (higher = calmer numbers on rough roads)
#define TILT_FAST_S          0.3f    // smoothing while catching up a large error
#else
#define TILT_SMOOTH_S        1.2f    // smoothing while steady (higher = calmer, but slower on slow tilts)
#define TILT_FAST_S          0.05f   // smoothing while the car is tilting (lower = snappier)
#endif
#define TILT_GYRO_MIN_DPS    2.0f    // [mode 0] tilt rate below this = not tilting (road shake)
#define TILT_GYRO_FULL_DPS   6.0f    // [mode 0] tilt rate at which the filter is fully fast
#define TILT_GYRO_HOLD_S     0.4f    // [mode 0] stay fast this long after the rotation stops
#define TILT_GYRO_AVG_S      30.0f   // gyro bias tracking time constant
#define TILT_GYRO_BIAS_GATE_DPS 3.0f // bias is only tracked while rotating slower than this
// a large, persistent accelerometer deviation speeds the filter up (gross errors can't stick)
#define TILT_DETECT_S        0.4f    // change detector time constant
#define TILT_ADAPT_MIN_DEG   5.0f    // deviation where it starts to speed up
#define TILT_ADAPT_DEG       10.0f   // deviation where it is fully fast
#define TILT_BUMP_G          0.15f   // |a| jumping more than this from its average = bump, sample ignored
#define TILT_BUMP_HOLD_S     0.5f    // ...but never ignore for longer than this
#define TILT_ACC_SPAN_MS     500     // forward accel = speed change over at least this long
#define TILT_ACC_SMOOTH_S    0.15f   // smoothing of that acceleration
#define TILT_ACC_DELAY_MS    500     // how late that acceleration is (OBD reply + span); accel is delayed to match
#define TILT_ACC_GAP_MS      1500    // no speed reading this long -> no correction
// Set Level is refused unless the car stood still for its ~1 s window. First values, from the
// MPU-6050's noise with room for an idling engine; not yet tuned against recordings
// (`imu_log = 1` records them, tools/replay plays them back).
#define TILT_LEVEL_G_TOL     0.10f   // average |a| this far from 1 g: not just gravity
#define TILT_LEVEL_RMS_G     0.03f   // spread of the accelerometer samples
#define TILT_LEVEL_GYRO_DPS  2.0f    // spread of the gyro samples
#define TILT_LEVEL_DRIFT_DEG 0.5f    // gravity direction, first half of the window against the second
#define TILT_LEVEL_MAX_MPS   0.5f    // the car's speed, while a speed source is live
#define DISPLAY_HYST_DEG     0.3f    // whole-degree readout changes only this far past the .5 boundary

// ---------------- board pins (do not change) ----------------
#define PIN_I2C_SDA     15
#define PIN_I2C_SCL     7
#define PIN_LCD_SPI_CLK 2
#define PIN_LCD_SPI_MOSI 1
#define PIN_BACKLIGHT   6
#define PIN_TOUCH_INT   16
#define PIN_BAT_ADC     4
// microSD, 1-bit SDMMC. CLK/CMD are the panel's init SPI pins (free after display init); D3 = EXIO4.
#define PIN_SD_CLK      2
#define PIN_SD_CMD      1
#define PIN_SD_D0       42
// CAN transceiver (SN65HVD230) on the UART header. TX on the RX pin on purpose: at reset the boot
// ROM prints its log on GPIO43, which must not reach the car's bus (see docs/obd-wiring.md).
#define PIN_CAN_TX      44   // -> transceiver D (CTX)
#define PIN_CAN_RX      43   // <- transceiver R (CRX), through 1 kOhm

#define LCD_HSYNC 38
#define LCD_VSYNC 39
#define LCD_DE    40
#define LCD_PCLK  41
#define LCD_DATA_PINS {5, 45, 48, 47, 21, 14, 13, 12, 11, 10, 9, 46, 3, 8, 18, 17}
#define LCD_PCLK_HZ (14 * 1000 * 1000)   // ~50 Hz refresh (less PSRAM load)

// TCA9554 I/O expander bits (EXIO1..8 -> bit0..7)
#define EXIO_LCD_RST  0
#define EXIO_TP_RST   1
#define EXIO_LCD_CS   2
#define EXIO_SD_CS    3
#define EXIO_BUZZER   7

#define I2C_ADDR_TCA9554 0x20
#define I2C_ADDR_GT911   0x5D
