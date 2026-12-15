#include <WiFi.h>
#include <WebServer.h>
#include <Keypad.h>
#include <BleKeyboard.h>
#include <string.h>

const char* AP_NAME = "ValynOkeY";
const char* AP_PASSWORD = "123456789";

WebServer server(80);
BleKeyboard bleKeyboard("ValynOkeY", "ValynOkeY", 100);

const byte ROWS = 5;
const byte COLS = 5;

char keys[ROWS][COLS] = {
  {'a', '1', '2', '3', 'm'},
  {'+', '4', '5', '6', 't'},
  {'-', '7', '8', '9', 'T'},
  {'n', 's', '0', 'p', 'r'},
  {'l', 'u', 'o', 'd', 'R'}
};

// Rows: GPIO0, GPIO1, GPIO3, GPIO4, GPIO10
// Columns: GPIO5, GPIO6, GPIO7, GPIO2, GPIO8
// Iwas: GPIO9 (BOOT), GPIO18/19 (USB), GPIO20/21 (serial)
byte rowPins[ROWS] = {0, 1, 3, 4, 10};
byte colPins[COLS] = {5, 6, 7, 2, 8};

Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

const unsigned long MULTITAP_TIMEOUT = 700;
char pendingLetter = 0;
char lastTapKey = 0;
byte letterIndex = 0;
unsigned long lastTapTime = 0;

const char* lettersForKey(char key) {
  switch (key) {
    case '2': return "ABC";
    case '3': return "DEF";
    case '4': return "GHI";
    case '5': return "JKL";
    case '6': return "MNO";
    case '7': return "PQRS";
    case '8': return "TUV";
    case '9': return "WXYZ";
    default: return "";
  }
}

bool isMultiTapKey(char key) {
  return key >= '2' && key <= '9';
}

void commitPending() {
  if (pendingLetter && bleKeyboard.isConnected()) {
    bleKeyboard.print(pendingLetter);
  }
  pendingLetter = 0;
  lastTapKey = 0;
  letterIndex = 0;
}

void handleMultiTap(char key) {
  const char* letters = lettersForKey(key);
  int len = strlen(letters);
  if (key == lastTapKey && pendingLetter && millis() - lastTapTime < MULTITAP_TIMEOUT) {
    letterIndex = (letterIndex + 1) % len;
  } else {
    commitPending();
    letterIndex = 0;
  }
  pendingLetter = letters[letterIndex];
  lastTapKey = key;
  lastTapTime = millis();
}

void sendAction(char key) {
  if (!bleKeyboard.isConnected()) return;
  switch (key) {
    case '1': bleKeyboard.print('1'); break;
    case '0': bleKeyboard.write(' '); break;
    case 's': bleKeyboard.write(KEY_BACKSPACE); break;
    case '+': bleKeyboard.write(KEY_MEDIA_VOLUME_UP); break;
    case '-': bleKeyboard.write(KEY_MEDIA_VOLUME_DOWN); break;
    case 'n': bleKeyboard.write(KEY_MEDIA_NEXT_TRACK); break;
    case 'p': bleKeyboard.write(KEY_MEDIA_PLAY_PAUSE); break;
    case 'l': bleKeyboard.write(KEY_LEFT_ARROW); break;
    case 'u': bleKeyboard.write(KEY_UP_ARROW); break;
    case 'd': bleKeyboard.write(KEY_DOWN_ARROW); break;
    case 'R': bleKeyboard.write(KEY_RIGHT_ARROW); break;
    case 'o': bleKeyboard.write(KEY_RETURN); break;
    default: break;  // a, m, t, T, r: wala pang action
  }
}

void handleRoot() {
  server.send(200, "text/plain", "ValynOkeY is running");
}

void setup() {
  Serial.begin(115200);
  WiFi.softAP(AP_NAME, AP_PASSWORD);
  server.on("/", handleRoot);
  server.begin();
  bleKeyboard.begin();
}

void loop() {
  server.handleClient();

  char key = keypad.getKey();
  if (key) {
    if (isMultiTapKey(key)) {
      handleMultiTap(key);
    } else {
      commitPending();
      sendAction(key);
    }
  }

  if (pendingLetter && millis() - lastTapTime >= MULTITAP_TIMEOUT) {
    commitPending();
  }
}
