// UTimerCore: what every sketch on the micro timer boards (rev E / E8, nRF52833) needs.
//
// Two kinds of rule, kept apart on purpose:
//   Board rules, the same for every sketch and enforced here without options
//     - the motor pin is low before it is an output, at start-up, in sleep and whenever the motor is stopped;
//     - a watchdog runs from ut::begin() on (the board has no reset button); a hung sketch restarts, motor off;
//     - the charger status input has its pull-up only for the instant it is read (0.23 mA otherwise while charging);
//     - the DC/DC converter is never enabled (no inductors on the board): nothing here touches it, and no sketch may.
//   Hook-up rules, which depend on the cell and motor fitted and are therefore each sketch's own settings
//     - how long the motor may run (ut::motorPolicy). The motor does not run at all until a sketch has stated this;
//     - at which cell voltage to stop (ut::cellIsEmpty takes the threshold);
//     - LED levels (ut::ledLevel, ut::ledBlipMs);
//     - how fast the motor is switched when it runs at less than fully on (ut::motorPwmHz).
#pragma once
#include <Arduino.h>

#define UT_CORE_VERSION "1.3"

namespace ut {

enum : uint8_t { RED = 1, GREEN = 2, BLUE = 4, YELLOW = 3, WHITE = 7 };   // colour masks
extern const uint8_t BUTTON[4];          // pins of "1", "5", "30", "60"
extern const uint8_t LEDPIN[3];          // pins of red, green, blue

// ---------------------------------------------------------------- start-up
struct Boot {
  uint32_t resetReason;                  // POWER.RESETREAS as it was at start-up
  uint32_t wakeLatch;                    // GPIO latch at start-up
  bool fromSleep;                        // this start is a wake from System OFF
  uint8_t wakeButtons;                   // bit i set: BUTTON[i] woke the chip (only when fromSleep)
};
extern Boot boot;

// First thing in setup(): watchdog (8 s), motor off, LED off, button pull-ups, charger pin, first cell reading.
void begin();
void feedWatchdog();
// Once per loop(): feeds the watchdog, stops a motor that has run its allowance, recalibrates the clock once a minute.
void service();
// One line saying what runs on this board, for the sketch's status output.
void printIdentity(Print &out, const char *app, const char *version);

// ---------------------------------------------------------------- clock
// The slow clock is the RC oscillator (no 32.768 kHz crystal): a few percent off unless calibrated against the 32 MHz
// crystal, about 0.05 % when it is. Skipped while the Bluetooth stack runs (it calibrates by itself).
void calibrateClock();

// ---------------------------------------------------------------- cell and USB power
extern uint16_t cellMv;                  // last resting reading (motor off)
extern uint16_t loadedMv;                // last reading taken with the motor on
extern uint32_t lastCellMs;              // when cellMv was taken
uint16_t readCellMv();                   // the cell voltage right now, through the chip's VDDH / 5 input; 0 = failed
void measureCell();                      // updates cellMv; call only with the motor off
bool usbPower();
bool charging();                         // the charger's status line: true while it is charging
// On the cell alone and below emptyMv at rest. Never true on USB power. The reading is fresh unless the motor ran in
// the last second (the cell is still recovering then).
bool cellIsEmpty(uint16_t emptyMv);
// Three red flashes, then waits (3 s at most) until every button is up, so that sleeping does not wake at once.
void showEmpty();

// ---------------------------------------------------------------- LED
extern uint8_t ledLevel[3];              // red, green, blue: PWM level of a plain colour, 0..255 (green looks brighter)
extern uint8_t ledBlipMs[3];             // red, green, blue: length of a blip
void ledRgb(uint8_t r, uint8_t g, uint8_t b);   // raw PWM levels, 980 Hz; all zero = off and PWM stopped
void ledSteady(uint8_t mask);            // a plain colour at the balanced levels; 0 = off
void ledFlash(uint8_t mask, uint16_t ms);        // blocks
void ledBlip(uint8_t mask);              // short, plain pin switching (no PWM, no fast clock); blocks for the blip
bool ledIsOn();

// ---------------------------------------------------------------- motor
struct MotorPolicy {
  uint16_t maxOnMs;                      // at most this much motor time ...
  uint16_t windowMs;                     // ... in any window of this length. Both 0: no such limit
  uint32_t maxRunMs;                     // one continuous run is cut off after this long. 0: no cut-off
};
void motorPolicy(const MotorPolicy &p);  // required: until it is called the motor does not run
// How often per second the motor is switched on and off when it runs at less than 100 %. 4 to 10000; applies from the
// next start. 10000 (the default) is smooth, but weakens the motor in proportion: at a low percentage it may not turn
// at all. A few Hz to a few tens give full-voltage bursts instead: full torque in each, slow and jerky on average.
extern uint16_t motorPwmHz;
// The voltage the motor gets while it is on, for motorStart: 0 (the default) = the cell's, whatever that is. Otherwise the
// on part is itself switched at 10 kHz with a duty of motorTargetMv / cellMv (3000: 71 % at 4.2 V, 86 % at 3.5 V), so the
// motor pushes the same on a full and on a tired cell. Independent of dutyPercent and motorPwmHz. The cell is measured
// at the start of the run, unless the motor ran in the last second.
extern uint16_t motorTargetMv;
uint16_t motorBudget();                  // motor time available now under maxOnMs / windowMs (65535 = no limit)
// Blocking pulse at an average of targetMv (PWM duty = targetMv / cell voltage). Shortened or skipped if the budget
// is short. Returns the time it ran. A pulse of 80 ms or more also updates loadedMv.
uint16_t motorPulse(uint16_t ms, uint16_t targetMv);
// Continuous run at dutyPercent (100 = fully on, no PWM). Returns false if the policy does not allow it now.
// Ends with motorStop(), with the policy's cut-off in service(), with sleep, or with a watchdog restart.
bool motorStart(uint8_t dutyPercent);
void motorStop();
// Bench check without an oscilloscope: runs the motor like motorStart(dutyPercent) for two periods of motorPwmHz (10 Hz or
// less) and watches the motor pin. Blocks. on: length of a burst; level: share of the time the pin is high within it.
struct MotorProbe { uint32_t periodUs, onUs; uint16_t levelPermille, cellMv; };
bool motorProbe(uint8_t dutyPercent, MotorProbe &result);
bool motorIsOn();
uint32_t msSinceMotor();                 // since the motor last stopped; 0xFFFFFFFF = never ran

// ---------------------------------------------------------------- buttons and sleep
bool buttonDown(uint8_t i);              // raw level, no debounce
bool anyButtonDown();
// System OFF (about 1 uA): motor and LED off, charger pin without pull-up, every button set to wake. Does not return;
// waking is a restart. Works with or without the Bluetooth stack enabled (an open connection is simply dropped).
void sleepNow();

}  // namespace ut
