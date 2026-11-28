#include <Preferences.h>#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsClient.h>
#include <BleKeyboard.h>
#include <NimBLEDevice.h>

BleKeyboard Keyboard("VanlynOkeY");

// ---- WiFi hotspot ----
const char* AP_SSID = "VanlynOkeY";
const char* AP_PASS = "12345678";
WebServer server(80);

const char* LABELS[25] = {
  "BGV", "1", "2", "3", "Melody",
  "Vol+", "4", "5", "6", "Temp+",
  "Vol-", "7", "8", "9", "Temp-",
  "Next", "Stop/Cancel", "0", "Play/Pause", "Reserve",
  "Left", "Up", "Ok/Select", "Down", "Right"
};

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

// ---- Mode: Bluetooth o Wi-Fi. Pindutin ang Temp+ ng 3 segundo para lumipat ----
// Temp+ = row 2 (GPIO1) x column 5 (GPIO9)
bool wifiMode = false;                 // false = Bluetooth mode (default)
constexpr uint32_t LONG_PRESS_MS = 3000;   // gaano katagal pipindutin ang Temp+
uint32_t tempPressedAt = 0;
bool tempLongDone = false;
Preferences prefs;
volatile uint32_t eventSeq = 0;        // bilang ng button events (WiFi mode)
volatile int eventIdx = -1;            // huling button (0-24)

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
    case 9:  sendKeyboardKey('+'); break;                       // Temp+

    case 10: sendMediaKey(KEY_MEDIA_VOLUME_DOWN); break;        // Vol-
    case 11: sendKeyboardKey('7'); break;
    case 12: sendKeyboardKey('8'); break;
    case 13: sendKeyboardKey('9'); break;
    case 14: sendKeyboardKey('-'); break;                       // Temp-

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

// ---- Direct connect sa SongHub (WebSocket client) ----
// Ang SongHub ang server: ws://192.168.4.2:48083 (IP ng phone sa hotspot)
const char* SONGHUB_HOST = "192.168.4.2";
const uint16_t SONGHUB_PORT = 48083;
WebSocketsClient ws;

// Dito ilalagay ang eksaktong mensahe ng SongHub para sa bawat button (0-24).
// Kapag nullptr, ang default na ipapadala ay {"key":"<pangalan ng button>"}
const char* CUSTOM_MSG[25] = { nullptr };

String buildMessage(int i) {
  if (CUSTOM_MSG[i]) return String(CUSTOM_MSG[i]);
  return String("{\"key\":\"") + LABELS[i] + "\"}";
}

void wsEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      Serial.println("SongHub: CONNECTED");
      break;
    case WStype_DISCONNECTED:
      Serial.println("SongHub: disconnected");
      break;
    case WStype_TEXT:
      Serial.printf("SongHub says: %s\n", (char*)payload);   // para makita ang format
      break;
    default:
      break;
  }
}

QueueHandle_t evQueue = nullptr;

void recordEvent(int i) {
  eventIdx = i;
  eventSeq++;
  if (evQueue) xQueueSend(evQueue, &i, 0);   // ipapadala ng network task sa SongHub
}

