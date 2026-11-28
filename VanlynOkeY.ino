// VanlynOkeY - 5x5 matrix remote keyboard
// Board: ESP32C3 Dev Module (ESP32-C3 Super Mini)
// Libraries: "ESP32 BLE Keyboard" by wakwak-koba (NimBLE version)
//            + NimBLE-Arduino (installed as dependency)

#include <WiFi.h>
#include <WebServer.h>
#include <BleKeyboard.h>

#define DEV_NAME  "VanlynOkeY"
#define AP_SSID   "VanlynOkeY"
#define AP_PASS   "12345678"

BleKeyboard bleKeyboard(DEV_NAME, "Vanlyn", 100);
WebServer server(80);

// Rows (driven)  = GPIO0..GPIO4
// Cols (sensed)  = GPIO5..GPIO9
const uint8_t ROWS[5] = {0, 1, 2, 3, 4};
const uint8_t COLS[5] = {5, 6, 7, 8, 9};

// Layout from diagram (row-major, index = row*5 + col)
const char* LABELS[25] = {
  "BGV", "1", "2", "3", "Melody",
  "Vol+", "4", "5", "6", "Temp+",
  "Vol-", "7", "8", "9", "Temp-",
  "Next", "Stop/Cancel", "0", "Play/Pause", "Reserve",
  "Left", "Up", "Ok/Select", "Down", "Right"
};

struct KeyDef { uint8_t key; const MediaKeyReport* media; };

const KeyDef MAP[25] = {
  {KEY_F1, 0}, {'1', 0}, {'2', 0}, {'3', 0}, {KEY_F2, 0},
  {0, &KEY_MEDIA_VOLUME_UP}, {'4', 0}, {'5', 0}, {'6', 0}, {KEY_F3, 0},
  {0, &KEY_MEDIA_VOLUME_DOWN}, {'7', 0}, {'8', 0}, {'9', 0}, {KEY_F4, 0},
  {0, &KEY_MEDIA_NEXT_TRACK}, {0, &KEY_MEDIA_STOP}, {'0', 0}, {0, &KEY_MEDIA_PLAY_PAUSE}, {0, 0}, {0, &KEY_MEDIA_RESERVE),
  {KEY_LEFT_ARROW, 0}, {KEY_UP_ARROW, 0}, {KEY_RETURN, 0}, {KEY_DOWN_ARROW, 0}, {KEY_RIGHT_ARROW, 0}
};

bool state[25] = {false};
uint8_t stable[25] = {0};

void sendKey(int i, bool down) {
  if (!bleKeyboard.isConnected()) return;
  const KeyDef& k = MAP[i];
  if (i == 19) {                     // Reserve button: tina-type ang salitang "Reserve"
    if (down) bleKeyboard.print("Reserve");
    return;
  }
  if (k.media) { down ? bleKeyboard.press(*k.media) : bleKeyboard.release(*k.media); }
  else         { down ? bleKeyboard.press(k.key)    : bleKeyboard.release(k.key); }
}

void scanMatrix() {
  for (int r = 0; r < 5; r++) {
    pinMode(ROWS[r], OUTPUT);
    digitalWrite(ROWS[r], LOW);
    delayMicroseconds(30);
    for (int c = 0; c < 5; c++) {
      int i = r * 5 + c;
      bool pressed = (digitalRead(COLS[c]) == LOW);
      if (pressed != state[i]) {
        if (++stable[i] >= 3) {          // simple debounce
          state[i] = pressed;
          stable[i] = 0;
          sendKey(i, pressed);
        }
      } else stable[i] = 0;
    }
    pinMode(ROWS[r], INPUT);             // high-Z
  }
}

// ---------- Web remote ----------
String page() {
  String h = F("<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>VanlynOkeY</title><style>body{font-family:sans-serif;background:#111;color:#fff;text-align:center}"
    ".g{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;padding:8px}"
    "button{padding:16px 2px;font-size:13px;border:0;border-radius:8px;background:#ff4500;color:#fff}"
    "button:active{background:#0af}</style></head><body><h3>VanlynOkeY Remote</h3>");
  h += "<p>BLE: ";
  h += bleKeyboard.isConnected() ? "Connected" : "Not connected";
  h += "</p><div class=g>";
  for (int i = 0; i < 25; i++) {
    h += "<button onclick=\"fetch('/k?i=" + String(i) + "')\">" + LABELS[i] + "</button>";
  }
  h += "</div></body></html>";
  return h;
}

void handleKey() {
  if (server.hasArg("i")) {
    int i = server.arg("i").toInt();
    if (i >= 0 && i < 25) { sendKey(i, true); delay(40); sendKey(i, false); }
  }
  server.send(200, "text/plain", "ok");
}

void setup() {
  for (int c = 0; c < 5; c++) pinMode(COLS[c], INPUT_PULLUP);
  for (int r = 0; r < 5; r++) pinMode(ROWS[r], INPUT);

  bleKeyboard.begin();

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);   // IP: 192.168.4.1

  server.on("/", []() { server.send(200, "text/html", page()); });
  server.on("/k", handleKey);
  server.begin();
}

void loop() {
  server.handleClient();
  scanMatrix();
  delay(5);
}
