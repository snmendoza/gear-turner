/*
  gear_turner.ino  --  waits, turns a gearmotor for a set time, waits again, turns again. Micro timer rev E / E8 (nRF52833).

  The routine (WAIT_MS): 4 minutes, one turn, 1 minute (from the end of that turn), one turn, end.

  Buttons (as printed on the board: 1 = "1", 2 = "5", 3 = "30", 4 = "60")
    1  press       start the routine. Pressed again while it runs: ignored (short red flash); cancel first
    2  hold        motor runs for as long as it is held, also during the routine, which is not affected.
                   Cut off after MOTOR_MAX_RUN_MS in case something leans on the button; press again to go on
    3  hold 1 s    cancel the whole routine; a turn in progress is stopped
    4  hold 2 s    pair a phone (again: stop pairing). A short press does nothing yet

  LED
    green, short   routine started                blue blip every 2 s   waiting for the next turn
    red, steady    motor running                  red, 0.6 s            cancelled
    green, 3x      last turn finished             red, very short       press ignored
    blue, blinking pairing                        white, 1 s            a phone has been paired
    three red flashes: cell empty, nothing started

  Routine done (after the last turn only) -> phone
    An iPhone shows nothing by itself when a plain Bluetooth device has something to say: that takes an app, or an
    automation on the phone. So the board pairs as a remote control (it never sends a key) and is off the air except
    after a routine. Then it calls, the paired phone connects, and THE CONNECTION IS THE MESSAGE: a Shortcuts
    automation "when uTimer-turner is connected" shows the notification. The board hangs up after a few seconds, so
    the next time counts again.
    The same broadcast carries a BTHome button "press" for Home Assistant, repeated long enough for its proxies.
    The radio starts only after the last turn: starting it takes a moment and would spoil the turn's timing.

  Keys over USB serial (Arduino Serial Monitor, or tools/timer.sh <keys> in the project)
    1 start   2 motor for 2 s   3 cancel   4 pairing on / off   s status   r restart
    t one turn now   + - turn duration by 0.1 s   > < PWM by 5 %   ] [ bursts per second, next / previous step
                     (for calibration; lost at a restart or sleep: put the result into TURN_MS, TURN_PWM, TURN_HZ)
                     A change while the motor runs applies from its next start
    x test: waits of 10 s, on / off   n send the "done" message now   f forget all paired phones

  Bluetooth needs an antenna on J8. Never enables the DC/DC converter (the board has no inductors for it).
*/
#include <Arduino.h>
#include <Adafruit_TinyUSB.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <bluefruit.h>
#include <UTimerCore.h>
using namespace ut;

#define VERSION "0.5"

// ============================ USER SETTINGS ============================
constexpr uint32_t TURN_MS  = 2250;              // DEFAULT TURN DURATION, in ms. To be calibrated
// The motor gets the full cell voltage in bursts, TURN_HZ times a second, and is on for TURN_PWM % of the time: full
// torque in every burst, and the percentage sets the average speed. One burst lasts 10 * TURN_PWM / TURN_HZ ms
// (10 % at 10 Hz: 10 ms on, 90 ms off). Too short a burst and the motor does not get going: then lower TURN_HZ.
constexpr uint8_t  TURN_PWM = 5;                // DEFAULT TURN PWM, in % of the time (100 = on all the time)
constexpr uint16_t TURN_HZ  = 4;                // bursts per second, 4 to 10000 (10000 = ordinary smooth PWM)

// THE ROUTINE: the waits, in minutes * 60 * 1000. After each wait the motor makes one turn; after the last turn it ends.
// One entry per turn: add or remove entries for more or fewer turns.
constexpr uint32_t WAIT_MS[] = { 4UL * 60 * 1000,
                                 1UL * 60 * 1000 };
constexpr uint32_t HOLD_CANCEL_MS = 1000;        // button 3
constexpr uint32_t HOLD_PAIR_MS   = 2000;        // button 4

constexpr uint32_t MOTOR_MAX_RUN_MS = 60000;     // hook-up limit: 900 mAh cell, gearmotor of about 20 mA
constexpr uint16_t EMPTY_MV = 3200;              // resting cell voltage below this, on the cell alone: nothing starts

