/*
  coffee_brewer.ino  --  runs an immersion coffee brewer: steep, open, drain, close. Micro timer rev E / E8 (nRF52833).

  The valve is sealed by gravity. A gearmotor that turns one way moves a lever that lifts it: one turn opens, the next
  one lets it close. There is no position sensor. The user lines up two marks before a brew, which is "sealed", and both
  positions are wide, so timed turns are good enough.

  Buttons (as printed on the board: 1 = "1", 2 = "5", 3 = "30", 4 = "60")
    1  press       start the brew. During a brew: nothing changes, the light stays on for a second
       hold 3 s    during a brew: stop it. Always ends sealed: if the valve is open or opening, it is closed first
    2  hold        the motor runs for as long as it is held, to line up the marks. Ignored during a brew
    3              not used
    4  tap         for whoever sets the brewer up: opens the web page's set-up part (motor drive, test turn)
    3 and 4 are meant to be covered. A press that wakes the board counts, so nothing has to be pressed twice.

  Light: three meanings for the user, and no other use of these colours
    blue, slow pulse     brewing, leave it alone
    green, blinking      coffee is ready. For DONE_SHOW_MS, or until a button is pressed
    red                  the battery. 3 s at the start: low, the brew runs all the same. Fast blinking: empty, nothing starts
    light blue           set-up part open (blinking) or page connected to it (steady)

  Web page (web/index.html) over Bluetooth
    It can connect whenever the light is blue or green. It changes the steep, drain and turn times, from the next brew on: a
    running brew keeps the times it started with. How the motor is driven, and test turns, only after a tap on button 4.
    Limits: valid(). Saved settings survive sleep and loading a program, but ARE DROPPED WHEN THE NUMBERS BELOW CHANGE:
    whoever edits the sketch gets what it says.

  Keys over USB serial (Arduino Serial Monitor, or tools/timer.sh <keys> in the project)
    1 start   2 motor for 2 s   3 stop   4 set-up part, open / close   t one turn   s status
    p measure the motor drive (moves the motor by two nudges)
    x test: steep and drain of 10 s, on / off   d back to the built-in settings   r restart

  Bluetooth needs an antenna on J8. Never enables the DC/DC converter (the board has no inductors for it).
*/
#include <Arduino.h>
#include <Adafruit_TinyUSB.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <bluefruit.h>
#include <UTimerCore.h>
#include <UTSettings.h>                          // settings over Bluetooth: the part shared with the other apps
using namespace ut;
using namespace utset;

#define VERSION "0.2"
#define VERSION_MAJOR 0
#define VERSION_MINOR 2

// ============================ USER SETTINGS ============================
constexpr uint16_t STEEP_S = 4 * 60;             // from the press until the valve opens, in seconds
constexpr uint16_t DRAIN_S = 1 * 60;             // from open until it closes, in seconds

// One turn of the motor: opens the valve, or closes it. The motor moves in nudges, TURN_HZ of them a second, and is on for
// TURN_PWM % of the time. In a nudge it gets MOTOR_MV whatever the battery has (fast switching inside the nudge), so a turn
// is the same on a full and on a tired battery. A turn changes in steps of one nudge: 250 ms at 4 a second.
// 2250 ms was set by hand with 5 % at the voltage of a full battery (4.18 V); 7 % at 3 V gives the same push per nudge.
constexpr uint16_t TURN_MS  = 2250;
constexpr uint8_t  TURN_PWM = 7;
constexpr uint16_t TURN_HZ  = 4;
constexpr uint16_t MOTOR_MV = 3000;              // in steps of 100

constexpr uint32_t HOLD_STOP_MS     = 3000;      // button 1, during a brew
constexpr uint32_t DONE_SHOW_MS     = 2UL * 60 * 60 * 1000;   // green light
constexpr uint32_t MOTOR_MAX_RUN_MS = 60000;     // hook-up limit: 900 mAh cell, gearmotor of about 20 mA
constexpr uint16_t EMPTY_MV = 3200;              // resting cell voltage below this, on the cell alone: nothing starts
constexpr uint16_t LOW_MV   = 3600;              // below this: red light at the start of a brew. An estimate

