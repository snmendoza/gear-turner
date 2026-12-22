# Coffee brewer

**How to brew, and the settings: https://snmendoza.github.io/gear-turner/**

A small controller with a motor for an immersion coffee brewer. It lets the coffee steep, opens the valve, lets it drain and
closes the valve again.

![The four buttons, the light and the USB-C socket](images/board.png)

| Button | What to do | What happens |
| --- | --- | --- |
| **1** | press | Starts: steep 4 minutes, open, drain 1 minute, close. Pressing it again during a brew changes nothing. |
| **1** | hold 3 seconds during a brew | Stops it. The valve always ends closed. |
| **2** | hold | Moves the lever, to line up the marks. Does nothing during a brew. |

| Light | Meaning |
| --- | --- |
| Blue, pulsing | Brewing |
| Green, blinking | Coffee is ready (for 2 hours) |
| Red for 3 seconds, then blue | Battery low. It still brews; charge it soon |
| Red, blinking fast | Battery empty. It does not brew; charge it |

## Charging

Plug in any USB-C charger or computer. Charging is deliberately gentle: **from empty it takes two to three days**. You can use it
while it charges. It contains a lithium battery: keep it dry and away from heat, do not crush or open it, and unplug it if it
ever gets hot or swells.

## Changing the times

The [page](https://snmendoza.github.io/gear-turner/) does it over Bluetooth while the light is blue or green: in Chrome on a computer or
Android phone, on an iPhone in the free browser Bluefy. Changes count from the next brew.

| Setting | Original | What it does |
| --- | --- | --- |
| Steep | 4:00 | From the press until the valve opens |
| Drain | 1:00 | How long the valve stays open |
| Motor turn | 2.25 s | How far the lever moves each time. One step is one nudge of the motor |

## For the curious: changing the program

Everything it does is in [`coffee_brewer/coffee_brewer.ino`](coffee_brewer/coffee_brewer.ino); the comment at the top describes all of it.

1. Install the [Arduino IDE](https://www.arduino.cc/en/software). In its Settings, add this line to **Additional boards manager URLs**:
   `https://adafruit.github.io/arduino-board-index/package_adafruit_index.json`
2. **Tools > Board > Boards Manager**: install **Adafruit nRF52**, version **1.7.0**.
3. Here, choose **Code > Download ZIP** and unpack it. Copy its folder `hardware` into your `Arduino` folder, so that
   `Documents/Arduino/hardware/utimer` exists. Restart the Arduino IDE.
4. Connect the brewer with a USB-C cable that carries data and **press button 2 briefly** to wake it. A sleeping brewer charges but does not
   show up on the computer.
5. **Tools > Board > Micro timer boards > Micro timer rev E (nRF52833)**, **Tools > Port**: the entry that has appeared. Open the sketch
   and press **Upload**. If it fails right at the start, press it again.

The numbers to change are under **USER SETTINGS**. Changing them there drops what the page has saved. The motor gets the same voltage (3 V)
whatever the battery has, so a turn does not get shorter as the battery empties.

In **Tools > Serial Monitor**, type `s` for the status, `x` for steep and drain times of 10 seconds (`x` again goes back), `t` for one turn of the
motor, `p` to measure how the motor is driven.

## Back to the original program

[`coffee_brewer.uf2`](coffee_brewer.uf2) loads without the Arduino IDE:

1. Unplug the brewer and wait until its light has been off for a few seconds.
2. Hold the button printed **60** (the last one, covered by the case), plug in the USB cable while holding, and keep holding for 3 seconds.
3. A drive called `UTIMERBOOT` appears. Copy `coffee_brewer.uf2` onto it. The drive disappears and the brewer restarts. A warning about the
   drive being removed is normal.

## What is in here

| | |
| --- | --- |
| `coffee_brewer/`, `coffee_brewer.uf2` | the program, and the same ready to load |
| `hardware/utimer/` | tells the Arduino IDE about this board (Nordic nRF52833) |
| `docs/` | the web pages: the brewer's, and in `timer/` the one of another device with the same board |

The first program for this board, a general gear turner with two timed turns, is in this repository's
[history](https://github.com/snmendoza/gear-turner/tree/279adb0).

Built on Adafruit's [nRF52 Arduino core](https://github.com/adafruit/Adafruit_nRF52_Arduino) and its Bluetooth library.

## Licence

[MIT](LICENSE) for the files in this repository. `coffee_brewer.uf2` also contains compiled parts of Adafruit's nRF52 Arduino core and
the Arduino core it is based on, which keep their own licences (mostly LGPL 2.1, with their source at the link above).
