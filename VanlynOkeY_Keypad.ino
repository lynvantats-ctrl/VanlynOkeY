/*
  VanlynOkeY Keypad by Jovanie and Eddielyn
  5 x 5 matrix - number-first multi-tap with letters
  Board  : ESP32-C3 Super Mini
  Library: ESP32 BLE Keyboard (T-vK)  https://github.com/T-vK/ESP32-BLE-Keyboard
  BLE name: "VanlynOkeY Keypad BT"

  Rows (output) : GPIO0, GPIO1, GPIO2, GPIO3, GPIO4
  Cols (input)  : GPIO5, GPIO6, GPIO7, GPIO8, GPIO9   (INPUT_PULLUP)

  Layout (row x column)
        C1(5)     C2(6)    C3(7)    C4(8)     C5(9)
  R1(0) BGV       1 ABC    2 DEF    3 GHI     Melody
  R2(1) Vol+      4 JKL    5 MNO    6 PQR     Temp+  (F6)
  R3(2) Vol-      7 STU    8 VWX    9 YZ      Temp-  (F5)
  R4(3) NextSong  Stop/Del 0/Space  Play/Pause Reserve
  R5(4) Left      Up       Ok/Sel   Down      Right
*/

#include <BleKeyboard.h>
#include <BLEDevice.h>
#include <BLEAdvertising.h>

#define DEVICE_NAME  "VanlynOkeY Keypad BT"
#define DEVICE_MFR   "Jovanie & Eddielyn"

BleKeyboard bleKeyboard(DEVICE_NAME, DEVICE_MFR, 100);

// ---------------- Settings ----------------
const uint16_t MULTITAP_TIMEOUT_MS = 700;   // TIMEOUT: 700ms
const uint8_t  DEBOUNCE_MS         = 25;
const uint8_t  SCAN_INTERVAL_MS    = 2;
const uint8_t  KEY_HOLD_MS         = 20;    // gaano katagal hawak ang bawat key (para hindi ma-miss ng phone/TV)
const uint8_t  BACKSPACE_GAP_MS    = 30;    // pagitan ng Backspace at kasunod na letra (multi-tap)

#define DEBUG_SERIAL 1                      // 1 = may print sa Serial Monitor (115200)
#if DEBUG_SERIAL
  #define DBG(...)  do { if (Serial) Serial.printf(__VA_ARGS__); } while (0)
#else
  #define DBG(...)
#endif

// Mga key na walang nakasaad na function sa larawan - palitan kung gusto
#define KEY_BGV      KEY_F1
#define KEY_MELODY   KEY_F2
#define KEY_RESERVE  KEY_F3
#define KEY_TEMP_DN  KEY_F5
#define KEY_TEMP_UP  KEY_F6

// ---------------- Matrix pins ----------------
const uint8_t ROWS = 5;
const uint8_t COLS = 5;
const uint8_t rowPins[ROWS] = {0, 1, 2, 3, 4};
const uint8_t colPins[COLS] = {5, 6, 7, 8, 9};

// ---------------- Action types ----------------
enum Kind : uint8_t { K_NONE, K_CHAR, K_KEY, K_MEDIA };

struct Action {
  Kind           kind;
  uint8_t        key;     // K_CHAR (ASCII) o K_KEY (special key)
  const uint8_t* media;   // K_MEDIA (MediaKeyReport)
};

#define CH(c)  {K_CHAR,  (uint8_t)(c), nullptr}
#define KY(k)  {K_KEY,   (uint8_t)(k), nullptr}
#define MD(m)  {K_MEDIA, 0, (const uint8_t*)(m)}

// Isang button = hanggang 4 na tap (multi-tap)
struct KeyDef {
  uint8_t count;       // ilan ang tap sa cycle (0 = walang function)
  Action  taps[4];
};

// Media keys
static const MediaKeyReport MK_VOL_UP   = {KEY_MEDIA_VOLUME_UP[0],   KEY_MEDIA_VOLUME_UP[1]};
static const MediaKeyReport MK_VOL_DN   = {KEY_MEDIA_VOLUME_DOWN[0], KEY_MEDIA_VOLUME_DOWN[1]};
static const MediaKeyReport MK_NEXT     = {KEY_MEDIA_NEXT_TRACK[0],  KEY_MEDIA_NEXT_TRACK[1]};
static const MediaKeyReport MK_PLAYPAUS = {KEY_MEDIA_PLAY_PAUSE[0],  KEY_MEDIA_PLAY_PAUSE[1]};
static const MediaKeyReport MK_STOP     = {KEY_MEDIA_STOP[0],        KEY_MEDIA_STOP[1]};

