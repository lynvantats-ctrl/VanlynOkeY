/*
  VanlynOkeY Keypad BT
  Board : ESP32-C3 Super Mini
  Type  : Bluetooth (BLE) HID Keyboard + Media keys
  Matrix: 5 rows (GPIO0-4) x 5 columns (GPIO5-9)

  Libraries:
    - NimBLE-Arduino 1.4.x
    - ESP32-NimBLE-Keyboard (wakwak-koba)  -> <BleKeyboard.h>
*/

#include <BleKeyboard.h>

#define DEVICE_NAME  "VanlynOkeY Keypad BT"
#define MANUFACTURER "Vanlyn"

const uint8_t ROWS = 5;
const uint8_t COLS = 5;
const uint8_t rowPins[ROWS] = {0, 1, 2, 3, 4};   // GPIO0..GPIO4
const uint8_t colPins[COLS] = {5, 6, 7, 8, 9};   // GPIO5..GPIO9

const uint16_t DEBOUNCE_MS = 20;

BleKeyboard bleKeyboard(DEVICE_NAME, MANUFACTURER, 100);

// ---------------- Key definitions ----------------
enum KeyKind : uint8_t { K_NORMAL, K_MEDIA };

struct KeyDef {
  KeyKind kind;
  uint8_t code;                 // for K_NORMAL
  const MediaKeyReport *media;  // for K_MEDIA
};

#define NK(c) { K_NORMAL, (uint8_t)(c), nullptr }
#define MK(m) { K_MEDIA, 0, &(m) }

// Matrix layout (row = GPIO0..4, column = GPIO5..9)
// Palitan ang mga key dito kung gusto mong ibang function.
const KeyDef keymap[ROWS][COLS] = {
  // GPIO5          GPIO6     GPIO7     GPIO8     GPIO9
  { NK(KEY_F1),     NK('1'),  NK('2'),  NK('3'),  NK(KEY_F2)        },  // GPIO0: Set, #1, #2, #3, Melody
  { MK(KEY_MEDIA_VOLUME_DOWN), NK('4'), NK('5'), NK('6'), NK(KEY_PAGE_UP)   },  // GPIO1: Vol-, #4, #5, #6, Temp+
  { MK(KEY_MEDIA_VOLUME_UP),   NK('7'), NK('8'), NK('9'), NK(KEY_PAGE_DOWN) },  // GPIO2: Vol+, #7, #8, #9, Temp-
  { MK(KEY_MEDIA_NEXT_TRACK),  NK(KEY_ESC), NK('0'), MK(KEY_MEDIA_PLAY_PAUSE), NK(KEY_F3) }, // GPIO3: Next, Stop/Cancel, #0, Play/Pause, Reserve
  { NK(KEY_LEFT_ARROW), NK(KEY_UP_ARROW), NK(KEY_RETURN), NK(KEY_DOWN_ARROW), NK(KEY_RIGHT_ARROW) } // GPIO4: Left, Up, Ok, Down, Right
};

bool     keyState[ROWS][COLS]     = {};
bool     lastRaw[ROWS][COLS]      = {};
uint32_t lastChange[ROWS][COLS]   = {};

// ---------------- Helpers ----------------
void sendKey(const KeyDef &k, bool pressed) {
  if (!bleKeyboard.isConnected()) return;
  if (k.kind == K_MEDIA) {
    if (pressed) bleKeyboard.press(*k.media);
    else         bleKeyboard.release(*k.media);
  } else {
    if (pressed) bleKeyboard.press(k.code);
    else         bleKeyboard.release(k.code);
  }
}

void setup() {
  Serial.begin(115200);

  for (uint8_t r = 0; r < ROWS; r++) pinMode(rowPins[r], INPUT);          // high-Z
  for (uint8_t c = 0; c < COLS; c++) pinMode(colPins[c], INPUT_PULLUP);

  bleKeyboard.begin();
  Serial.println("VanlynOkeY Keypad BT started");
}

void loop() {
  uint32_t now = millis();

  for (uint8_t r = 0; r < ROWS; r++) {
    pinMode(rowPins[r], OUTPUT);
    digitalWrite(rowPins[r], LOW);
    delayMicroseconds(30);

    for (uint8_t c = 0; c < COLS; c++) {
      bool raw = (digitalRead(colPins[c]) == LOW);

      if (raw != lastRaw[r][c]) {
        lastRaw[r][c] = raw;
        lastChange[r][c] = now;
      }

      if ((now - lastChange[r][c]) >= DEBOUNCE_MS && raw != keyState[r][c]) {
        keyState[r][c] = raw;
        sendKey(keymap[r][c], raw);
        Serial.printf("R%u C%u %s\n", r, c, raw ? "DOWN" : "UP");
      }
    }

    pinMode(rowPins[r], INPUT);   // release row
  }

  delay(1);
}