constexpr char     PAGE_NAME[] = "Coffee brewer";   // the name in the web page's list
constexpr int8_t   BLE_TX_DBM  = 0;              // -20, -8, 0, 4 or 8
constexpr uint32_t SETUP_MS     = 120000;        // set-up part: wait this long for the page
constexpr uint32_t PAGE_IDLE_MS = 600000;        // hang up when the page has sent nothing for this long, brews not counted
// =======================================================================

constexpr uint32_t DEBOUNCE_MS = 15, TEST_WAIT_MS = 10000, AWAKE_MS = 3000;
constexpr uint32_t PRESSED_SHOW_MS = 1000, LOW_SHOW_MS = 3000, EMPTY_SHOW_MS = 10000;
constexpr uint16_t MIN_STEEP_S = 10, MAX_STEEP_S = 3600, MIN_DRAIN_S = 5, MAX_DRAIN_S = 600, MIN_TURN_MS = 100, MAX_TURN_MS = 10000;
enum : uint8_t { F_SETUP = 8, F_DRAINING = 16, F_DONE = 32 };        // for the page, in the state's flags

// Types come before the first function: the Arduino builder puts its own declarations there.
enum Phase : uint8_t { READY, STEEP, OPENING, DRAIN, CLOSING };

// ------------------------------ settings ------------------------------
// Exactly as they go over the air (UTSettings.h). web/index.html counts on this layout.
struct __attribute__((packed)) Settings {
  uint16_t steepS, drainS;
  uint16_t turnMs;
  uint8_t  pwm;                                   // %
  uint16_t hz;
  uint8_t  motorDv;                               // motor voltage in 0.1 V
  uint8_t  spare[8];                              // 0
};
static_assert(sizeof(Settings) == MAX_VALUES, "the web page counts on this layout");
constexpr char SETTINGS_FILE[] = "/coffee.set";

static Settings S;                                // what the next brew uses
static Settings brew;                             // what the running one started with
static bool fromFlash = false;                    // S came from the saved file
static bool tried = false;                        // S was changed by a test turn and not saved

static Settings builtIn() {
  Settings s;
  memset(&s, 0, sizeof(s));
  s.steepS = STEEP_S; s.drainS = DRAIN_S;
  s.turnMs = TURN_MS; s.pwm = TURN_PWM; s.hz = TURN_HZ; s.motorDv = MOTOR_MV / 100;
  return s;
}
static bool valid(const Settings &s) {
  for (uint8_t b : s.spare) if (b) return false;
  return s.steepS >= MIN_STEEP_S && s.steepS <= MAX_STEEP_S && s.drainS >= MIN_DRAIN_S && s.drainS <= MAX_DRAIN_S &&
         s.turnMs >= MIN_TURN_MS && s.turnMs <= MAX_TURN_MS && s.pwm >= 1 && s.pwm <= 100 && s.hz >= 4 && s.hz <= 10000 &&
         s.motorDv >= 15 && s.motorDv <= 42;
}
static bool sameDrive(const Settings &a, const Settings &b) { return a.pwm == b.pwm && a.hz == b.hz && a.motorDv == b.motorDv; }

static void loadSettings() {
  Settings own = builtIn(), saved;
  fromFlash = readSaved(SETTINGS_FILE, &own, &saved, sizeof(own)) && valid(saved);
  S = fromFlash ? saved : own;
  tried = false;
}
// Blocks for up to some tenths of a second (flash): not while the motor runs.
static bool saveSettings() {
  Settings own = builtIn();
  if (!save(SETTINGS_FILE, &own, &S, sizeof(S))) return false;
  fromFlash = true;
  tried = false;
  return true;
}
static void dropTried() { if (tried) { loadSettings(); Serial.println("Settings tried from the page dropped"); } }

// -------------------------------- light --------------------------------
static uint8_t ledShown = 0, showMask = 0;
static uint32_t showUntil = 0, emptyUntil = 0;
static void led(uint8_t mask) { if (mask != ledShown) { ledSteady(mask); ledShown = mask; } }
static void showFor(uint8_t mask, uint32_t ms) { showMask = mask; showUntil = (millis() + ms) | 1; led(mask); }
static bool until(uint32_t &t) { if (t && (int32_t)(millis() - t) >= 0) t = 0; return t; }

