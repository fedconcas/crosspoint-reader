#pragma once

class GfxRenderer;
class HalGPIO;

// "Clock While Asleep": the sleep screen becomes a clock face that is redrawn
// once a minute from light sleep until the power button is pressed.
namespace sleepclock {
// Board can run it: battery-backed RTC and an active-low GPIO power button.
bool isSupported();
// Supported and switched on in Clock settings.
bool isEnabled();
// Call during sleep entry, after the SD card is shut down and before the
// display sleeps. Returns true for an accepted power press (the caller then
// calls wakeDevice()), false when it stopped (low battery, clock error).
bool hold(GfxRenderer& renderer, HalGPIO& gpio);
// Restarts into a normal power-button wake that boot will not re-verify.
[[noreturn]] void wakeDevice();
// Boot: true once if the last restart was wakeDevice().
bool takeAcceptedWake();
// Boot, once the card is mounted: appends one line about the last hold (sleep
// time, refused sleeps, battery) to /sleep-clock-log.txt.
void writeLog();
}  // namespace sleepclock
