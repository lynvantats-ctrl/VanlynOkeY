#include <BleKeyboard.h>
#include <NimBLEDevice.h>   // NimBLE lang (hindi Bluedroid)

BleKeyboard Keyboard("VanlynOkeY");

constexpr uint8_t ROW_COUNT = 5;
constexpr uint8_t COL_COUNT = 5;
constexpr uint32_t DEBOUNCE_MS = 30;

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

void sendKeyboardKey(uint8_t key) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(50);
  Keyboard.releaseAll();
  delay(50);
}

void sendMediaKey(const uint8_t key[2]) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(50);
  Keyboard.releaseAll();
  delay(50);
}

void sendButtonKey(uint8_t row, uint8_t col) {
  switch (row * COL_COUNT + col) {
    case 0:  sendKeyboardKey(KEY_TAB); break;                    // Move focus toward Settings
    case 1:  sendKeyboardKey('1'); break;
    case 2:  sendKeyboardKey('2'); break;
    case 3:  sendKeyboardKey('3'); break;
    case 4:  sendKeyboardKey(KEY_F2); break;                    // Melody

    case 5:  sendMediaKey(KEY_MEDIA_VOLUME_UP); break;           // Vol+
    case 6:  sendKeyboardKey('4'); break;
    case 7:  sendKeyboardKey('5'); break;
    case 8:  sendKeyboardKey('6'); break;
    case 9:  sendKeyboardKey(KEY_F3); break;                    // Temp+ in SongHub

    case 10: sendMediaKey(KEY_MEDIA_VOLUME_DOWN); break;        // Vol-
    case 11: sendKeyboardKey('7'); break;
    case 12: sendKeyboardKey('8'); break;
    case 13: sendKeyboardKey('9'); break;
    case 14: sendKeyboardKey(KEY_F4); break;                     // Temp- in SongHub

    case 15: sendMediaKey(KEY_MEDIA_NEXT_TRACK); break;          // Next Song
    case 16: sendMediaKey(KEY_MEDIA_STOP); break;                // Stop/Cancel
    case 17: sendKeyboardKey('0'); break;
    case 18: sendMediaKey(KEY_MEDIA_PLAY_PAUSE); break;          // Play/Pause
    case 19: sendKeyboardKey(KEY_RETURN); break;                 // Reserve / add selected music

    case 20: sendKeyboardKey(KEY_LEFT_ARROW); break;             // Left / settings navigation
    case 21: sendKeyboardKey(KEY_UP_ARROW); break;               // Up / settings navigation
    case 22: sendKeyboardKey(KEY_RETURN); break;                 // Select / OK
    case 23: sendKeyboardKey(KEY_DOWN_ARROW); break;             // Down / settings navigation
    case 24: sendKeyboardKey(KEY_RIGHT_ARROW); break;            // Right / settings navigation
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

void setup() {
  Serial.begin(115200);

  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    pinMode(rowPins[row], INPUT_PULLUP);
  }

  // Keep inactive matrix columns pulled high to avoid floating input paths.
  for (uint8_t col = 0; col < COL_COUNT; ++col) {
    pinMode(colPins[col], INPUT_PULLUP);
  }

  Keyboard.begin();
  delay(200);                         // hayaang magsimula ang BLE advertising
  Serial.print("Bluetooth MAC: ");
  Serial.println(NimBLEDevice::getAddress().toString().c_str());
}

void loop() {
  scanMatrix();
  const uint32_t now = millis();
  const bool connected = Keyboard.isConnected();

  if (connected != wasConnected) {
    wasConnected = connected;
    Serial.println(connected ? "BLE connected" : "BLE disconnected");
  }

  if (now - lastStatusAt >= 2000) {
    lastStatusAt = now;
    Serial.printf("BLE status: %s\n", connected ? "connected" : "not connected");
  }

  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    for (uint8_t col = 0; col < COL_COUNT; ++col) {
      ButtonState &button = buttons[row][col];
      const bool current = pressedNow[row][col];

      if (current != button.rawPressed) {
        button.rawPressed = current;
        button.changedAt = now;
      }

      if (button.staPressed != button.rawPressed &&
          now - button.changedAt >= DEBOUNCE_MS) {
        button.staPressed = button.rawPressed;
        if (button.staPressed) {
          Serial.printf("Button detected: row %u, column %u; BLE %s\n",
                        row + 1, col + 1, connected ? "connected" : "not connected");
          if (connected) {
            sendButtonKey(row, col);
          }
        }
      }
    }
  }

  delay(5);
}
