/*
 * ============================================================================
 * VanlynOkeY - BLE Remote Keyboard Firmware for ESP32-C3 Super Mini
 * ============================================================================
 * Bluetooth Device Name : VanlynOkeY
 * Target MCU            : ESP32-C3 Super Mini (4MB Flash, DIO)
 * Matrix Layout         : 5 Rows (GPIO0..GPIO4) x 5 Columns (GPIO5..GPIO9)
 *
 * Wiring Map (from schematic):
 *   Rows:    R0=GPIO0, R1=GPIO1, R2=GPIO2, R3=GPIO3, R4=GPIO4
 *   Columns: C0=GPIO5, C1=GPIO6, C2=GPIO7, C3=GPIO8, C4=GPIO9
 *
 *   R0 (GPIO0): Set        | 1           | 2         | 3          | Melody
 *   R1 (GPIO1): Vol +      | 4           | 5         | 6          | Temp +
 *   R2 (GPIO2): Vol -      | 7           | 8         | 9          | Temp -
 *   R3 (GPIO3): Next Song  | Stop/Cancel | 0         | Play/Pause | Reserve
 *   R4 (GPIO4): Left       | Up          | Ok/Select | Down       | Right
 *
 * Features:
 *   - Pure BLE HID Keyboard + Consumer Control (Media Keys) via NimBLE
 *   - 6-Key Rollover + Hardware-safe High-Z Row Scanning (no diodes needed)
 *   - GPIO8/GPIO9 strapping-pin safe (Columns are INPUT_PULLUP; LED on GPIO8 untouched)
 *   - Smooth Volume/Media Auto-Repeat when held
 *   - On-Demand Wi-Fi Web Configurator (192.168.4.1) for key remapping,
 *     live button tester, presets (SongHub / Kara-okay), Vol+/Vol- swap,
 *     and Bluetooth bond reset:
 *       * Hold [Set] while powering on (or pressing RST), OR
 *       * Hold [Set] + [Ok/Select] together for 3 seconds
 *     (During normal BLE mode, Wi-Fi stays completely OFF for max stability.)
 * ============================================================================
 */

#include <Arduino.h>
#include <string>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>

// ============================================================================
// Hardware Pin Definitions (ESP32-C3 Super Mini)
// ============================================================================
static constexpr uint8_t NUM_ROWS = 5;
static constexpr uint8_t NUM_COLS = 5;
static constexpr uint8_t NUM_KEYS = NUM_ROWS * NUM_COLS;

static constexpr uint8_t ROW_PINS[NUM_ROWS] = { 0, 1, 2, 3, 4 };
static constexpr uint8_t COL_PINS[NUM_COLS] = { 5, 6, 7, 8, 9 };

static constexpr uint8_t IDX_SET = 0;         // R0, C0 (GPIO0 + GPIO5)
static constexpr uint8_t IDX_VOL_PLUS = 5;    // R1, C0 (GPIO1 + GPIO5)
static constexpr uint8_t IDX_VOL_MINUS = 10;  // R2, C0 (GPIO2 + GPIO5)
static constexpr uint8_t IDX_STOP = 16;       // R3, C1 (GPIO3 + GPIO6)
static constexpr uint8_t IDX_OK = 22;         // R4, C2 (GPIO4 + GPIO7)

static constexpr char DEFAULT_DEVICE_NAME[] = "VanlynOkeY";
static constexpr char CONFIG_AP_SSID[]      = "VanlynOkeY-Config";

// Debounce and repeat timings (milliseconds)
static constexpr uint32_t DEBOUNCE_MS           = 25;
static constexpr uint32_t MEDIA_REPEAT_DELAY_MS = 450;
static constexpr uint32_t MEDIA_REPEAT_RATE_MS  = 140;
static constexpr uint32_t CONFIG_COMBO_HOLD_MS  = 3000;

// ============================================================================
// Packed Action Encoding: [type:8][mod:8][code:16]
//   type 0 = None
//   type 1 = Standard HID Keyboard Usage (Page 0x07), optional modifier mask
//   type 2 = Consumer Control Usage (Page 0x0C, 16-bit)
// ============================================================================
static constexpr uint8_t ACT_NONE  = 0;
static constexpr uint8_t ACT_KEY   = 1;
static constexpr uint8_t ACT_MEDIA = 2;

static constexpr uint32_t makeKeyAction(uint8_t usage, uint8_t mod = 0) {
  return (static_cast<uint32_t>(ACT_KEY) << 24) |
         (static_cast<uint32_t>(mod) << 16) |
         static_cast<uint32_t>(usage);
}

static constexpr uint32_t makeMediaAction(uint16_t usage) {
  return (static_cast<uint32_t>(ACT_MEDIA) << 24) |
         static_cast<uint32_t>(usage);
}

