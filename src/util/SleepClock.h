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
// display sleeps. Returns true when the power button ended the hold (wake the
// device), false when it stopped for low battery or a clock error.
bool hold(GfxRenderer& renderer, HalGPIO& gpio);
}  // namespace sleepclock
