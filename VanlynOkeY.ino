/******************************************************************************
 *
 *  VanlynOkeY  —  BLE Karaoke Remote Keyboard
 *  ---------------------------------------------------------------
 *  Board   : ESP32-C3 Super Mini
 *  Stack   : Arduino-ESP32 (esp32:esp32:esp32c3), built-in BLE HID
 *  Name    : advertises itself as "ROMEL_VIDEOKE"
 *
 *  A 25-key videoke/karaoke remote that pairs with a phone, tablet, PC or
 *  TV box as a standard Bluetooth LE keyboard + consumer-control device.
 *
 *  Key layout (matches VanlynOkeY_key_layout.png):
 *
 *        BGV    1      2      3      Melody
 *        Vol+   4      5      6      Temp+
 *        Vol-   7      8      9      Temp-
 *        Next   Stop   0      Play/  Reserve
 *        Song                 Pause
 *
 *        (nav cluster)   ^
 *                    <  Ok/Select  >
 *                        v
 *
 *  Keys are wired as a 5x5 matrix (one 1N4148 diode in series with every
 *  switch, cathode/stripe toward the ROW wire).  See README.md for the
 *  wiring table.
 *
 *  Two faceplates share this matrix (see the KEYMAP section below):
 *    karaoke  (default) - VanlynOkeY_key_layout.png
 *    keyboard           - VanlynOkeY_keyboard_layout.png  (#define KEYMAP_KEYBOARD)
 *
 *  HID reports:
 *    Report ID 1  - keyboard input   (modifiers + 6-key rollover)
 *    Report ID 2  - keyboard output  (LED bitfield, ignored by the remote)
 *    Report ID 3  - consumer control input (media keys)
 *
 *  Per the HID-over-GATT spec the Report ID is carried by the Report
 *  Reference descriptor of each characteristic, NOT inside the notification
 *  payload (this is what BlueZ / Android / ESP-IDF's esp_hid all expect).
 *
 ******************************************************************************/

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>

#if defined(CONFIG_BLUEDROID_ENABLED)
#include <esp_gap_ble_api.h>   // esp_ble_remove_bond_device() - pairing recovery
#endif

/******************************************************************************
 *                             Configuration
 ******************************************************************************/

#define DEVICE_NAME     "ROMEL_VIDEOKE"
#define MANUFACTURER    "ROMEL_VIDEOKE"
#define FIRMWARE_VERSION 0x0100            // 1.00

/* --- key matrix wiring (GPIO numbers of the ESP32-C3 Super Mini) --- */
constexpr uint8_t NUM_ROWS          = 5;
constexpr uint8_t NUM_COLS          = 5;
const uint8_t ROW_PINS[NUM_ROWS]    = { 2, 3, 4, 5, 6 };   // R1..R5
const uint8_t COL_PINS[NUM_COLS]    = { 7, 10, 1, 20, 21 }; // C1..C5

/* Onboard blue LED of the Super Mini lives on GPIO8 and is active-LOW. */
constexpr uint8_t STATUS_LED_PIN    = 8;

/* --- scan tuning --- */
constexpr uint16_t SCAN_INTERVAL_MS = 10;   // one full matrix sweep
constexpr uint16_t DEBOUNCE_MS      = 25;   // stable time before a key change
constexpr uint32_t SETTLE_US        = 12;   // row drive settle time

/* Pairing fallback: most hosts pair on their own when the user taps the
   device; if a host connects but never pairs within this grace period, the
   remote nudges it with one Security Request.  Sending it immediately breaks
   the link on some hosts (they abort discovery), so it is delayed. */
constexpr uint32_t SECURITY_GRACE_MS = 2000;

/* --- HID report ids (must match the report map below) --- */
enum : uint8_t {
  HID_RID_KEYBOARD  = 1,   // keyboard input report
  HID_RID_LEDS      = 2,   // keyboard LED output report
  HID_RID_CONSUMER  = 3,   // consumer control input report
};

/******************************************************************************
 *                        HID usage codes
 ******************************************************************************/

