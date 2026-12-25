#include "SleepClock.h"

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_timer.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "CrossPointSettings.h"
#include "activities/RenderLock.h"
#include "fontIds.h"
#include "util/ClockFace.h"
#include "util/PowerButtonInput.h"

namespace sleepclock {
namespace {
// Survives esp_restart(); garbage on cold boot, so only the exact magic counts.
constexpr uint32_t ACCEPTED_WAKE_MAGIC = 0x534C434BU;  // "SLCK"
RTC_NOINIT_ATTR uint32_t acceptedWake;
}  // namespace

bool takeAcceptedWake() {
  const bool accepted = acceptedWake == ACCEPTED_WAKE_MAGIC;
  acceptedWake = 0;
  return accepted;
}

void wakeDevice() {
  acceptedWake = ACCEPTED_WAKE_MAGIC;
  esp_restart();
}

bool isEnabled() { return SETTINGS.clockOnSleep != 0 && isSupported(); }

#if FREEINK_MCU_C3
// No RTC on the C3 Xteink boards; keep the hold out of their flash.
bool isSupported() { return false; }
bool hold(GfxRenderer&, HalGPIO&) { return false; }
void writeLog() {}
#else
namespace {
// Battery test: each hold runs the three clock variants in turn, two hours each
// (the last one until the wake), and boot appends the measurements to the card.
constexpr int PHASES = 3;
constexpr unsigned long PHASE_MS = 2UL * 60 * 60 * 1000;
constexpr const char* PHASE_NAMES[PHASES] = {"1: cpu sleeps in refresh, panel off",
                                             "2: cpu awake in refresh, panel off",
                                             "3: cpu awake in refresh, panel on (November)"};
struct PhaseStats {
  uint32_t lastedMs, updates, refreshMs, refreshMaxMs;
  uint32_t asleepMs, timerWakes, buttonWakes, refused;
  uint32_t panelAsleepMs, panelSleeps, panelRefused;
  uint16_t startPercent, endPercent, startMv, endMv;
  uint16_t usbSeen;
};
struct ClockLog {
  uint32_t magic;
  int16_t year, month, day, hour, minute;
  uint16_t finished;
  PhaseStats phase[PHASES];
};
constexpr uint32_t LOG_MAGIC = 0x534C4731U;
// In RTC memory because the card is off during the hold; survives a crash too.
RTC_NOINIT_ATTR ClockLog clockLog;
int currentPhase = 0;

uint32_t msSince(const int64_t startUs) { return static_cast<uint32_t>((esp_timer_get_time() - startUs) / 1000); }

bool panelBusySleep(const int8_t busyPin, const uint8_t busyLevel) {
  PhaseStats& s = clockLog.phase[currentPhase];
  const int64_t start = esp_timer_get_time();
  const bool slept = HalPowerManager::lightSleepWhilePanelBusy(busyPin, busyLevel);
  if (slept) {
    ++s.panelSleeps;
    s.panelAsleepMs += msSince(start);
  } else {
    ++s.panelRefused;
  }
  return slept;
}

// Two readings at or below this stop the clock; the device then sleeps normally.
constexpr uint16_t LOW_BATTERY_PERCENT = 5;
// One ghost-clearing half refresh per hour; fast refreshes in between.
constexpr int UPDATES_PER_CLEAN = 60;
// Wake this long after the minute turns: covers RC-clock timer drift.
constexpr uint64_t AFTER_MINUTE_US = 1000 * 1000ULL;
// Ghost-wake filter: the press must stay down this long (click-to-wake setting)
// or a long press (default), matching what the boot-time wake check demands.
constexpr unsigned long CLICK_MS = 30;
constexpr unsigned long HOLD_MS = PowerButtonInput::LONG_PRESS_MS;
// Built-in flash font: SD fonts are unusable once the card is shut down.
constexpr int TEXT_FONT_ID = NOTOSANS_14_FONT_ID;

GfxRenderer::Orientation orientationFor(const uint8_t layout) {
  switch (layout) {
    case 1:
      return GfxRenderer::Orientation::LandscapeClockwise;
    case 2:
      return GfxRenderer::Orientation::LandscapeCounterClockwise;
    default:
      return GfxRenderer::Orientation::Portrait;
  }
}

void drawBattery(const GfxRenderer& renderer, const int percent) {
  // Icon plus digits: no translated label, so every UI language renders.
  const int lineH = renderer.getLineHeight(TEXT_FONT_ID);
  char text[8];
  snprintf(text, sizeof(text), "%d%%", percent);
  const int textW = renderer.getTextWidth(TEXT_FONT_ID, text);
  constexpr int ICON_W = 36, ICON_H = 18, TIP_W = 4, GAP = 10;
  const int totalW = ICON_W + TIP_W + GAP + textW;
  const int x = (renderer.getScreenWidth() - totalW) / 2;
  const int y = renderer.getScreenHeight() - lineH * 2;
  const int iconY = y + (lineH - ICON_H) / 2;
  renderer.drawRect(x, iconY, ICON_W, ICON_H, 2, true);
  renderer.fillRect(x + ICON_W, iconY + ICON_H / 4, TIP_W, ICON_H / 2, true);
  const int fillW = (ICON_W - 8) * (percent > 100 ? 100 : percent) / 100;
  if (fillW > 0) renderer.fillRect(x + 4, iconY + 4, fillW, ICON_H - 8, true);
  renderer.drawText(TEXT_FONT_ID, x + ICON_W + TIP_W + GAP, y, text);
}

// now == nullptr draws "--:--" (RTC unreadable).
void drawFace(const GfxRenderer& renderer, const tm* now, const int battery) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const bool landscape = w > h;
  const int lineH = renderer.getLineHeight(TEXT_FONT_ID);

