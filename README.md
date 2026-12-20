# Gear turner

A small button-operated timer with a motor. Press a button: four minutes later it turns a gear, and one minute after
that it turns it once more.

![The four buttons, the light and the USB-C socket](images/board.png)

## Using it

| Button | What to do | What happens |
| --- | --- | --- |
| **1** | press | Starts the routine: **wait 4 minutes, turn, wait 1 minute, turn, done.** Each turn lasts about 2 seconds. |
| **5** | hold | Runs the motor for as long as you hold it, up to a minute. Works during the routine too, without changing its timing. |
| **30** | hold 1 second | Cancels the routine, also in the middle of a turn. |
| **60** | hold 2 seconds | Bluetooth pairing. Optional, see [Phone alert](#phone-alert-experimental). |

It switches itself off when there is nothing to do, and any button wakes it. There is no power switch.

**What the light means**

| Light | Meaning |
| --- | --- |
| One green flash | Routine started |
| Short blue blink every 2 seconds | Waiting for the next turn |
| Steady red | Motor running |
| Three slow green flashes | Finished (after the second turn) |
| One long red flash | Cancelled |
| One very short red flash | Routine already running, press ignored |
| Three quick red flashes | **Battery empty**, nothing was started. Charge it. |

## Charging

Plug in any USB-C charger or computer. Charging is deliberately gentle: **from empty it takes two to three days**. You can
use it while it charges. No light shows that it is charging or full. A charge should last for months (an estimate, not measured).

It contains a lithium battery: keep it dry, do not crush or open it, and unplug it if it ever gets hot or swells.

## Changing the timings

You change a number in the program and load it again over USB. The first time takes about half an hour, after that a minute.

### 1. Set up the computer (once)

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. In its Settings, add this line to **Additional boards manager URLs**:
   `https://adafruit.github.io/arduino-board-index/package_adafruit_index.json`
3. Open **Tools > Board > Boards Manager**, search for **Adafruit nRF52** and install version **1.7.0**.
4. On this page choose **Code > Download ZIP** and unpack it.
5. Copy the folder `hardware` from it into your `Arduino` folder (`Documents/Arduino`), so that
   `Documents/Arduino/hardware/utimer` exists. Restart the Arduino IDE.

### 2. Change the numbers

Open `gear_turner/gear_turner.ino`. The settings are near the top, under **USER SETTINGS**:

| Setting | Now | What it does |
| --- | --- | --- |
| `WAIT_MS` | `4UL * 60 * 1000,`<br>`1UL * 60 * 1000` | The waits, one line per turn. The first is from the press to the first turn, the second from the end of the first turn to the second. Change the `4` or `1` for other minutes; add a line for a third turn, or remove one for a single turn. |
| `TURN_MS` | `2250` | How long the motor turns, in thousandths of a second. Keep it below 60000. |
| `TURN_PWM` | `5` | Speed, in percent. Higher is faster. |
| `TURN_HZ` | `4` | Nudges per second. The motor moves in small full-strength nudges. Higher is smoother but weaker; 4 is the lowest. |

With these settings one turn is nine nudges, one every 250 ms. To turn a little further or less, change `TURN_MS` in steps of 250.

### 3. Load it

1. Connect the timer with a USB-C cable that carries data (some cables only charge), then **press any button** to
   wake it: a sleeping timer charges but does not show up on the computer. Hold **30** for a second if that started
   the routine.
2. **Tools > Board > Micro timer boards > Micro timer rev E (nRF52833)**.
3. **Tools > Port**: the entry that appears when you plug the timer in.
4. Press **Upload** (the arrow). If it fails right at the start, press it again.

Loading restarts the timer, so a running routine is lost.

### Trying a turn before you commit to it

With the timer connected, open **Tools > Serial Monitor**, type one of these and press Enter:

| Type | Effect |
| --- | --- |
| `t` | one turn now |
| `+` or `-` | turn 0.1 s longer or shorter |
| `>` or `<` | faster or slower, by 5 % |
| `]` or `[` | more or fewer nudges per second |
| `x` | make every wait 10 seconds, for testing the whole routine quickly; `x` again goes back |
| `s` | show the current settings, battery voltage and whether it is charging |

These changes are forgotten when it switches off. Put the numbers you like into the program and load it.

## Back to the original

[`gear_turner.uf2`](gear_turner.uf2) is the original program, ready to load without the Arduino IDE:

1. Unplug the timer and wait until it is off (a few seconds after the last light).
2. Hold button **60**, plug in the USB cable while holding, and keep holding for 3 seconds.
3. A drive called `UTIMERBOOT` appears on the computer. Copy `gear_turner.uf2` onto it. The drive disappears and the timer
   restarts. A warning about the drive being removed is normal.

## If something is wrong

| Problem | Try |
| --- | --- |
| Nothing happens on a button press | Charge it for a few hours. |
| Three quick red flashes | The battery is empty. Charge it. |
| The motor twitches but does not turn | Raise `TURN_PWM`. |
| The computer does not see it | Press a button to wake it. Then try another USB-C cable, then the steps under *Back to the original*. |

## Phone alert (experimental)

This part is **not tested with a phone**. It uses the small antenna on the board. When the routine ends, the timer
connects to a paired phone for a few seconds, which an automation on the phone can use as its signal.

1. Tap **60** once to wake the timer, then hold it for 2 seconds until the light blinks blue.
2. iPhone: Settings > Bluetooth > **uTimer-turner** > Pair. A white light confirms it.
3. Shortcuts > Automation > Bluetooth > uTimer-turner > *Is Connected*, *Run Immediately*, with the action *Show Notification*.

It also broadcasts a BTHome button press at the end of each routine, which Home Assistant can pick up by itself.

## What is in here

| | |
| --- | --- |
| `gear_turner/` | the program |
| `gear_turner.uf2` | the same program, ready to load |
| `hardware/utimer/` | tells the Arduino IDE about this board (Nordic nRF52833) |

Built on Adafruit's [nRF52 Arduino core](https://github.com/adafruit/Adafruit_nRF52_Arduino) and its Bluetooth library.

## Licence

[MIT](LICENSE) for the files in this repository. `gear_turner.uf2` also contains compiled parts of Adafruit's nRF52
Arduino core and the Arduino core it is based on, which keep their own licences (mostly LGPL 2.1, with their source at
the link above).