/* Keyboard / Keypad usage page (0x07) */
enum HidKey : uint8_t {
  KEY_A        = 0x04,
  KEY_C        = 0x06,
  KEY_M        = 0x10,
  KEY_Q        = 0x14,
  KEY_R        = 0x15,
  KEY_S        = 0x16,
  KEY_V        = 0x19,
  KEY_W        = 0x1A,
  KEY_X        = 0x1B,
  KEY_Z        = 0x1D,
  KEY_1        = 0x1E,
  KEY_2        = 0x1F,
  KEY_3        = 0x20,
  KEY_4        = 0x21,
  KEY_5        = 0x22,
  KEY_6        = 0x23,
  KEY_7        = 0x24,
  KEY_8        = 0x25,
  KEY_9        = 0x26,
  KEY_0        = 0x27,
  KEY_ENTER    = 0x28,
  KEY_ESCAPE   = 0x29,
  KEY_TAB      = 0x2B,
  KEY_MINUS    = 0x2D,   // '-'
  KEY_EQUAL    = 0x2E,   // '=' / '+'
  KEY_RIGHT    = 0x4F,
  KEY_LEFT     = 0x50,
  KEY_DOWN     = 0x51,
  KEY_UP       = 0x52,
};

/* Consumer usage page (0x0C) */
enum HidConsumer : uint16_t {
  CONS_SCAN_NEXT_TRACK = 0x00B5,   // "Next Song"
  CONS_STOP            = 0x00B7,   // "Stop"
  CONS_PLAY_PAUSE      = 0x00CD,   // "Play/Pause"
  CONS_VOLUME_UP       = 0x00E9,   // "Vol+"
  CONS_VOLUME_DOWN     = 0x00EA,   // "Vol-"
};

/******************************************************************************
 *                     Key matrix -> HID action mapping
 ******************************************************************************/

enum KeyType : uint8_t { KEY_NONE = 0, KEY_KEYBOARD, KEY_CONSUMER };

struct KeyAction {
  KeyType      type;
  uint16_t     code;    // HidKey or HidConsumer depending on type
  const char*  name;
};

#define KB(code, label) { KEY_KEYBOARD, (uint16_t)(code), label }
#define CC(code, label) { KEY_CONSUMER, (uint16_t)(code), label }
#define UNUSED          { KEY_NONE, 0, "-" }

/*
 * Faceplate selection
 * -------------------
 * Both faceplates use the identical 5x5 matrix, digits 1-9/0 and the nav
 * diamond - only the ten side keys differ.
 *
 *   Default (commented out): karaoke remote - VanlynOkeY_key_layout.png
 *     BGV, Melody, Vol+/-, Temp+/-, Next Song, Stop, Play/Pause, Reserve.
 *     The keys 'key-' and 'key+' are intentionally ABSENT and there is no
 *     'SET' key (it became 'BGV').
 *
 *   Uncomment KEYMAP_KEYBOARD for the keyboard faceplate:
 *     VanlynOkeY_keyboard_layout.png - Esc, Tab, Q, W, A, S, Z, X, C, V.
 */
//#define KEYMAP_KEYBOARD

#ifndef KEYMAP_KEYBOARD
#define FACEPLATE_NAME "karaoke"

/*
 *                C1(7)      C2(10)     C3(1)       C4(20)      C5(21)
 *  R1(2)         BGV        1          2           3           Melody
 *  R2(3)         Vol+       4          5           6           Temp+
 *  R3(4)         Vol-       7          8           9           Temp-
 *  R4(5)         Next Song  Stop       0           Play/Pause  Reserve
 *  R5(6)         Up         Left       Ok/Select   Right       Down
 */
const KeyAction KEYMAP[NUM_ROWS][NUM_COLS] = {
  { KB(KEY_V,        "BGV"),       KB(KEY_1,   "1"),    KB(KEY_2, "2"),
    KB(KEY_3,        "3"),         KB(KEY_M,   "Melody")                          },

  { CC(CONS_VOLUME_UP, "Vol+"),    KB(KEY_4,   "4"),    KB(KEY_5, "5"),
    KB(KEY_6,        "6"),         KB(KEY_EQUAL, "Temp+")                           },

  { CC(CONS_VOLUME_DOWN, "Vol-"),  KB(KEY_7,   "7"),    KB(KEY_8, "8"),
    KB(KEY_9,        "9"),         KB(KEY_MINUS, "Temp-")                           },

  { CC(CONS_SCAN_NEXT_TRACK, "Next Song"),
    CC(CONS_STOP,    "Stop"),      KB(KEY_0, "0"),
    CC(CONS_PLAY_PAUSE, "Play/Pause"), KB(KEY_R, "Reserve")                   },

  { KB(KEY_UP,     "Up"),          KB(KEY_LEFT, "Left"), KB(KEY_ENTER, "Ok/Select"),
    KB(KEY_RIGHT,   "Right"),       KB(KEY_DOWN, "Down")                             },
};