  char time[8] = "--:--";
  const char* suffix = nullptr;
  if (now && SETTINGS.clockFormat == 1) {
    const int hour12 = now->tm_hour % 12 == 0 ? 12 : now->tm_hour % 12;
    snprintf(time, sizeof(time), "%d:%02d", hour12, now->tm_min);
    suffix = now->tm_hour < 12 ? "AM" : "PM";
  } else if (now) {
    snprintf(time, sizeof(time), "%02d:%02d", now->tm_hour, now->tm_min);
  }

  renderer.clearScreen();
  const int digitsH = landscape ? h * 9 / 20 : h / 5;
  const int centerY = h * 2 / 5;
  clockface::drawTime(renderer, SETTINGS.clockFace, time, centerY, digitsH, w * 9 / 10);

  int y = centerY + digitsH / 2 + lineH;
  if (suffix) {
    renderer.drawCenteredText(TEXT_FONT_ID, y, suffix, true, EpdFontFamily::BOLD);
    y += lineH;
  }
  if (now) {
    // ISO date: unambiguous in every language without month-name strings.
    char date[16];
    snprintf(date, sizeof(date), "%04d-%02d-%02d", now->tm_year + 1900, now->tm_mon + 1, now->tm_mday);
    renderer.drawCenteredText(TEXT_FONT_ID, y + lineH / 2, date);
  }
  if (!SETTINGS.clockHasBeenSynced) {
    renderer.drawCenteredText(TEXT_FONT_ID, y + lineH * 2, tr(STR_CLOCK_TIMER_NOT_SET));
  }
  char test[12];
  snprintf(test, sizeof(test), "TEST %d/%d", currentPhase + 1, PHASES);
  renderer.drawText(TEXT_FONT_ID, lineH, lineH, test);
  if (battery >= 0) drawBattery(renderer, battery);
}

void showFrame(const GfxRenderer& renderer, const HalDisplay::RefreshMode mode) {
  PhaseStats& s = clockLog.phase[currentPhase];
  const int64_t start = esp_timer_get_time();
  if (currentPhase == 2) {
    renderer.displayBuffer(mode);
  } else {
    // Not controllerIdle(): the X4 drivers do not implement it.
    display.displayBuffer(mode, /*turnOffScreen=*/true);
  }
  const uint32_t took = msSince(start);
  ++s.updates;
  s.refreshMs += took;
  if (took > s.refreshMaxMs) s.refreshMaxMs = took;
}

// Cuts the card's supply for the hold; deep sleep would only cut it later.
void powerDownSdCard() {
  const int8_t pin = BoardConfig::ACTIVE.sd.powerEnable;
  if (pin < 0) return;
  pinMode(pin, OUTPUT);
  digitalWrite(pin, BoardConfig::ACTIVE.sd.powerActiveHigh ? LOW : HIGH);
}

// A deliberate press, not a bump: stays down for the wake threshold.
bool pressAccepted(HalGPIO& gpio) {
  const unsigned long needed = SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP ? CLICK_MS : HOLD_MS;
  const unsigned long start = millis();
  while (millis() - start < needed) {
    if (!gpio.isPowerButtonPhysicallyPressed()) return false;
    delay(5);
  }
  return true;
}

bool readTime(tm& now) {
  halClock.invalidateCache();
  return halClock.localTime(now);
}

uint64_t usUntilNextMinute(const tm& now) {
  return static_cast<uint64_t>(60 - now.tm_sec) * 1000000ULL + AFTER_MINUTE_US;
}
}  // namespace