// --------------------------- the brew and the motor ---------------------------
static const char *const PHASE_NAME[] = {"ready", "steeping", "opening", "draining", "closing"};
static Phase phase = READY;
static uint32_t phaseStart, turnStart, turnLen, serialHoldUntil, doneSince, lastActivity;
static bool turning = false;                      // a timed turn is under way: the brew's, or a test turn in READY
static bool stopping = false;                     // the brew was stopped: close, but do not call it done
static bool manual = false, serialHold = false, motorWanted = false;
static bool doneShow = false, testWaits = false, setupMode = false;
static uint32_t setupSince;

static bool brewing() { return phase != READY; }
static uint32_t phaseLen() { return testWaits ? TEST_WAIT_MS : (phase == STEEP ? brew.steepS : brew.drainS) * 1000UL; }

static bool refuseIfEmpty() {
  if (!cellIsEmpty(EMPTY_MV)) return false;
  Serial.printf("Cell empty: %u mV at rest, limit %u mV. Nothing started\n", cellMv, EMPTY_MV);
  emptyUntil = (millis() + EMPTY_SHOW_MS) | 1;
  showUntil = 0;
  doneShow = false;
  return true;
}

static void useDrive(const Settings &s) { motorPwmHz = s.hz; motorTargetMv = s.motorDv * 100; }

static void startTurn(const Settings &s) {
  if (motorIsOn()) motorStop();
  useDrive(s);
  turnLen = s.turnMs;
  turning = true;
  turnStart = millis();
  motorWanted = motorStart(s.pwm);
}

static void enter(Phase p) {
  phase = p;
  phaseStart = lastActivity = millis();
  if (p == STEEP || p == DRAIN) Serial.printf("Brew: %s, %lu s\n", PHASE_NAME[p], phaseLen() / 1000);
  else Serial.printf("Brew: %s\n", PHASE_NAME[p]);
  if (p == OPENING || p == CLOSING) startTurn(brew);
}

static void startBrew() {
  if (brewing()) { showFor(BLUE, PRESSED_SHOW_MS); return; }
  if (turning || motorIsOn()) return;             // the lever is being moved
  if (refuseIfEmpty()) return;
  dropTried();                                    // a brew runs on saved settings only
  brew = S;
  doneShow = stopping = setupMode = false;
  emptyUntil = 0;
  enter(STEEP);
  if (!usbPower() && cellMv < LOW_MV) { showFor(RED, LOW_SHOW_MS); Serial.printf("Cell low: %u mV\n", cellMv); }
  else showFor(BLUE, PRESSED_SHOW_MS);
}

static void stopBrew() {
  if (!brewing()) return;
  Serial.println("Stopped");
  showUntil = 0;
  stopping = true;
  if (phase == STEEP) enter(READY);               // sealed all along
  else if (phase == DRAIN) enter(CLOSING);
  // OPENING: closes as soon as that turn is over. CLOSING: goes on.
}

static void turnFinished() {
  Serial.printf("Turn finished after %lu ms\n", millis() - turnStart);
  if (phase == OPENING) enter(stopping ? CLOSING : DRAIN);
  else if (phase == CLOSING) {
    enter(READY);
    if (stopping) return;
    doneShow = true;
    doneSince = millis();
    Serial.println("Coffee is ready");
  }
}

static void motorService() {
  if (motorWanted && !motorIsOn()) {              // the library's cut-off: stays off until the next press
    Serial.println("Motor cut off: longest run reached");
    manual = serialHold = motorWanted = false;
  }
  if (serialHold && (int32_t)(millis() - serialHoldUntil) >= 0) serialHold = false;
  if (turning) {
    if (millis() - turnStart < turnLen) return;
    motorStop();
    turning = motorWanted = false;
    turnFinished();
  }
  if ((phase == STEEP || phase == DRAIN) && millis() - phaseStart >= phaseLen()) enter(phase == STEEP ? OPENING : CLOSING);
  if (turning) return;
  bool want = (manual || serialHold) && !brewing();
  if (want && !motorIsOn()) { useDrive(S); motorWanted = motorStart(S.pwm); }
  else if (!want && motorIsOn()) { motorStop(); motorWanted = false; }
  if (want) lastActivity = millis();
}