static inline uint8_t  actType(uint32_t a) { return static_cast<uint8_t>((a >> 24) & 0xFF); }
static inline uint8_t  actMod(uint32_t a)  { return static_cast<uint8_t>((a >> 16) & 0xFF); }
static inline uint16_t actCode(uint32_t a) { return static_cast<uint16_t>(a & 0xFFFF); }

// Human-readable button labels matching the wiring schematic
static const char* const KEY_LABELS[NUM_KEYS] = {
  "Set",        "1",           "2",         "3",          "Melody",
  "Vol +",      "4",           "5",         "6",          "Temp +",
  "Vol -",      "7",           "8",         "9",          "Temp -",
  "Next Song",  "Stop/Cancel", "0",         "Play/Pause", "Reserve",
  "Left",       "Up",          "Ok/Select", "Down",       "Right"
};

// Default Keymap (SongHub / Android TV / PC Videoke Ready)
static const uint32_t DEFAULT_KEYMAP[NUM_KEYS] = {
  // Row 0 (GPIO0): Set, 1, 2, 3, Melody
  makeKeyAction(0x42),      // F9 (Settings)
  makeKeyAction(0x1E),      // 1
  makeKeyAction(0x1F),      // 2
  makeKeyAction(0x20),      // 3
  makeKeyAction(0x3B),      // F2 (Melody)

  // Row 1 (GPIO1): Vol +, 4, 5, 6, Temp +
  makeMediaAction(0x00E9),  // Media Volume Up
  makeKeyAction(0x21),      // 4
  makeKeyAction(0x22),      // 5
  makeKeyAction(0x23),      // 6
  makeKeyAction(0x3D),      // F4 (Tempo +)

  // Row 2 (GPIO2): Vol -, 7, 8, 9, Temp -
  makeMediaAction(0x00EA),  // Media Volume Down
  makeKeyAction(0x24),      // 7
  makeKeyAction(0x25),      // 8
  makeKeyAction(0x26),      // 9
  makeKeyAction(0x3E),      // F5 (Tempo -)

  // Row 3 (GPIO3): Next Song, Stop/Cancel, 0, Play/Pause, Reserve
  makeMediaAction(0x00B5),  // Media Next Track
  makeMediaAction(0x00B7),  // Media Stop
  makeKeyAction(0x27),      // 0
  makeMediaAction(0x00CD),  // Media Play/Pause
  makeKeyAction(0x58),      // Numpad Enter (Reserve / Confirm)

  // Row 4 (GPIO4): Left, Up, Ok/Select, Down, Right
  makeKeyAction(0x50),      // Left Arrow
  makeKeyAction(0x52),      // Up Arrow
  makeKeyAction(0x28),      // Enter (Ok/Select)
  makeKeyAction(0x51),      // Down Arrow
  makeKeyAction(0x4F)       // Right Arrow
};

// Kara-okay / Generic Videoke Preset
static const uint32_t KARAOKAY_KEYMAP[NUM_KEYS] = {
  makeKeyAction(0x42),      // F9 (Settings)
  makeKeyAction(0x1E),      // 1
  makeKeyAction(0x1F),      // 2
  makeKeyAction(0x20),      // 3
  makeKeyAction(0x3B),      // F2 (Melody)

  makeMediaAction(0x00E9),  // Media Volume Up
  makeKeyAction(0x21),      // 4
  makeKeyAction(0x22),      // 5
  makeKeyAction(0x23),      // 6
  makeKeyAction(0x30),      // ] (Tempo +)

  makeMediaAction(0x00EA),  // Media Volume Down
  makeKeyAction(0x24),      // 7
  makeKeyAction(0x25),      // 8
  makeKeyAction(0x26),      // 9
  makeKeyAction(0x2F),      // [ (Tempo -)

  makeMediaAction(0x00B5),  // Media Next Track
  makeKeyAction(0x29),      // ESC (Stop/Cancel)
  makeKeyAction(0x27),      // 0
  makeMediaAction(0x00CD),  // Media Play/Pause
  makeKeyAction(0x28),      // Enter (Reserve)

  makeKeyAction(0x50),      // Left Arrow
  makeKeyAction(0x52),      // Up Arrow
  makeKeyAction(0x28),      // Enter (Ok/Select)
  makeKeyAction(0x51),      // Down Arrow
  makeKeyAction(0x4F)       // Right Arrow
};

// Catalog of selectable actions for the Web Configurator
struct ActionOption {
  uint32_t action;
  const char* name;
};