// Network task: hiwalay sa button scanning para hindi mabara ang mga button
// kapag naghihintay ang koneksyon sa SongHub.
void netTask(void*) {
  bool wsStarted = false;
  uint32_t lastInfo = 0;
  for (;;) {
    server.handleClient();

    const int stations = WiFi.softAPgetStationNum();
    if (stations > 0) {
      if (!wsStarted) {
        ws.begin(SONGHUB_HOST, SONGHUB_PORT, "/");
        ws.onEvent(wsEvent);
        ws.setReconnectInterval(2000);
        wsStarted = true;
        Serial.println("May phone na nakakonekta sa hotspot. Kumokonekta sa SongHub...");
      }
      ws.loop();
    } else if (wsStarted) {
      ws.disconnect();
      wsStarted = false;
      Serial.println("Walang phone sa hotspot.");
    }

    int idx;
    while (xQueueReceive(evQueue, &idx, 0) == pdTRUE) {
      if (wsStarted && ws.isConnected()) {
        String m = buildMessage(idx);
        ws.sendTXT(m);
        Serial.printf("Sent to SongHub: %s\n", m.c_str());
      } else {
        Serial.println("Hindi pa nakakonekta sa SongHub - hindi naipadala.");
      }
    }

    if (millis() - lastInfo > 5000) {
      lastInfo = millis();
      Serial.printf("WiFi stations: %d, SongHub: %s\n", stations,
                    (wsStarted && ws.isConnected()) ? "connected" : "not connected");
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

String buildPage() {
  String h = F("<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>VanlynOkeY</title><style>body{font-family:sans-serif;background:#111;color:#fff;text-align:center}"
    ".g{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;padding:8px}"
    "button{padding:16px 2px;font-size:13px;border:0;border-radius:8px;background:#ff4500;color:#fff}"
    "button:active{background:#0af}</style></head><body><h3>VanlynOkeY Remote</h3><p>Wi-Fi Mode</p><div class=g>");
  for (int i = 0; i < 25; i++) {
    h += "<button onclick=\"fetch('/k?i=" + String(i) + "')\">" + LABELS[i] + "</button>";
  }
  h += "</div></body></html>";
  return h;
}

void sendJson(const String& body) {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", body);
}

void handleKey() {
  if (server.hasArg("i")) {
    int i = server.arg("i").toInt();
    if (i >= 0 && i < 25) recordEvent(i);
  }
  sendJson("{\"ok\":true}");
}

void handleEvent() {
  String b = "{\"seq\":" + String(eventSeq) + ",\"idx\":" + String(eventIdx);
  if (eventIdx >= 0 && eventIdx < 25) b += ",\"name\":\"" + String(LABELS[eventIdx]) + "\"";
  b += "}";
  sendJson(b);
}

void switchMode() {
  prefs.begin("vanlyn", false);
  prefs.putBool("wifi", !wifiMode);      // tandaan ang bagong mode
  prefs.end();
  Serial.println(wifiMode ? "Lilipat sa BLUETOOTH mode..." : "Lilipat sa WI-FI mode...");
  delay(300);
  ESP.restart();
}

void dispatchButton(uint8_t row, uint8_t col) {
  if (wifiMode) {
    recordEvent(row * COL_COUNT + col);
  } else if (Keyboard.isConnected()) {
    sendButtonKey(row, col);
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

  // Huling ginamit na mode (Bluetooth ang default)
  prefs.begin("vanlyn", true);
  wifiMode = prefs.getBool("wifi", false);
  prefs.end();

  // Kung may hawak pang button pagkabukas (hal. Temp+ pagkatapos lumipat), wag itong bilangin
  scanMatrix();
  for (uint8_t r = 0; r < ROW_COUNT; ++r) {
    for (uint8_t c = 0; c < COL_COUNT; ++c) {
      buttons[r][c].rawPressed = pressedNow[r][c];
      buttons[r][c].staPressed = pressedNow[r][c];
    }
  }

  if (wifiMode) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);      // IP: 192.168.4.1
    server.on("/", []() { server.send(200, "text/html", buildPage()); });
    server.on("/k", handleKey);
    server.on("/event", handleEvent);
    server.on("/status", []() { sendJson("{\"mode\":\"wifi\"}"); });
    server.begin();
    evQueue = xQueueCreate(16, sizeof(int));
    xTaskCreate(netTask, "net", 8192, nullptr, 1, nullptr);   // kusang kokonekta sa SongHub
    Serial.print("WI-FI MODE. AP IP: ");
    Serial.println(WiFi.softAPIP());
  } else {
    Keyboard.begin();
    Serial.println("BLUETOOTH MODE");
    Serial.print("Bluetooth MAC: ");
    Serial.println(NimBLEDevice::getAddress().toString().c_str());
  }
}

void loop() {
  scanMatrix();
  const uint32_t now = millis();
  const bool connected = wifiMode ? true : Keyboard.isConnected();

  if (!wifiMode) {
    if (connected != wasConnected) {
      wasConnected = connected;
      Serial.println(connected ? "BLE connected" : "BLE disconnected");
    }
    if (now - lastStatusAt >= 2000) {
      lastStatusAt = now;
      Serial.printf("BLE status: %s\n", connected ? "connected" : "not connected");
    }
  }

  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    for (uint8_t col = 0; col < COL_COUNT; ++col) {
      ButtonState &button = buttons[row][col];
      const bool current = pressedNow[row][col];
      const bool isTemp = (row == 1 && col == 4);   // Temp+

      if (current != button.rawPressed) {
        button.rawPressed = current;
        button.changedAt = now;
      }

      if (button.staPressed != button.rawPressed &&
          now - button.changedAt >= DEBOUNCE_MS) {
        button.staPressed = button.rawPressed;
        if (button.staPressed) {
          Serial.printf("Button detected: row %u, column %u; %s\n",
                        row + 1, col + 1, wifiMode ? "WiFi" : (connected ? "BLE connected" : "BLE not connected"));
          if (isTemp) {
            tempPressedAt = now;        // hintayin kung maikli o mahaba ang pindot
            tempLongDone = false;
          } else {
            dispatchButton(row, col);
          }
        } else if (isTemp) {
          // Maikling pindot lang ang Temp+ = normal na Temp+
          if (!tempLongDone && tempPressedAt && now - tempPressedAt < LONG_PRESS_MS) {
            dispatchButton(row, col);
          }
          tempPressedAt = 0;
        }
      }
    }
  }

  // Temp+ hawak ng 3 segundo -> lipat ng mode
  if (buttons[1][4].staPressed && tempPressedAt && !tempLongDone &&
      now - tempPressedAt >= LONG_PRESS_MS) {
    tempLongDone = true;
    switchMode();
  }

  delay(5);
}
(now - lastStatusAt >= 2000) {
      lastStatusAt = now;
      Serial.printf("BLE status: %s\n", connected ? "connected" : "not connected");
    }
  }

  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    for (uint8_t col = 0; col < COL_COUNT; ++col) {
      ButtonState &button = buttons[row][col];
      const bool current = pressedNow[row][col];
      const bool isTemp = (row == 1 && col == 4);   // Temp+

      if (current != button.rawPressed) {
        button.rawPressed = current;
        button.changedAt = now;
      }

      if (button.staPressed != button.rawPressed &&
          now - button.changedAt >= DEBOUNCE_MS) {
        button.staPressed = button.rawPressed;
        if (button.staPressed) {
          Serial.printf("Button detected: row %u, column %u; %s\n",
                        row + 1, col + 1, wifiMode ? "WiFi" : (connected ? "BLE connected" : "BLE not connected"));
          if (isTemp) {
            tempPressedAt = now;        // hintayin kung maikli o mahaba ang pindot
            tempLongDone = false;
          } else {
            dispatchButton(row, col);
          }
        } else if (isTemp) {
          // Maikling pindot lang ang Temp+ = normal na Temp+
          if (!tempLongDone && tempPressedAt && now - tempPressedAt < LONG_PRESS_MS) {
            dispatchButton(row, col);
          }
          tempPressedAt = 0;
        }
      }
    }
  }

  // Temp+ hawak ng 3 segundo -> lipat ng mode
  if (buttons[1][4].staPressed && tempPressedAt && !tempLongDone &&
      now - tempPressedAt >= LONG_PRESS_MS) {
    tempLongDone = true;
    switchMode();
  }

  delay(5);
}#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsClient.h>
#include <BleKeyboard.h>
#include <NimBLEDevice.h>

