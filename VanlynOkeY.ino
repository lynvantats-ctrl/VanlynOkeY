// VanlynOkeY KeyPad 5x5 matrix - ESP32-C3 SuperMini
// Arduino-ESP32 core 3.0.7, Board: "ESP32C3 Dev Module", USB CDC On Boot: Enabled
// Rows (output): GPIO0..GPIO4   Cols (input pull-up): GPIO5..GPIO9
// Same BLE name + HID descriptor as the original merged-flash.bin

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLEHIDDevice.h>
#include <BLE2902.h>

static const uint8_t ROW_PINS[5] = {0, 1, 2, 3, 4};
static const uint8_t COL_PINS[5] = {5, 6, 7, 8, 9};

// Consumer bits (same order as the descriptor from the bin file)
#define C_NEXT  0x01  // 0xB5
#define C_PREV  0x02  // 0xB6
#define C_VOLUP 0x04  // 0xE9
#define C_VOLDN 0x08  // 0xEA
#define C_STOP  0x10  // 0xB7
#define C_PLAY  0x20  // 0xCD

struct Key { uint8_t kb; uint8_t cons; const char* name; };

// Layout copied from the wiring diagram [row][col]
static const Key KEYMAP[5][5] = {
  {{0x3A,0,"BGV"},        {0x1E,0,"#1"},        {0x1F,0,"#2"},           {0x20,0,"#3"},          {0x3B,0,"Melody"}},
  {{0,C_VOLDN,"Vol -"},   {0x21,0,"#4"},        {0x22,0,"#5"},           {0x23,0,"#6"},          {0x3C,0,"Temp +"}},
  {{0,C_VOLUP,"Vol +"},   {0x24,0,"#7"},        {0x25,0,"#8"},           {0x26,0,"#9"},          {0x3D,0,"Temp -"}},
  {{0,C_NEXT,"Next Song"},{0,C_STOP,"Stop/Cancel"},{0x27,0,"#0"},        {0,C_PLAY,"Play/Pause"},{0x3E,0,"Reserve"}},
  {{0x50,0,"Left"},       {0x52,0,"Up"},        {0x28,0,"Ok/Select"},    {0x51,0,"Down"},        {0x4F,0,"Right"}}
};
// BGV=F1, Melody=F2, Temp+=F3, Temp-=F4, Reserve=F5 (change codes above if needed)

static const uint8_t HID_DESC[] = {
  0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x85,0x01,
  0x05,0x07, 0x19,0xE0, 0x29,0xE7, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x08, 0x81,0x02,
  0x15,0x00, 0x25,0x65, 0x75,0x08, 0x95,0x01, 0x19,0x00, 0x29,0x65, 0x81,0x00,
  0x05,0x0C, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x06,
  0x09,0xB5, 0x09,0xB6, 0x09,0xE9, 0x09,0xEA, 0x09,0xB7, 0x09,0xCD, 0x81,0x02,
  0x95,0x02, 0x81,0x03,
  0xC0
};

BLEHIDDevice* hid;
BLECharacteristic* input;
bool connected = false;

class ServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer*) override { connected = true; Serial.println("BLE CONNECTED"); }
  void onDisconnect(BLEServer*) override {
    connected = false;
    Serial.println("BLE DISCONNECTED");
    BLEDevice::startAdvertising();
    Serial.println("BLE ADVERTISING RESTARTED");
  }
};

bool state[5][5], lastRaw[5][5];
uint32_t changedAt[5][5];

void sendReport() {
  uint8_t key = 0, cons = 0;
  for (int r = 0; r < 5; r++)
    for (int c = 0; c < 5; c++)
      if (state[r][c]) {
        if (!key && KEYMAP[r][c].kb) key = KEYMAP[r][c].kb;
        cons |= KEYMAP[r][c].cons;
      }
  uint8_t rep[3] = {0, key, cons};
  if (connected) { input->setValue(rep, 3); input->notify(); }
}

void setup() {
  Serial.begin(115200);
  for (int c = 0; c < 5; c++) pinMode(COL_PINS[c], INPUT_PULLUP);
  for (int r = 0; r < 5; r++) pinMode(ROW_PINS[r], INPUT);  // high-Z when idle

  BLEDevice::init("VanlynOkeY KeyPad 5x5matrix");
  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new ServerCb());

  hid = new BLEHIDDevice(server);
  input = hid->inputReport(1);
  hid->manufacturer()->setValue("Rines DIY");
  hid->pnp(0x02, 0xE502, 0xA111, 0x0210);
  hid->hidInfo(0x00, 0x01);
  hid->reportMap((uint8_t*)HID_DESC, sizeof(HID_DESC));
  hid->startServices();

  BLESecurity* sec = new BLESecurity();
  sec->setAuthenticationMode(ESP_LE_AUTH_BOND);
  sec->setCapability(ESP_IO_CAP_NONE);

  BLEAdvertising* adv = server->getAdvertising();
  adv->setAppearance(0x03C1);  // keyboard
  adv->addServiceUUID(hid->hidService()->getUUID());
  adv->start();

  Serial.println("RINES SONGHUB REMOTE READY");
  Serial.println("5x5 MATRIX ENABLED");
}

void loop() {
  bool changed = false;
  uint32_t now = millis();
  for (int r = 0; r < 5; r++) {
    pinMode(ROW_PINS[r], OUTPUT);
    digitalWrite(ROW_PINS[r], LOW);
    delayMicroseconds(40);
    for (int c = 0; c < 5; c++) {
      bool raw = (digitalRead(COL_PINS[c]) == LOW);
      if (raw != lastRaw[r][c]) { lastRaw[r][c] = raw; changedAt[r][c] = now; }
      if (raw != state[r][c] && now - changedAt[r][c] > 20) {
        state[r][c] = raw;
        changed = true;
        if (raw) { Serial.print("BUTTON PRESSED: "); Serial.println(KEYMAP[r][c].name); }
      }
    }
    pinMode(ROW_PINS[r], INPUT);
  }
  if (changed) sendReport();
  delay(2);
}
