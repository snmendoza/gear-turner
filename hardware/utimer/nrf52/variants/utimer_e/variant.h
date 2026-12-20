// Micro timer rev E / E8 (nRF52833-QDAA): pins for the Adafruit nRF52 Arduino core.
// Arduino pin n is P0.n, 32 + n is P1.n (same numbering as the schematic and boards/e-nrf52833/docs/SPEC_mini_nrf.md).
#ifndef _VARIANT_UTIMER_E_
#define _VARIANT_UTIMER_E_

/** Master clock frequency */
#define VARIANT_MCK       (64000000ul)

// No 32.768 kHz crystal on the board: the slow clock is the internal RC oscillator.
#define USE_LFRC

#include "WVariant.h"

#ifdef __cplusplus
extern "C"
{
#endif // __cplusplus

#define PINS_COUNT           (48)
#define NUM_DIGITAL_PINS     (48)
#define NUM_ANALOG_INPUTS    (1)
#define NUM_ANALOG_OUTPUTS   (0)

// RGB LED D3, low = lit
#define PIN_LED_R            (2)
#define PIN_LED_G            (3)
#define PIN_LED_B            (30)
#define LED_RED              PIN_LED_R
#define LED_GREEN            PIN_LED_G
#define LED_BLUE             PIN_LED_B
#define LED_BUILTIN          PIN_LED_R
#define LED_CONN             PIN_LED_B      // the Bluetooth library blinks this one
#define LED_STATE_ON         0

// Buttons: no resistors on the board, use INPUT_PULLUP; low = pressed
#define PIN_BTN_1            (4)
#define PIN_BTN_5            (5)
#define PIN_BTN_30           (1)
#define PIN_BTN_60           (28)
#define PIN_BUTTON1          PIN_BTN_1

// Motor switch (gate of Q1): high = motor on. Made a low output by initVariant().
#define PIN_MOTOR            (0)

// Charger status (MCP73832 STAT, open drain): INPUT_PULLUP, low = charging.
// The pull-up draws 0.23 mA while charging: switch it off (pinMode INPUT) whenever the pin is not being read.
#define PIN_CHG_STAT         (31)

// Spare pads on the bottom face (rev E8 only): TP5 = P1.09, TP6 = P0.18
#define PIN_TP5              (41)
#define PIN_TP6              (18)

// Analog: no analog signal is wired. A0 is P0.29, a pin that goes nowhere on the board.
#define PIN_A0               (29)
#define PIN_A1               (0xff)
#define PIN_A2               (0xff)
#define PIN_A3               (0xff)
#define PIN_A4               (0xff)
#define PIN_A5               (0xff)
#define PIN_A6               (0xff)
#define PIN_A7               (0xff)
static const uint8_t A0  = PIN_A0 ;
static const uint8_t A1  = PIN_A1 ;
static const uint8_t A2  = PIN_A2 ;
static const uint8_t A3  = PIN_A3 ;
static const uint8_t A4  = PIN_A4 ;
static const uint8_t A5  = PIN_A5 ;
static const uint8_t A6  = PIN_A6 ;
static const uint8_t A7  = PIN_A7 ;
#define ADC_RESOLUTION    14

#define PIN_AREF           (0xff)
#define PIN_NFC1           (9)
#define PIN_NFC2           (10)
static const uint8_t AREF = PIN_AREF;

// I2C (Wire) on the two spare pads: SDA = TP5 (P1.09), SCL = TP6 (P0.18). Needs external pull-ups.
#define WIRE_INTERFACES_COUNT 1
#define PIN_WIRE_SDA         PIN_TP5
#define PIN_WIRE_SCL         PIN_TP6

// The core wants pins for Serial1 and SPI. The board has none to give: these are chip pins that go nowhere
// (P0.11, P0.15, P0.17, P0.20, P0.29), so Serial1 and SPI do nothing useful unless rewired to the spare pads.
#define PIN_SERIAL1_RX      (11)
#define PIN_SERIAL1_TX      (15)

#define SPI_INTERFACES_COUNT 1
#define PIN_SPI_MISO         (17)
#define PIN_SPI_MOSI         (20)
#define PIN_SPI_SCK          (29)
static const uint8_t SS   = 11 ;
static const uint8_t MOSI = PIN_SPI_MOSI ;
static const uint8_t MISO = PIN_SPI_MISO ;
static const uint8_t SCK  = PIN_SPI_SCK ;

#ifdef __cplusplus
}
#endif

#endif