BleKeyboard Keyboard("VanlynOkeY");

// ---- WiFi hotspot ----
const char* AP_SSID = "VanlynOkeY";
const char* AP_PASS = "12345678";
WebServer server(80);

const char* LABELS[25] = {
  "BGV", "1", "2", "3", "Melody",
  "Vol+", "4", "5", "6", "Temp+",
  "Vol-", "7", "8", "9", "Temp-",
  "Next", "Stop/Cancel", "0", "Play/Pause", "Reserve",
  "Left", "Up", "Ok/Select", "Down", "Right"
};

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

// ---- Mode: Bluetooth o Wi-Fi. Pindutin ang Temp+ ng 3 segundo para lumipat ----
// Temp+ = row 2 (GPIO1) x column 5 (GPIO9)
bool wifiMode = false;                 // false = Bluetooth mode (default)
constexpr uint32_t LONG_PRESS_MS = 3000;   // gaano katagal pipindutin ang Temp+
uint32_t tempPressedAt = 0;
bool tempLongDone = false;
Preferences prefs;
volatile uint32_t eventSeq = 0;        // bilang ng button events (WiFi mode)
volatile int eventIdx = -1;            // huling button (0-24)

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
    case 9:  sendKeyboardKey('+'); break;                       // Temp+

    case 10: sendMediaKey(KEY_MEDIA_VOLUME_DOWN); break;        // Vol-
    case 11: sendKeyboardKey('7'); break;
    case 12: sendKeyboardKey('8'); break;
    case 13: sendKeyboardKey('9'); break;
    case 14: sendKeyboardKey('-'); break;                       // Temp-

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