// ------------------------------- radio -------------------------------
static bool stackUp = false, onAir = false, linkSeen = false;
static uint32_t lastCommand = 0;
static volatile uint16_t link = BLE_CONN_HANDLE_INVALID;       // written in the Bluetooth library's own task
static void onConnect(uint16_t h) { link = h; }
static void onDisconnect(uint16_t h, uint8_t reason) { (void)h; (void)reason; link = BLE_CONN_HANDLE_INVALID; }
static bool linked() { return link != BLE_CONN_HANDLE_INVALID; }

static void stackBegin() {
  if (stackUp) return;
  Bluefruit.autoConnLed(false);
  Bluefruit.begin();
  feedWatchdog();
  Bluefruit.setTxPower(BLE_TX_DBM);
  Bluefruit.Periph.setConnectCallback(onConnect);
  Bluefruit.Periph.setDisconnectCallback(onDisconnect);
  beginLink(sizeof(Settings));
  Bluefruit.Advertising.restartOnDisconnect(false);
  stackUp = true;
}

static void setupToggle() {
  if (brewing() || turning || motorIsOn()) return;
  setupMode = !setupMode;
  setupSince = lastCommand = millis();
  if (!setupMode) dropTried();
  doneShow = false;
  Serial.printf("Set-up part %s\n", setupMode ? "open: connect from the web page" : "closed");
}

// On the air while there is a reason to be. A connection stays until the page leaves or has long been idle.
static void radioService(uint32_t now) {
  if (linked() && !linkSeen) { linkSeen = true; lastCommand = now; Serial.println("Page connected"); }
  if (linkSeen && !linked()) {
    linkSeen = onAir = false;
    if (closeWaiting()) setupMode = false;
    commandLen = 0;
    setupSince = lastActivity = now;
    dropTried();
    Serial.println("Page disconnected");
  }
  if (linked()) {
    uint32_t quiet = min(now - lastCommand, now - phaseStart);
    if (!brewing() && quiet >= PAGE_IDLE_MS) { setupMode = false; Bluefruit.disconnect(link); }
    return;
  }
  if (setupMode && now - setupSince >= SETUP_MS) { setupMode = false; Serial.println("Set-up part closed: no page came"); }
  bool want = setupMode || brewing() || doneShow;
  if (want && !onAir && !motorIsOn()) {           // starting the radio takes a moment: not during a turn
    stackBegin();
    onAir = advertise(PAGE_NAME, &S, sizeof(S));
  } else if (!want && onAir) {
    Bluefruit.Advertising.stop();
    onAir = false;
  }
}

// ------------------------ the page's commands ------------------------
static void tellPage(bool turnComes, bool now) {
  bool waiting = phase == STEEP || phase == DRAIN;
  uint32_t left = waiting ? (phaseLen() - min(millis() - phaseStart, phaseLen()) + 999) / 1000 : 0;
  uint8_t more = (setupMode ? F_SETUP : 0) | (phase == DRAIN || phase == CLOSING ? F_DRAINING : 0) | (doneShow ? F_DONE : 0);
  sendState(link, COFFEE_BREWER, turnComes || motorIsOn() ? MOTOR : waiting ? WAITING : IDLE, left, fromFlash, VERSION_MAJOR, VERSION_MINOR, now, more);
}

static uint8_t runCommand(uint8_t what, uint8_t len, const Settings &wanted) {
  switch (what) {
    case C_TEST:
    case C_SAVE:
      if (len != sizeof(wanted) || !valid(wanted)) return BAD_VALUES;
      if (!setupMode && (what == C_TEST || !sameDrive(wanted, S))) return BAD_VALUES;    // only in the set-up part
      if (motorIsOn()) return BUSY;
      if (what == C_TEST && refuseIfEmpty()) return CELL_EMPTY;
      S = wanted;
      tried = true;
      if (what == C_SAVE && !saveSettings()) { loadSettings(); return NOT_SAVED; }
      return DONE_OK;
    case C_BUILTIN: {
      if (motorIsOn()) return BUSY;
      Settings own = builtIn();
      if (setupMode) { forget(SETTINGS_FILE); loadSettings(); return fromFlash ? NOT_SAVED : DONE_OK; }
      S.steepS = own.steepS;                      // the user's three numbers only
      S.drainS = own.drainS;
      S.turnMs = own.turnMs;
      if (saveSettings()) return DONE_OK;
      loadSettings();
      return NOT_SAVED;
    }
    case C_STOP:
      if (brewing()) stopBrew();
      else if (turning) { motorStop(); turning = motorWanted = false; }
      return DONE_OK;
    default: return UNKNOWN;
  }
}

