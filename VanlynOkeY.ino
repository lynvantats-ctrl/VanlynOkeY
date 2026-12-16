#include <Arduino.h>
#include <BleKeyboard.h>
#include <WiFi.h>
#include <WebServer.h>

// ===================== USER CONFIGURATION =====================

// Optional Wi-Fi station. Leave SSID blank to use AP-only mode.
const char *WIFI_SSID = "";
const char *WIFI_PASSWORD = "";

// Default configuration/web-remote access point:
// SSID: VanlynOkeY
// Password: karaoke123
// Address: http://192.168.4.1
const char *AP_SSID = "VanlynOkeY";
const char *AP_PASSWORD = "karaoke123";

constexpr uint32_t MULTITAP_TIMEOUT_MS = 700;
constexpr uint32_t DEBOUNCE_MS = 25;

// ===================== KEYPAD HARDWARE =====================

constexpr uint8_t ROW_COUNT = 5;
constexpr uint8_t COL_COUNT = 5;

const uint8_t ROW_PINS[ROW_COUNT] = {0, 1, 2, 3, 4};
const uint8_t COL_PINS[COL_COUNT] = {5, 6, 7, 8, 9};

enum KeyId : uint8_t {
  BGV, K1, K2, K3, MELODY,
  VOL_UP, K4, K5, K6, TEMP_UP,
  VOL_DOWN, K7, K8, K9, TEMP_DOWN,
  NEXT_SONG, STOP_KEY, K0, PLAY_PAUSE, RESERVE,
  LEFT_KEY, UP_KEY, OK_KEY, DOWN_KEY, RIGHT_KEY,
  KEY_COUNT
};

// Physical matrix order: R1C1 through R5C5.
const uint8_t KEY_AT[KEY_COUNT] = {
  BGV,       K1,   K2,   K3,   MELODY,
  VOL_UP,    K4,   K5,   K6,   TEMP_UP,
  VOL_DOWN,  K7,   K8,   K9,   TEMP_DOWN,
  NEXT_SONG, STOP_KEY, K0, PLAY_PAUSE, RESERVE,
  LEFT_KEY,  UP_KEY, OK_KEY, DOWN_KEY, RIGHT_KEY
};

const char *const KEY_LABELS[KEY_COUNT] = {
  "BGV", "1", "2", "3", "Melody",
  "Vol+", "4", "5", "6", "Temp+",
  "Vol-", "7", "8", "9", "Temp-",
  "Next", "STOP / Delete", "0", "Play/Pause", "Reserve",
  "Left", "Up", "OK", "Down", "Right"
};

// ===================== GLOBAL OBJECTS/STATE =====================

BleKeyboard bleKeyboard("VanlynOkeY", "J&E", 100);
WebServer server(80);

bool rawState[KEY_COUNT] = {};
bool stableState[KEY_COUNT] = {};
uint32_t rawChangedAt[KEY_COUNT] = {};

struct PendingTap {
  bool active;
  uint8_t key;
  uint8_t count;
  uint32_t lastMs;
};

PendingTap pending = {false, 0, 0, 0};
String lastEvent = "Booting";

// ===================== OUTPUT HELPERS =====================

void logEvent(const String &text) {
  lastEvent = text;
  Serial.println(text);
}

void sendKeyboardCode(uint8_t code, const char *label) {
  const bool connected = bleKeyboard.isConnected();

  if (connected) {
    bleKeyboard.write(code);
  }

  logEvent(String(connected ? "Sent: " : "BLE offline: ") + label);
}

void sendMediaReport(const MediaKeyReport &report, const char *label) {
  const bool connected = bleKeyboard.isConnected();

  if (connected) {
    bleKeyboard.write(report);
  }

  logEvent(String(connected ? "Sent: " : "BLE offline: ") + label);
}

void sendCharacter(char c) {
  const bool connected = bleKeyboard.isConnected();

  if (connected) {
    bleKeyboard.write(static_cast<uint8_t>(c));
  }

  const String shown = (c == ' ') ? String("SPACE") : String(c);
  logEvent(String(connected ? "Sent: " : "BLE offline: ") + shown);
}

// ===================== MULTI-TAP =====================

bool isMultiTapKey(uint8_t key) {
  switch (key) {
    case K1:
    case K2:
    case K3:
    case K4:
    case K5:
    case K6:
    case K7:
    case K8:
    case K9:
    case K0:
    case STOP_KEY:
      return true;
    default:
      return false;
  }
}