// ---- Direct connect sa SongHub (WebSocket client) ----
// Ang SongHub ang server: ws://192.168.4.2:48083 (IP ng phone sa hotspot)
const char* SONGHUB_HOST = "192.168.4.2";
const uint16_t SONGHUB_PORT = 48083;
WebSocketsClient ws;

// Dito ilalagay ang eksaktong mensahe ng SongHub para sa bawat button (0-24).
// Kapag nullptr, ang default na ipapadala ay {"key":"<pangalan ng button>"}
const char* CUSTOM_MSG[25] = { nullptr };

String buildMessage(int i) {
  if (CUSTOM_MSG[i]) return String(CUSTOM_MSG[i]);
  return String("{\"key\":\"") + LABELS[i] + "\"}";
}

void wsEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      Serial.println("SongHub: CONNECTED");
      break;
    case WStype_DISCONNECTED:
      Serial.println("SongHub: disconnected");
      break;
    case WStype_TEXT:
      Serial.printf("SongHub says: %s\n", (char*)payload);   // para makita ang format
      break;
    default:
      break;
  }
}

QueueHandle_t evQueue = nullptr;

void recordEvent(int i) {
  eventIdx = i;
  eventSeq++;
  if (evQueue) xQueueSend(evQueue, &i, 0);   // ipapadala ng network task sa SongHub
}

