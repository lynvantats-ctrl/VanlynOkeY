/**
 * VanlynOkeY BT — ESP32-C3 Super Mini BLE HID Keypad Firmware
 * Layout by Jovanie and Eddielyn
 *
 * Hardware  : ESP32-C3 Super Mini
 * Connection: Bluetooth LE HID
 * Device name: "VanlynOkeY BT"
 *
 * Matrix 5×5
 *   Rows (drive) : GPIO0, GPIO1, GPIO2, GPIO3, GPIO4
 *   Cols (read)  : GPIO5, GPIO6, GPIO7, GPIO8, GPIO9   INPUT_PULLUP
 *
 * Multi-tap (number-first), commit timeout 700 ms:
 *   1→A→B→C   2→D→E→F   3→G→H→I
 *   4→J→K→L   5→M→N→O   6→P→Q→R
 *   7→S→T→U   8→V→W→X   9→Y→Z
 *   0→Space   STOP→Stop, then Delete (Backspace) on every further tap
 */

#include <Arduino.h>
#include <BleKeyboard.h>

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
static const char *kDeviceName = "VanlynOkeY BT";
static const uint16_t kMultiTapTimeoutMs = 700;
static const uint16_t kDebounceMs = 35;
static const uint16_t kScanSettleUs = 20;
// BLE connection intervals are typically 15–30 ms; each HID notify must
// outlive one interval or press/release/backspace reports get dropped.
static const uint16_t kHidReportDelayMs = 40;
static const uint16_t kHidKeyGapMs = 30;
// STOP's second tap deletes the character before the cursor (Backspace),
// like a phone keypad. KEY_DELETE (forward-delete) does nothing at end of text.
static const bool kStopDeleteUsesBackspace = true;

// Rows = outputs, Columns = inputs with pull-up (matches diagram)
static const uint8_t ROW_PINS[5] = {0, 1, 2, 3, 4}; // GPIO00..GPIO04
static const uint8_t COL_PINS[5] = {5, 6, 7, 8, 9}; // GPIO05..GPIO09

// ---------------------------------------------------------------------------
// Key identifiers (matrix positions)
// ---------------------------------------------------------------------------
enum KeyId : uint8_t {
  KEY_BGV = 0,
  KEY_1,
  KEY_2,
  KEY_3,
  KEY_MELODY,
  KEY_VOL_UP,
  KEY_4,
  KEY_5,
  KEY_6,
  KEY_TEMP_UP,
  KEY_VOL_DOWN,
  KEY_7,
  KEY_8,
  KEY_9,
  KEY_TEMP_DOWN,
  KEY_NEXT,
  KEY_STOP,
  KEY_0,
  KEY_PLAY_PAUSE,
  KEY_RESERVE,
  KEY_LEFT,
  KEY_UP,
  KEY_OK,
  KEY_DOWN,
  KEY_RIGHT,
  KEY_NONE = 255
};

// Row-major 5×5 map: MATRIX[row][col]
// R1 (GPIO00): BGV | 1 | 2 | 3 | Melody
// R2 (GPIO01): Vol+ | 4 | 5 | 6 | Temp+
// R3 (GPIO02): Vol- | 7 | 8 | 9 | Temp-
// R4 (GPIO03): Next | STOP | 0 | Play/Pause | Reserve
// R5 (GPIO04): Left | Up | OK | Down | Right
static const KeyId MATRIX[5][5] = {
    {KEY_BGV, KEY_1, KEY_2, KEY_3, KEY_MELODY},
    {KEY_VOL_UP, KEY_4, KEY_5, KEY_6, KEY_TEMP_UP},
    {KEY_VOL_DOWN, KEY_7, KEY_8, KEY_9, KEY_TEMP_DOWN},
    {KEY_NEXT, KEY_STOP, KEY_0, KEY_PLAY_PAUSE, KEY_RESERVE},
    {KEY_LEFT, KEY_UP, KEY_OK, KEY_DOWN, KEY_RIGHT},
};

// ---------------------------------------------------------------------------
// Multi-tap sequence tables (number-first)
// Special tokens >= 0x80 are handled in sendToken()
// ---------------------------------------------------------------------------
static const uint8_t MT_MEDIA_STOP = 0x81;
static const uint8_t MT_DELETE = 0x82;

