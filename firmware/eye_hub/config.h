#pragma once
// EyeBot firmware configuration (safe to commit: no secrets here).
// Wi-Fi credentials are NOT stored in code any more: the phone app sends them
// over Bluetooth and the device keeps them in flash (NVS).

#define FW_VERSION   "0.6.0"

// Where animations live. Must end with a slash.
#define BASE_URL     "https://deepanker69.github.io/eye-anims/"

// Pins (ESP32-C3 Super Mini)
#define PIN_SDA      5
#define PIN_SCL      6
#define PIN_TOUCH    4      // TTP223 I/O pin  (VCC->3V3, GND->GND)

// Touch timing
#define HOLD_MS      800    // press longer than this = "hold" (opens the menu / picks an item)
#define LONG_MS      2000   // press longer than this = "long hold" (quits a game)

// Bluetooth LE service (custom UUIDs; keep in sync with docs/app/index.html)
#define BLE_SVC_UUID "7e5a0001-eb0b-4a6e-9c1e-3d1f5c0e1a01"
#define BLE_RX_UUID  "7e5a0002-eb0b-4a6e-9c1e-3d1f5c0e1a01"   // phone -> device (write)
#define BLE_TX_UUID  "7e5a0003-eb0b-4a6e-9c1e-3d1f5c0e1a01"   // device -> phone (notify)
#define BLE_UP_UUID  "7e5a0004-eb0b-4a6e-9c1e-3d1f5c0e1a01"   // phone -> device: animation upload data (write)