#else
#define FACEPLATE_NAME "keyboard"

/*
 *                C1(7)      C2(10)     C3(1)       C4(20)      C5(21)
 *  R1(2)         Esc        1          2           3           Tab
 *  R2(3)         Q          4          5           6           W
 *  R3(4)         A          7          8           9           S
 *  R4(5)         Z          X          0           C           V
 *  R5(6)         Up         Left       Ok/Select   Right       Down
 */
const KeyAction KEYMAP[NUM_ROWS][NUM_COLS] = {
  { KB(KEY_ESCAPE,  "Esc"),       KB(KEY_1,   "1"),    KB(KEY_2, "2"),
    KB(KEY_3,        "3"),         KB(KEY_TAB, "Tab")                               },

  { KB(KEY_Q,       "Q"),         KB(KEY_4,   "4"),    KB(KEY_5, "5"),
    KB(KEY_6,        "6"),         KB(KEY_W,   "W")                                 },

  { KB(KEY_A,       "A"),         KB(KEY_7,   "7"),    KB(KEY_8, "8"),
    KB(KEY_9,        "9"),         KB(KEY_S,   "S")                                 },

  { KB(KEY_Z,       "Z"),         KB(KEY_X,   "X"),    KB(KEY_0, "0"),
    KB(KEY_C,        "C"),         KB(KEY_V,   "V")                                 },

  { KB(KEY_UP,     "Up"),          KB(KEY_LEFT, "Left"), KB(KEY_ENTER, "Ok/Select"),
    KB(KEY_RIGHT,   "Right"),       KB(KEY_DOWN, "Down")                             },
};
#endif

/******************************************************************************
 *                       HID report map descriptor
 ******************************************************************************/

/*
 * Two top-level collections:
 *   - Keyboard : Report ID 1 input (8 modifiers + reserved + 6 key codes)
 *                Report ID 2 output (5 LED bits + 3 padding)
 *   - Consumer : Report ID 3 input (2 x 16-bit usage array)
 */
const uint8_t HID_REPORT_MAP[] = {
  /* ---------------------------- Keyboard ---------------------------- */
  0x05, 0x01,        // Usage Page (Generic Desktop)
  0x09, 0x06,        // Usage (Keyboard)
  0xA1, 0x01,        // Collection (Application)
  0x85, HID_RID_KEYBOARD,  //   Report ID (1)
  0x05, 0x07,        //   Usage Page (Key Codes)
  0x19, 0xE0,        //   Usage Minimum (Left Control)
  0x29, 0xE7,        //   Usage Maximum (Right GUI)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x01,        //   Logical Maximum (1)
  0x75, 0x01,        //   Report Size (1)
  0x95, 0x08,        //   Report Count (8)
  0x81, 0x02,        //   Input (Data, Variable, Absolute) - modifier byte
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x08,        //   Report Size (8)
  0x81, 0x01,        //   Input (Constant) - reserved byte
  0x95, 0x06,        //   Report Count (6)
  0x75, 0x08,        //   Report Size (8)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x73,        //   Logical Maximum (0x73)
  0x19, 0x00,        //   Usage Minimum (0)
  0x29, 0x73,        //   Usage Maximum (0x73)
  0x81, 0x00,        //   Input (Data, Array) - 6-key rollover
  0x85, HID_RID_LEDS,      //   Report ID (2)
  0x05, 0x08,        //   Usage Page (LEDs)
  0x19, 0x01,        //   Usage Minimum (Num Lock)
  0x29, 0x05,        //   Usage Maximum (Kana)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x01,        //   Logical Maximum (1)
  0x75, 0x01,        //   Report Size (1)
  0x95, 0x05,        //   Report Count (5)
  0x91, 0x02,        //   Output (Data, Variable, Absolute)
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x03,        //   Report Size (3)
  0x91, 0x01,        //   Output (Constant) - padding
  0xC0,              // End Collection

  /* ------------------------ Consumer control ------------------------ */
  0x05, 0x0C,        // Usage Page (Consumer)
  0x09, 0x01,        // Usage (Consumer Control)
  0xA1, 0x01,        // Collection (Application)
  0x85, HID_RID_CONSUMER,  //   Report ID (3)
  0x75, 0x10,        //   Report Size (16)
  0x95, 0x02,        //   Report Count (2)
  0x15, 0x00,        //   Logical Minimum (0)
  0x26, 0xFF, 0x03,  //   Logical Maximum (0x03FF)
  0x19, 0x00,        //   Usage Minimum (0)
  0x2A, 0xFF, 0x03,  //   Usage Maximum (0x03FF)
  0x81, 0x00,        //   Input (Data, Array)
  0xC0,              // End Collection
};