static void pageService() {
  if (!stackUp || !(onAir || linked())) return;
  if (!linked()) { tellPage(false, false); return; }           // ready before a page can read it
  bool stop = commandLen && command[0] == C_STOP;
  if (turning && !stop) return;                   // answering can block for up to 0.1 s: after the turn
  Command c;
  bool answered = take(c);
  if (answered) {
    Settings wanted;
    memcpy(&wanted, c.values, sizeof(wanted));
    lastCommand = millis();
    if (c.what == C_CLOSE) { setupMode = false; Bluefruit.disconnect(link); return; }
    uint8_t result = runCommand(c.what, c.len, wanted);
    answer(c.number, result, &S, sizeof(S));
    Serial.printf("Page: command %u, result %u\n", c.what, result);
    if (c.what == C_TEST && result == DONE_OK) { tellPage(true, true); startTurn(S); return; }   // answer first, then turn
  }
  if (!turning) tellPage(false, answered);
}

// ------------------------------ buttons ------------------------------
static bool stable[4], holdDone[4];
static uint32_t lastSame[4], pressedAt[4];

static void onPress(uint8_t i) {
  if (i == 0) {
    holdDone[0] = !brewing();                     // the press that starts a brew, held on, does not stop it
    startBrew();
  } else if (i == 1) {
    if (brewing()) showFor(BLUE, PRESSED_SHOW_MS);
    else if (!refuseIfEmpty()) { manual = true; doneShow = false; }
  }
}
static void buttonService(uint32_t now) {
  for (uint8_t i = 0; i < 4; i++) {
    bool raw = buttonDown(i);
    if (raw == stable[i]) lastSame[i] = now;
    else if (now - lastSame[i] >= DEBOUNCE_MS) {
      stable[i] = raw;
      pressedAt[i] = now;
      if (raw) { holdDone[i] = false; onPress(i); }
      else if (i == 1) manual = false;
      else if (i == 3) setupToggle();
    }
    if (stable[i]) lastActivity = now;
  }
  if (stable[0] && !holdDone[0] && now - pressedAt[0] >= HOLD_STOP_MS) { holdDone[0] = true; stopBrew(); }
}

// ------------------------------- serial -------------------------------
static void status() {
  printIdentity(Serial, "coffee_brewer", VERSION);
  Serial.printf("  %s", PHASE_NAME[phase]);
  if (phase == STEEP || phase == DRAIN) Serial.printf(", %lu s left", (phaseLen() - (millis() - phaseStart) + 999) / 1000);
  Serial.printf(", motor %s%s%s\n", motorIsOn() ? "ON" : "off", doneShow ? ", coffee is ready" : "", testWaits ? ", TEST waits of 10 s" : "");
  Serial.printf("  settings (%s): steep %u s, drain %u s, turn %u ms at %u %%, %u Hz, motor %u.%u V\n",
                tried ? "tried, not saved" : fromFlash ? "saved on the board" : "built in", S.steepS, S.drainS, S.turnMs, S.pwm, S.hz, S.motorDv / 10, S.motorDv % 10);
  Serial.printf("  cell %u mV at rest, usb power %d, charging %d, up %lu s, reset reason 0x%lX\n",
                cellMv, usbPower(), charging(), millis() / 1000, (unsigned long)boot.resetReason);
  Serial.printf("  radio: %s%s\n", linked() ? "page connected" : onAir ? "on the air" : "off", setupMode ? ", set-up part open" : "");
}

