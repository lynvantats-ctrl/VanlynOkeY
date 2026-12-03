/*
  VanlynOkeY Keypad by Jovanie and Eddielyn
  ESP32-C3 Super Mini  |  BLE keyboard  |  5x5 matrix

  Rows    : GPIO0-4  (INPUT_PULLUP)
  Columns : GPIO5-9  (idle = INPUT / high-Z, driven LOW only while scanning)

  Why columns idle as high-Z: GPIO8 and GPIO9 are boot strapping pins
  (GPIO9 = BOOT button). Never leaving them driven LOW prevents boot
  problems and accidental download mode.

  Libraries (pin these versions):
    - Arduino-ESP32 core 2.0.17
    - NimBLE-Arduino 1.4.3
    - ESP32-NimBLE-Keyboard (wakwak-koba)  -> provides <BleKeyboard.h>
  Board: ESP32C3 Dev Module, USB CDC On Boot: Enabled
*/

#include <BleKeyboard.h>

// ---------- Pins ----------
const uint8_t ROW_PINS[5] = {0, 1, 2, 3, 4};
const uint8_t COL_PINS[5] = {5, 6, 7, 8, 9};

// ---------- Timing ----------
const uint32_t DEBOUNCE_MS = 25;
const uint32_t MULTITAP_MS = 700;

// ---------- Keys ----------
// Digits are 0..9 so the key id doubles as the digit.
enum KeyId : uint8_t {
  K_0, K_1, K_2, K_3, K_4, K_5, K_6, K_7, K_8, K_9,
  K_BGV, K_MELODY, K_VOLDN, K_VOLUP, K_TEMPUP, K_TEMPDN,
  K_NEXT, K_STOP, K_PLAY, K_RESERVE,
  K_LEFT, K_UP, K_OK, K_DOWN, K_RIGHT
};

// LAYOUT[row][col]  -- EDIT THIS to match your physical keypad.
const KeyId LAYOUT[5][5] = {
  { K_BGV,    K_1,     K_2,     K_3,      K_4       },  // row 1 (GPIO0)
  { K_5,      K_6,     K_7,     K_8,      K_9       },  // row 2 (GPIO1)
  { K_0,      K_MELODY,K_VOLDN, K_VOLUP,  K_TEMPUP  },  // row 3 (GPIO2)
  { K_TEMPDN, K_NEXT,  K_STOP,  K_PLAY,   K_RESERVE },  // row 4 (GPIO3)
  { K_LEFT,   K_UP,    K_OK,    K_DOWN,   K_RIGHT   }   // row 5 (GPIO4)
};

// Number-first multi-tap: digit, then letters.
const char *TAPS[10] = {
  "0 ",   // 0 -> Space
  "1ABC", "2DEF", "3GHI", "4JKL", "5MNO", "6PQR", "7STU", "8VWX",
  "9YZ"
};

BleKeyboard kb("VanlynOkeY Keypad BT", "Jovanie and Eddielyn", 100);

// ---------- Multi-tap state ----------
int8_t   lastDigit = -1;
uint8_t  tapIndex  = 0;
uint32_t lastTapMs = 0;

void multiTap(uint8_t digit) {
  const char *s = TAPS[digit];
  uint8_t len = strlen(s);
  uint32_t now = millis();

  if (lastDigit == digit && (now - lastTapMs) <= MULTITAP_MS) {
    tapIndex = (tapIndex + 1) % len;
    kb.write(KEY_BACKSPACE);   // replace previous character
    delay(5);
  } else {
    lastDigit = digit;
    tapIndex = 0;
  }
  kb.write((uint8_t)s[tapIndex]);
  lastTapMs = now;
}

void handlePress(KeyId k) {
  if (!kb.isConnected()) return;

  if (k <= K_9) {            // digits
    multiTap(k);
    return;
  }

  lastDigit = -1;            // any other key ends multi-tap

  switch (k) {
    case K_BGV:     kb.write(KEY_F1); break;   // assumption: edit as needed
    case K_MELODY:  kb.write(KEY_F2); break;   // assumption
    case K_RESERVE: kb.write(KEY_F3); break;   // assumption
    case K_TEMPUP:  kb.write(KEY_F6); break;
    case K_TEMPDN:  kb.write(KEY_F5); break;
    case K_VOLUP:   kb.write(KEY_MEDIA_VOLUME_UP);   break;
    case K_VOLDN:   kb.write(KEY_MEDIA_VOLUME_DOWN); break;
    case K_NEXT:    kb.write(KEY_MEDIA_NEXT_TRACK);  break;
    case K_PLAY:    kb.write(KEY_MEDIA_PLAY_PAUSE);  break;
    case K_STOP:    kb.write(KEY_BACKSPACE); break;  // Stop/Cancel = Delete
    case K_LEFT:    kb.write(KEY_LEFT_ARROW);  break;
    case K_UP:      kb.write(KEY_UP_ARROW);    break;
    case K_DOWN:    kb.write(KEY_DOWN_ARROW);  break;
    case K_RIGHT:   kb.write(KEY_RIGHT_ARROW); break;
    case K_OK:      kb.write(KEY_RETURN);      break;
    default: break;
  }
}

// ---------- Matrix scan ----------
uint32_t scanMatrix() {
  uint32_t mask = 0;
  for (uint8_t c = 0; c < 5; c++) {
    pinMode(COL_PINS[c], OUTPUT);
    digitalWrite(COL_PINS[c], LOW);
    delayMicroseconds(30);
    for (uint8_t r = 0; r < 5; r++) {
      if (digitalRead(ROW_PINS[r]) == LOW) mask |= (1UL << (r * 5 + c));
    }
    pinMode(COL_PINS[c], INPUT);   // back to high-Z
  }
  return mask;
}

uint32_t stableMask = 0, candMask = 0, candSince = 0;

void setup() {
  for (uint8_t r = 0; r < 5; r++) pinMode(ROW_PINS[r], INPUT_PULLUP);
  for (uint8_t c = 0; c < 5; c++) pinMode(COL_PINS[c], INPUT);

  Serial.begin(115200);
  kb.begin();
}

void loop() {
  uint32_t now = millis();
  uint32_t raw = scanMatrix();

  if (raw != candMask) {
    candMask = raw;
    candSince = now;
  } else if (candMask != stableMask && (now - candSince) >= DEBOUNCE_MS) {
    uint32_t pressed = candMask & ~stableMask;   // newly pressed only
    stableMask = candMask;

    for (uint8_t i = 0; i < 25; i++) {
      if (pressed & (1UL << i)) handlePress(LAYOUT[i / 5][i % 5]);
    }
  }
  delay(1);
}