static const ActionOption ACTION_CATALOG[] = {
  { 0,                        "Disabled (None)" },
  // Media / Consumer Control
  { makeMediaAction(0x00E9),  "Media: Volume Up" },
  { makeMediaAction(0x00EA),  "Media: Volume Down" },
  { makeMediaAction(0x00E2),  "Media: Mute" },
  { makeMediaAction(0x00CD),  "Media: Play / Pause" },
  { makeMediaAction(0x00B5),  "Media: Next Track" },
  { makeMediaAction(0x00B6),  "Media: Previous Track" },
  { makeMediaAction(0x00B7),  "Media: Stop" },
  { makeMediaAction(0x0223),  "Media: Home (Android TV)" },
  { makeMediaAction(0x0224),  "Media: Back (Android TV)" },
  { makeMediaAction(0x0221),  "Media: Search" },
  // Navigation & Control
  { makeKeyAction(0x28),      "Key: Enter (Ok/Select)" },
  { makeKeyAction(0x58),      "Key: Numpad Enter (Reserve)" },
  { makeKeyAction(0x29),      "Key: Escape (Cancel/Back)" },
  { makeKeyAction(0x2A),      "Key: Backspace (Clear)" },
  { makeKeyAction(0x2C),      "Key: Space" },
  { makeKeyAction(0x2B),      "Key: Tab" },
  { makeKeyAction(0x52),      "Key: Up Arrow" },
  { makeKeyAction(0x51),      "Key: Down Arrow" },
  { makeKeyAction(0x50),      "Key: Left Arrow" },
  { makeKeyAction(0x4F),      "Key: Right Arrow" },
  { makeKeyAction(0x4B),      "Key: Page Up" },
  { makeKeyAction(0x4E),      "Key: Page Down" },
  { makeKeyAction(0x4A),      "Key: Home" },
  { makeKeyAction(0x4D),      "Key: End" },
  { makeKeyAction(0x4C),      "Key: Delete" },
  // Digits
  { makeKeyAction(0x27),      "Number: 0" },
  { makeKeyAction(0x1E),      "Number: 1" },
  { makeKeyAction(0x1F),      "Number: 2" },
  { makeKeyAction(0x20),      "Number: 3" },
  { makeKeyAction(0x21),      "Number: 4" },
  { makeKeyAction(0x22),      "Number: 5" },
  { makeKeyAction(0x23),      "Number: 6" },
  { makeKeyAction(0x24),      "Number: 7" },
  { makeKeyAction(0x25),      "Number: 8" },
  { makeKeyAction(0x26),      "Number: 9" },
  // Function keys
  { makeKeyAction(0x3A),      "Key: F1 (Song Search)" },
  { makeKeyAction(0x3B),      "Key: F2 (Melody)" },
  { makeKeyAction(0x3C),      "Key: F3 (Chorus/MPX)" },
  { makeKeyAction(0x3D),      "Key: F4 (Tempo +)" },
  { makeKeyAction(0x3E),      "Key: F5 (Tempo -)" },
  { makeKeyAction(0x3F),      "Key: F6" },
  { makeKeyAction(0x40),      "Key: F7" },
  { makeKeyAction(0x41),      "Key: F8 (Play Selected)" },
  { makeKeyAction(0x42),      "Key: F9 (Settings)" },
  { makeKeyAction(0x43),      "Key: F10" },
  { makeKeyAction(0x44),      "Key: F11 (Fullscreen)" },
  { makeKeyAction(0x45),      "Key: F12 (Song List)" },
  // Symbols & Common Shortcuts
  { makeKeyAction(0x2E, 0x02),"Symbol: + (Plus)" },
  { makeKeyAction(0x2D),      "Symbol: - (Minus)" },
  { makeKeyAction(0x57),      "Numpad: +" },
  { makeKeyAction(0x56),      "Numpad: -" },
  { makeKeyAction(0x2F),      "Symbol: [" },
  { makeKeyAction(0x30),      "Symbol: ]" },
  { makeKeyAction(0x10),      "Letter: M" },
  { makeKeyAction(0x15),      "Letter: R" },
  { makeKeyAction(0x16),      "Letter: S" },
  { makeKeyAction(0x11),      "Letter: N" },
  { makeKeyAction(0x13),      "Letter: P" },
  { makeKeyAction(0x05),      "Letter: B" },
  { makeKeyAction(0x06),      "Letter: C" },
  { makeKeyAction(0x0E),      "Letter: K" },
  { makeKeyAction(0x17),      "Letter: T" },
  { makeKeyAction(0x19),      "Letter: V" }
};
static constexpr size_t ACTION_CATALOG_COUNT = sizeof(ACTION_CATALOG) / sizeof(ACTION_CATALOG[0]);