/******************************************************************************
 *                              BLE state
 ******************************************************************************/

BLEHIDDevice*      hid            = nullptr;
BLECharacteristic* keyboardInput  = nullptr;
BLECharacteristic* consumerInput  = nullptr;

volatile bool      deviceConnected       = false;
volatile bool      restartAdvertising    = false;
volatile bool      keepAdvertising       = true;   // keep "VanlynOkeY" in the scan list
volatile bool      linkEncrypted         = false;  // host finished pairing/bonding
volatile bool      securityNudged        = false;  // fallback request already sent
volatile bool      pendingUnpair         = false;  // stale-bond cleanup deferred to loop()
volatile uint32_t  connectedAtMs         = 0;
volatile uint16_t  pendingSecurityHandle = 0;
ble_addr_t         unpairAddr            = {};     // peer whose bond must be dropped

/* keyboard report bookkeeping (6-key rollover) */
uint8_t            pressedKeys[6]        = { 0 };
uint8_t            pressedKeyCount       = 0;
uint16_t           activeConsumer        = 0;

/******************************************************************************
 *                              Callbacks
 ******************************************************************************/

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* /*server*/) override {
    deviceConnected = true;
    Serial.println("[BLE] host connected");
  }

#if defined(CONFIG_BLUEDROID_ENABLED)
  /* Kick off pairing/encryption from our side the moment the link is up.
     Some hosts (TV boxes, smart TVs, kiosk/videoke players) connect but never
     request pairing themselves, which used to leave the link unencrypted and
     the HID reports unsent.  With a bonded peer this simply re-encrypts with
     the stored LTK, so reconnects stay fast. */
  void onConnect(BLEServer* /*server*/, esp_ble_gatts_cb_param_t* param) override {
    esp_bd_addr_t bda;
    memcpy(bda, param->connect.remote_bda, sizeof(esp_bd_addr_t));
    BLESecurity::startSecurity(bda);
    Serial.printf("[BLE] pairing/encryption requested for %02X:%02X:%02X:%02X:%02X:%02X\n",
                  bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
  }
#elif defined(CONFIG_NIMBLE_ENABLED)
  /* NimBLE (the BT host compiled for the ESP32-C3).  Pairing is left to the
     host - it starts as soon as the user taps the device in the Bluetooth
     list.  A fallback Security Request is sent from loop() only if the host
     is still unpaired after SECURITY_GRACE_MS. */
  void onConnect(BLEServer* /*server*/, ble_gap_conn_desc* desc) override {
    pendingSecurityHandle = desc->conn_handle;
    connectedAtMs         = millis();
    securityNudged        = false;
    Serial.printf("[BLE] host connected (%s) - waiting for pairing\n",
                  BLEAddress(desc->peer_id_addr).toString().c_str());
  }
#endif

  void onDisconnect(BLEServer* /*server*/) override {
    deviceConnected = false;
    linkEncrypted   = false;
    securityNudged  = false;
    restartAdvertising = true;
    BLESecurity::resetSecurity();   // re-arm device-side pairing for the next link
    Serial.println("[BLE] host disconnected - will re-advertise");
  }
};

