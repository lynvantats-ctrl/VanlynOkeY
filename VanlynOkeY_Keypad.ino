#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsClient.h>
#include <WebSocketsServer.h>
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
uint32_t comboAt = 0;          // Vol+ at Vol- sabay (alternatibong paglipat ng mode)
bool comboArmed = false;
Preferences prefs;
volatile uint32_t eventSeq = 0;        // bilang ng button events (WiFi mode)
volatile int eventIdx = -1;            // huling button (0-24)

void sendKeyboardKey(uint8_t key) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(50);
  Keyboard.releaseAll();
  delay(40);
  Keyboard.releaseAll();   // ulit, para siguradong nabitawan ang key
  delay(30);
}

void sendMediaKey(const uint8_t key[2]) {
  Keyboard.releaseAll();
  delay(30);
  Keyboard.press(key);
  delay(50);
  Keyboard.releaseAll();
  delay(40);
  Keyboard.releaseAll();   // ulit, para siguradong nabitawan ang key
  delay(30);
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
String songhubHost = "192.168.4.2";   // iikot sa 192.168.4.2 - .5 kapag hindi makakonekta
const uint16_t SONGHUB_PORT = 48083;
WebSocketsClient ws;

// Format na nakuha mula sa gumaganang firmware (Rines Songhub Remote):
//   {"action":"<action>","payload":<payload>}      (payload = raw JSON, walang quotes sa numero)
// Mga action na nakita: digit, digit_clear, reserve, play_pause, play, stop, next, tempo, volume, melody, bgv
// payload = null kapag walang laman.
// HULA pa: payload ng tempo/volume (1 / -1) at ng digit (isang numero). Subukan sa /test page.
struct SongMsg { const char* action; const char* payload; };   // payload = JSON literal

// action = nullptr -> walang katumbas sa SongHub (arrows, OK). Gumagana ang mga iyon sa Bluetooth mode.
const SongMsg SONG_MSG[25] = {
  {"bgv","null"},      {"digit","1"},        {"digit","2"},        {"digit","3"},        {"melody","null"},
  {"volume","1"},      {"digit","4"},        {"digit","5"},        {"digit","6"},        {"tempo","1"},
  {"volume","-1"},     {"digit","7"},        {"digit","8"},        {"digit","9"},        {"tempo","-1"},
  {"next","null"},     {"stop","null"},      {"digit","0"},        {"play_pause","null"},{"reserve","null"},
  {nullptr,""},        {nullptr,""},         {nullptr,""},         {nullptr,""},         {nullptr,""}
};

String makeMsg(const char* action, const char* payload) {
  return String("{\"action\":\"") + action + "\",\"payload\":" + payload + "}";
}

String buildMessage(int i) {
  if (!SONG_MSG[i].action) return "";
  return makeMsg(SONG_MSG[i].action, SONG_MSG[i].payload);
}

String logBuf;                       // makikita sa http://192.168.4.1/test
void logLine(const String& t) {
  Serial.println(t);
  logBuf += t + "\n";
  if (logBuf.length() > 3000) logBuf.remove(0, logBuf.length() - 2000);
}

// ---- "Pekeng SongHub" para makita kung ano ang ipinapadala ng sariling remote app ng SongHub ----
// Sa remote app, ilagay ang IP 192.168.4.1 at port 48083
WebSocketsServer wsServer(48083);

void wsServerEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      logLine("REMOTE APP connected (#" + String(num) + ")");
      break;
    case WStype_DISCONNECTED:
      logLine("REMOTE APP disconnected (#" + String(num) + ")");
      break;
    case WStype_TEXT:
      logLine(String("REMOTE: ") + (char*)payload);
      break;
    case WStype_BIN: {
      String h = "REMOTE bin: ";
      for (size_t i = 0; i < length && i < 32; i++) { char b[4]; snprintf(b, sizeof(b), "%02X ", payload[i]); h += b; }
      logLine(h);
      break;
    }
    default: break;
  }
}

void wsEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:    logLine("CONNECTED sa SongHub"); break;
    case WStype_DISCONNECTED: logLine("DISCONNECTED sa SongHub"); break;
    case WStype_TEXT:         logLine(String("RX: ") + (char*)payload); break;
    case WStype_BIN:          logLine("RX binary, bytes: " + String((unsigned)length)); break;
    case WStype_ERROR:        logLine("WS ERROR"); break;
    default: break;
  }
}