constexpr bool     BLUETOOTH = true;             // false: the radio is never started
constexpr char     BLE_NAME[] = "uTimer-turner";
constexpr int8_t   BLE_TX_DBM = 8;               // -20, -8, 0, 4 or 8
constexpr uint32_t CALL_MS      = 30000;         // how long to call the phone after the routine
constexpr uint32_t LINK_HOLD_MS = 4000;          // stay connected this long, then hang up
constexpr uint32_t HA_MS        = 15000;         // after the phone: go on broadcasting for Home Assistant
constexpr uint32_t PAIR_MS      = 60000;         // pairing window
// =======================================================================

constexpr uint32_t DEBOUNCE_MS = 15, TEST_WAIT_MS = 10000, DONE_SHOW_MS = 3000, AWAKE_MS = 3000;
constexpr uint8_t TURNS = sizeof(WAIT_MS) / sizeof(WAIT_MS[0]);
static_assert(TURN_MS < MOTOR_MAX_RUN_MS, "TURN_MS must be shorter than MOTOR_MAX_RUN_MS");

enum Radio { R_OFF, R_PAIRING, R_CALLING, R_HA };

static uint32_t turnMs = TURN_MS;
static uint8_t  turnPwm = TURN_PWM;
constexpr uint16_t HZ_STEP[] = {4, 5, 7, 10, 15, 20, 30, 50, 100, 200, 1000, 10000};
static void hzStep(int dir) {                     // to the next value of the list, up or down
  int n = sizeof(HZ_STEP) / sizeof(HZ_STEP[0]), i = 0;
  while (i < n - 1 && HZ_STEP[i] < motorPwmHz) i++;
  if (HZ_STEP[i] != motorPwmHz && dir > 0) i--;
  motorPwmHz = HZ_STEP[constrain(i + dir, 0, n - 1)];
}
static void printDrive(const char *end) {
  Serial.printf("%lu ms at %u %%, %u Hz (%lu ms on, %lu ms off)%s", turnMs, turnPwm, motorPwmHz,
                10UL * turnPwm / motorPwmHz, 10UL * (100 - turnPwm) / motorPwmHz, end);
}
static bool testWaits = false;
static uint32_t lastActivity;

// -------------------------------- LED --------------------------------
static uint8_t ledShown = 0, flashMask = 0;
static uint32_t flashUntil = 0;
static void led(uint8_t mask) { if (mask != ledShown) { ledSteady(mask); ledShown = mask; } }
static void flash(uint8_t mask, uint32_t ms) { flashMask = mask; flashUntil = millis() + ms; led(mask); }

// ------------------------------- radio -------------------------------
static const char *const RADIO_NAME[] = {"off the air", "pairing", "calling the phone", "Home Assistant broadcast"};
static Radio radio = R_OFF;
static bool stackUp = false, notifyPending = false, radioOk = false;
static uint32_t radioSince = 0, linkedSince = 0, securedSince = 0;
static bool linkSeen = false, securedSeen = false;
static const char *lastNotify = "none since start";
// Written in the Bluetooth library's own task, read in loop()
static volatile uint16_t link = BLE_CONN_HANDLE_INVALID;
static volatile bool linkSecured = false, pairedNow = false;

// A remote control with one "consumer" report. iOS lists and reconnects such a device; no key is ever sent.
static const uint8_t REPORT_MAP[] = { TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(1)) };
static BLEHidGeneric hid(1);
static BLEDis devInfo;
static BLEBas battery;

static uint8_t cellPercent() { return constrain(((int32_t)cellMv - 3500) * 100 / 650, 0, 100); }   // rough

static void onConnect(uint16_t h) { linkSecured = false; link = h; }
static void onDisconnect(uint16_t h, uint8_t reason) { (void)h; (void)reason; link = BLE_CONN_HANDLE_INVALID; linkSecured = false; }
static void onSecured(uint16_t h) { BLEConnection *c = Bluefruit.Connection(h); if (c && c->secured()) linkSecured = true; }
static void onPaired(uint16_t h, uint8_t status) { (void)h; if (status == BLE_GAP_SEC_STATUS_SUCCESS) { pairedNow = true; linkSecured = true; } }