// ============================================================================
// Standard USB/BLE HID Report Descriptor
//   Report ID 1: Standard Boot-Compatible 6KRO Keyboard (8 bytes IN, 1 byte OUT)
//   Report ID 2: Consumer Control Media Keys (2 bytes IN, 16-bit Usage ID)
// ============================================================================
static const uint8_t HID_REPORT_MAP[] = {
  // --- Report ID 1: Keyboard ---
  0x05, 0x01,        // Usage Page (Generic Desktop)
  0x09, 0x06,        // Usage (Keyboard)
  0xA1, 0x01,        // Collection (Application)
  0x85, 0x01,        //   Report ID (1)
  0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
  0x19, 0xE0,        //   Usage Minimum (Left Control)
  0x29, 0xE7,        //   Usage Maximum (Right GUI)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x01,        //   Logical Maximum (1)
  0x75, 0x01,        //   Report Size (1)
  0x95, 0x08,        //   Report Count (8)
  0x81, 0x02,        //   Input (Data, Variable, Absolute) ; Modifier byte
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x08,        //   Report Size (8)
  0x81, 0x01,        //   Input (Constant) ; Reserved byte
  0x95, 0x05,        //   Report Count (5)
  0x75, 0x01,        //   Report Size (1)
  0x05, 0x08,        //   Usage Page (LEDs)
  0x19, 0x01,        //   Usage Minimum (Num Lock)
  0x29, 0x05,        //   Usage Maximum (Kana)
  0x91, 0x02,        //   Output (Data, Variable, Absolute) ; LED report
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x03,        //   Report Size (3)
  0x91, 0x01,        //   Output (Constant) ; LED padding
  0x95, 0x06,        //   Report Count (6)
  0x75, 0x08,        //   Report Size (8)
  0x15, 0x00,        //   Logical Minimum (0)
  0x26, 0xFF, 0x00,  //   Logical Maximum (255)
  0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
  0x19, 0x00,        //   Usage Minimum (0)
  0x2A, 0xFF, 0x00,  //   Usage Maximum (255)
  0x81, 0x00,        //   Input (Data, Array, Absolute) ; 6-key rollover
  0xC0,              // End Collection

  // --- Report ID 2: Consumer Control (Media Keys) ---
  0x05, 0x0C,        // Usage Page (Consumer)
  0x09, 0x01,        // Usage (Consumer Control)
  0xA1, 0x01,        // Collection (Application)
  0x85, 0x02,        //   Report ID (2)
  0x19, 0x00,        //   Usage Minimum (Unassigned)
  0x2A, 0xFF, 0x03,  //   Usage Maximum (0x03FF)
  0x15, 0x00,        //   Logical Minimum (0)
  0x26, 0xFF, 0x03,  //   Logical Maximum (0x03FF)
  0x75, 0x10,        //   Report Size (16)
  0x95, 0x01,        //   Report Count (1)
  0x81, 0x00,        //   Input (Data, Array, Absolute)
  0xC0               // End Collection
};

// ============================================================================
// Runtime State
// ============================================================================
Preferences prefs;
String bleDeviceName = DEFAULT_DEVICE_NAME;
uint32_t keymap[NUM_KEYS];

bool configMode = false;
WebServer* webServer = nullptr;

// BLE HID objects
NimBLEServer*         pServer        = nullptr;
NimBLEHIDDevice*      pHid           = nullptr;
NimBLECharacteristic* pInputKeyboard = nullptr;
NimBLECharacteristic* pOutputKeyboard= nullptr;
NimBLECharacteristic* pInputMedia    = nullptr;
volatile bool         bleConnected   = false;

// Matrix debounce & press tracking
bool     rawState[NUM_KEYS]       = { false };
bool     stableState[NUM_KEYS]    = { false };
uint32_t lastEdgeMs[NUM_KEYS]     = { 0 };
uint32_t pressStartMs[NUM_KEYS]   = { 0 };
uint32_t lastRepeatMs[NUM_KEYS]   = { 0 };
int8_t   lastPressedIdx           = -1;
uint32_t configComboStartMs       = 0;

// ============================================================================
// Matrix Pin Init & Safe High-Z Scanning
// ============================================================================
void initMatrixPins() {
  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    pinMode(ROW_PINS[r], INPUT);
  }
  for (uint8_t c = 0; c < NUM_COLS; c++) {
    pinMode(COL_PINS[c], INPUT_PULLUP);
  }
}

void scanRawMatrix(bool out[NUM_KEYS]) {
  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    pinMode(ROW_PINS[r], OUTPUT);
    digitalWrite(ROW_PINS[r], LOW);
    delayMicroseconds(25);

    for (uint8_t c = 0; c < NUM_COLS; c++) {
      out[r * NUM_COLS + c] = (digitalRead(COL_PINS[c]) == LOW);
    }

    pinMode(ROW_PINS[r], INPUT); // Return row to High-Z before next row
  }
}

