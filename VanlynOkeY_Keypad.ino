// VanlynOkeY - Bluetooth keyboard remote (5x5 matrix)
// ESP32-C3 Super Mini | Bluetooth name: VanlynOkeY | Walang WiFi

#include <BleKeyboard.h>
#include <NimBLEDevice.h>

// TEST: 1 = Vol+ ay magta-type ng U at Vol- ng D (para malaman kung nababasa ang button). Gawing 0 kapag tapos.
#define VOLUME_DIAG 1

BleKeyboard Keyboard("VanlynOkeY");

constexpr uint8_t ROW_COUNT = 5;
constexpr uint8_t COL_COUNT = 5;
constexpr uint32_t DEBOUNCE_MS = 30;
constexpr uint32_t REPEAT_DELAY_MS = 400;   // Vol+/Vol-: hintay bago mag-repeat
constexpr uint32_t REPEAT_RATE_MS  = 120;   // Vol+/Vol-: bilis ng repeat

const uint8_t rowPins[ROW_COUNT] = {0, 1, 2, 3, 4};
const uint8_t colPins[COL_COUNT] = {5, 6, 7, 8, 9};

struct ButtonState {
  bool rawPressed = false;
  bool staPressed = false;
  uint32_t changedAt = 0;
};

ButtonState buttons[ROW_COUNT][COL_COUNT];
bool pressedNow[ROW_COUNT][COL_COUNT];
bool wasConnected = false;
uint32_t lastStatusAt = 0;
uint32_t volNextAt[2] = {0, 0};

void sendKeyboardKey(uint8_t key) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(50);
  Keyboard.releaseAll();
  delay(30);
}

void sendMediaKey(const uint8_t key[2]) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(50);
  Keyboard.releaseAll();
  delay(30);
}

void sendVolumeKey(const uint8_t key[2], char mark) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(90);                    // mas matagal na pindot para sigurado
  Keyboard.releaseAll();
  delay(40);
#if VOLUME_DIAG
  sendKeyboardKey(mark);
#endif
}

void sendButtonKey(uint8_t row, uint8_t col) {
  switch (row * COL_COUNT + col) {
    case 0:  sendKeyboardKey(KEY_F7); break;                     // BGV
    case 1:  sendKeyboardKey('1'); break;
    case 2:  sendKeyboardKey('2'); break;
    case 3:  sendKeyboardKey('3'); break;
    case 4:  sendKeyboardKey(KEY_F2); break;                     // Melody

    case 5:  sendVolumeKey(KEY_MEDIA_VOLUME_UP, 'U'); break;           // Vol+
    case 6:  sendKeyboardKey('4'); break;
    case 7:  sendKeyboardKey('5'); break;
    case 8:  sendKeyboardKey('6'); break;
    case 9:  sendKeyboardKey(KEY_F6); break;                     // Temp Up

    case 10: sendVolumeKey(KEY_MEDIA_VOLUME_DOWN, 'D'); break;         // Vol-
    case 11: sendKeyboardKey('7'); break;
    case 12: sendKeyboardKey('8'); break;
    case 13: sendKeyboardKey('9'); break;
    case 14: sendKeyboardKey(KEY_F5); break;                     // Temp Down

    case 15: sendMediaKey(KEY_MEDIA_NEXT_TRACK); break;          // Next Song
    case 16: sendMediaKey(KEY_MEDIA_STOP); break;                // Stop/Cancel
    case 17: sendKeyboardKey('0'); break;
    case 18: sendMediaKey(KEY_MEDIA_PLAY_PAUSE); break;          // Play/Pause
    case 19: sendKeyboardKey(KEY_RETURN); break;                 // Reserve

    case 20: sendKeyboardKey(KEY_LEFT_ARROW); break;
    case 21: sendKeyboardKey(KEY_UP_ARROW); break;
    case 22: sendKeyboardKey(KEY_RETURN); break;                 // Ok/Select
    case 23: sendKeyboardKey(KEY_DOWN_ARROW); break;
    case 24: sendKeyboardKey(KEY_RIGHT_ARROW); break;
  }
}