// Network task: hiwalay sa button scanning para hindi mabara ang mga button
// kapag naghihintay ang koneksyon sa SongHub.
void netTask(void*) {
  bool wsStarted = false;
  uint32_t lastInfo = 0;
  for (;;) {
    server.handleClient();

    const int stations = WiFi.softAPgetStationNum();
    if (stations > 0) {
      if (!wsStarted) {
        ws.begin(SONGHUB_HOST, SONGHUB_PORT, "/");
        ws.onEvent(wsEvent);
        ws.setReconnectInterval(2000);
        wsStarted = true;
        Serial.println("May phone na nakakonekta sa hotspot. Kumokonekta sa SongHub...");
      }
      ws.loop();
    } else if (wsStarted) {
      ws.disconnect();
      wsStarted = false;
      Serial.println("Walang phone sa hotspot.");
    }

    int idx;
    while (xQueueReceive(evQueue, &idx, 0) == pdTRUE) {
      if (wsStarted && ws.isConnected()) {
        String m = buildMessage(idx);
        ws.sendTXT(m);
        Serial.printf("Sent to SongHub: %s\n", m.c_str());
      } else {
        Serial.println("Hindi pa nakakonekta sa SongHub - hindi naipadala.");
      }
    }

    if (millis() - lastInfo > 5000) {
      lastInfo = millis();
      Serial.printf("WiFi stations: %d, SongHub: %s\n", stations,
                    (wsStarted && ws.isConnected()) ? "connected" : "not connected");
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

String buildPage() {
  String h = F("<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>VanlynOkeY</title><style>body{font-family:sans-serif;background:#111;color:#fff;text-align:center}"
    ".g{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;padding:8px}"
    "button{padding:16px 2px;font-size:13px;border:0;border-radius:8px;background:#ff4500;color:#fff}"
    "button:active{background:#0af}</style></head><body><h3>VanlynOkeY Remote</h3><p>Wi-Fi Mode</p><div class=g>");
  for (int i = 0; i < 25; i++) {
    h += "<button onclick=\"fetch('/k?i=" + String(i) + "')\">" + LABELS[i] + "</button>";
  }
  h += "</div></body></html>";
  return h;
}

void sendJson(const String& body) {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", body);
}

void handleKey() {
  if (server.hasArg("i")) {
    int i = server.arg("i").toInt();
    if (i >= 0 && i < 25) recordEvent(i);
  }
  sendJson("{\"ok\":true}");
}

void handleEvent() {
  String b = "{\"seq\":" + String(eventSeq) + ",\"idx\":" + String(eventIdx);
  if (eventIdx >= 0 && eventIdx < 25) b += ",\"name\":\"" + String(LABELS[eventIdx]) + "\"";
  b += "}";
  sendJson(b);
}

void switchMode() {
  prefs.begin("vanlyn", false);
  prefs.putBool("wifi", !wifiMode);      // tandaan ang bagong mode
  prefs.end();
  Serial.println(wifiMode ? "Lilipat sa BLUETOOTH mode..." : "Lilipat sa WI-FI mode...");
  delay(300);
  ESP.restart();
}

void dispatchButton(uint8_t row, uint8_t col) {
  if (wifiMode) {
    recordEvent(row * COL_COUNT + col);
  } else if (Keyboard.isConnected()) {
    sendButtonKey(row, col);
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

  // Huling ginamit na mode (Bluetooth ang default)
  prefs.begin("vanlyn", true);
  wifiMode = prefs.getBool("wifi", false);
  prefs.end();

  // Kung may hawak pang button pagkabukas (hal. Temp+ pagkatapos lumipat), wag itong bilangin
  scanMatrix();
  for (uint8_t r = 0; r < ROW_COUNT; ++r) {
    for (uint8_t c = 0; c < COL_COUNT; ++c) {
      buttons[r][c].rawPressed = pressedNow[r][c];
      buttons[r][c].staPressed = pressedNow[r][c];
    }
  }

  if (wifiMode) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);      // IP: 192.168.4.1
    server.on("/", []() { server.send(200, "text/html", buildPage()); });
    server.on("/k", handleKey);
    server.on("/event", handleEvent);
    server.on("/status", []() { sendJson("{\"mode\":\"wifi\"}"); });
    server.begin();
    evQueue = xQueueCreate(16, sizeof(int));
    xTaskCreate(netTask, "net", 8192, nullptr, 1, nullptr);   // kusang kokonekta sa SongHub
    Serial.print("WI-FI MODE. AP IP: ");
    Serial.println(WiFi.softAPIP());
  } else {
    Keyboard.begin();
    Serial.println("BLUETOOTH MODE");
    Serial.print("Bluetooth MAC: ");
    Serial.println(NimBLEDevice::getAddress().toString().c_str());
  }
}

void loop() {
  scanMatrix();
  const uint32_t now = millis();
  const bool connected = wifiMode ? true : Keyboard.isConnected();

  if (!wifiMode) {
    if (connected != wasConnected) {
      wasConnected = connected;
      Serial.println(connected ? "BLE connected" : "BLE disconnected");
    }
    if (now - lastStatusAt >= 2000) {
      lastStatusAt = now;
      Serial.printf("BLE status: %s\n", connected ? "connected" : "not connected");
    }
  }

  for (uint8_t row = 0; row < ROW_COUNT; ++row) {
    for (uint8_t col = 0; col < COL_COUNT; ++col) {
      ButtonState &button = buttons[row][col];
      const bool current = pressedNow[row][col];
      const bool isTemp = (row == 1 && col == 4);   // Temp+

      if (current != button.rawPressed) {
        button.rawPressed = current;
        button.changedAt = now;
      }

      if (button.staPressed != button.rawPressed &&
          now - button.changedAt >= DEBOUNCE_MS) {
        button.staPressed = button.rawPressed;
        if (button.staPressed) {
          Serial.printf("Button detected: row %u, column %u; %s\n",
                        row + 1, col + 1, wifiMode ? "WiFi" : (connected ? "BLE connected" : "BLE not connected"));
          if (isTemp) {
            tempPressedAt = now;        // hintayin kung maikli o mahaba ang pindot
            tempLongDone = false;
          } else {
            dispatchButton(row, col);
          }
        } else if (isTemp) {
          // Maikling pindot lang ang Temp+ = normal na Temp+
          if (!tempLongDone && tempPressedAt && now - tempPressedAt < LONG_PRESS_MS) {
            dispatchButton(row, col);
          }
          tempPressedAt = 0;
        }
      }
    }
  }

  // Temp+ hawak ng 3 segundo -> lipat ng mode
  if (buttons[1][4].staPressed && tempPressedAt && !tempLongDone &&
      now - tempPressedAt >= LONG_PRESS_MS) {
    tempLongDone = true;
    switchMode();
  }

  delay(5);
}
gDone && tempPressedAt && now - tempPressedAt < LONG_PRESS_MS) {
            dispatchButton(row, col);
          }
          tempPressedAt = 0;
        }
      }
    }
  }

  // Temp+ hawak ng 3 segundo -> lipat ng mode
  if (buttons[1][4].staPressed && tempPressedAt && !tempLongDone &&
      now - tempPressedAt >= LONG_PRESS_MS) {
    tempLongDone = true;
    switchMode();
  }

  delay(5);
}