QueueHandle_t evQueue = nullptr;

void recordEvent(int i) {
  eventIdx = i;
  eventSeq++;
  if (evQueue) xQueueSend(evQueue, &i, 0);   // ipapadala ng network task sa SongHub
}

// IP ng phone (SongHub) na nakakonekta sa hotspot - kusang nakukuha (gaya ng reference firmware)
char clientIpBuf[16] = "";
void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED) {
    IPAddress ip(info.wifi_ap_staipassigned.ip.addr);
    String t = ip.toString();
    strncpy(clientIpBuf, t.c_str(), sizeof(clientIpBuf) - 1);
    clientIpBuf[sizeof(clientIpBuf) - 1] = 0;
  }
}

// Network task: hiwalay sa button scanning para hindi mabara ang mga button
// kapag naghihintay ang koneksyon sa SongHub.
void netTask(void*) {
  bool wsStarted = false;
  uint32_t lastInfo = 0;
  uint32_t startedAt = 0;
  uint8_t hostIdx = 0;
  String songBuf = "";          // numerong tina-type (para sa Stop/Cancel)
  String usedClientIp = "";
  for (;;) {
    server.handleClient();
    wsServer.loop();

    const int stations = WiFi.softAPgetStationNum();
    if (stations > 0) {
      if (clientIpBuf[0] && usedClientIp != clientIpBuf) {      // may bagong IP ng phone
        usedClientIp = clientIpBuf;
        songhubHost = usedClientIp;
        if (wsStarted) { ws.disconnect(); wsStarted = false; }
        logLine("CLIENT IP: " + songhubHost);
      }
      if (!wsStarted) {
        startedAt = millis();
        ws.begin(songhubHost.c_str(), SONGHUB_PORT, "/");
        ws.onEvent(wsEvent);
        ws.setReconnectInterval(2000);
        wsStarted = true;
        logLine("May phone na nakakonekta sa hotspot. Kumokonekta sa SongHub...");
      }
      ws.loop();
      // Kung hindi pa nakakonekta pagkalipas ng 7 segundo, subukan ang susunod na IP
      if (wsStarted && !ws.isConnected() && !clientIpBuf[0] && millis() - startedAt > 7000) {
        hostIdx = (hostIdx + 1) % 4;
        songhubHost = "192.168.4." + String(2 + hostIdx);
        ws.disconnect();
        ws.begin(songhubHost.c_str(), SONGHUB_PORT, "/");
        startedAt = millis();
        logLine("Sinusubukan ang SongHub sa " + songhubHost);
      }
    } else if (wsStarted) {
      ws.disconnect();
      wsStarted = false;
      Serial.println("Walang phone sa hotspot.");
    }

    int idx;
    while (xQueueReceive(evQueue, &idx, 0) == pdTRUE) {
      if (!(wsStarted && ws.isConnected())) {
        logLine("Hindi pa nakakonekta sa SongHub - hindi naipadala.");
        continue;
      }
      String m;
      const char* act = SONG_MSG[idx].action;
      if (idx == 16) {                                   // Stop/Cancel
        if (songBuf.length()) {                          // may tina-type -> burahin
          m = makeMsg("digit_clear", "null");
          songBuf = "";
          logLine("SONG NUMBER CLEARED");
        } else {
          m = makeMsg("stop", "null");                   // wala -> stop
        }
      } else {
        m = buildMessage(idx);
        if (act && strcmp(act, "digit") == 0) {
          songBuf += SONG_MSG[idx].payload;
          if (songBuf.length() > 6) songBuf.remove(0, songBuf.length() - 6);
          logLine("SONG NUMBER: " + songBuf);
        } else if (idx == 19) {
          songBuf = "";                                  // Reserve -> malinis na ulit
        }
      }
      if (m.length() == 0) {
        logLine(String("Walang action sa WiFi mode para sa: ") + LABELS[idx]);
      } else {
        ws.sendTXT(m);
        logLine("TX: " + m);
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
    "button:active{background:#0af}</style></head><body><h3>VanlynOkeY Remote</h3><p>Wi-Fi Mode - <a href=/test style=color:#0af>Test SongHub</a></p><div class=g>");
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

const char TEST_PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html><html><head>
<meta name=viewport content='width=device-width,initial-scale=1'><title>Test SongHub</title>
<style>body{font-family:sans-serif;background:#111;color:#fff;padding:8px}
button{padding:10px;margin:3px;border:0;border-radius:6px;background:#ff4500;color:#fff}
input{width:95%;padding:8px}pre{background:#000;color:#0f0;padding:6px;min-height:150px;white-space:pre-wrap}</style></head><body>
<h3>Test SongHub</h3>
<p>Pindutin ang isa, tapos tingnan kung ano ang ginawa ng SongHub (hal. may lumabas na 1 sa number entry):</p>
<button onclick="autoDigit()" style="background:#0a7">AUTO TEST (digit)</button>
<p id=ad style="font-size:12px"></p>
<div id=b></div>
<input id=m placeholder='sariling mensahe'><button onclick="s(document.getElementById('m').value)">Send</button>
<h4>Log</h4><pre id=l></pre>
<script>
const P=['{"action":"digit","payload":1}','{"action":"digit","payload":"1"}',
'{"action":"reserve","payload":null}','{"action":"play_pause","payload":null}','{"action":"next","payload":null}',
'{"action":"melody","payload":null}','{"action":"bgv","payload":null}','{"action":"digit_clear","payload":null}',
'{"action":"tempo","payload":1}','{"action":"tempo","payload":-1}','{"action":"tempo","payload":"up"}','{"action":"tempo","payload":"down"}',
'{"action":"volume","payload":1}','{"action":"volume","payload":-1}','{"action":"volume","payload":"up"}','{"action":"stop","payload":null}'];
function s(v){fetch('/send?m='+encodeURIComponent(v));}
function autoDigit(){
 const V=['{"action":"digit","payload":1}','{"action":"digit","payload":"2"}','{"action":"digit","payload":{"digit":3}}',
 '{"action":"digit","payload":{"value":4}}','{"action":"digit","payload":{"number":5}}','{"action":"number","payload":6}',
 '{"action":"digit","payload":{"key":"7"}}','{"action":"digit","payload":8}'];
 const ad=document.getElementById('ad');
 ad.textContent='Binubuksan ang 1 test bawat 2 segundo... Tingnan ang SongHub (song entry). Anong numero ang lumabas?';
 V.forEach((m,i)=>setTimeout(()=>{s(m);ad.textContent='Naipadala #'+(i+1)+': '+m;},i*2000));
 setTimeout(()=>{ad.textContent='Tapos. Ang numerong lumabas sa SongHub ang tamang format (hal. lumabas ang 2 = #2).';},V.length*2000);
}
const b=document.getElementById('b');
P.forEach(v=>{const x=document.createElement('button');x.textContent=v;x.onclick=()=>s(v);b.appendChild(x);});
setInterval(()=>fetch('/log').then(r=>r.text()).then(t=>{const l=document.getElementById('l');l.textContent=t;}),1500);
</script></body></html>)rawliteral";

void handleSend() {
  String m = server.arg("m");
  if (ws.isConnected()) {
    ws.sendTXT(m);
    logLine("TX: " + m);
  } else {
    logLine("Hindi nakakonekta sa SongHub");
  }
  sendJson("{}");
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
    WiFi.onEvent(onWiFiEvent, ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);      // IP: 192.168.4.1
    server.on("/", []() { server.send(200, "text/html", buildPage()); });
    server.on("/k", handleKey);
    wsServer.begin();                       // port 48083 (para sa sniff ng remote app)
    wsServer.onEvent(wsServerEvent);
    server.on("/event", handleEvent);
    server.on("/test", []() { server.send_P(200, "text/html", TEST_PAGE); });
    server.on("/send", handleSend);
    server.on("/log", []() { server.send(200, "text/plain", logBuf); });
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

  // Alternatibo: Vol+ at Vol- sabay na hawak ng 3 segundo -> lipat ng mode
  // (para gumana kahit may problema ang Temp+)
  const bool combo = buttons[1][0].staPressed && buttons[2][0].staPressed;
  if (!combo) {
    comboArmed = true;      // kailangan munang nabitawan bago mabilang
    comboAt = 0;
  } else if (comboArmed) {
    if (!comboAt) comboAt = now;
    else if (now - comboAt >= LONG_PRESS_MS) switchMode();
  }

  // Temp+ hawak ng 3 segundo -> lipat ng mode
  if (buttons[1][4].staPressed && tempPressedAt && !tempLongDone &&
      now - tempPressedAt >= LONG_PRESS_MS) {
    tempLongDone = true;
    switchMode();
  }

  delay(5);
}