// ============================================================================
// NVS Persistent Configuration
// ============================================================================
void loadConfig() {
  prefs.begin("vanlynokey", true);
  bleDeviceName = prefs.getString("devname", DEFAULT_DEVICE_NAME);
  if (bleDeviceName.length() == 0 || bleDeviceName.length() > 24) {
    bleDeviceName = DEFAULT_DEVICE_NAME;
  }

  size_t len = prefs.getBytesLength("keymap");
  if (len == sizeof(keymap)) {
    prefs.getBytes("keymap", keymap, sizeof(keymap));
  } else {
    memcpy(keymap, DEFAULT_KEYMAP, sizeof(keymap));
  }
  prefs.end();
}

void saveConfig() {
  prefs.begin("vanlynokey", false);
  prefs.putString("devname", bleDeviceName);
  prefs.putBytes("keymap", keymap, sizeof(keymap));
  prefs.end();
}

bool consumeBootConfigFlag() {
  prefs.begin("vanlynokey", false);
  bool flag = prefs.getBool("cfgmode", false);
  if (flag) {
    prefs.putBool("cfgmode", false);
  }
  prefs.end();
  return flag;
}

void requestRebootToConfigMode() {
  prefs.begin("vanlynokey", false);
  prefs.putBool("cfgmode", true);
  prefs.end();
  delay(100);
  ESP.restart();
}

bool consumeClearBondsFlag() {
  prefs.begin("vanlynokey", false);
  bool flag = prefs.getBool("clrbonds", false);
  if (flag) {
    prefs.putBool("clrbonds", false);
  }
  prefs.end();
  return flag;
}

void setClearBondsFlag() {
  prefs.begin("vanlynokey", false);
  prefs.putBool("clrbonds", true);
  prefs.end();
}

// ============================================================================
// BLE HID Callbacks & Report Senders
// ============================================================================
class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* server, NimBLEConnInfo& connInfo) override {
    bleConnected = true;
    Serial.printf("[BLE] Connected: %s\n", connInfo.getAddress().toString().c_str());
    // Request fast, responsive HID connection interval (7.5ms - 15ms)
    server->updateConnParams(connInfo.getConnHandle(), 6, 12, 0, 400);
  }

  void onDisconnect(NimBLEServer* server, NimBLEConnInfo& connInfo, int reason) override {
    bleConnected = false;
    Serial.printf("[BLE] Disconnected (reason=%d), restarting advertising...\n", reason);
    NimBLEDevice::startAdvertising();
  }

  void onAuthenticationComplete(NimBLEConnInfo& connInfo) {
    if (connInfo.isEncrypted()) {
      Serial.println("[BLE] Pairing / encryption complete!");
    } else {
      Serial.println("[BLE] Encryption failed.");
    }
  }
};

void sendKeyboardReport() {
  if (!bleConnected || !pInputKeyboard) return;

  uint8_t report[8] = { 0 };
  uint8_t slot = 2;

  for (uint8_t i = 0; i < NUM_KEYS; i++) {
    if (stableState[i] && actType(keymap[i]) == ACT_KEY) {
      report[0] |= actMod(keymap[i]);
      uint8_t code = static_cast<uint8_t>(actCode(keymap[i]));
      if (code != 0 && slot < 8) {
        report[slot++] = code;
      }
    }
  }

  pInputKeyboard->setValue(report, sizeof(report));
  pInputKeyboard->notify();
}

void sendMediaTap(uint16_t usage) {
  if (!bleConnected || !pInputMedia || usage == 0) return;

  uint8_t pressReport[2]   = { static_cast<uint8_t>(usage & 0xFF), static_cast<uint8_t>((usage >> 8) & 0xFF) };
  uint8_t releaseReport[2] = { 0x00, 0x00 };

  pInputMedia->setValue(pressReport, sizeof(pressReport));
  pInputMedia->notify();
  delay(30);
  pInputMedia->setValue(releaseReport, sizeof(releaseReport));
  pInputMedia->notify();
}