static const uint8_t SEQ_1[] = {'1', 'A', 'B', 'C', 0}; // 1→A→B→C
static const uint8_t SEQ_2[] = {'2', 'D', 'E', 'F', 0}; // 2→D→E→F
static const uint8_t SEQ_3[] = {'3', 'G', 'H', 'I', 0}; // 3→G→H→I
static const uint8_t SEQ_4[] = {'4', 'J', 'K', 'L', 0}; // 4→J→K→L
static const uint8_t SEQ_5[] = {'5', 'M', 'N', 'O', 0}; // 5→M→N→O
static const uint8_t SEQ_6[] = {'6', 'P', 'Q', 'R', 0}; // 6→P→Q→R
static const uint8_t SEQ_7[] = {'7', 'S', 'T', 'U', 0}; // 7→S→T→U
static const uint8_t SEQ_8[] = {'8', 'V', 'W', 'X', 0}; // 8→V→W→X
static const uint8_t SEQ_9[] = {'9', 'Y', 'Z', 0};      // 9→Y→Z
static const uint8_t SEQ_0[] = {'0', ' ', 0};           // 0→Space
static const uint8_t SEQ_STOP[] = {MT_MEDIA_STOP, MT_DELETE, 0}; // STOP→Delete

struct MultiTapDef {
  KeyId id;
  const uint8_t *seq;
};

static const MultiTapDef MULTI_TAP_KEYS[] = {
    {KEY_1, SEQ_1}, {KEY_2, SEQ_2}, {KEY_3, SEQ_3}, {KEY_4, SEQ_4},
    {KEY_5, SEQ_5}, {KEY_6, SEQ_6}, {KEY_7, SEQ_7}, {KEY_8, SEQ_8},
    {KEY_9, SEQ_9}, {KEY_0, SEQ_0}, {KEY_STOP, SEQ_STOP},
};
static const size_t MULTI_TAP_COUNT =
    sizeof(MULTI_TAP_KEYS) / sizeof(MULTI_TAP_KEYS[0]);

// ---------------------------------------------------------------------------
// BLE Keyboard — advertises as "VanlynOkeY BT"
// ---------------------------------------------------------------------------
BleKeyboard bleKeyboard(kDeviceName, "VanlynOkeY", 100);

// ---------------------------------------------------------------------------
// Matrix scan state
// ---------------------------------------------------------------------------
static bool rawState[5][5];
static bool stableState[5][5];
static bool prevStable[5][5];
static uint32_t lastChangeMs[5][5];

// Multi-tap runtime
static KeyId mtActiveKey = KEY_NONE;
static int8_t mtIndex = -1;
static uint32_t mtLastPressMs = 0;
static bool mtCharPending = false; // true if a replaceable typed char was sent
static bool mtAwaitRelease = false; // require key-up before next multi-tap step
static KeyId mtHeldKey = KEY_NONE;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static const uint8_t *findSequence(KeyId id) {
  for (size_t i = 0; i < MULTI_TAP_COUNT; i++) {
    if (MULTI_TAP_KEYS[i].id == id)
      return MULTI_TAP_KEYS[i].seq;
  }
  return nullptr;
}

static uint8_t sequenceLength(const uint8_t *seq) {
  uint8_t n = 0;
  while (seq[n] != 0)
    n++;
  return n;
}

// Full keystroke with clean release — required so BLE hosts see every report.
static void hidStroke(uint8_t keyCode) {
  if (!bleKeyboard.isConnected())
    return;
  bleKeyboard.press(keyCode);
  delay(kHidReportDelayMs);
  bleKeyboard.release(keyCode);
  delay(kHidReportDelayMs);
  bleKeyboard.releaseAll();
  delay(kHidKeyGapMs);
}

static void hidStrokeMedia(const MediaKeyReport media) {
  if (!bleKeyboard.isConnected())
    return;
  bleKeyboard.press(media);
  delay(kHidReportDelayMs);
  bleKeyboard.release(media);
  delay(kHidReportDelayMs);
  bleKeyboard.releaseAll();
  delay(kHidKeyGapMs);
}