void scanMatrix() {
  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    for (uint8_t col = 0; col < COL_COUNT; ++col) {
      pressedNow[row][col] = false;
    }
  }
  for (uint8_t col = 0; col < COL_COUNT; ++col) {
    digitalWrite(colPins[col], LOW);
    pinMode(colPins[col], OUTPUT);
    delayMicroseconds(30);
    for (uint8_t row = 0; row < ROW_COUNT; ++row) {
      pressedNow[row][col] = digitalRead(rowPins[row]) == LOW;
    }
    pinMode(colPins[col], INPUT_PULLUP);
  }
}

void startAdvertisingNamed() {
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (!adv) return;
  adv->stop();
  adv->setName("VanlynOkeY");          // siguraduhing nasa advertising ang pangalan
  adv->enableScanResponse(true);
  adv->start();
}

void setup() {
  Serial.begin(115200);
  delay(100);

  Keyboard.begin();                    // Bluetooth muna, bago ang lahat
  delay(300);
  startAdvertisingNamed();

  for (uint8_t row = 0; row < ROW_COUNT; ++row) pinMode(rowPins[row], INPUT_PULLUP);
  for (uint8_t col = 0; col < COL_COUNT; ++col) pinMode(colPins[col], INPUT_PULLUP);

  // Kung may hawak na button pagkabukas, wag itong bilangin bilang pindot
  scanMatrix();
  for (uint8_t r = 0; r < ROW_COUNT; ++r) {
    for (uint8_t c = 0; c < COL_COUNT; ++c) {
      buttons[r][c].rawPressed = pressedNow[r][c];
      buttons[r][c].staPressed = pressedNow[r][c];
    }
  }

  Serial.println("BLUETOOTH: VanlynOkeY");
}

void loop() {
  scanMatrix();
  const uint32_t now = millis();
  const bool connected = Keyboard.isConnected();

  if (connected != wasConnected) {
    wasConnected = connected;
    Serial.println(connected ? "BLE connected" : "BLE disconnected");
    if (connected) {
      delay(300);
      Keyboard.releaseAll();     // linisin ang anumang naiwang "pressed" na key
    }
  }
  if (now - lastStatusAt >= 2000) {
    lastStatusAt = now;
    Serial.printf("BLE status: %s\n", connected ? "connected" : "not connected");
    if (!connected) {
      NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
      if (adv && !adv->isAdvertising()) {
        adv->start();                  // siguraduhing nakikita pa rin ang VanlynOkeY
        Serial.println("Advertising ulit");
      }
    }
  }

  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    for (uint8_t col = 0; col < COL_COUNT; ++col) {
      ButtonState &button = buttons[row][col];
      const bool isVol = (col == 0 && (row == 1 || row == 2));
      bool current = pressedNow[row][col];
      if (isVol && current) {
        // "Multo": kung 3 kanto ng isang parihaba ay pinipindot, ang pang-apat ay maaaring multo lang
        for (uint8_t r2 = 0; r2 < ROW_COUNT; ++r2) {
          for (uint8_t c2 = 0; c2 < COL_COUNT; ++c2) {
            if (r2 != row && c2 != col && pressedNow[row][c2] && pressedNow[r2][col] && pressedNow[r2][c2]) {
              current = false;
            }
          }
        }
      }

      if (current != button.rawPressed) {
        button.rawPressed = current;
        button.changedAt = now;
      }

      if (button.staPressed != button.rawPressed &&
          now - button.changedAt >= DEBOUNCE_MS) {
        button.staPressed = button.rawPressed;
        if (button.staPressed) {
          Serial.printf("Button: row %u, column %u; BLE %s\n", row + 1, col + 1,
                        connected ? "connected" : "not connected");
          if (connected) sendButtonKey(row, col);
          if (isVol) {
            Serial.println(row == 1 ? "VOL+ sent" : "VOL- sent");
            volNextAt[row - 1] = now + REPEAT_DELAY_MS;
          }
        }
      }
    }
  }

  // Hawak ang Vol+ / Vol- -> tuloy-tuloy ang pagbabago ng volume
  for (uint8_t v = 0; v < 2; ++v) {
    const uint8_t row = v + 1;
    if (connected && buttons[row][0].staPressed && volNextAt[v] != 0 &&
        (int32_t)(millis() - volNextAt[v]) >= 0) {
      sendButtonKey(row, 0);
      volNextAt[v] = millis() + REPEAT_RATE_MS;
    }
    if (!buttons[row][0].staPressed) volNextAt[v] = 0;
  }

  delay(5);
}