void startBleKeyboard(bool clearBonds) {
  WiFi.mode(WIFI_OFF);

  NimBLEDevice::init(bleDeviceName.c_str());
  NimBLEDevice::setPower(9); // +9 dBm max TX power for strong living-room range
  NimBLEDevice::setSecurityAuth(true, false, true); // Bonding=ON, MITM=OFF, SecureConnections=ON
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  if (clearBonds) {
    NimBLEDevice::deleteAllBonds();
    Serial.println("[BLE] Cleared all saved Bluetooth pairings.");
  }

  pServer = NimBLEDevice::createServer();
  pServer->setCallbacks(new ServerCallbacks());
  pServer->advertiseOnDisconnect(true);

  pHid = new NimBLEHIDDevice(pServer);
  pInputKeyboard  = pHid->getInputReport(1);
  pOutputKeyboard = pHid->getOutputReport(1);
  pInputMedia     = pHid->getInputReport(2);

  pHid->setManufacturer("VanlynOkeY");
  pHid->setPnp(0x02, 0x02E5, 0xA111, 0x0100);
  pHid->setHidInfo(0x00, 0x02);
  pHid->setReportMap(const_cast<uint8_t*>(HID_REPORT_MAP), sizeof(HID_REPORT_MAP));
  pHid->setBatteryLevel(100);

  pServer->start();

  NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
  pAdv->setAppearance(0x03C1);   // HID Keyboard
  pAdv->addServiceUUID(pHid->getHidService()->getUUID());
  pAdv->setName(bleDeviceName.c_str());
  pAdv->enableScanResponse(true);
  pAdv->start();

  Serial.printf("[BLE] Advertising HID keyboard as \"%s\"...\n", bleDeviceName.c_str());
}

// ============================================================================
// Web Configurator Mode (Wi-Fi AP: VanlynOkeY-Config @ 192.168.4.1)
// ============================================================================
String htmlEscape(const String& s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&')      out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else               out += c;
  }
  return out;
}

void handleRoot() {
  String html;
  html.reserve(10500);
  html += F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>VanlynOkeY Config</title><style>"
            "body{font-family:system-ui,sans-serif;background:#0f172a;color:#f1f5f9;margin:0;padding:16px;}"
            ".wrap{max-width:760px;margin:0 auto;}"
            "h1{margin:0 0 4px;font-size:22px;color:#38bdf8;}"
            ".sub{color:#94a3b8;font-size:13px;margin-bottom:14px;}"
            ".card{background:#1e293b;border-radius:12px;padding:14px;margin-bottom:14px;border:1px solid #334155;}"
            "label{font-size:13px;color:#cbd5e1;display:block;margin-bottom:6px;}"
            "input[type=text],select{width:100%;padding:8px;border-radius:8px;border:1px solid #475569;background:#0f172a;color:#f8fafc;font-size:13px;box-sizing:border-box;}"
            ".grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(138px,1fr));gap:8px;}"
            ".kbox{background:#0f172a;border:1px solid #334155;border-radius:8px;padding:8px;}"
            ".kbox.active{border-color:#22c55e;box-shadow:0 0 0 2px #22c55e55;}"
            ".ktitle{font-weight:700;font-size:13px;color:#38bdf8;margin-bottom:2px;}"
            ".kpin{font-size:11px;color:#64748b;margin-bottom:6px;}"
            ".btns{display:flex;flex-wrap:wrap;gap:8px;margin-top:10px;}"
            "button{cursor:pointer;border:0;border-radius:8px;padding:10px 14px;font-weight:600;font-size:13px;color:#fff;}"
            ".b-save{background:#22c55e;}.b-blue{background:#0284c7;}.b-amber{background:#d97706;}.b-red{background:#dc2626;}"
            "#live{font-size:14px;font-weight:600;color:#4ade80;}"
            "</style></head><body><div class='wrap'>"
            "<h1>VanlynOkeY Remote Config</h1>"
            "<div class='sub'>ESP32-C3 Super Mini 5x5 BLE Karaoke Keyboard &bull; 192.168.4.1</div>"
            "<div class='card'><div>Live Button Tester: <span id='live'>Press any button on the remote...</span></div></div>"
            "<form method='POST' action='/save'>"
            "<div class='card'><label>Bluetooth Device Name</label>"
            "<input type='text' name='devname' maxlength='24' value='");
  html += htmlEscape(bleDeviceName);
  html += F("'></div><div class='card'><label>Quick Actions</label><div class='btns'>"
            "<button class='b-blue' type='button' onclick=\"location='/preset?p=songhub'\">SongHub Default</button>"
            "<button class='b-blue' type='button' onclick=\"location='/preset?p=karaokay'\">Kara-okay Preset</button>"
            "<button class='b-amber' type='button' onclick=\"location='/swapvol'\">Swap Vol+ / Vol-</button>"
            "<button class='b-red' type='button' onclick=\"if(confirm('Clear all Bluetooth pairings?'))location='/clearbonds'\">Forget BT Pairings</button>"
            "</div></div>"
            "<div class='card'><label>5x5 Key Matrix Mapping (Rows GPIO0-4, Cols GPIO5-9)</label><div class='grid'>");

  for (uint8_t i = 0; i < NUM_KEYS; i++) {
    uint8_t r = i / NUM_COLS;
    uint8_t c = i % NUM_COLS;
    html += "<div class='kbox' id='k" + String(i) + "'><div class='ktitle'>" + String(KEY_LABELS[i]) + "</div>";
    html += "<div class='kpin'>GPIO" + String(ROW_PINS[r]) + " + GPIO" + String(COL_PINS[c]) + "</div>";
    html += "<select name='k" + String(i) + "'>";
    for (size_t j = 0; j < ACTION_CATALOG_COUNT; j++) {
      html += "<option value='" + String(ACTION_CATALOG[j].action) + "'";
      if (keymap[i] == ACTION_CATALOG[j].action) html += " selected";
      html += ">" + String(ACTION_CATALOG[j].name) + "</option>";
    }
    html += "</select></div>";
  }

  html += F("</div><div class='btns'>"
            "<button class='b-save' type='submit'>Save &amp; Reboot to Bluetooth Mode</button>"
            "<button class='b-amber' type='button' onclick=\"location='/reboot'\">Exit Without Saving</button>"
            "</div></div></form>"
            "<script>setInterval(async()=>{try{let r=await fetch('/live');let j=await r.json();"
            "document.querySelectorAll('.kbox').forEach(e=>e.classList.remove('active'));"
            "if(j.idx>=0){document.getElementById('live').textContent=j.label+' (GPIO'+j.r+' + GPIO'+j.c+')';"
            "let el=document.getElementById('k'+j.idx);if(el)el.classList.add('active');}}catch(e){}},250);</script>"
            "</div></body></html>");

  webServer->send(200, "text/html", html);
}