// ---------------- Keymap [row][col] ----------------
const KeyDef keymap[ROWS][COLS] = {
  // ROW 1 (GPIO0)
  {
    {1, {KY(KEY_BGV)}},
    {4, {CH('1'), CH('A'), CH('B'), CH('C')}},
    {4, {CH('2'), CH('D'), CH('E'), CH('F')}},
    {4, {CH('3'), CH('G'), CH('H'), CH('I')}},
    {1, {KY(KEY_MELODY)}},
  },
  // ROW 2 (GPIO1)
  {
    {1, {MD(MK_VOL_UP)}},
    {4, {CH('4'), CH('J'), CH('K'), CH('L')}},
    {4, {CH('5'), CH('M'), CH('N'), CH('O')}},
    {4, {CH('6'), CH('P'), CH('Q'), CH('R')}},
    {1, {KY(KEY_TEMP_UP)}},
  },
  // ROW 3 (GPIO2)
  {
    {1, {MD(MK_VOL_DN)}},
    {4, {CH('7'), CH('S'), CH('T'), CH('U')}},
    {4, {CH('8'), CH('V'), CH('W'), CH('X')}},
    {3, {CH('9'), CH('Y'), CH('Z')}},
    {1, {KY(KEY_TEMP_DN)}},
  },
  // ROW 4 (GPIO3)
  {
    {1, {MD(MK_NEXT)}},
    {2, {MD(MK_STOP), KY(KEY_BACKSPACE)}},      // Stop -> Delete
    {2, {CH('0'), CH(' ')}},                    // 0 -> Space
    {1, {MD(MK_PLAYPAUS)}},
    {1, {KY(KEY_RESERVE)}},
  },
  // ROW 5 (GPIO4)
  {
    {1, {KY(KEY_LEFT_ARROW)}},
    {1, {KY(KEY_UP_ARROW)}},
    {1, {KY(KEY_RETURN)}},                      // OK / Select
    {1, {KY(KEY_DOWN_ARROW)}},
    {1, {KY(KEY_RIGHT_ARROW)}},
  },
};

// ---------------- State ----------------
bool     stableState[ROWS][COLS];
bool     lastRaw[ROWS][COLS];
uint32_t lastChange[ROWS][COLS];

int8_t   mtRow = -1, mtCol = -1;   // huling multi-tap key
uint8_t  mtIndex = 0;              // anong tap na
Kind     mtLastKind = K_NONE;      // uri ng huling na-send
uint32_t mtLastTime = 0;

// ---------------- Helpers ----------------
void sendAction(const Action& a) {
  switch (a.kind) {
    case K_CHAR:
      bleKeyboard.write(a.key);
      break;
    case K_KEY:
      bleKeyboard.write(a.key);
      break;
    case K_MEDIA:
      bleKeyboard.write(*(const MediaKeyReport*)a.media);
      break;
    default:
      break;
  }
}

void handlePress(uint8_t r, uint8_t c) {
  const KeyDef& kd = keymap[r][c];
  DBG("PRESS R%uC%u (GPIO%u x GPIO%u)\n", r + 1, c + 1, rowPins[r], colPins[c]);

  if (kd.count == 0) return;
  if (!bleKeyboard.isConnected()) { DBG("  (BT not connected)\n"); return; }

  uint32_t now = millis();

  // Isang function lang -> diretso send, reset ang multi-tap
  if (kd.count == 1) {
    sendAction(kd.taps[0]);
    mtRow = -1; mtCol = -1; mtLastKind = K_NONE;
    return;
  }

  // Multi-tap: pareho ang key at nasa loob ng 700ms
  bool sameKey = (mtRow == (int8_t)r && mtCol == (int8_t)c &&
                  (now - mtLastTime) <= MULTITAP_TIMEOUT_MS);

  if (sameKey) {
    mtIndex = (mtIndex + 1) % kd.count;
    // Kapag character ang huling na-type, burahin muna bago palitan
    if (mtLastKind == K_CHAR) {
      bleKeyboard.write(KEY_BACKSPACE);
      delay(BACKSPACE_GAP_MS);
    }
  } else {
    mtIndex = 0;
  }

  const Action& a = kd.taps[mtIndex];
  DBG("  multi-tap index %u\n", mtIndex);
  sendAction(a);

  mtRow = r; mtCol = c;
  mtLastKind = a.kind;
  mtLastTime = millis();   // simula ng 700ms ay pagkatapos ng send
}