static void hidStrokeChar(char c) {
  // ASCII path through BleKeyboard::press (handles shift for A–Z)
  hidStroke(static_cast<uint8_t>(c));
}

static void sendToken(uint8_t token, bool replacePrevious) {
  if (!bleKeyboard.isConnected())
    return;

  const bool printable =
      (token != MT_DELETE && token != MT_MEDIA_STOP);

  // Replace previous multi-tap glyph: Backspace, then new char.
  // Long gaps are mandatory — short delays drop reports on BLE HID.
  if (replacePrevious && mtCharPending && printable) {
    hidStroke(KEY_BACKSPACE);
  }

  if (token == MT_MEDIA_STOP) {
    hidStrokeMedia(KEY_MEDIA_STOP);
    mtCharPending = false;
    return;
  }
  if (token == MT_DELETE) {
    hidStroke(kStopDeleteUsesBackspace ? KEY_BACKSPACE : KEY_DELETE);
    mtCharPending = false;
    return;
  }

  hidStrokeChar(static_cast<char>(token));
  mtCharPending = true;
}

static void commitMultiTap() {
  // Character already delivered over HID; clear cycle state.
  mtActiveKey = KEY_NONE;
  mtIndex = -1;
  mtCharPending = false;
  // keep mtAwaitRelease / mtHeldKey — physical key may still be down
}

static void handleMultiTapPress(KeyId id) {
  const uint8_t *seq = findSequence(id);
  if (!seq)
    return;

  // Ignore auto-repeat / bounce until the key has been released
  if (mtAwaitRelease && mtHeldKey == id)
    return;

  const uint32_t now = millis();
  const uint8_t len = sequenceLength(seq);
  if (len == 0)
    return;

  if (mtActiveKey == id && (now - mtLastPressMs) < kMultiTapTimeoutMs) {
    // Same key within 700 ms → advance cycle, replace previous glyph
    if (id == KEY_STOP) {
      // Stop → Delete, then keep deleting (never wrap back to Stop mid-edit)
      mtIndex = static_cast<int8_t>(len - 1);
    } else {
      mtIndex = static_cast<int8_t>((mtIndex + 1) % len);
    }
    sendToken(seq[mtIndex], /*replacePrevious=*/true);
  } else {
    // New cycle (timeout elapsed, or different multi-tap key)
    if (mtActiveKey != KEY_NONE && mtActiveKey != id) {
      commitMultiTap();
    }
    mtActiveKey = id;
    mtIndex = 0;
    // Previous glyph (if any) stays on screen; start fresh character
    mtCharPending = false;
    sendToken(seq[0], /*replacePrevious=*/false);
  }

  mtLastPressMs = millis(); // after HID delays so timeout is fair
  mtAwaitRelease = true;
  mtHeldKey = id;
}

// ---------------------------------------------------------------------------
// Immediate (non multi-tap) key actions — karaoke / media / navigation
// ---------------------------------------------------------------------------
static void handleImmediateKey(KeyId id) {
  if (!bleKeyboard.isConnected())
    return;

  // Commit any open multi-tap cycle before a different action
  if (mtActiveKey != KEY_NONE) {
    commitMultiTap();
  }

  switch (id) {
  case KEY_BGV:
    hidStroke(KEY_F1);
    break;
  case KEY_MELODY:
    hidStroke(KEY_F2);
    break;
  case KEY_RESERVE:
    hidStroke(KEY_F3);
    break;
  case KEY_TEMP_DOWN:
    hidStroke(KEY_F5);
    break;
  case KEY_TEMP_UP:
    hidStroke(KEY_F6);
    break;
  case KEY_VOL_UP:
    hidStrokeMedia(KEY_MEDIA_VOLUME_UP);
    break;
  case KEY_VOL_DOWN:
    hidStrokeMedia(KEY_MEDIA_VOLUME_DOWN);
    break;
  case KEY_NEXT:
    hidStrokeMedia(KEY_MEDIA_NEXT_TRACK);
    break;
  case KEY_PLAY_PAUSE:
    hidStrokeMedia(KEY_MEDIA_PLAY_PAUSE);
    break;
  case KEY_LEFT:
    hidStroke(KEY_LEFT_ARROW);
    break;
  case KEY_UP:
    hidStroke(KEY_UP_ARROW);
    break;
  case KEY_DOWN:
    hidStroke(KEY_DOWN_ARROW);
    break;
  case KEY_RIGHT:
    hidStroke(KEY_RIGHT_ARROW);
    break;
  case KEY_OK:
    hidStroke(KEY_RETURN); // Enter / Select
    break;
  default:
    break;
  }
}