void handleLive() {
  if (lastPressedIdx >= 0 && lastPressedIdx < NUM_KEYS) {
    uint8_t r = lastPressedIdx / NUM_COLS;
    uint8_t c = lastPressedIdx % NUM_COLS;
    String json = "{\"idx\":" + String(lastPressedIdx) +
                  ",\"label\":\"" + String(KEY_LABELS[lastPressedIdx]) +
                  "\",\"r\":" + String(ROW_PINS[r]) +
                  ",\"c\":" + String(COL_PINS[c]) + "}";
    webServer->send(200, "application/json", json);
  } else {
    webServer->send(200, "application/json", "{\"idx\":-1}");
  }
}

void handleSave() {
  if (webServer->hasArg("devname")) {
    String n = webServer->arg("devname");
    n.trim();
    if (n.length() > 0 && n.length() <= 24) {
      bleDeviceName = n;
    }
  }
  for (uint8_t i = 0; i < NUM_KEYS; i++) {
    String argName = "k" + String(i);
    if (webServer->hasArg(argName)) {
      keymap[i] = strtoul(webServer->arg(argName).c_str(), nullptr, 10);
    }
  }
  saveConfig();
  webServer->send(200, "text/html",
                  "<html><body style='font-family:sans-serif;background:#0f172a;color:#4ade80;padding:24px;'>"
                  "<h2>Saved! Rebooting into Bluetooth Keyboard mode...</h2>"
                  "<p style='color:#cbd5e1;'>Connect to <b>" + htmlEscape(bleDeviceName) +
                  "</b> in your TV/Phone/PC Bluetooth settings.</p></body></html>");
  delay(600);
  ESP.restart();
}

void handlePreset() {
  String p = webServer->arg("p");
  if (p == "karaokay") {
    memcpy(keymap, KARAOKAY_KEYMAP, sizeof(keymap));
  } else {
    memcpy(keymap, DEFAULT_KEYMAP, sizeof(keymap));
  }
  saveConfig();
  webServer->sendHeader("Location", "/");
  webServer->send(302, "text/plain", "");
}

void handleSwapVol() {
  uint32_t tmp = keymap[IDX_VOL_MINUS];
  keymap[IDX_VOL_MINUS] = keymap[IDX_VOL_PLUS];
  keymap[IDX_VOL_PLUS] = tmp;
  saveConfig();
  webServer->sendHeader("Location", "/");
  webServer->send(302, "text/plain", "");
}

void handleClearBonds() {
  setClearBondsFlag();
  webServer->send(200, "text/html",
                  "<html><body style='font-family:sans-serif;background:#0f172a;color:#fbbf24;padding:24px;'>"
                  "<h2>Bluetooth Pairings Cleared! Rebooting...</h2></body></html>");
  delay(600);
  ESP.restart();
}

void handleReboot() {
  webServer->send(200, "text/html",
                  "<html><body style='font-family:sans-serif;background:#0f172a;color:#38bdf8;padding:24px;'>"
                  "<h2>Rebooting to Bluetooth Keyboard Mode...</h2></body></html>");
  delay(500);
  ESP.restart();
}