static uint8_t pairedPhones() {
  using namespace Adafruit_LittleFS_Namespace;
  if (!stackUp) return 0;
  uint8_t n = 0;
  File dir("/adafruit/bond_prph", FILE_O_READ, InternalFS);
  if (!dir) return 0;
  for (;;) { File f = dir.openNextFile(FILE_O_READ); if (!f) break; n++; f.close(); }
  dir.close();
  return n;
}

// The number of finished routines, in a register that survives sleep and restarts. It is the BTHome packet number:
// Home Assistant skips a message whose number it has just seen.
static uint8_t doneCount = 0;
static void countDone() {
  doneCount++;
  if (stackUp) { sd_power_gpregret_clr(1, 0xFF); sd_power_gpregret_set(1, doneCount); }
  else NRF_POWER->GPREGRET2 = doneCount;
}

static void stackBegin() {
  if (stackUp) return;
  led(0);                                         // the next lines block for a moment: do not freeze on "motor running"
  uint32_t t0 = millis();
  Bluefruit.autoConnLed(false);
  Bluefruit.begin();
  feedWatchdog();
  Bluefruit.setName(BLE_NAME);
  Bluefruit.setTxPower(BLE_TX_DBM);
  Bluefruit.Periph.setConnectCallback(onConnect);
  Bluefruit.Periph.setDisconnectCallback(onDisconnect);
  Bluefruit.Security.setSecuredCallback(onSecured);
  Bluefruit.Security.setPairCompleteCallback(onPaired);
  devInfo.setManufacturer("uTimer");
  devInfo.setModel("rev E8 gear_turner " VERSION);
  devInfo.begin();
  battery.begin();
  battery.write(cellPercent());
  static uint16_t inputLen[] = {2};
  hid.setReportLen(inputLen);
  hid.setReportMap(REPORT_MAP, sizeof(REPORT_MAP));
  hid.begin();
  Bluefruit.ScanResponse.addName();
  Bluefruit.Advertising.restartOnDisconnect(false);
  stackUp = true;
  Serial.printf("Radio started in %lu ms\n", millis() - t0);
}

static void radioGo(Radio next) {
  radio = next;
  radioSince = millis();
  linkSeen = securedSeen = false;
  lastActivity = millis();
  if (!stackUp) return;
  Bluefruit.Advertising.stop();
  if (next == R_OFF) {
    uint16_t h = link;
    if (h != BLE_CONN_HANDLE_INVALID) Bluefruit.disconnect(h);
    return;
  }
  bool connectable = next != R_HA;
  Bluefruit.Advertising.clearData();
  radioOk = Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
  if (connectable) {
    radioOk &= Bluefruit.Advertising.addAppearance(BLE_APPEARANCE_GENERIC_HID);
    radioOk &= Bluefruit.Advertising.addService(hid);
  }
  if (next != R_PAIRING) {                        // BTHome version 2, not encrypted: packet number, battery %, button press
    uint8_t d[] = {0xD2, 0xFC, 0x44, 0x00, doneCount, 0x01, cellPercent(), 0x3A, 0x01};
    radioOk &= Bluefruit.Advertising.addData(BLE_GAP_AD_TYPE_SERVICE_DATA, d, sizeof(d));
  }
  Bluefruit.Advertising.setType(connectable ? BLE_GAP_ADV_TYPE_CONNECTABLE_SCANNABLE_UNDIRECTED
                                            : BLE_GAP_ADV_TYPE_NONCONNECTABLE_SCANNABLE_UNDIRECTED);
  uint16_t units = connectable ? 32 : 160;        // 20 ms (what Apple asks for, for a quick reconnection) or 100 ms
  Bluefruit.Advertising.setInterval(units, units);
  radioOk &= Bluefruit.Advertising.start(0);
}

static void pairingToggle() {
  if (!BLUETOOTH || motorIsOn()) { flash(RED, 60); return; }   // starting the radio would stretch a running turn
  if (radio == R_PAIRING) { radioGo(R_OFF); Serial.println("Pairing stopped"); return; }
  stackBegin();
  radioGo(R_PAIRING);
  Serial.printf("Pairing for %lu s: on the phone, Settings > Bluetooth > \"%s\"\n", PAIR_MS / 1000, BLE_NAME);
}