class SecurityCallbacks : public BLESecurityCallbacks {
  bool onSecurityRequest() override { return true; }

#if defined(CONFIG_BLUEDROID_ENABLED)
  void onAuthenticationComplete(esp_ble_auth_cmpl_t auth_cmpl) override {
    if (auth_cmpl.success) {
      Serial.println("[BLE] pairing/bonding complete");
    } else {
      /* Drop the half-made bond so the host can retry pairing cleanly
         instead of looping on a stale key. */
      Serial.printf("[BLE] pairing failed (reason 0x%02X) - clearing stale bond for retry\n",
                    auth_cmpl.fail_reason);
      esp_ble_remove_bond_device(auth_cmpl.bd_addr);
    }
  }
#elif defined(CONFIG_NIMBLE_ENABLED)
  /* Two-arg form: fired on every encryption change, status != 0 means
     pairing/encryption failed.  Remove that peer's stale bond so the host
     can retry pairing without the user having to unpair first.  The delete
     itself is deferred to loop() - deleting bonds from inside a GAP callback
     can deadlock the host task and freeze the device. */
  void onAuthenticationComplete(ble_gap_conn_desc* desc, int status) override {
    if (status == 0 && desc->sec_state.encrypted) {
      linkEncrypted = true;
      Serial.println("[BLE] pairing/bonding complete");
    } else {
      Serial.printf("[BLE] pairing failed (status %d) - clearing stale bond for retry\n", status);
      memcpy(&unpairAddr, &desc->peer_id_addr, sizeof(ble_addr_t));
      pendingUnpair = true;
    }
  }
#endif

  uint32_t onPassKeyRequest() override { return 0; }         // "just works"
  void onPassKeyNotify(uint32_t) override {}
  bool onConfirmPIN(uint32_t) override { return true; }
};

/* Host may write the keyboard LED bitmap (Num Lock etc.) - log it only. */
class LedOutputCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    String v = c->getValue();
    if (v.length() > 0) {
      Serial.printf("[HID] LED report 0x%02X\n", (uint8_t)v[0]);
    }
  }
};

/******************************************************************************
 *                     HID input report construction
 ******************************************************************************/

/*
 * Input reports are created with an ENCRYPTION REQUIREMENT (HID-over-GATT:
 * report values shall only be readable over an encrypted link - the same
 * rule the Espressif esp_hid stack applies to its CCCDs).  This is what
 * makes pairing actually happen: while enumerating, the host reads the
 * report, gets "Insufficient Authentication" and its own stack starts the
 * pairing/bonding procedure - on Android, iOS, Windows, macOS and TV boxes.
 * Without it some hosts simply subscribe and never pair at all.
 */
BLECharacteristic* makeInputReport(uint8_t reportID) {
#if defined(CONFIG_NIMBLE_ENABLED)
  BLECharacteristic* c = hid->hidService()->createCharacteristic(
      (uint16_t)0x2A4D,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY |
          BLECharacteristic::PROPERTY_READ_ENC);

  /* Report Reference descriptor: {report id, type=input}.  Readable without
     encryption per HOGP so hosts can enumerate before pairing. */
  BLEDescriptor* reportRef = new BLEDescriptor(BLEUUID((uint16_t)0x2908));
  uint8_t refVal[2] = { reportID, 0x01 };
  reportRef->setValue(refVal, sizeof(refVal));
  reportRef->setAccessPermissions(ESP_GATT_PERM_READ);
  c->addDescriptor(reportRef);
  return c;
#else
  /* Bluedroid build of the wrapper already sets encrypted read permissions. */
  return hid->inputReport(reportID);
#endif
}

/******************************************************************************
 *                          HID report helpers
 ******************************************************************************/

void sendKeyboardReport() {
  if (!deviceConnected || keyboardInput == nullptr) return;

  uint8_t rpt[8] = { 0 };                       // [mods, reserved, k1..k6]
  for (uint8_t i = 0; i < pressedKeyCount && i < 6; i++) {
    rpt[2 + i] = pressedKeys[i];
  }
  keyboardInput->setValue(rpt, sizeof(rpt));
  keyboardInput->notify();
  delay(5);                                     // pace notifications
}

void sendConsumerReport(uint16_t usage) {
  if (!deviceConnected || consumerInput == nullptr) return;

  uint8_t rpt[4] = {                            // 2 x 16-bit usage array
    (uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8), 0x00, 0x00
  };
  consumerInput->setValue(rpt, sizeof(rpt));
  consumerInput->notify();
  delay(5);
}

void addKeyboardKey(uint8_t code) {
  for (uint8_t i = 0; i < pressedKeyCount; i++) {
    if (pressedKeys[i] == code) return;         // already down
  }
  if (pressedKeyCount < 6) {
    pressedKeys[pressedKeyCount++] = code;
  }
}

