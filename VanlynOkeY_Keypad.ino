/*
  VanlynOkeY Keypad - Bluetooth (BLE) Keyboard
  Board : ESP32-C3 Super Mini
  Library: ESP32-NimBLE-Keyboard (by wakwak-koba) + NimBLE-Arduino
           (https://github.com/wakwak-koba/ESP32-NimBLE-Keyboard)

  Arduino IDE settings:
    Board: "ESP32C3 Dev Module"
    USB CDC On Boot: Enabled

  Matrix:
    ROWS    = GPIO0, 1, 2, 3, 4  (output, nagiging LOW isa-isa)
    COLUMNS = GPIO5, 6, 7, 8, 9  (INPUT_PULLUP, LOW = pressed)

  Layout:
            C5(GPIO5)  C6(GPIO6) C7(GPIO7) C8(GPIO8)    C9(GPIO9)
  R0 GPIO0  Set        1         2         3            Melody
  R1 GPIO1  Vol -      4         5         6            Temp +
  R2 GPIO2  Vol +      7         8         9            Temp -
  R3 GPIO3  Next Song  Stop/Canc 0         Play/Pause   Reserve
  R4 GPIO4  Left       Up        Ok/Select Down         Right
*/

#include <BleKeyboard.h>

#define DEVICE_NAME  "VanlynOkeY Keypad"
#define DEVICE_MAKER "VanlynOkeY"

BleKeyboard bleKeyboard(DEVICE_NAME, DEVICE_MAKER, 100);

const uint8_t ROWS = 5;
const uint8_t COLS = 5;
const uint8_t rowPins[ROWS] = {0, 1, 2, 3, 4};
const uint8_t colPins[COLS] = {5, 6, 7, 8, 9};

const unsigned long DEBOUNCE_MS = 25;

// ---- Key definition ----
struct KeyDef {
  bool media;            // true = media/consumer key
  uint8_t key;           // normal key (kung media = false)
  const uint8_t *mkey;   // media key report (kung media = true)
};

#define NK(k) {false, (uint8_t)(k), nullptr}
#define MK(m) {true, 0, (m)}

// Custom keys (walang standard HID) -> naka-map sa F-keys.
// Pwede mong palitan sa app/receiver mo.
#define KEY_SET      KEY_F1
#define KEY_MELODY   KEY_F2
#define KEY_TEMP_UP  KEY_F3
#define KEY_TEMP_DN  KEY_F4
#define KEY_RESERVE  KEY_F5

const KeyDef keymap[ROWS][COLS] = {
  { NK(KEY_SET),  NK('1'),      NK('2'),         NK('3'),                  NK(KEY_MELODY)  },
  { MK(KEY_MEDIA_VOLUME_DOWN), NK('4'), NK('5'), NK('6'),                  NK(KEY_TEMP_UP) },
  { MK(KEY_MEDIA_VOLUME_UP),   NK('7'), NK('8'), NK('9'),                  NK(KEY_TEMP_DN) },
  { MK(KEY_MEDIA_NEXT_TRACK),  NK(KEY_ESC), NK('0'), MK(KEY_MEDIA_PLAY_PAUSE), NK(KEY_RESERVE) },
  { NK(KEY_LEFT_ARROW), NK(KEY_UP_ARROW), NK(KEY_RETURN), NK(KEY_DOWN_ARROW), NK(KEY_RIGHT_ARROW) }
};

bool keyState[ROWS][COLS];            // stable state
bool lastRaw[ROWS][COLS];             // last raw reading
unsigned long lastChange[ROWS][COLS]; // debounce timer

void setRowsIdle() {
  for (uint8_t r = 0; r < ROWS; r++) pinMode(rowPins[r], INPUT); // high-Z
}

void handlePress(const KeyDef &k) {
  if (!bleKeyboard.isConnected()) return;
  if (k.media) bleKeyboard.write(k.mkey);   // press + release
  else         bleKeyboard.press(k.key);
}

void handleRelease(const KeyDef &k) {
  if (!bleKeyboard.isConnected()) return;
  if (!k.media) bleKeyboard.release(k.key);
}

void setup() {
  Serial.begin(115200);
  Serial.println("Starting VanlynOkeY Keypad...");

  setRowsIdle();
  for (uint8_t c = 0; c < COLS; c++) pinMode(colPins[c], INPUT_PULLUP);

  for (uint8_t r = 0; r < ROWS; r++)
    for (uint8_t c = 0; c < COLS; c++) {
      keyState[r][c] = false;
      lastRaw[r][c] = false;
      lastChange[r][c] = 0;
    }

  bleKeyboard.begin();
}

void loop() {
  unsigned long now = millis();

  for (uint8_t r = 0; r < ROWS; r++) {
    // Activate current row (LOW), others stay high-Z
    pinMode(rowPins[r], OUTPUT);
    digitalWrite(rowPins[r], LOW);
    delayMicroseconds(50);

    for (uint8_t c = 0; c < COLS; c++) {
      bool raw = (digitalRead(colPins[c]) == LOW);

      if (raw != lastRaw[r][c]) {
        lastRaw[r][c] = raw;
        lastChange[r][c] = now;
      }

      if ((now - lastChange[r][c]) >= DEBOUNCE_MS && raw != keyState[r][c]) {
        keyState[r][c] = raw;
        Serial.printf("R%d C%d %s\n", r, c, raw ? "PRESSED" : "RELEASED");
        if (raw) handlePress(keymap[r][c]);
        else     handleRelease(keymap[r][c]);
      }
    }

    pinMode(rowPins[r], INPUT); // back to high-Z
  }
}