static void radioService(uint32_t now) {
  if (notifyPending && !motorIsOn() && radio != R_PAIRING) {
    notifyPending = false;
    if (!BLUETOOTH) return;
    stackBegin();
    if (radio != R_OFF) radioGo(R_OFF);
    if (pairedPhones()) { radioGo(R_CALLING); lastNotify = "calling"; Serial.println("Calling the phone"); }
    else { radioGo(R_HA); lastNotify = "no phone paired"; Serial.println("No phone paired: Home Assistant broadcast only"); }
    return;
  }
  if (radio == R_OFF) return;
  lastActivity = now;
  bool linked = link != BLE_CONN_HANDLE_INVALID;
  if (linked && !linkSeen) { linkSeen = true; linkedSince = now; Serial.println("Phone connected"); }
  if (linkSecured && !securedSeen) {
    securedSeen = true;
    securedSince = now;
    Serial.println("Link encrypted: this is a paired phone");
    if (radio == R_CALLING) lastNotify = "phone connected";
  }
  if (pairedNow) { pairedNow = false; flash(WHITE, 1000); Serial.println("Paired"); }

  switch (radio) {
    case R_PAIRING:                               // after pairing the phone needs a moment to read the services
      if (securedSeen && (!linked || now - securedSince >= 10000)) { radioGo(R_OFF); Serial.println("Pairing finished"); }
      else if (!securedSeen && now - radioSince >= PAIR_MS) { radioGo(R_OFF); Serial.println("Pairing window closed, no phone paired"); }
      else if (!securedSeen && linkSeen && !linked) radioGo(R_PAIRING);       // it left without pairing: offer again
      break;
    case R_CALLING:
      if (securedSeen ? (!linked || now - securedSince >= LINK_HOLD_MS) : (linkSeen && (!linked || now - linkedSince >= 8000))) {
        uint16_t h = link;
        if (h != BLE_CONN_HANDLE_INVALID) Bluefruit.disconnect(h);
        if (!securedSeen) { lastNotify = "a device connected but is not paired"; Serial.println(lastNotify); }
        radioGo(R_HA);
      } else if (!linkSeen && now - radioSince >= CALL_MS) {
        lastNotify = "phone did not answer";
        Serial.println("The phone did not answer");
        radioGo(R_OFF);
      }
      break;
    case R_HA:
      if (now - radioSince >= HA_MS) radioGo(R_OFF);
      break;
    default: break;
  }
}

// -------------------------- motor, routine, turns --------------------------
// counting: waiting for the next turn. turning: the motor makes a turn, which belongs to the routine if routineTurn
// is set (and not if it came from the serial key t). stage: turns of the routine that are finished
static uint8_t stage = 0;
static bool counting = false, turning = false, routineTurn = false, manual = false, motorWanted = false;
static uint32_t waitStart, waitLen, turnStart, serialHoldUntil, doneSince, lastBlip;
static bool doneShow = false, serialHold = false;

// On the cell alone and empty: three red flashes, nothing starts. Asleep again, unless the routine is running.
static bool refuseIfEmpty() {
  if (!cellIsEmpty(EMPTY_MV)) return false;
  Serial.printf("Cell empty: %u mV at rest, limit %u mV. Nothing started\n", cellMv, EMPTY_MV);
  showEmpty();
  ledShown = 0;
  if (!counting && radio == R_OFF) sleepNow();
  return true;
}

static void startWait() {
  counting = true;
  waitStart = lastBlip = millis();
  waitLen = testWaits ? TEST_WAIT_MS : WAIT_MS[stage];
  Serial.printf("Waiting %lu s for turn %u of %u\n", waitLen / 1000, stage + 1, TURNS);
}

static void startRoutine() {
  if (counting || turning) { flash(RED, 60); Serial.println("Ignored: already running (hold 3 to cancel)"); return; }
  if (refuseIfEmpty()) return;
  stage = 0;
  doneShow = false;
  startWait();
  flash(GREEN, 300);
}

static void startTurn() {
  if (motorIsOn()) motorStop();                   // held by button 2 just now: start afresh, so the cut-off counts from here
  turning = true;
  turnStart = millis();
  motorWanted = motorStart(turnPwm);
  Serial.print("Turn: "); printDrive("\n");
}

static void cancel() {
  if (!counting && !turning) { Serial.println("Nothing to cancel"); return; }
  counting = turning = routineTurn = false;
  flash(RED, 600);
  Serial.println("Cancelled");
}

