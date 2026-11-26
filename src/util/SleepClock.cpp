#include "SleepClock.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Logging.h>

#include <cstdio>
#include <ctime>

#include "CrossPointSettings.h"
#include "activities/RenderLock.h"
#include "fontIds.h"
#include "util/ClockFace.h"

namespace sleepclock {
namespace {
// Below this charge the clock stops and the device sleeps normally.
constexpr uint16_t LOW_BATTERY_PERCENT = 5;
// One ghost-clearing half refresh per hour; fast refreshes in between.
constexpr int UPDATES_PER_CLEAN = 60;
// Wake just after the minute turns so the RTC already shows the new minute.
constexpr uint64_t AFTER_MINUTE_US = 300 * 1000ULL;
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

void drawFace(const GfxRenderer& renderer, const tm& now, const int battery) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const bool landscape = w > h;
  const int lineH = renderer.getLineHeight(TEXT_FONT_ID);

  char time[8];
  const char* suffix = nullptr;
  if (SETTINGS.clockFormat == 1) {
    const int hour12 = now.tm_hour % 12 == 0 ? 12 : now.tm_hour % 12;
    snprintf(time, sizeof(time), "%d:%02d", hour12, now.tm_min);
    suffix = now.tm_hour < 12 ? "AM" : "PM";
  } else {
    snprintf(time, sizeof(time), "%02d:%02d", now.tm_hour, now.tm_min);
  }

  renderer.clearScreen();
  const int digitsH = landscape ? h * 9 / 20 : h / 5;
  const int centerY = landscape ? h * 2 / 5 : h * 2 / 5;
  clockface::drawTime(renderer, SETTINGS.clockFace, time, centerY, digitsH, w * 9 / 10);

  int y = centerY + digitsH / 2 + lineH;
  if (suffix) {
    renderer.drawCenteredText(TEXT_FONT_ID, y, suffix, true, EpdFontFamily::BOLD);
    y += lineH;
  }
  // ISO date: unambiguous in every language without month-name strings.
  char date[16];
  snprintf(date, sizeof(date), "%04d-%02d-%02d", now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
  renderer.drawCenteredText(TEXT_FONT_ID, y + lineH / 2, date);

  if (battery >= 0) {
    char level[24];
    snprintf(level, sizeof(level), "%s %d%%", tr(STR_BATTERY), battery);
    renderer.drawCenteredText(TEXT_FONT_ID, h - lineH * 2, level);
  }
}
}  // namespace

bool isSupported() {
#if FREEINK_MCU_C3
  return false;
#else
  return halClock.isAvailable() && (BoardConfig::isX4Classic() || BoardConfig::isX4Pro());
#endif
}

bool isEnabled() { return SETTINGS.clockOnSleep != 0 && isSupported(); }

bool hold(GfxRenderer& renderer, HalGPIO& gpio) {
  const auto savedOrientation = renderer.getOrientation();
  renderer.setOrientation(orientationFor(SETTINGS.clockSleepLayout));
  LOG_INF("SLPCLK", "Sleep clock started");

  bool woke = false;
  for (int updates = 0;; ++updates) {
    tm now{};
    halClock.invalidateCache();
    if (!halClock.localTime(now)) {
      LOG_ERR("SLPCLK", "RTC read failed; sleeping normally");
      break;
    }
    uint16_t percent = 0;
    const bool batteryKnown = powerManager.readBatteryPercentage(percent);
    {
      RenderLock lock;
      if (batteryKnown && percent <= LOW_BATTERY_PERCENT) {
        renderer.clearScreen();
        renderer.drawCenteredText(TEXT_FONT_ID, renderer.getScreenHeight() / 2, tr(STR_SLEEP_CLOCK_LOW_BATTERY), true,
                                  EpdFontFamily::BOLD);
        renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        LOG_INF("SLPCLK", "Battery %u%%; stopping", percent);
        break;
      }
      drawFace(renderer, now, batteryKnown ? percent : -1);
      renderer.displayBuffer(updates % UPDATES_PER_CLEAN == 0 ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    }
    const uint64_t untilNextMinute = static_cast<uint64_t>(60 - now.tm_sec) * 1000000ULL + AFTER_MINUTE_US;
    if (powerManager.lightSleepUntilPowerButton(gpio, untilNextMinute)) {
      woke = true;
      break;
    }
  }

  renderer.setOrientation(savedOrientation);
  return woke;
}
}  // namespace sleepclock
