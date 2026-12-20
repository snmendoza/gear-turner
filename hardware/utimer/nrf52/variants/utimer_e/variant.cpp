// Micro timer rev E / E8: pin table and start-up pin states. Arduino pin n is P0.n, 32 + n is P1.n.
#include "variant.h"
#include "wiring_constants.h"
#include "wiring_digital.h"
#include "nrf.h"

const uint32_t g_ADigitalPinMap[] =
{
  // P0
  0 , 1 , 2 , 3 , 4 , 5 , 6 , 7 ,
  8 , 9 , 10, 11, 12, 13, 14, 15,
  16, 17, 18, 19, 20, 21, 22, 23,
  24, 25, 26, 27, 28, 29, 30, 31,

  // P1
  32, 33, 34, 35, 36, 37, 38, 39,
  40, 41, 42, 43, 44, 45, 46, 47
};

void initVariant()
{
  // The core presets every output latch high so that LEDs wired like these start dark. The motor is the opposite:
  // high = running. Its pin is made a low output here, before any sketch code, so that no sketch can start the
  // motor by forgetting to.
  digitalWrite(PIN_MOTOR, LOW);
  pinMode(PIN_MOTOR, OUTPUT);

  pinMode(LED_RED, OUTPUT);   ledOff(LED_RED);
  pinMode(LED_GREEN, OUTPUT); ledOff(LED_GREEN);
  pinMode(LED_BLUE, OUTPUT);  ledOff(LED_BLUE);
}
