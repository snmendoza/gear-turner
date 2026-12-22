#include "UTimerCore.h"

namespace ut {

const uint8_t BUTTON[4] = {PIN_BTN_1, PIN_BTN_5, PIN_BTN_30, PIN_BTN_60};
const uint8_t LEDPIN[3] = {LED_RED, LED_GREEN, LED_BLUE};
Boot boot;
uint16_t cellMv = 3800, loadedMv = 0;
uint32_t lastCellMs = 0;
uint8_t ledLevel[3] = {255, 90, 255};
uint8_t ledBlipMs[3] = {8, 3, 8};

static uint32_t lastCalMs;

// ---------------------------------------------------------------- watchdog
void feedWatchdog() { NRF_WDT->RR[0] = WDT_RR_RR_Reload; }
static void startWatchdog() {
  if (NRF_WDT->RUNSTATUS) return;             // survives a soft reset, and cannot be set up twice
  NRF_WDT->CONFIG = WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos | WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos;
  NRF_WDT->CRV = 8 * 32768 - 1;
  NRF_WDT->RREN = WDT_RREN_RR0_Msk;
  NRF_WDT->TASKS_START = 1;
}

// ---------------------------------------------------------------- clock
static bool waitFor(volatile uint32_t &event, uint32_t ms) {
  for (uint32_t t = 0; t < ms * 10 && !event; t++) delayMicroseconds(100);
  return event;
}
static bool stackOn() {                       // the Bluetooth stack (SoftDevice) is enabled: it then owns the power and clock blocks
  uint8_t sd = 0;
  sd_softdevice_is_enabled(&sd);
  return sd;
}
bool usbPower() {
  uint32_t status = 0;
  if (stackOn()) sd_power_usbregstatus_get(&status);
  else status = NRF_POWER->USBREGSTATUS;
  return status & POWER_USBREGSTATUS_VBUSDETECT_Msk;
}

void calibrateClock() {
  if (stackOn()) { lastCalMs = millis(); return; }   // a running Bluetooth stack owns the clock and calibrates it itself
  const uint32_t XTAL_ON = (CLOCK_HFCLKSTAT_SRC_Xtal << CLOCK_HFCLKSTAT_SRC_Pos) | (CLOCK_HFCLKSTAT_STATE_Running << CLOCK_HFCLKSTAT_STATE_Pos);
  bool wasOn = (NRF_CLOCK->HFCLKSTAT & (CLOCK_HFCLKSTAT_SRC_Msk | CLOCK_HFCLKSTAT_STATE_Msk)) == XTAL_ON;   // USB keeps it on
  if (!wasOn) {
    NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
    NRF_CLOCK->TASKS_HFCLKSTART = 1;
    waitFor(NRF_CLOCK->EVENTS_HFCLKSTARTED, 10);
  }
  NRF_CLOCK->EVENTS_DONE = 0;
  NRF_CLOCK->TASKS_CAL = 1;
  for (int i = 0; i < 60 && !NRF_CLOCK->EVENTS_DONE; i++) delay(1);
  if (!wasOn && !usbPower()) NRF_CLOCK->TASKS_HFCLKSTOP = 1;
  lastCalMs = millis();
}

// ---------------------------------------------------------------- cell voltage (the chip's own VDDH / 5 input)
uint16_t readCellMv() {
  static volatile int16_t raw;
  NRF_SAADC->ENABLE = 1;
  NRF_SAADC->RESOLUTION = SAADC_RESOLUTION_VAL_12bit;
  NRF_SAADC->OVERSAMPLE = 0;
  NRF_SAADC->CH[0].PSELP = SAADC_CH_PSELP_PSELP_VDDHDIV5;
  NRF_SAADC->CH[0].PSELN = SAADC_CH_PSELN_PSELN_NC;
  NRF_SAADC->CH[0].CONFIG = (SAADC_CH_CONFIG_GAIN_Gain1_2 << SAADC_CH_CONFIG_GAIN_Pos) |          // range 0 .. 1.2 V
                            (SAADC_CH_CONFIG_REFSEL_Internal << SAADC_CH_CONFIG_REFSEL_Pos) |      // 0.6 V reference
                            (SAADC_CH_CONFIG_TACQ_40us << SAADC_CH_CONFIG_TACQ_Pos);
  NRF_SAADC->RESULT.PTR = (uint32_t)&raw;
  NRF_SAADC->RESULT.MAXCNT = 1;
  NRF_SAADC->EVENTS_STARTED = 0; NRF_SAADC->TASKS_START = 1;  waitFor(NRF_SAADC->EVENTS_STARTED, 5);
  NRF_SAADC->EVENTS_END = 0;     NRF_SAADC->TASKS_SAMPLE = 1; bool ok = waitFor(NRF_SAADC->EVENTS_END, 5);
  NRF_SAADC->EVENTS_STOPPED = 0; NRF_SAADC->TASKS_STOP = 1;   waitFor(NRF_SAADC->EVENTS_STOPPED, 5);
  NRF_SAADC->CH[0].PSELP = SAADC_CH_PSELP_PSELP_NC;
  NRF_SAADC->ENABLE = 0;
  if (!ok || raw < 0) return 0;
  return (uint32_t)raw * 6000 / 4096;         // 1.2 V full scale, times 5
}
void measureCell() {
  uint16_t mv = readCellMv();
  if (mv) cellMv = mv;
  lastCellMs = millis();
}
bool charging() {
  pinMode(PIN_CHG_STAT, INPUT_PULLUP);
  delayMicroseconds(200);
  bool low = !digitalRead(PIN_CHG_STAT);
  pinMode(PIN_CHG_STAT, INPUT);
  return low;
}
bool cellIsEmpty(uint16_t emptyMv) {
  if (usbPower()) return false;               // on USB power the charger carries the load
  if (!motorIsOn() && msSinceMotor() > 1000) measureCell();
  return cellMv < emptyMv;
}
void showEmpty() {
  for (int i = 0; i < 3; i++) { ledFlash(RED, 90); delay(130); }
  feedWatchdog();
  for (int t = 0; t < 300 && anyButtonDown(); t++) delay(10);
}

// ---------------------------------------------------------------- LED
static bool ledPwm, ledLit;
static void ledPinsOff() { for (uint8_t pin : LEDPIN) { digitalWrite(pin, !LED_STATE_ON); pinMode(pin, OUTPUT); } }
void ledRgb(uint8_t r, uint8_t g, uint8_t b) {
  if (!r && !g && !b) {
    if (ledPwm) { HwPWM1.stop(); for (uint8_t pin : LEDPIN) HwPWM1.removePin(pin); ledPwm = false; }
    ledPinsOff();
    ledLit = false;
    return;
  }
  if (!ledPwm) {
    HwPWM1.setClockDiv(PWM_PRESCALER_PRESCALER_DIV_64);     // 250 kHz / 255 = 980 Hz
    HwPWM1.setMaxValue(255);
    for (uint8_t pin : LEDPIN) HwPWM1.addPin(pin);
    HwPWM1.begin();
    ledPwm = true;
  }
  const uint8_t v[3] = {r, g, b};
  for (int c = 0; c < 3; c++) HwPWM1.writePin(LEDPIN[c], v[c], true);   // inverted: low = lit
  ledLit = true;
}
void ledSteady(uint8_t mask) {
  ledRgb((mask & RED) ? ledLevel[0] : 0, (mask & GREEN) ? ledLevel[1] : 0, (mask & BLUE) ? ledLevel[2] : 0);
}
void ledFlash(uint8_t mask, uint16_t ms) { ledSteady(mask); delay(ms); ledSteady(0); }
void ledBlip(uint8_t mask) {
  if (ledPwm) ledSteady(0);
  uint8_t longest = 0;
  for (int c = 0; c < 3; c++) if (mask & (1 << c)) { digitalWrite(LEDPIN[c], LED_STATE_ON); longest = max(longest, ledBlipMs[c]); }
  for (uint8_t t = 1; t <= longest; t++) {
    delay(1);
    for (int c = 0; c < 3; c++) if (t >= ledBlipMs[c]) digitalWrite(LEDPIN[c], !LED_STATE_ON);
  }
  ledPinsOff();
}
bool ledIsOn() { return ledLit; }

// ---------------------------------------------------------------- motor
// The window limit is exact: a list of the recent runs, and the sum of those that ended inside the window. A run that
// straddles the window's start counts in full, so the limit errs on the safe side.
static MotorPolicy policy;
static bool policySet, motorOn, motorPwm, motorChop;
static uint32_t motorStartMs, motorAllowMs, lastMotorEnd;
static struct { uint32_t end; uint16_t ms; } runs[24];
static uint8_t runHead;

void motorPolicy(const MotorPolicy &p) { policy = p; policySet = true; }
bool motorIsOn() { return motorOn; }
uint32_t msSinceMotor() { return lastMotorEnd ? millis() - lastMotorEnd : 0xFFFFFFFFu; }

uint16_t motorBudget() {
  if (!policySet) return 0;
  if (!policy.maxOnMs || !policy.windowMs) return 65535;
  uint32_t now = millis(), used = 0;
  for (auto &r : runs) if (r.ms && now - r.end < policy.windowMs) used += r.ms;
  auto &next = runs[runHead];                 // the slot the next run would take: still inside the window = list full
  if (next.ms && now - next.end < policy.windowMs) return 0;
  return used >= policy.maxOnMs ? 0 : policy.maxOnMs - used;
}
static void motorPinLow() { digitalWrite(PIN_MOTOR, LOW); pinMode(PIN_MOTOR, OUTPUT); }
uint16_t motorPwmHz = 10000, motorTargetMv = 0;
// The PWM unit counts to at most 32767. Fast: 1 MHz steps (10 kHz = 100 steps, 1 kHz = 1000). Slow: 125 kHz steps
// (100 Hz = 1250 steps, 4 Hz = 31250). Each period starts with its on part, so a run starts with a burst.
static void motorPwmOn(uint32_t dutyPercent, uint32_t levelPermille = 1000) {
  uint32_t hz = constrain(motorPwmHz, 4, 10000);
  bool fast = hz >= 1000;
  uint32_t top = (fast ? 1000000UL : 125000UL) / hz;
  HwPWM0.addPin(PIN_MOTOR);
  HwPWM0.setClockDiv(fast ? PWM_PRESCALER_PRESCALER_DIV_16 : PWM_PRESCALER_PRESCALER_DIV_128);
  HwPWM0.setMaxValue(top);
  HwPWM0.begin();
  HwPWM0.writePin(PIN_MOTOR, top * min<uint32_t>(dutyPercent, 100) / 100 * levelPermille / 1000);
  motorPwm = true;
}
// Slow bursts, each one switched at 10 kHz to levelPermille of the cell voltage. The PWM unit plays a list of compare
// values from memory over and over, one for every 0.5 ms of a burst period: nothing else on the chip can disturb it.
static uint16_t chopList[500];                // 4 Hz, the slowest: 250 ms
static void motorChopOn(uint32_t dutyPercent, uint32_t levelPermille) {
  constexpr uint16_t TOP = 1600;              // 16 MHz / 1600 = 10 kHz
  uint32_t n = 2000 / constrain(motorPwmHz, 4, 200), on = constrain((n * dutyPercent + 50) / 100, 1UL, n);
  for (uint32_t i = 0; i < n; i++) chopList[i] = (i < on ? TOP * levelPermille / 1000 : 0) | 0x8000;   // bit 15: high first
  NRF_PWM_Type *p = NRF_PWM0;                 // the unit HwPWM0 uses otherwise; never both at once
  p->ENABLE = 0;
  p->PSEL.OUT[0] = g_ADigitalPinMap[PIN_MOTOR];
  for (int c = 1; c < 4; c++) p->PSEL.OUT[c] = 0xFFFFFFFF;
  p->MODE = PWM_MODE_UPDOWN_Up;
  p->PRESCALER = PWM_PRESCALER_PRESCALER_DIV_1;
  p->COUNTERTOP = TOP;
  p->DECODER = PWM_DECODER_LOAD_Common << PWM_DECODER_LOAD_Pos | PWM_DECODER_MODE_RefreshCount << PWM_DECODER_MODE_Pos;
  for (int s = 0; s < 2; s++) { p->SEQ[s].PTR = (uint32_t)chopList; p->SEQ[s].CNT = n; p->SEQ[s].REFRESH = 4; p->SEQ[s].ENDDELAY = 0; }
  p->LOOP = 1;                                // list, list, and by the shortcut again from the start
  p->SHORTS = PWM_SHORTS_LOOPSDONE_SEQSTART0_Msk;
  p->ENABLE = 1;
  p->TASKS_SEQSTART[0] = 1;
  motorChop = true;
}
static void motorChopOff() {
  NRF_PWM0->SHORTS = 0;
  NRF_PWM0->EVENTS_STOPPED = 0;
  NRF_PWM0->TASKS_STOP = 1;                   // at the end of the present 0.1 ms
  for (int t = 0; t < 50 && !NRF_PWM0->EVENTS_STOPPED; t++) delayMicroseconds(10);
  NRF_PWM0->ENABLE = 0;
  NRF_PWM0->LOOP = 0;
  NRF_PWM0->PSEL.OUT[0] = 0xFFFFFFFF;         // the pin is an ordinary low output again
  motorChop = false;
}
static void motorOff(uint32_t ranMs) {
  if (motorChop) motorChopOff();
  if (motorPwm) { HwPWM0.writePin(PIN_MOTOR, 0); HwPWM0.stop(); HwPWM0.removePin(PIN_MOTOR); motorPwm = false; }
  motorPinLow();
  motorOn = false;
  if (!ranMs) return;
  lastMotorEnd = millis() | 1;
  runs[runHead] = {millis(), (uint16_t)min<uint32_t>(ranMs, 65535)};
  runHead = (runHead + 1) % (sizeof(runs) / sizeof(runs[0]));
}

uint16_t motorPulse(uint16_t ms, uint16_t targetMv) {
  if (motorOn) return 0;
  ms = min(ms, motorBudget());
  if (policy.maxRunMs) ms = min<uint32_t>(ms, policy.maxRunMs);
  if (ms < 10) return 0;
  uint32_t duty = (uint32_t)targetMv * 100 / max<uint16_t>(cellMv, targetMv);
  motorOn = true;
  motorPwmOn(constrain(duty, 20, 100));
  if (ms >= 80) { delay(60); uint16_t mv = readCellMv(); if (mv) loadedMv = mv; delay(ms - 60); }
  else delay(ms);
  motorOff(ms);
  feedWatchdog();
  return ms;
}

bool motorStart(uint8_t dutyPercent) {
  if (motorOn) return true;
  uint32_t allow = motorBudget();
  if (allow == 65535) allow = 0xFFFFFFFFu;
  if (policy.maxRunMs) allow = min<uint32_t>(allow, policy.maxRunMs);
  if (allow < 10) return false;
  if (motorTargetMv && msSinceMotor() > 1000) measureCell();
  uint32_t level = motorTargetMv ? min<uint32_t>(1000UL * motorTargetMv / max<uint16_t>(cellMv, 1), 1000) : 1000;
  motorAllowMs = allow;
  motorStartMs = millis();
  motorOn = true;
  if (level < 1000 && motorPwmHz <= 200) motorChopOn(min<uint8_t>(dutyPercent, 100), level);
  else if (level < 1000) motorPwmOn(dutyPercent, level);
  else if (dutyPercent >= 100) { digitalWrite(PIN_MOTOR, HIGH); pinMode(PIN_MOTOR, OUTPUT); }
  else motorPwmOn(dutyPercent);
  return true;
}
void motorStop() { motorOff(motorOn ? max<uint32_t>(millis() - motorStartMs, 1) : 0); }

bool motorProbe(uint8_t dutyPercent, MotorProbe &r) {
  if (motorOn || motorPwmHz > 10) return false;
  NRF_GPIO_Type *port = PIN_MOTOR < 32 ? NRF_P0 : NRF_P1;
  uint32_t pin = PIN_MOTOR & 31, mask = 1UL << pin, us = 1000000UL / motorPwmHz;
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;        // 64 counts per us; at 4 Hz or more it does not wrap in here
  if (!motorStart(dutyPercent)) return false;
  port->PIN_CNF[pin] &= ~GPIO_PIN_CNF_INPUT_Msk;       // lets the output be read back
  uint32_t t0 = DWT->CYCCNT, now, first = 0, last = 0, second = 0, high = 0, before = 0;
  bool wasUp = false;
  while ((now = DWT->CYCCNT - t0) < 64 * (us + us / 2)) {      // one and a half periods: two bursts begin
    bool up = port->IN & mask;
    if (up && last && !second && now - last > 64 * 1000) second = now;     // low for over 1 ms: the next burst
    if (second) continue;
    if (up && !first) first = now | 1;
    if (!first) continue;
    if (wasUp) high += now - before;          // by time, not by number of looks: a look takes longer when the pin is high
    if (up) last = now;
    wasUp = up;
    before = now;
  }
  motorStop();
  feedWatchdog();
  if (!first || !second) return false;
  r.periodUs = (second - first) / 64;
  r.onUs = (last - first) / 64;
  r.levelPermille = 1000ULL * high / max<uint32_t>(last - first, 1);
  r.cellMv = cellMv;
  return true;
}

// ---------------------------------------------------------------- buttons and sleep
bool buttonDown(uint8_t i) { return !digitalRead(BUTTON[i & 3]); }
bool anyButtonDown() { for (uint8_t pin : BUTTON) if (!digitalRead(pin)) return true; return false; }

void sleepNow() {
  ledSteady(0);
  motorStop();
  pinMode(PIN_CHG_STAT, INPUT);
  for (uint8_t pin : BUTTON) nrf_gpio_cfg_sense_input(g_ADigitalPinMap[pin], NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_SENSE_LOW);
  NRF_GPIO->LATCH = NRF_GPIO->LATCH;          // clear, so the next start-up sees only what woke it
  if (stackOn()) sd_power_system_off();       // with the Bluetooth stack enabled the request has to go through it
  NRF_POWER->SYSTEMOFF = 1;                   // direct register write: valid while the stack is not enabled
  for (;;) { }
}

// ---------------------------------------------------------------- start-up and housekeeping
void begin() {
  boot.resetReason = readResetReason();
  boot.wakeLatch = NRF_GPIO->LATCH;
  NRF_GPIO->LATCH = boot.wakeLatch;
  startWatchdog();
  motorPinLow();
  ledPinsOff();
  pinMode(PIN_CHG_STAT, INPUT);
  for (uint8_t pin : BUTTON) pinMode(pin, INPUT_PULLUP);
  boot.fromSleep = boot.resetReason & POWER_RESETREAS_OFF_Msk;
  boot.wakeButtons = 0;
  if (boot.fromSleep)
    for (int i = 0; i < 4; i++) if (boot.wakeLatch & (1u << g_ADigitalPinMap[BUTTON[i]])) boot.wakeButtons |= 1 << i;
  measureCell();
}

void service() {
  feedWatchdog();
  if (motorOn && millis() - motorStartMs >= motorAllowMs) motorStop();
  if (!motorOn && millis() - lastCalMs >= 60000) calibrateClock();
}

void printIdentity(Print &out, const char *app, const char *version) {
  out.printf("%s %s on %s, UTimerCore %s, built %s\n", app, version, "utimer_e (rev E / E8, nRF52833)", UT_CORE_VERSION, __DATE__);
}

}  // namespace ut
