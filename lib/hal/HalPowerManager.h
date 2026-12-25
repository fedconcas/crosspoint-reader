#pragma once

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <InputManager.h>
#include <Logging.h>
#include <freertos/semphr.h>

#include <cassert>

#include "HalGPIO.h"

class HalPowerManager;
extern HalPowerManager powerManager;  // Singleton

class HalPowerManager {
  int normalFreq = 0;  // MHz
  bool isLowPower = false;

  mutable int _batteryCachedPercent = 0;         // Last read battery percentage (0-100)
  mutable unsigned long _batteryLastPollMs = 0;  // Timestamp of last battery read in milliseconds

  enum LockMode { None, NormalSpeed };
  LockMode currentLockMode = None;
  SemaphoreHandle_t modeMutex = nullptr;  // Protect access to currentLockMode

 public:
#if BOARD_HAS_PSRAM
  static constexpr int LOW_POWER_FREQ = 80;  // MHz
#else
  static constexpr int LOW_POWER_FREQ = 10;  // MHz
#endif
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;  // ms
  static constexpr unsigned long BATTERY_POLL_MS = 1500;       // ms

  void begin();

  // Control CPU frequency for power saving
  void setPowerSaving(bool enabled);

  // Setup wake up GPIO and enter deep sleep
  // Should be called inside main loop() to handle the currentLockMode
  // wakeOnHeldButton: arm the wake without waiting for the power button's
  // release, so a press that is still down wakes the device straight back up
  // through the normal power-button wake path.
  void startDeepSleep(HalGPIO& gpio, bool wakeOnHeldButton = false) const;

#if FREEINK_DEVICE_PICCO
  // While USB powers the device, light-sleep instead of deep sleep (deep sleep
  // cannot observe the charger), calling onStatus whenever the charging state
  // or percentage changes. Returns true when the power button ended the hold,
  // false when USB went away or was never present.
  bool holdWhileUsbPowered(HalGPIO& gpio, void (*onStatus)(bool charging, uint16_t percent)) const;
#endif

#if !FREEINK_MCU_C3
  enum class LightSleepWake { Timer, PowerButton, Failed };
  // Light sleep (RAM, display and timers kept) until timeoutUs passes or the
  // power button goes low. Waits for a still-held press to be released first.
  // Boards with an active-low GPIO power button only.
  LightSleepWake lightSleepUntilPowerButton(HalGPIO& gpio, uint64_t timeoutUs) const;
  // Light sleep until timeoutUs passes or any button goes low (all-GPIO
  // active-low button boards only). Does nothing and returns Failed while a
  // power Lock is held or a button is already down. PowerButton means a
  // button woke it (not necessarily the power button).
  LightSleepWake lightSleepUntilAnyButton(uint64_t timeoutUs);
  // Display busy-wait slice hook: light sleep until BUSY leaves busyLevel, at
  // most 500 ms. Freezes every task, so only for use while nothing else runs.
  // False when the sleep was refused; the caller then polls as usual.
  static bool lightSleepWhilePanelBusy(int8_t busyPin, uint8_t busyLevel);
#endif

  // Get battery percentage (range 0-100)
  uint16_t getBatteryPercentage() const;

  // One fresh reading. False when the battery cannot be read, which
  // getBatteryPercentage() reports as its last value or 0.
  bool readBatteryPercentage(uint16_t& percent) const;

  // RAII helper class to manage power saving locks
  // Usage: create an instance of Lock in a scope to disable power saving, for example when running a task that needs
  // full performance. When the Lock instance is destroyed (goes out of scope), power saving will be re-enabled.
  class Lock {
    friend class HalPowerManager;
    bool valid = false;

   public:
    explicit Lock();
    ~Lock();

    // Non-copyable and non-movable
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    Lock(Lock&&) = delete;
    Lock& operator=(Lock&&) = delete;
  };
};