static void motorService(uint32_t now) {
  if (motorWanted && !motorIsOn()) {              // the library's cut-off stopped it: stays off until the next press
    Serial.println("Motor cut off: longest run reached");
    manual = serialHold = false;
    turning = routineTurn = motorWanted = false;
  }
  if (serialHold && now - serialHoldUntil < 0x80000000u) serialHold = false;
  if (counting && now - waitStart >= waitLen) {
    counting = false;
    routineTurn = true;
    startTurn();
  }
  if (turning && millis() - turnStart >= turnMs) {
    turning = false;
    if (!manual && !serialHold) { motorStop(); motorWanted = false; }
    uint32_t ran = millis() - turnStart;
    Serial.printf("Turn finished after %lu ms%s\n", ran, motorIsOn() ? ", motor still on (held)" : "");
    if (routineTurn) {
      routineTurn = false;
      if (++stage < TURNS) startWait();
      else {
        doneShow = true;
        doneSince = now;
        countDone();
        notifyPending = true;
        Serial.println("Routine done");
      }
    }
    Serial.flush();
  }
  bool want = turning || manual || serialHold;
  if (want && !motorIsOn()) motorWanted = motorStart(turnPwm);
  else if (!want && motorIsOn()) { motorStop(); motorWanted = false; }
  if (want) lastActivity = now;
}

// ------------------------------ buttons ------------------------------
static bool stable[4], holdDone[4];
static uint32_t lastSame[4], pressedAt[4];

static void onPress(uint8_t i) {
  if (i == 0) startRoutine();
  else if (i == 1 && !refuseIfEmpty()) manual = true;
}
static void buttonService(uint32_t now) {
  for (uint8_t i = 0; i < 4; i++) {
    bool raw = buttonDown(i);
    if (raw == stable[i]) lastSame[i] = now;
    else if (now - lastSame[i] >= DEBOUNCE_MS) {
      stable[i] = raw;
      holdDone[i] = false;
      pressedAt[i] = now;
      if (raw) onPress(i);
      else if (i == 1) manual = false;
    }
    if (stable[i]) lastActivity = now;
  }
  if (stable[2] && !holdDone[2] && now - pressedAt[2] >= HOLD_CANCEL_MS) { holdDone[2] = true; cancel(); }
  if (stable[3] && !holdDone[3] && now - pressedAt[3] >= HOLD_PAIR_MS) { holdDone[3] = true; pairingToggle(); }
}

// ------------------------------- serial -------------------------------
static void status() {
  printIdentity(Serial, "gear_turner", VERSION);
  Serial.printf("  %s", counting ? "waiting" : turning ? "turning" : "idle");
  if (counting) Serial.printf(", %lu s left until turn %u of %u", (waitLen - (millis() - waitStart) + 999) / 1000, stage + 1, TURNS);
  Serial.print(", waits");
  for (uint32_t w : WAIT_MS) Serial.printf(" %lu", (testWaits ? TEST_WAIT_MS : w) / 1000);
  Serial.print(" s, turn ");
  printDrive("");
  Serial.printf(", motor %s\n", motorIsOn() ? "ON" : "off");
  uint32_t a0 = NRF_FICR->DEVICEADDR[0], a1 = NRF_FICR->DEVICEADDR[1] | 0xC000;   // tells boards apart
  Serial.printf("  Bluetooth address %02X:%02X:%02X:%02X:%02X:%02X\n", (uint8_t)(a1 >> 8), (uint8_t)a1, (uint8_t)(a0 >> 24),
                (uint8_t)(a0 >> 16), (uint8_t)(a0 >> 8), (uint8_t)a0);
  Serial.printf("  cell %u mV at rest, usb power %d, charging %d, up %lu s, reset reason 0x%lX, routines done %u\n",
                cellMv, usbPower(), charging(), millis() / 1000, (unsigned long)boot.resetReason, doneCount);
  if (stackUp) Serial.printf("  radio: %s, data accepted %d, on the air %d, paired phones %u, last message: %s\n", RADIO_NAME[radio],
                             radioOk, Bluefruit.Advertising.isRunning(), pairedPhones(), lastNotify);
  else Serial.printf("  radio: %s\n", BLUETOOTH ? "not started yet (starts after a routine or for pairing)" : "switched off in the settings");
}