void startWebConfigMode() {
  configMode = true;
  WiFi.mode(WIFI_AP);
  WiFi.softAP(CONFIG_AP_SSID); // Open AP, default IP 192.168.4.1
  delay(100);

  webServer = new WebServer(80);
  webServer->on("/",           HTTP_GET,  handleRoot);
  webServer->on("/live",       HTTP_GET,  handleLive);
  webServer->on("/save",       HTTP_POST, handleSave);
  webServer->on("/preset",     HTTP_GET,  handlePreset);
  webServer->on("/swapvol",    HTTP_GET,  handleSwapVol);
  webServer->on("/clearbonds", HTTP_GET,  handleClearBonds);
  webServer->on("/reboot",     HTTP_GET,  handleReboot);
  webServer->begin();

  Serial.println("[CFG] Wi-Fi Config Mode active!");
  Serial.printf("[CFG] Connect to Wi-Fi \"%s\" and open http://%s\n",
                CONFIG_AP_SSID, WiFi.softAPIP().toString().c_str());
}

// ============================================================================
// Setup & Main Loop
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(150);
  Serial.println("\n=== VanlynOkeY ESP32-C3 Super Mini ===");

  initMatrixPins();
  loadConfig();

  // Check if user held [Set] at boot, or rebooted into Config Mode
  bool bootScan[NUM_KEYS] = { false };
  scanRawMatrix(bootScan);

  bool clearBonds = consumeClearBondsFlag();
  if (bootScan[IDX_SET] && bootScan[IDX_STOP]) {
    Serial.println("[BOOT] Set + Stop held -> Clearing Bluetooth bonds!");
    clearBonds = true;
  }

  bool enterConfig = consumeBootConfigFlag();
  if (!enterConfig && bootScan[IDX_SET] && !bootScan[IDX_STOP]) {
    // Confirm [Set] is held for 1.5s at power-on to avoid accidental trigger
    uint32_t t0 = millis();
    bool stillHeld = true;
    while (millis() - t0 < 1500) {
      scanRawMatrix(bootScan);
      if (!bootScan[IDX_SET]) {
        stillHeld = false;
        break;
      }
      delay(20);
    }
    if (stillHeld) {
      enterConfig = true;
    }
  }

  if (enterConfig) {
    startWebConfigMode();
  } else {
    startBleKeyboard(clearBonds);
  }
}

void loop() {
  if (configMode && webServer) {
    webServer->handleClient();
  }

  bool currentRaw[NUM_KEYS];
  scanRawMatrix(currentRaw);

  uint32_t now = millis();
  bool keyboardChanged = false;

  for (uint8_t i = 0; i < NUM_KEYS; i++) {
    if (currentRaw[i] != rawState[i]) {
      rawState[i] = currentRaw[i];
      lastEdgeMs[i] = now;
    }

    if ((now - lastEdgeMs[i]) >= DEBOUNCE_MS && stableState[i] != rawState[i]) {
      stableState[i] = rawState[i];

      if (stableState[i]) {
        // Button pressed
        pressStartMs[i] = now;
        lastRepeatMs[i] = now;
        lastPressedIdx  = static_cast<int8_t>(i);
        Serial.printf("[KEY] Press: %s (R%u C%u)\n",
                      KEY_LABELS[i], i / NUM_COLS, i % NUM_COLS);

        if (!configMode) {
          uint8_t type = actType(keymap[i]);
          if (type == ACT_KEY) {
            keyboardChanged = true;
          } else if (type == ACT_MEDIA) {
            sendMediaTap(actCode(keymap[i]));
          }
        }
      } else {
        // Button released
        if (!configMode && actType(keymap[i]) == ACT_KEY) {
          keyboardChanged = true;
        }
      }
    }

    // Smooth auto-repeat for held Volume Up / Volume Down media keys
    if (!configMode && stableState[i] && actType(keymap[i]) == ACT_MEDIA) {
      uint16_t code = actCode(keymap[i]);
      if (code == 0x00E9 || code == 0x00EA) {
        if ((now - pressStartMs[i]) >= MEDIA_REPEAT_DELAY_MS &&
            (now - lastRepeatMs[i]) >= MEDIA_REPEAT_RATE_MS) {
          lastRepeatMs[i] = now;
          sendMediaTap(code);
        }
      }
    }
  }

  if (keyboardChanged) {
    sendKeyboardReport();
  }

  // Runtime shortcut: hold [Set] + [Ok/Select] for 3 seconds to enter Config Mode
  if (!configMode) {
    if (stableState[IDX_SET] && stableState[IDX_OK]) {
      if (configComboStartMs == 0) {
        configComboStartMs = now;
      } else if ((now - configComboStartMs) >= CONFIG_COMBO_HOLD_MS) {
        Serial.println("[SYS] Set + Ok/Select held 3s -> Rebooting to Wi-Fi Config Mode...");
        requestRebootToConfigMode();
      }
    } else {
      configComboStartMs = 0;
    }
  }

  delay(5);
}