void removeKeyboardKey(uint8_t code) {
  for (uint8_t i = 0; i < pressedKeyCount; i++) {
    if (pressedKeys[i] == code) {
      for (uint8_t j = i; j < pressedKeyCount - 1; j++) {
        pressedKeys[j] = pressedKeys[j + 1];
      }
      pressedKeys[--pressedKeyCount] = 0;
      return;
    }
  }
}

/* One key state change (already debounced). */
void dispatchKey(uint8_t row, uint8_t col, bool pressed) {
  const KeyAction& action = KEYMAP[row][col];
  if (action.type == KEY_NONE) return;

  /* row/col + GPIOs in the log so a mis-wired matrix is easy to spot */
  Serial.printf("[KEY] R%u(GP%u) C%u(GP%u) %-10s %s\n",
                row + 1, ROW_PINS[row], col + 1, COL_PINS[col],
                action.name, pressed ? "down" : "up");

  switch (action.type) {
    case KEY_KEYBOARD:
      if (pressed) addKeyboardKey((uint8_t)action.code);
      else         removeKeyboardKey((uint8_t)action.code);
      sendKeyboardReport();
      break;

    case KEY_CONSUMER:
      if (pressed) {
        activeConsumer = action.code;
        sendConsumerReport(activeConsumer);
      } else if (activeConsumer == action.code) {
        activeConsumer = 0;
        sendConsumerReport(0);
      }
      break;

    default:
      break;
  }
}

/******************************************************************************
 *                             Matrix scanning
 ******************************************************************************/

struct KeyDebounce {
  bool     stable;
  bool     lastRaw;
  uint32_t lastEdgeMs;
};

KeyDebounce debounce[NUM_ROWS][NUM_COLS];

void setupMatrix() {
  for (uint8_t c = 0; c < NUM_COLS; c++) {
    pinMode(COL_PINS[c], INPUT_PULLUP);         // columns listen, pulled high
  }
  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    pinMode(ROW_PINS[r], INPUT);                // rows driven one at a time
    digitalWrite(ROW_PINS[r], LOW);
  }
  memset(debounce, 0, sizeof(debounce));
}

void scanMatrix() {
  const uint32_t now = millis();

  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    /* drive one row low, release the others */
    pinMode(ROW_PINS[r], OUTPUT);
    digitalWrite(ROW_PINS[r], LOW);
    delayMicroseconds(SETTLE_US);

    for (uint8_t c = 0; c < NUM_COLS; c++) {
      const bool raw    = (digitalRead(COL_PINS[c]) == LOW);   // pressed = low
      KeyDebounce&  d   = debounce[r][c];

      if (raw != d.lastRaw) {
        d.lastRaw    = raw;
        d.lastEdgeMs = now;
      } else if (raw != d.stable && (now - d.lastEdgeMs) >= DEBOUNCE_MS) {
        d.stable = raw;
        dispatchKey(r, c, raw);
      }
    }

    pinMode(ROW_PINS[r], INPUT);                // back to Hi-Z
  }
}

/******************************************************************************
 *                              Status LED
 ******************************************************************************/

void updateStatusLed() {
  /* active-LOW onboard LED: solid while connected, blink while advertising */
  if (deviceConnected) {
    digitalWrite(STATUS_LED_PIN, LOW);
    return;
  }
  digitalWrite(STATUS_LED_PIN, (millis() / 400) % 2 ? LOW : HIGH);
}

/******************************************************************************
 *                                 Setup
 ******************************************************************************/