const char *multiTapCharacters(uint8_t key) {
  switch (key) {
    case K1: return "1ABC";
    case K2: return "2DEF";
    case K3: return "3GHI";
    case K4: return "4JKL";
    case K5: return "5MNO";
    case K6: return "6PQR";
    case K7: return "7STU";
    case K8: return "8VWX";
    case K9: return "9YZ";
    case K0: return "0 ";
    default: return nullptr;
  }
}

void commitPendingTap() {
  if (!pending.active) {
    return;
  }

  const uint8_t key = pending.key;
  const uint8_t count = pending.count;
  pending.active = false;

  if (key == STOP_KEY) {
    sendMediaReport(KEY_MEDIA_STOP, "STOP");
    return;
  }

  const char *characters = multiTapCharacters(key);
  if (characters == nullptr || count == 0) {
    return;
  }

  const size_t length = strlen(characters);
  sendCharacter(characters[(count - 1) % length]);
}

void pressMultiTapKey(uint8_t key, uint32_t now) {
  const bool continuing =
      pending.active &&
      pending.key == key &&
      static_cast<uint32_t>(now - pending.lastMs) <= MULTITAP_TIMEOUT_MS;

  if (continuing) {
    // Second STOP press within 700 ms selects DELETE.
    if (key == STOP_KEY && pending.count == 1) {
      pending.active = false;
      sendKeyboardCode(KEY_BACKSPACE, "DELETE");
      return;
    }

    if (pending.count < 255) {
      pending.count++;
    }

    pending.lastMs = now;
    logEvent(
        String("Multi-tap: ") + KEY_LABELS[key] +
        " x" + String(pending.count)
    );
    return;
  }

  // Confirm the previous character before starting another key.
  if (pending.active) {
    commitPendingTap();
  }

  pending.active = true;
  pending.key = key;
  pending.count = 1;
  pending.lastMs = now;

  logEvent(String("Multi-tap: ") + KEY_LABELS[key] + " x1");
}

void updatePendingTap(uint32_t now) {
  if (
      pending.active &&
      static_cast<uint32_t>(now - pending.lastMs) >= MULTITAP_TIMEOUT_MS
  ) {
    commitPendingTap();
  }
}

// ===================== DIRECT BUTTON FUNCTIONS =====================

void performDirectKey(uint8_t key) {
  switch (key) {
    case VOL_UP:
      sendMediaReport(KEY_MEDIA_VOLUME_UP, "Volume Up");
      break;

    case VOL_DOWN:
      sendMediaReport(KEY_MEDIA_VOLUME_DOWN, "Volume Down");
      break;

    case TEMP_UP:
      sendKeyboardCode(KEY_F6, "Tempo Up / F6");
      break;

    case TEMP_DOWN:
      sendKeyboardCode(KEY_F5, "Tempo Down / F5");
      break;

    case NEXT_SONG:
      sendMediaReport(KEY_MEDIA_NEXT_TRACK, "Next Song");
      break;

    case PLAY_PAUSE:
      sendMediaReport(KEY_MEDIA_PLAY_PAUSE, "Play/Pause");
      break;

    case LEFT_KEY:
      sendKeyboardCode(KEY_LEFT_ARROW, "Left Arrow");
      break;

    case UP_KEY:
      sendKeyboardCode(KEY_UP_ARROW, "Up Arrow");
      break;

    case OK_KEY:
      sendKeyboardCode(KEY_RETURN, "OK / Enter");
      break;

    case DOWN_KEY:
      sendKeyboardCode(KEY_DOWN_ARROW, "Down Arrow");
      break;

    case RIGHT_KEY:
      sendKeyboardCode(KEY_RIGHT_ARROW, "Right Arrow");
      break;

    // These functions were not specified in the original layout.
    // Default shortcuts are provided and can be changed here.
    case BGV:
      sendKeyboardCode(KEY_F1, "BGV / F1");
      break;

    case MELODY:
      sendKeyboardCode(KEY_F2, "Melody / F2");
      break;

    case RESERVE:
      logEvent("Reserve: no function assigned");
      break;

    default:
      break;
  }
}

void handleKeyPress(uint8_t key) {
  if (key >= KEY_COUNT) {
    return;
  }

  if (isMultiTapKey(key)) {
    pressMultiTapKey(key, millis());
    return;
  }

  if (pending.active) {
    commitPendingTap();
  }

  performDirectKey(key);
}

// ===================== MATRIX SCANNER =====================