// Binabasa ang buong matrix sa DALAWANG direksyon:
//  1) Row = LOW, Col = INPUT_PULLUP  (karaniwang wiring / walang diode)
//  2) Col = LOW, Row = INPUT_PULLUP  (kung baligtad ang diode)
// Kaya gagana ang button kahit alin ang direksyon ng diode o kahit walang diode.
void readMatrix(bool raw[ROWS][COLS]) {
  for (uint8_t r = 0; r < ROWS; r++)
    for (uint8_t c = 0; c < COLS; c++) raw[r][c] = false;

  // --- Direksyon 1: drive ROW ---
  for (uint8_t c = 0; c < COLS; c++) pinMode(colPins[c], INPUT_PULLUP);
  for (uint8_t r = 0; r < ROWS; r++) {
    for (uint8_t i = 0; i < ROWS; i++) pinMode(rowPins[i], INPUT);
    pinMode(rowPins[r], OUTPUT);
    digitalWrite(rowPins[r], LOW);
    delayMicroseconds(60);
    for (uint8_t c = 0; c < COLS; c++) {
      if (digitalRead(colPins[c]) == LOW) raw[r][c] = true;
    }
  }
  for (uint8_t i = 0; i < ROWS; i++) pinMode(rowPins[i], INPUT);

  // --- Direksyon 2: drive COL ---
  for (uint8_t r = 0; r < ROWS; r++) pinMode(rowPins[r], INPUT_PULLUP);
  for (uint8_t c = 0; c < COLS; c++) {
    for (uint8_t i = 0; i < COLS; i++) pinMode(colPins[i], INPUT);
    pinMode(colPins[c], OUTPUT);
    digitalWrite(colPins[c], LOW);
    delayMicroseconds(60);
    for (uint8_t r = 0; r < ROWS; r++) {
      if (digitalRead(rowPins[r]) == LOW) raw[r][c] = true;
    }
  }

  // Ibalik sa idle
  for (uint8_t i = 0; i < COLS; i++) pinMode(colPins[i], INPUT_PULLUP);
  for (uint8_t i = 0; i < ROWS; i++) pinMode(rowPins[i], INPUT);
}

void scanMatrix() {
  static bool raw[ROWS][COLS];
  readMatrix(raw);
  uint32_t now = millis();

  for (uint8_t r = 0; r < ROWS; r++) {
    for (uint8_t c = 0; c < COLS; c++) {
      bool pressed = raw[r][c];

      if (pressed != lastRaw[r][c]) {
        lastRaw[r][c] = pressed;
        lastChange[r][c] = now;
      }

      if ((now - lastChange[r][c]) >= DEBOUNCE_MS && pressed != stableState[r][c]) {
        stableState[r][c] = pressed;
        if (pressed) handlePress(r, c);
      }
    }
  }
}

// ---------------- BLE advertising (para lumabas ang pangalan) ----------------
// Ang 20-character na pangalan + HID service + appearance ay hindi kasya sa
// iisang 31-byte advertising packet, kaya nawawala ang pangalan sa scan.
// Solusyon: maikling pangalan sa advertising packet, buong pangalan sa scan response.
bool advFixed = false;

void fixAdvertising() {
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  if (adv == nullptr) return;

  adv->stop();

  BLEAdvertisementData advData;
  advData.setFlags(0x06);                           // General discoverable, no BR/EDR
  advData.setAppearance(0x03C1);                    // HID Keyboard
  advData.setCompleteServices(BLEUUID((uint16_t)0x1812));   // HID service
  advData.setShortName("VanlynOkeY");

  BLEAdvertisementData scanData;
  scanData.setName(DEVICE_NAME);                    // buong pangalan: "VanlynOkeY Keypad BT"

  adv->setAdvertisementData(advData);
  adv->setScanResponseData(scanData);
  adv->setScanResponse(true);
  adv->start();

  advFixed = true;
  DBG("Advertising name: %s\n", DEVICE_NAME);
}

// ---------------- Arduino ----------------
void setup() {
  Serial.begin(115200);

  for (uint8_t i = 0; i < ROWS; i++) pinMode(rowPins[i], INPUT);
  for (uint8_t i = 0; i < COLS; i++) pinMode(colPins[i], INPUT_PULLUP);

  memset(stableState, 0, sizeof(stableState));
  memset(lastRaw, 0, sizeof(lastRaw));
  memset(lastChange, 0, sizeof(lastChange));

  bleKeyboard.setDelay(KEY_HOLD_MS);
  bleKeyboard.begin();
  Serial.println("VanlynOkeY Keypad BT started");
}

bool wasConnected = false;

void loop() {
  bool conn = bleKeyboard.isConnected();
  if (conn != wasConnected) {
    wasConnected = conn;
    DBG(conn ? "BT connected\n" : "BT disconnected\n");
  }

  // Hintayin munang matapos ang BLE init ng library, saka ayusin ang advertising
  if (!advFixed && millis() > 2500 && BLEDevice::getInitialized() && !conn) {
    fixAdvertising();
  }

  static uint32_t lastBeat = 0;
  if (millis() - lastBeat > 5000) {
    lastBeat = millis();
    DBG("alive | BT %s\n", conn ? "connected" : "waiting");
  }

  scanMatrix();            // laging nag-i-scan para makita sa Serial kahit hindi pa connected
  delay(SCAN_INTERVAL_MS);
}