static void key(int ch) {
  switch (ch) {
    case '1': startRoutine(); break;
    case '2': if (!refuseIfEmpty()) { serialHold = true; serialHoldUntil = millis() + 2000; } break;
    case '3': cancel(); break;
    case '4': pairingToggle(); break;
    case 's': status(); break;
    case 't': if (!turning && !refuseIfEmpty()) startTurn(); break;
    case '+': turnMs = min<uint32_t>(turnMs + 100, MOTOR_MAX_RUN_MS - 1000); break;
    case '-': turnMs = turnMs > 100 ? turnMs - 100 : 100; break;
    case '>': turnPwm = min(turnPwm + 5, 100); break;
    case '<': turnPwm = max(turnPwm - 5, 5); break;
    case ']': hzStep(1); break;
    case '[': hzStep(-1); break;
    case 'x': testWaits = !testWaits; Serial.printf("Waits from the next one on: %s\n", testWaits ? "10 s (TEST)" : "as set"); break;
    case 'n': countDone(); notifyPending = true; break;
    case 'f': if (BLUETOOTH) { stackBegin(); Bluefruit.Periph.clearBonds(); Serial.println("All phones forgotten. Also remove the device on the phone"); } break;
    case 'r': Serial.println("Restart"); Serial.flush(); delay(50); NVIC_SystemReset(); break;
    default: return;
  }
  if (strchr("+-<>[]", ch)) { Serial.print("Turn: "); printDrive(" (until restart)\n"); }
}

// --------------------------------------------------------------------------
void setup() {
  begin();                                        // watchdog, motor off, LED off, button pull-ups, first cell reading
  motorPolicy({0, 0, MOTOR_MAX_RUN_MS});          // no duty limit: the cell is large and the motor small
  motorPwmHz = constrain(TURN_HZ, 4, 10000);      // 4 is the slowest the PWM unit can count; status shows what is used
  doneCount = NRF_POWER->GPREGRET2;               // before the Bluetooth stack starts: direct access is valid
  Serial.begin(115200);
  uint32_t now = lastActivity = millis();
  // A button already down at a restart does nothing until it is pressed anew, except the one that woke the board.
  for (uint8_t i = 0; i < 4; i++) {
    bool woke = boot.wakeButtons & (1 << i);
    stable[i] = buttonDown(i) && (!woke || i == 0);
    lastSame[i] = pressedAt[i] = now;
  }
  if (boot.wakeButtons & 1) startRoutine();     // it may be up again by now: the wake-up is the press
  calibrateClock();
}

void loop() {
  service();                                      // watchdog, motor cut-off, clock calibration once a minute
  uint32_t now = millis();
  while (Serial.available()) { key(Serial.read()); lastActivity = now; }
  buttonService(now);
  motorService(millis());
  radioService(millis());

  now = millis();
  bool flashing = flashUntil && (int32_t)(now - flashUntil) < 0;
  if (!flashing) flashUntil = 0;
  if (doneShow && now - doneSince >= DONE_SHOW_MS) doneShow = false;
  if (flashing) led(flashMask);
  else if (motorIsOn()) led(RED);
  else if (radio == R_PAIRING) led((now % 500) < 250 ? BLUE : 0);
  else if (doneShow) led(((now - doneSince) % 1000) < 250 ? GREEN : 0);
  else {
    led(0);
    if (counting && now - lastBlip >= 2000) { lastBlip = now; ledBlip(BLUE); }
  }

  bool busy = counting || motorIsOn() || radio != R_OFF || notifyPending || doneShow || flashing;
  if (!busy && now - lastCellMs >= 60000 && msSinceMotor() > 1000) measureCell();
  // Nothing to do, on the cell alone: off (about 1 uA) until a button is pressed. Never with USB power present:
  // it costs the cell nothing, and a board that fell asleep before the computer had recognised it (0.2 allowed
  // 3 s) stayed invisible with the cable in, because only plugging in or a button wakes it.
  if (!busy && !anyButtonDown() && !usbPower() && now - lastActivity >= AWAKE_MS) sleepNow();

  uint32_t wait = 10;
  if (turning) { uint32_t ran = millis() - turnStart; wait = ran >= turnMs ? 0 : min<uint32_t>(wait, turnMs - ran); }
  delay(wait);
}