static void measureDrive() {
  if (brewing() || turning || motorIsOn() || refuseIfEmpty()) return;
  MotorProbe m;
  useDrive(S);
  if (!motorProbe(S.pwm, m)) { Serial.println("Motor drive: not measured"); return; }
  Serial.printf("Motor drive: a nudge every %lu us, %lu us long, pin high %u.%u %% of it; battery %u mV, so the motor gets %lu mV\n",
                m.periodUs, m.onUs, m.levelPermille / 10, m.levelPermille % 10, m.cellMv, (unsigned long)m.cellMv * m.levelPermille / 1000);
}

static void key(int ch) {
  switch (ch) {
    case '1': startBrew(); break;
    case '2': if (!brewing() && !refuseIfEmpty()) { serialHold = true; serialHoldUntil = millis() + 2000; } break;
    case '3': stopBrew(); break;
    case '4': setupToggle(); break;
    case 't': if (!brewing() && !turning && !refuseIfEmpty()) startTurn(S); break;
    case 'p': measureDrive(); break;
    case 's': status(); break;
    case 'x': if (!brewing()) testWaits = !testWaits; Serial.printf("Steep and drain: %s\n", testWaits ? "10 s (TEST)" : "as set"); break;
    case 'd': if (!brewing() && !motorIsOn()) { forget(SETTINGS_FILE); loadSettings(); Serial.println("Built-in settings"); } break;
    case 'r': Serial.println("Restart"); Serial.flush(); delay(50); NVIC_SystemReset(); break;
    default: return;
  }
}

// --------------------------------------------------------------------------
void setup() {
  begin();                                        // watchdog, motor off, LED off, button pull-ups, first cell reading
  motorPolicy({0, 0, MOTOR_MAX_RUN_MS});          // no duty limit: the cell is large and the motor small
  InternalFS.begin();
  loadSettings();
  Serial.begin(115200);
  uint32_t now = lastActivity = millis();
  // A button already down at a restart does nothing until it is pressed anew, except the one that woke the board.
  for (uint8_t i = 0; i < 4; i++) {
    bool woke = boot.wakeButtons & (1 << i);
    stable[i] = buttonDown(i) && (!woke || i == 0);
    holdDone[i] = stable[i];
    lastSame[i] = pressedAt[i] = now;
  }
  if (boot.wakeButtons & 1) startBrew();          // it may be up again by now: the wake-up is the press
  calibrateClock();
  if ((boot.wakeButtons & 8) && !buttonDown(3)) setupToggle();   // a tap on 4 that woke the board and is over already
}

static uint8_t light(uint32_t now) {
  if (until(emptyUntil)) return now % 250 < 125 ? RED : 0;
  if (until(showUntil)) return showMask;
  if (brewing()) return (stable[0] && !holdDone[0]) || (now - phaseStart) % 2000 < 400 ? BLUE : 0;   // steady while being held to stop
  if (setupMode) return linked() || now % 1000 < 250 ? GREEN | BLUE : 0;
  if (doneShow) return (now - doneSince) % 2000 < 150 ? GREEN : 0;
  return 0;
}

void loop() {
  service();                                      // watchdog, motor cut-off, clock calibration once a minute
  while (Serial.available()) { key(Serial.read()); lastActivity = millis(); }
  buttonService(millis());
  motorService();
  radioService(millis());
  pageService();
  uint32_t now = millis();
  if (doneShow && (now - doneSince >= DONE_SHOW_MS || (cellMv < EMPTY_MV && !usbPower()))) doneShow = false;
  led(light(now));

  bool lit = showUntil || emptyUntil;
  bool quiet = !motorIsOn() && !turning && msSinceMotor() > 1000;
  if (quiet && now - lastCellMs >= 60000) measureCell();
  // Nothing to do, on the cell alone: off (about 1 uA) until a button is pressed. Never with USB power present: a
  // sleeping board does not show up on a computer.
  bool busy = brewing() || turning || motorIsOn() || setupMode || doneShow || onAir || linked() || lit;
  if (!busy && !anyButtonDown() && !usbPower() && now - lastActivity >= AWAKE_MS) sleepNow();

  uint32_t wait = 10;
  if (turning) { uint32_t ran = millis() - turnStart; wait = ran >= turnLen ? 0 : min<uint32_t>(wait, turnLen - ran); }
  delay(wait);
}
