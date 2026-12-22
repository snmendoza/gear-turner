// UTSettings: an app's settings, changed from a web page over Bluetooth and kept on the chip. Used by gear_turner,
// coffee_brewer and the Bluetooth build of timer. Include it from the sketch itself, once, and only in a build with a radio.
//
// The app decides what its settings are (a packed struct of at most 18 bytes), which values are allowed, when the
// board may be reached, and what each command does. This file holds what is the same for all: the service, the
// address, the saved file. The other half is firmware/web/settings-link.js; both must agree.
//
// Service 9b6e0001-8a37-4e1d-a86f-d2930bc4517e, no pairing: whoever is in range while the app has it open can use it.
//   ...0002 values   read           the settings struct as it is in memory (little-endian)
//   ...0003 command  write          {what, number 1..255, settings struct with C_TEST and C_SAVE}: at most 20 bytes, which
//                                   every Bluetooth connection can carry in one piece
//   ...0004 state    read, notify   {protocol, app, what the board does, result and number of the last command,
//                                   cell mV (2), flags, seconds left (2), version (2)}
#pragma once
#include <UTimerCore.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <bluefruit.h>

namespace utset {
enum App : uint8_t { GEAR_TURNER = 1, TIMER = 2, COFFEE_BREWER = 3 };
enum : uint8_t { C_TEST = 1, C_SAVE, C_STOP, C_BUILTIN, C_CLOSE };
enum : uint8_t { DONE_OK, BAD_VALUES, BUSY, CELL_EMPTY, NOT_SAVED, UNKNOWN };
enum : uint8_t { IDLE, WAITING, MOTOR };                    // what the board does
constexpr uint8_t PROTOCOL = 1, STATE_LEN = 12, MAX_VALUES = 18, COMMAND_MAX = 2 + MAX_VALUES;

// ---------------------------------------------------------------- the saved file
// {format, length, the built-in settings when it was saved, the saved ones}. The built-in ones are kept so that saved
// settings can be dropped when the sketch comes with other numbers: who edits a sketch gets what it says.
// Call InternalFS.begin() once before. Saving blocks for up to some tenths of a second.
constexpr uint8_t FILE_FORMAT = 1;

static bool readFile(const char *name, uint8_t *data, uint8_t len) {
  Adafruit_LittleFS_Namespace::File file(name, Adafruit_LittleFS_Namespace::FILE_O_READ, InternalFS);
  if (!file) return false;
  bool ok = file.size() == len && file.read(data, len) == (int)len;
  file.close();
  return ok;
}
// Returns false, and leaves used alone, if nothing (whole) is saved or it belongs to other built-in settings.
static bool readSaved(const char *name, const void *builtIn, void *used, uint8_t size) {
  uint8_t f[2 + 2 * MAX_VALUES];
  if (!readFile(name, f, 2 + 2 * size) || f[0] != FILE_FORMAT || f[1] != size || memcmp(f + 2, builtIn, size)) return false;
  memcpy(used, f + 2 + size, size);
  return true;
}
static bool save(const char *name, const void *builtIn, const void *used, uint8_t size) {
  uint8_t f[2 + 2 * MAX_VALUES] = {FILE_FORMAT, size}, back[sizeof(f)];
  uint8_t len = 2 + 2 * size;
  memcpy(f + 2, builtIn, size);
  memcpy(f + 2 + size, used, size);
  if (readFile(name, back, len) && !memcmp(f, back, len)) return true;      // as it is: spare the flash
  InternalFS.remove(name);
  Adafruit_LittleFS_Namespace::File file(name, Adafruit_LittleFS_Namespace::FILE_O_WRITE, InternalFS);
  if (file) { file.write(f, len); file.close(); }
  return readFile(name, back, len) && !memcmp(f, back, len);
}
static void forget(const char *name) { InternalFS.remove(name); }

// ---------------------------------------------------------------- the service
#define UTSET_UUID(n) { 0x7E, 0x51, 0xC4, 0x0B, 0x93, 0xD2, 0x6F, 0xA8, 0x1D, 0x4E, 0x37, 0x8A, (n), 0x00, 0x6E, 0x9B }
static const uint8_t UUID_SERVICE[] = UTSET_UUID(1), UUID_VALUES[] = UTSET_UUID(2), UUID_COMMAND[] = UTSET_UUID(3),
                     UUID_STATE[] = UTSET_UUID(4);          // last byte first
static BLEService settingsSvc(UUID_SERVICE);
static BLECharacteristic valuesChr(UUID_VALUES), commandChr(UUID_COMMAND), stateChr(UUID_STATE);
static ble_gap_addr_t usualAddr, setupAddr;
static uint8_t command[COMMAND_MAX];                        // written in the Bluetooth library's task while commandLen is 0 ...
static volatile uint8_t commandLen = 0;                     // ... and read in loop() while it is not
static void (*wakeLoop)() = nullptr;                        // called from that task when a command has come
static uint8_t ackNumber = 0, ackResult = DONE_OK;
static uint8_t lastState[STATE_LEN];
static uint32_t lastLook = 0;

static void onCommand(uint16_t h, BLECharacteristic *chr, uint8_t *data, uint16_t len) {
  (void)h; (void)chr;
  if (commandLen || len < 2 || len > COMMAND_MAX) return;   // the page notices that no answer comes
  memcpy(command, data, len);
  commandLen = len;
  if (wakeLoop) wakeLoop();
}

// Once, after Bluefruit.begin().
static void beginLink(uint8_t size) {
  settingsSvc.begin();
  valuesChr.setProperties(CHR_PROPS_READ);
  valuesChr.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
  valuesChr.setFixedLen(size);
  valuesChr.begin();
  commandChr.setProperties(CHR_PROPS_WRITE);
  commandChr.setPermission(SECMODE_NO_ACCESS, SECMODE_OPEN);
  commandChr.setMaxLen(COMMAND_MAX);
  commandChr.setWriteCallback(onCommand);
  commandChr.begin();
  stateChr.setProperties(CHR_PROPS_READ | CHR_PROPS_NOTIFY);
  stateChr.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
  stateChr.setFixedLen(STATE_LEN);
  stateChr.begin();
  // The settings are on the air under an address of their own. Under the usual one a phone paired with the board
  // connects by itself the moment it hears it, and the page would not find it.
  usualAddr = setupAddr = Bluefruit.getAddr();
  setupAddr.addr[0] ^= 1;
}

// On the air for the page. The radio must be silent and nobody connected. The caller sets the transmit power.
static bool advertise(const char *name, const void *values, uint8_t size) {
  commandLen = 0;
  ackNumber = 0;
  ackResult = DONE_OK;
  lastLook = 0;
  valuesChr.write(values, size);
  Bluefruit.setAddr(&setupAddr);
  Bluefruit.setName(name);
  Bluefruit.ScanResponse.clearData();
  Bluefruit.ScanResponse.addName();
  Bluefruit.Advertising.clearData();
  bool ok = Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
  ok &= Bluefruit.Advertising.addService(settingsSvc);
  Bluefruit.Advertising.setType(BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED);
  Bluefruit.Advertising.setInterval(160, 160);              // 100 ms
  return Bluefruit.Advertising.start(0) && ok;
}
// Back to the board's usual address and name, for whatever the app sends next. Same conditions.
static void usualIdentity(const char *name) {
  Bluefruit.setAddr(&usualAddr);
  Bluefruit.setName(name);
  Bluefruit.ScanResponse.clearData();
  Bluefruit.ScanResponse.addName();
}

struct Command { uint8_t what, number, len; uint8_t values[MAX_VALUES]; };   // len: bytes of values that came
static bool take(Command &c) {
  if (!commandLen) return false;
  c.what = command[0];
  c.number = command[1];
  c.len = commandLen - 2;
  memset(c.values, 0, sizeof(c.values));
  memcpy(c.values, command + 2, c.len);
  commandLen = 0;
  return true;
}
static bool closeWaiting() { return commandLen && command[0] == C_CLOSE; }   // it hung up right after saying so
static void answer(uint8_t number, uint8_t result, const void *values, uint8_t size) {
  ackNumber = number;
  ackResult = result;
  valuesChr.write(values, size);
}

// Tells the page if something has changed; looks four times a second, or at once if now is set (after an answer).
// h: the connection, or BLE_CONN_HANDLE_INVALID: then only kept ready for the page to read. Can block for 0.1 s.
// moreFlags: bits 3 to 7 of the flags byte are the app's own.
static void sendState(uint16_t h, uint8_t app, uint8_t does, uint32_t secondsLeft, bool saved, uint8_t major, uint8_t minor, bool now, uint8_t moreFlags = 0) {
  if (!now && lastLook && millis() - lastLook < 250) return;
  lastLook = millis() | 1;
  uint16_t left = min<uint32_t>(secondsLeft, 65535), mv = ut::cellMv;
  uint8_t s[STATE_LEN] = {PROTOCOL, app, does, ackResult, ackNumber, (uint8_t)mv, (uint8_t)(mv >> 8),
                          (uint8_t)((ut::usbPower() ? 1 : 0) | (ut::charging() ? 2 : 0) | (saved ? 4 : 0) | moreFlags),
                          (uint8_t)left, (uint8_t)(left >> 8), major, minor};
  if (!memcmp(s, lastState, sizeof(s))) return;
  stateChr.write(s, sizeof(s));
  if (h == BLE_CONN_HANDLE_INVALID || stateChr.notify(h, s, sizeof(s))) memcpy(lastState, s, sizeof(s));
}
}  // namespace utset