void setup() {
  Serial.begin(115200);
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, HIGH);           // LED off

  setupMatrix();

  Serial.println();
  Serial.println("==============================================");
  Serial.printf("  %s  BLE remote keyboard (%s faceplate)\n", DEVICE_NAME, FACEPLATE_NAME);
  Serial.printf("  firmware v%d.%02d\n", FIRMWARE_VERSION >> 8, FIRMWARE_VERSION & 0xFF);
  Serial.println("==============================================");

  BLEDevice::init(DEVICE_NAME);

  /* "Just works" pairing with bonding, like a real BLE remote */
  BLESecurity* security = new BLESecurity();
  security->setCapability(ESP_IO_CAP_NONE);
  security->setAuthenticationMode(true /*bond*/, false /*mitm*/, true /*sc*/);
  BLEDevice::setSecurityCallbacks(new SecurityCallbacks());

  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());

  /* --- HID over GATT services --- */
  hid = new BLEHIDDevice(server);
  hid->manufacturer(String(MANUFACTURER));
  hid->pnp(0x02, 0x303A, 0x0001, FIRMWARE_VERSION);   // USBIF vendor id, Espressif
  hid->hidInfo(0x00, 0x01);                           // remote wake (matches Espressif HID example)
  hid->reportMap((uint8_t*)HID_REPORT_MAP, sizeof(HID_REPORT_MAP));

  keyboardInput = makeInputReport(HID_RID_KEYBOARD);
  consumerInput = makeInputReport(HID_RID_CONSUMER);
  hid->outputReport(HID_RID_LEDS)->setCallbacks(new LedOutputCallbacks());

  hid->setBatteryLevel(100);
  hid->startServices();

  /* --- advertising: appear as a HID keyboard --- */
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  advertising->setAppearance(HID_KEYBOARD);           // 0x03C1
  advertising->addServiceUUID(hid->hidService()->getUUID());
  advertising->setName(DEVICE_NAME);                  // "ROMEL_VIDEOKE" in the scan list
  advertising->setMinInterval(0x20);                  // 20 ms - shows up fast in a scan
  advertising->setMaxInterval(0x40);                  // 40 ms
  advertising->setScanResponse(true);
  /* NOTE: no setMinPreferred/setMaxPreferred here - the "ROMEL_VIDEOKE"
     name is 13 chars and the complete-name AD only fits in the main
     advertising packet when the connection-hint AD is left out, so passive
     scanners see the name too. */
  BLEDevice::startAdvertising();

  Serial.printf("[BLE] advertising as \"%s\" - waiting for a host...\n", DEVICE_NAME);

  /* --- wiring / keymap self-test: verify the build against the diagram --- */
  Serial.println("[MAP] matrix wiring (1N4148 diode per key, stripe toward ROW):");
  Serial.println("[MAP] rows R1..R5 -> GPIO 2, 3, 4, 5, 6");
  Serial.println("[MAP] cols C1..C5 -> GPIO 7, 10, 1, 20, 21");
  for (uint8_t r = 0; r < NUM_ROWS; r++) {
    for (uint8_t c = 0; c < NUM_COLS; c++) {
      const KeyAction& a = KEYMAP[r][c];
      Serial.printf("[MAP] R%u(GP%u) x C%u(GP%u) -> %-10s (%s 0x%02X)\n",
                    r + 1, ROW_PINS[r], c + 1, COL_PINS[c], a.name,
                    a.type == KEY_CONSUMER ? "consumer" : "keyboard", a.code);
    }
  }
}

/******************************************************************************
 *                                  Loop
 ******************************************************************************/

void loop() {
  /* Stale-bond cleanup, deferred out of the GAP callback (see above). */
  if (pendingUnpair) {
    pendingUnpair = false;
    ble_gap_unpair(&unpairAddr);
    BLESecurity::resetSecurity();
    Serial.println("[BLE] stale bond cleared - host can pair again");
  }

  /* Pairing fallback: only if the host connected but never paired itself
     (some TV boxes / kiosk players), nudge it once after the grace period. */
  if (deviceConnected && !linkEncrypted && !securityNudged &&
      (millis() - connectedAtMs) >= SECURITY_GRACE_MS) {
    securityNudged = true;
    BLESecurity::startSecurity(pendingSecurityHandle);
    Serial.println("[BLE] host still unpaired - requesting pairing/encryption");
  }

  if (restartAdvertising) {
    delay(500);                                 // let the stack settle
    BLEDevice::startAdvertising();
    restartAdvertising = false;
    Serial.println("[BLE] advertising restarted");
  }

  /* Keep "VanlynOkeY" visible in the Bluetooth list even while a host is
     connected - opening a link stops the advertisement, so restart it (the
     stack allows up to 3 simultaneous connections). */
  if (keepAdvertising && deviceConnected &&
      !BLEDevice::getAdvertising()->isAdvertising()) {
    BLEDevice::startAdvertising();
  }

  if (deviceConnected) {
    scanMatrix();
  }

  updateStatusLed();
  delay(SCAN_INTERVAL_MS);
}