static bool isMultiTapKey(KeyId id) { return findSequence(id) != nullptr; }

static void onKeyDown(KeyId id) {
  if (id == KEY_NONE)
    return;

  if (isMultiTapKey(id)) {
    handleMultiTapPress(id);
  } else {
    handleImmediateKey(id);
  }
}

// ---------------------------------------------------------------------------
// Matrix scanning (active-low columns, one row driven LOW at a time)
// ---------------------------------------------------------------------------
static void matrixInit() {
  for (uint8_t r = 0; r < 5; r++) {
    pinMode(ROW_PINS[r], OUTPUT);
    digitalWrite(ROW_PINS[r], HIGH); // idle high (inactive)
  }
  for (uint8_t c = 0; c < 5; c++) {
    pinMode(COL_PINS[c], INPUT_PULLUP);
  }
  for (uint8_t r = 0; r < 5; r++) {
    for (uint8_t c = 0; c < 5; c++) {
      rawState[r][c] = false;
      stableState[r][c] = false;
      prevStable[r][c] = false;
      lastChangeMs[r][c] = 0;
    }
  }
}

static void matrixScan() {
  const uint32_t now = millis();

  for (uint8_t r = 0; r < 5; r++) {
    for (uint8_t i = 0; i < 5; i++) {
      digitalWrite(ROW_PINS[i], (i == r) ? LOW : HIGH);
    }
    delayMicroseconds(kScanSettleUs);

    for (uint8_t c = 0; c < 5; c++) {
      // Pressed when column reads LOW (switch to driven row)
      const bool pressed = (digitalRead(COL_PINS[c]) == LOW);

      if (pressed != rawState[r][c]) {
        rawState[r][c] = pressed;
        lastChangeMs[r][c] = now;
      }

      if ((now - lastChangeMs[r][c]) >= kDebounceMs) {
        stableState[r][c] = rawState[r][c];
      }
    }
  }

  // All rows idle HIGH
  for (uint8_t i = 0; i < 5; i++) {
    digitalWrite(ROW_PINS[i], HIGH);
  }

  // Rising-edge press + falling-edge release (multi-tap needs key-up)
  for (uint8_t r = 0; r < 5; r++) {
    for (uint8_t c = 0; c < 5; c++) {
      const KeyId kid = MATRIX[r][c];
      if (stableState[r][c] && !prevStable[r][c]) {
        onKeyDown(kid);
      }
      if (!stableState[r][c] && prevStable[r][c]) {
        // Key released — allow next multi-tap step on this key
        if (mtHeldKey == kid) {
          mtAwaitRelease = false;
          mtHeldKey = KEY_NONE;
        }
      }
      prevStable[r][c] = stableState[r][c];
    }
  }
}

static void multiTapTimeoutService() {
  if (mtActiveKey == KEY_NONE)
    return;
  if ((millis() - mtLastPressMs) >= kMultiTapTimeoutMs) {
    commitMultiTap();
  }
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println(F("===================================="));
  Serial.println(F("  VanlynOkeY BT  |  ESP32-C3 Super Mini"));
  Serial.println(F("  5x5 matrix BLE HID keypad"));
  Serial.println(F("  Multi-tap timeout: 700 ms"));
  Serial.println(F("===================================="));

  matrixInit();

  // Must be >= BLE conn interval so press AND release notifies both arrive
  bleKeyboard.setDelay(kHidReportDelayMs);
  bleKeyboard.begin();

  Serial.printf("BLE device name: %s\n", kDeviceName);
  Serial.println(F("Waiting for Bluetooth pairing..."));
}

void loop() {
  matrixScan();
  multiTapTimeoutService();
  delay(2);
}
