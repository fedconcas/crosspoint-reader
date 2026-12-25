# Clock, Timer and Sleep Clock (fork of CrossPoint Reader)

This fork adds three things to CrossPoint Reader, based on release 2.1.0:

1. **Clock & Timer app**: a clock and a focus timer on the home screen.
2. **Clock While Asleep**: the sleep screen shows the time and updates it every
   minute, built to use as little battery as possible.
3. **Sleep Between Page Turns**: while you read, the processor sleeps between
   page turns instead of staying awake.

Everything else is unchanged upstream CrossPoint.

> Status: experimental. It builds in CI and the code has been reviewed, but
> long-term battery use has not been measured on hardware yet.

## Download and install

1. Download the firmware for your device from the
   [Releases page](https://github.com/fedconcas/crosspoint-reader/releases):
   - `crosspoint-sleep-clock-x4-classic.bin`: Xteink X4 Classic (ESP32-S3).
   - `crosspoint-sleep-clock-x4-x3.bin`: Xteink X4 / X3 (ESP32-C3). These
     devices get the Clock & Timer app only. Clock While Asleep needs an
     ESP32-S3 device with a real-time clock chip.
2. Copy the `.bin` file to the root of the SD card. You can use **File
   Transfer** in CrossPoint and upload it from a browser.
3. On the reader, open **Settings › General › SD Firmware Update** and choose
   the file.

To go back, install an official CrossPoint release the same way.

Set the clock once: connect to Wi-Fi (for example with File Transfer) so the
reader can sync the time, and pick your time zone in **Settings › General ›
Clock**.

## Clock & Timer app

Open **Clock** from the home screen.

| Screen | Button | Action |
| --- | --- | --- |
| Clock | Confirm | Switch to the timer |
| Clock | Back | Return to the home screen |
| Timer | Confirm | Start, pause or resume |
| Timer (not started) | Previous / Next | Change the length (focus ±5 min, breaks ±1 min) |
| Timer (paused) | Previous | Reset the current phase |
| Timer (paused) | Next | Skip to the next phase |
| Timer | Back | Return to the clock |

- Phases: Focus 25 min, Short break 5 min, Long break 15 min. A long break
  comes after every 4 completed focus sessions. Skipped sessions do not count.
- The timer keeps running if you leave the app; the clock screen shows its
  status.
- When a phase ends, the screen flashes and the device vibrates (if vibration
  is on).
- The reader does not auto-sleep while the timer is running.
- To save battery, the timer redraws once a minute, and every 5 seconds only
  in the last minute.
- Devices without a real-time clock open straight into the timer.

## Clock While Asleep

Turn it on in **Settings › General › Clock › Clock While Asleep**. When the
reader goes to sleep, the screen shows:

- the time (12 h or 24 h, following the clock format setting) and the date,
- the battery level,
- a hint if the clock has never been synced.

Options in the same menu:

- **Clock Face**: Bold, Light or Digital (seven-segment). Also used by the app.
- **Sleep Clock Layout**: Portrait, Landscape CW or Landscape CCW. The layout
  is fixed; the tilt sensor is not used, to save power.

Press the power button to wake up as usual. The reader restarts into
CrossPoint, the same as waking from normal sleep.

### How it saves power

- Between minutes the processor is in **light sleep**. It wakes on a timer
  just after the next minute starts, or when the power button is pressed.
- The screen is redrawn only when the minute changes, with a fast refresh. A
  fuller refresh runs on the first frame and every 60 minutes to clear
  ghosting.
- The processor stays awake until each refresh has finished, then sleeps.
- The **SD card is powered off** for the whole time. The clock uses only the
  real-time clock chip, the battery gauge and fonts built into the firmware.
- The time is read fresh from the real-time clock each minute, so it does not
  drift.

Estimated battery life with the sleep clock on: about 3 to 5 weeks on the X4
Classic. This is an estimate from the design, not a measurement.

### Safety limits

- If the battery drops to 5 % or less (two readings in a row), the screen
  shows a low-battery message and the device goes to normal deep sleep.
- If the clock chip cannot be read, the screen shows `--:--` and the device
  goes to normal deep sleep.
- The power button must be held briefly (about 0.4 s) to wake the device, so
  an accidental tap does not wake it. If the power button's "Short click"
  setting is Sleep, a short click is enough.

## Sleep Between Page Turns

Upstream CrossPoint keeps the processor awake the whole time a book is open. It
only slows it down after 3 seconds without a key press. On the X4 Classic, this
fork also puts the processor into **light sleep** once 2 seconds have passed
without a key press. Any button wakes it at once, and the key press is not lost.

It is on by default. Turn it off in **Settings › System › Sleep Between Page
Turns**.

The reader stays awake as before while:

- a menu or other screen is open over the page,
- a chapter is still being prepared, or a page turn is waiting,
- automatic page turning is on,
- Wi-Fi, the Bluetooth page turner or tilt page turning is in use,
- a USB cable is connected.

Without a key press it still wakes every 10 seconds, so auto-sleep and USB
detection keep working. Only EPUB books use it; XTC books behave as upstream.

## Battery log

Each time the sleep clock ends, one line is added to `/sleep-clock-log.txt` on
the SD card: how long it ran, how long the processor slept, how often sleep was
refused, and the battery level at the start and end. It stays on the card.

## Code overview

| Area | Files |
| --- | --- |
| Clock & Timer app | `src/activities/util/ClockTimerActivity.*` |
| Home screen entry | `src/activities/home/HomeActivity.*`, `CoverGridHomeUi.*`, `ActivityManager.*` |
| Clock faces | `src/util/ClockFace.*`, `src/util/LargeText.*` |
| Sleep clock loop | `src/util/SleepClock.*`, `src/main.cpp` (`enterDeepSleep`, `setup`) |
| Light sleep until power button | `lib/hal/HalPowerManager.*` (`lightSleepUntilPowerButton`) |
| Sleep between page turns | `src/main.cpp` (`readingLightSleepAllowed`, main loop), `HalPowerManager` (`lightSleepUntilAnyButton`), `allowsIdleLightSleep()` in `Activity`, `ActivityManager`, `EpubReaderActivity` |
| Settings | `src/CrossPointSettings.h`, `src/SettingsList.cpp`, `src/activities/settings/ClockSettingsActivity.*` |
| Strings | `lib/I18n/translations/english.yaml` |

Builds run in GitHub Actions
([`sleep-clock-build.yml`](../.github/workflows/sleep-clock-build.yml)) for
`x4c-gh_release` and `gh_release`.

## Known limits

- Not yet measured on hardware for battery use over several days.
- The Clock & Timer app is outside upstream CrossPoint's scope ("no interactive
  apps"), so it stays in this fork.
- New strings are in English only; other languages show the English text.
