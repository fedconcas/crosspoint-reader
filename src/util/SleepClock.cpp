#include "SleepClock.h"

#include <Arduino.h>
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
// What the last hold did, for the battery log. In RTC memory because the card is
// off during the hold; writeLog() saves it on the next boot.
struct HoldStats {
  uint32_t magic;
  uint32_t minutes, updates, asleepSeconds, refusedSleeps;
  uint16_t startPercent, endPercent;
};
constexpr uint32_t STATS_MAGIC = 0x534C4732U;
RTC_NOINIT_ATTR HoldStats stats;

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
  if (battery >= 0) drawBattery(renderer, battery);
}

void showFrame(const GfxRenderer& renderer, const HalDisplay::RefreshMode mode) {
  // Keep the panel powered and never light sleep before this returns: sleep
  // releases every GPIO, including the panel rail (GPIO1) and its control lines.
  renderer.displayBuffer(mode);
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
  stats = {};
  stats.magic = STATS_MAGIC;
  const int64_t holdStart = esp_timer_get_time();
  int64_t asleepUs = 0;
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

    const int minuteOfDay = now.tm_hour * 60 + now.tm_min;
    if (minuteOfDay != shownMinute) {
      uint16_t percent = 0;
      const bool batteryKnown = powerManager.readBatteryPercentage(percent);
      if (batteryKnown) {
        if (stats.startPercent == 0) stats.startPercent = percent;
        stats.endPercent = percent;
      }
      stats.updates = updates + 1;
      stats.minutes = static_cast<uint32_t>((esp_timer_get_time() - holdStart) / 60000000);
      stats.asleepSeconds = static_cast<uint32_t>(asleepUs / 1000000);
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

    const int64_t sleepStart = esp_timer_get_time();
    const auto wake = powerManager.lightSleepUntilPowerButton(gpio, usUntilNextMinute(now));
    if (wake != HalPowerManager::LightSleepWake::Failed) asleepUs += esp_timer_get_time() - sleepStart;
    switch (wake) {
      case HalPowerManager::LightSleepWake::Timer:
        break;
      case HalPowerManager::LightSleepWake::PowerButton:
        if (pressAccepted(gpio)) {
          woke = true;
        } else {
          LOG_DBG("SLPCLK", "Power press too short; staying asleep");
        }
        break;
      case HalPowerManager::LightSleepWake::Failed:
        // Sleep was refused (pending wake source): pause instead of spinning.
        ++stats.refusedSleeps;
        delay(1000);
        break;
    }
    if (woke) break;
  }

  {
    RenderLock lock;
    renderer.setOrientation(savedOrientation);
  }
  return woke;
}

void writeLog() {
  if (stats.magic != STATS_MAGIC) return;
  stats.magic = 0;
  HalFile file = Storage.open("/sleep-clock-log.txt", O_WRONLY | O_CREAT | O_APPEND);
  if (!file) {
    LOG_ERR("SLPCLK", "Cannot write the battery log");
    return;
  }
  char line[160];
  const int n = snprintf(line, sizeof(line), "minutes=%lu updates=%lu asleep_s=%lu refused=%lu battery=%u%%->%u%%\n",
                         static_cast<unsigned long>(stats.minutes), static_cast<unsigned long>(stats.updates),
                         static_cast<unsigned long>(stats.asleepSeconds),
                         static_cast<unsigned long>(stats.refusedSleeps), stats.startPercent, stats.endPercent);
  file.write(reinterpret_cast<const uint8_t*>(line), n);
  file.close();
}
#endif
}  // namespace sleepclock