bool isSupported() { return halClock.isAvailable() && (BoardConfig::isX4Classic() || BoardConfig::isX4Pro()); }

bool hold(GfxRenderer& renderer, HalGPIO& gpio) {
  powerDownSdCard();
  const auto savedOrientation = renderer.getOrientation();
  {
    RenderLock lock;
    renderer.setOrientation(orientationFor(SETTINGS.clockSleepLayout));
  }
  static const BatteryMonitor gauge;
  clockLog = {};
  currentPhase = 0;
  const unsigned long holdStart = millis();
  unsigned long phaseStart = holdStart;
  // Sleep through the panel's waveform too; nothing else runs during the hold.
  display.setBusyWaitSliceHook(&panelBusySleep);
  LOG_INF("SLPCLK", "Sleep clock started");

  bool woke = false;
  int shownMinute = -1;
  int updates = 0;
  int lowReadings = 0;
  for (;;) {
    tm now{};
    if (!readTime(now)) {
      LOG_ERR("SLPCLK", "RTC read failed; sleeping normally");
      RenderLock lock;
      drawFace(renderer, nullptr, -1);
      showFrame(renderer, HalDisplay::HALF_REFRESH);
      break;
    }

    if (clockLog.magic != LOG_MAGIC) {
      clockLog.year = now.tm_year + 1900;
      clockLog.month = now.tm_mon + 1;
      clockLog.day = now.tm_mday;
      clockLog.hour = now.tm_hour;
      clockLog.minute = now.tm_min;
      clockLog.magic = LOG_MAGIC;
    }
    const int phase = static_cast<int>(std::min<unsigned long>((millis() - holdStart) / PHASE_MS, PHASES - 1));
    if (phase != currentPhase) {
      currentPhase = phase;
      phaseStart = millis();
      if (phase == 1) display.setBusyWaitSliceHook(nullptr);
    }

    const int minuteOfDay = now.tm_hour * 60 + now.tm_min;
    if (minuteOfDay != shownMinute) {
      uint16_t percent = 0;
      const bool batteryKnown = powerManager.readBatteryPercentage(percent);
      PhaseStats& s = clockLog.phase[currentPhase];
      s.endPercent = percent;
      s.endMv = gauge.readMillivolts();
      if (s.updates == 0) {
        s.startPercent = s.endPercent;
        s.startMv = s.endMv;
      }
      s.lastedMs = millis() - phaseStart;
      if (gpio.isUsbConnected()) ++s.usbSeen;
      lowReadings = batteryKnown && percent <= LOW_BATTERY_PERCENT ? lowReadings + 1 : 0;
      RenderLock lock;
      if (lowReadings >= 2) {
        renderer.clearScreen();
        renderer.drawCenteredText(TEXT_FONT_ID, renderer.getScreenHeight() / 2, tr(STR_SLEEP_CLOCK_LOW_BATTERY), true,
                                  EpdFontFamily::BOLD);
        showFrame(renderer, HalDisplay::HALF_REFRESH);
        LOG_INF("SLPCLK", "Battery %u%%; stopping", percent);
        break;
      }
      drawFace(renderer, &now, batteryKnown ? percent : -1);
      showFrame(renderer, updates % UPDATES_PER_CLEAN == 0 ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
      shownMinute = minuteOfDay;
      ++updates;
      // The refresh took time: time the sleep from a fresh reading.
      if (!readTime(now)) continue;
    }

    PhaseStats& s = clockLog.phase[currentPhase];
    const int64_t sleepStart = esp_timer_get_time();
    const auto wake = powerManager.lightSleepUntilPowerButton(gpio, usUntilNextMinute(now));
    if (wake != HalPowerManager::LightSleepWake::Failed) s.asleepMs += msSince(sleepStart);
    switch (wake) {
      case HalPowerManager::LightSleepWake::Timer:
        ++s.timerWakes;
        break;
      case HalPowerManager::LightSleepWake::PowerButton:
        ++s.buttonWakes;
        if (pressAccepted(gpio)) {
          woke = true;
        } else {
          LOG_DBG("SLPCLK", "Power press too short; staying asleep");
        }
        break;
      case HalPowerManager::LightSleepWake::Failed:
        // Sleep was refused (pending wake source): pause instead of spinning.
        ++s.refused;
        delay(1000);
        break;
    }
    if (woke) break;
  }

  display.setBusyWaitSliceHook(nullptr);
  clockLog.phase[currentPhase].lastedMs = millis() - phaseStart;
  clockLog.finished = 1;
  {
    RenderLock lock;
    renderer.setOrientation(savedOrientation);
  }
  return woke;
}

void writeLog() {
  if (clockLog.magic != LOG_MAGIC) return;
  clockLog.magic = 0;
  HalFile file = Storage.open("/clock-battery-test.txt", O_WRONLY | O_CREAT | O_APPEND);
  if (!file) {
    LOG_ERR("SLPCLK", "Cannot write the battery test log");
    return;
  }
  char line[240];
  int n = snprintf(line, sizeof(line), "== %04d-%02d-%02d %02d:%02d  finished=%u  reset=%d\n", clockLog.year,
                   clockLog.month, clockLog.day, clockLog.hour, clockLog.minute, clockLog.finished,
                   static_cast<int>(esp_reset_reason()));
  file.write(reinterpret_cast<const uint8_t*>(line), n);
  for (int i = 0; i < PHASES; ++i) {
    const PhaseStats& s = clockLog.phase[i];
    if (s.updates == 0) continue;
    n = snprintf(line, sizeof(line), "%s\n  min=%lu battery=%u%%->%u%% mV=%u->%u usb=%u\n", PHASE_NAMES[i],
                 static_cast<unsigned long>(s.lastedMs / 60000), s.startPercent, s.endPercent, s.startMv, s.endMv,
                 s.usbSeen);
    file.write(reinterpret_cast<const uint8_t*>(line), n);
    n = snprintf(line, sizeof(line), "  asleep_s=%lu timer=%lu button=%lu refused=%lu\n",
                 static_cast<unsigned long>(s.asleepMs / 1000), static_cast<unsigned long>(s.timerWakes),
                 static_cast<unsigned long>(s.buttonWakes), static_cast<unsigned long>(s.refused));
    file.write(reinterpret_cast<const uint8_t*>(line), n);
    n = snprintf(line, sizeof(line),
                 "  updates=%lu refresh_ms_total=%lu max=%lu panel_asleep_ms=%lu sleeps=%lu refused=%lu\n",
                 static_cast<unsigned long>(s.updates), static_cast<unsigned long>(s.refreshMs),
                 static_cast<unsigned long>(s.refreshMaxMs), static_cast<unsigned long>(s.panelAsleepMs),
                 static_cast<unsigned long>(s.panelSleeps), static_cast<unsigned long>(s.panelRefused));
    file.write(reinterpret_cast<const uint8_t*>(line), n);
  }
  file.close();
}
#endif
}  // namespace sleepclock