void scanMatrix() {
  const uint32_t now = millis();

  for (uint8_t row = 0; row < ROW_COUNT; row++) {
    digitalWrite(ROW_PINS[row], LOW);
    delayMicroseconds(5);

    for (uint8_t col = 0; col < COL_COUNT; col++) {
      const uint8_t index = row * COL_COUNT + col;
      const bool pressed = digitalRead(COL_PINS[col]) == LOW;

      if (pressed != rawState[index]) {
        rawState[index] = pressed;
        rawChangedAt[index] = now;
      }

      if (
          stableState[index] != rawState[index] &&
          static_cast<uint32_t>(now - rawChangedAt[index]) >= DEBOUNCE_MS
      ) {
        stableState[index] = rawState[index];

        // Trigger once when pressed, not continuously while held.
        if (stableState[index]) {
          handleKeyPress(KEY_AT[index]);
        }
      }
    }

    digitalWrite(ROW_PINS[row], HIGH);
  }
}

// ===================== WI-FI WEB REMOTE =====================

const char PAGE_HEAD[] PROGMEM = R"rawliteral(
<!doctype html>
<html>
<head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>VanlynOkeY</title>
<style>
body{font-family:sans-serif;max-width:720px;margin:auto;padding:14px;background:#111;color:#eee}
.grid{display:grid;grid-template-columns:repeat(5,1fr);gap:7px}
.key{display:block;padding:15px 2px;text-align:center;background:#2864a8;color:white;
text-decoration:none;border-radius:7px;font-size:13px}
.key:active{background:#48a0ef}
.status{line-height:1.6}
</style>
</head>
<body>
<h2>VanlynOkeY</h2>
)rawliteral";

void handleRoot() {
  String html = FPSTR(PAGE_HEAD);
  html.reserve(6000);

  html += "<div class='status'>BLE: ";
  html += bleKeyboard.isConnected()
              ? "Connected"
              : "Advertising / not connected";
  html += "<br>AP address: ";
  html += WiFi.softAPIP().toString();

  if (WiFi.status() == WL_CONNECTED) {
    html += "<br>Station address: ";
    html += WiFi.localIP().toString();
  }

  html += "<br>Last event: ";
  html += lastEvent;
  html += "</div><hr><div class='grid'>";

  for (uint8_t i = 0; i < KEY_COUNT; i++) {
    html += "<a class='key' href='/key?k=";
    html += String(i);
    html += "'>";
    html += KEY_LABELS[i];
    html += "</a>";
  }

  html += "</div><p>Multi-tap timeout: 700 ms</p></body></html>";
  server.send(200, "text/html; charset=utf-8", html);
}

void handleWebKey() {
  if (!server.hasArg("k")) {
    server.send(400, "text/plain", "Missing key");
    return;
  }

  const long requestedKey = server.arg("k").toInt();

  if (requestedKey < 0 || requestedKey >= KEY_COUNT) {
    server.send(400, "text/plain", "Invalid key");
    return;
  }

  handleKeyPress(static_cast<uint8_t>(requestedKey));

  server.sendHeader("Location", "/");
  server.send(303, "text/plain", "OK");
}

void startWiFi() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASSWORD);

  if (WIFI_SSID[0] != '\0') {
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    const uint32_t started = millis();
    while (
        WiFi.status() != WL_CONNECTED &&
        static_cast<uint32_t>(millis() - started) < 6000
    ) {
      delay(100);
    }
  }

  server.on("/", handleRoot);
  server.on("/key", handleWebKey);
  server.onNotFound([]() {
    server.send(404, "text/plain", "Not found");
  });
  server.begin();

  Serial.print("AP IP address: ");
  Serial.println(WiFi.softAPIP());

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Station IP address: ");
    Serial.println(WiFi.localIP());
  }
}

// ===================== ARDUINO ENTRY POINTS =====================

void setup() {
  Serial.begin(115200);
  delay(150);

  for (uint8_t row = 0; row < ROW_COUNT; row++) {
    digitalWrite(ROW_PINS[row], HIGH);
    pinMode(ROW_PINS[row], OUTPUT);
  }

  for (uint8_t col = 0; col < COL_COUNT; col++) {
    pinMode(COL_PINS[col], INPUT_PULLUP);
  }

  bleKeyboard.begin();
  startWiFi();

  logEvent("Ready");
}

void loop() {
  server.handleClient();
  updatePendingTap(millis());
  scanMatrix();
  delay(1);
}
