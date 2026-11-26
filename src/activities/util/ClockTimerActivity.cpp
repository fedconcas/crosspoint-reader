#include "ClockTimerActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalHaptics.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/ButtonNavigator.h"

namespace {
// Durations live for this boot so edits survive leaving and reopening the screen.
uint8_t focusMinutes = 25;
uint8_t shortBreakMinutes = 5;
uint8_t longBreakMinutes = 15;

constexpr uint8_t SESSIONS_PER_CYCLE = 4;
constexpr uint32_t MINUTE_MS = 60000;
// Fast refreshes between ghost-clearing half refreshes.
constexpr uint8_t FAST_REFRESH_LIMIT = 10;
constexpr int BIG_FONT_ID = UI_12_FONT_ID;

const char* phaseName(const uint8_t phase) {
  switch (phase) {
    case 1:
      return tr(STR_POMO_SHORT_BREAK);
    case 2:
      return tr(STR_POMO_LONG_BREAK);
    default:
      return tr(STR_POMO_FOCUS);
  }
}

uint32_t ceilMinutes(const uint32_t ms) { return (ms + MINUTE_MS - 1) / MINUTE_MS; }
}  // namespace

uint8_t& ClockTimerActivity::minutesFor(const Phase p) {
  switch (p) {
    case Phase::ShortBreak:
      return shortBreakMinutes;
    case Phase::LongBreak:
      return longBreakMinutes;
    default:
      return focusMinutes;
  }
}

ClockTimerActivity::Phase ClockTimerActivity::nextPhase() const {
  if (phase != Phase::Focus) return Phase::Focus;
  // focusDone already includes the session that just ended when state is Done.
  const uint8_t done = state == State::Done ? focusDone : static_cast<uint8_t>(focusDone + 1);
  return done >= SESSIONS_PER_CYCLE ? Phase::LongBreak : Phase::ShortBreak;
}

uint32_t ClockTimerActivity::phaseMs() const { return static_cast<uint32_t>(minutesFor(phase)) * MINUTE_MS; }

uint32_t ClockTimerActivity::remainingMs() const {
  uint32_t counted = elapsedMs;
  if (state == State::Running) counted += millis() - runStartMs;
  const uint32_t total = phaseMs();
  return counted >= total ? 0 : total - counted;
}

// Minutes while more than one remains, then seconds in steps of 5 (+1000 to
// keep the two ranges distinct). Bounds e-ink refreshes to ~37 per session.
int ClockTimerActivity::timerKey() const {
  if (state == State::Ready) return minutesFor(phase);
  const uint32_t ms = remainingMs();
  if (ms > MINUTE_MS) return static_cast<int>(ceilMinutes(ms));
  const int seconds = static_cast<int>((ms + 999) / 1000);
  return 1000 + (seconds + 4) / 5 * 5;
}

int ClockTimerActivity::clockKey() const {
  uint8_t hour = 0;
  uint8_t minute = 0;
  if (!halClock.getTime(hour, minute)) return -1;
  return hour * 60 + minute;
}

// The clock view shows the timer in whole minutes only, so it repaints at most once a minute.
int ClockTimerActivity::frameKey() const {
  if (view == View::Timer) return timerKey();
  return (clockKey() + 1) * 100 + static_cast<int>(ceilMinutes(remainingMs()) % 100);
}

void ClockTimerActivity::onEnter() {
  Activity::onEnter();
  clockAvailable = halClock.isAvailable();
  view = clockAvailable ? View::Clock : View::Timer;
  fullRefreshPending = true;
  requestUpdate();
}

void ClockTimerActivity::toggleRun() {
  switch (state) {
    case State::Running:
      elapsedMs += millis() - runStartMs;
      state = State::Paused;
      break;
    case State::Done:
      advancePhase();
      [[fallthrough]];
    case State::Ready:
    case State::Paused:
      runStartMs = millis();
      state = State::Running;
      break;
  }
}

void ClockTimerActivity::advancePhase() {
  const Phase next = nextPhase();
  if (phase == Phase::LongBreak) focusDone = 0;
  phase = next;
  elapsedMs = 0;
  state = State::Ready;
}

void ClockTimerActivity::adjustMinutes(const int dir) {
  uint8_t& minutes = minutesFor(phase);
  const int step = phase == Phase::Focus ? 5 : 1;
  const int maxMinutes = phase == Phase::Focus ? 90 : 30;
  minutes = static_cast<uint8_t>(std::clamp(minutes + dir * step, step, maxMinutes));
}

void ClockTimerActivity::checkTimerFinished() {
  if (state != State::Running || remainingMs() > 0) return;
  {
    RenderLock lock(*this);
    elapsedMs = phaseMs();
    if (phase == Phase::Focus && focusDone < SESSIONS_PER_CYCLE) focusDone++;
    state = State::Done;
    view = View::Timer;
    alertPending = true;
  }
  if (SETTINGS.vibration != CrossPointSettings::VIBRATION_OFF) {
    HalHaptics::longPress(true, SETTINGS.hapticIntensity);
  }
  requestUpdate();
}

void ClockTimerActivity::handleTimerInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    {
      RenderLock lock(*this);
      toggleRun();
    }
    requestUpdate();
    return;
  }

  // Previous/Next: change length before starting; reset/skip while paused.
  const auto onStep = [this](const int dir) {
    if (state != State::Ready && state != State::Paused) return;
    {
      RenderLock lock(*this);
      if (state == State::Ready) {
        adjustMinutes(dir);
      } else if (dir < 0) {
        elapsedMs = 0;
        state = State::Ready;
      } else {
        advancePhase();
      }
    }
    requestUpdate();
  };
  ButtonNavigator::onPreviousPress([&onStep] { onStep(-1); });
  ButtonNavigator::onNextPress([&onStep] { onStep(+1); });
}

void ClockTimerActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (view == View::Timer && clockAvailable) {
      {
        RenderLock lock(*this);
        view = View::Clock;
      }
      requestUpdate();
      return;
    }
    finish();
    return;
  }

  if (view == View::Clock) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      {
        RenderLock lock(*this);
        view = View::Timer;
      }
      requestUpdate();
      return;
    }
  } else {
    handleTimerInput();
  }

  checkTimerFinished();
  if (frameKey() != shownKey) requestUpdate();
}

void ClockTimerActivity::drawBigText(const char* text, const int centerY, const int maxHeight) const {
  int32_t advanceFP = 0;
  int digitTop = 0;
  if (!renderer.getCodepointMetrics(BIG_FONT_ID, '0', EpdFontFamily::BOLD, advanceFP, digitTop) || digitTop <= 0) {
    renderer.drawCenteredText(BIG_FONT_ID, centerY, text, true, EpdFontFamily::BOLD);
    return;
  }

  int64_t textAdvanceFP = 0;
  for (const char* c = text; *c; ++c) {
    int top = 0;
    if (renderer.getCodepointMetrics(BIG_FONT_ID, static_cast<unsigned char>(*c), EpdFontFamily::BOLD, advanceFP,
                                     top)) {
      textAdvanceFP += advanceFP;
    }
  }
  if (textAdvanceFP <= 0) return;

  // Scale by digit height, then shrink if the text would overflow the width.
  const int maxWidth = UITheme::getContentArea(renderer).width * 17 / 20;
  int scale256 = maxHeight * 256 / digitTop;
  const auto widthAt = [textAdvanceFP](const int scale) {
    return static_cast<int>((textAdvanceFP * scale / 256) >> 4);
  };
  if (widthAt(scale256) > maxWidth) scale256 = scale256 * maxWidth / widthAt(scale256);

  int x = (renderer.getScreenWidth() - widthAt(scale256)) / 2;
  const int baseline = centerY + digitTop * scale256 / 256 / 2;
  for (const char* c = text; *c; ++c) {
    x += renderer.drawScaledCodepoint(BIG_FONT_ID, static_cast<unsigned char>(*c), EpdFontFamily::BOLD, x, baseline,
                                      scale256);
  }
}

void ClockTimerActivity::renderClock(const int top, const int areaH) const {
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);
  const bool use12Hour = SETTINGS.clockFormat == 1;

  // formatTime gives "HH:MM" or "H:MM PM"; the AM/PM suffix goes on its own line.
  char time[12] = {0};
  if (!halClock.formatTime(time, sizeof(time), use12Hour)) strncpy(time, "--:--", sizeof(time) - 1);
  char* suffix = strchr(time, ' ');
  if (suffix) *suffix++ = '\0';

  const int centerY = top + areaH * 2 / 5;
  const int bigH = areaH / 4;
  drawBigText(time, centerY, bigH);
  int y = centerY + bigH / 2 + lineH;
  if (suffix && *suffix) {
    renderer.drawCenteredText(UI_12_FONT_ID, y, suffix, true, EpdFontFamily::BOLD);
    y += lineH;
  }

  if (!SETTINGS.clockHasBeenSynced) {
    UITheme::drawCenteredWrappedText(
        renderer, Rect{0, top + areaH * 3 / 4, renderer.getScreenWidth(), lineH * 3}, UI_10_FONT_ID,
        tr(STR_CLOCK_TIMER_NOT_SET), 3);
  }

  // Background timer status.
  if (state == State::Ready && elapsedMs == 0) return;
  char status[64];
  if (state == State::Done) {
    snprintf(status, sizeof(status), "%s", tr(STR_POMO_TIME_UP));
  } else if (state == State::Paused) {
    snprintf(status, sizeof(status), "%s: %s", phaseName(static_cast<uint8_t>(phase)), tr(STR_POMO_PAUSED));
  } else {
    snprintf(status, sizeof(status), "%s: %u %s", phaseName(static_cast<uint8_t>(phase)),
             static_cast<unsigned>(ceilMinutes(remainingMs())), tr(STR_POMO_MINUTES_LEFT));
  }
  renderer.drawCenteredText(UI_12_FONT_ID, top + areaH * 3 / 4 - lineH * 2, status);
}

void ClockTimerActivity::renderTimer(const int top, const int areaH) const {
  const int screenW = renderer.getScreenWidth();
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);
  char number[8];

  if (state == State::Done) {
    const Phase next = nextPhase();
    renderer.drawCenteredText(UI_12_FONT_ID, top + areaH / 8, tr(STR_POMO_TIME_UP), true, EpdFontFamily::BOLD);
    char upNext[64];
    snprintf(upNext, sizeof(upNext), "%s %s", tr(STR_POMO_UP_NEXT), phaseName(static_cast<uint8_t>(next)));
    renderer.drawCenteredText(UI_10_FONT_ID, top + areaH / 8 + lineH * 2, upNext);
    snprintf(number, sizeof(number), "%u", static_cast<unsigned>(minutesFor(next)));
    drawBigText(number, top + areaH / 2, areaH / 4);
    renderer.drawCenteredText(UI_10_FONT_ID, top + areaH / 2 + areaH / 8 + lineH, tr(STR_POMO_MINUTES));
    return;
  }

  // Phase name, then one box per focus session in the cycle.
  renderer.drawCenteredText(UI_12_FONT_ID, top + areaH / 12, phaseName(static_cast<uint8_t>(phase)), true,
                            EpdFontFamily::BOLD);
  constexpr int BOX = 14;
  constexpr int GAP = 10;
  const int boxesW = SESSIONS_PER_CYCLE * BOX + (SESSIONS_PER_CYCLE - 1) * GAP;
  const int boxY = top + areaH / 12 + lineH + lineH / 2;
  for (int i = 0; i < SESSIONS_PER_CYCLE; ++i) {
    const int bx = (screenW - boxesW) / 2 + i * (BOX + GAP);
    if (i < focusDone) {
      renderer.fillRect(bx, boxY, BOX, BOX, true);
    } else {
      renderer.drawRect(bx, boxY, BOX, BOX, 2, true);
    }
  }

  const int key = timerKey();
  const bool showingSeconds = key >= 1000;
  snprintf(number, sizeof(number), "%d", showingSeconds ? key - 1000 : key);
  const int centerY = top + areaH * 9 / 20;
  const int bigH = areaH * 3 / 10;
  drawBigText(number, centerY, bigH);

  const char* label = tr(STR_POMO_MINUTES);
  if (state == State::Paused) {
    label = tr(STR_POMO_PAUSED);
  } else if (state == State::Running) {
    label = showingSeconds ? tr(STR_POMO_SECONDS_LEFT) : tr(STR_POMO_MINUTES_LEFT);
  }
  renderer.drawCenteredText(UI_12_FONT_ID, centerY + bigH / 2 + lineH, label, true,
                            state == State::Paused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

  // Progress bar of elapsed time in this phase.
  const int barW = UITheme::getContentArea(renderer).width * 7 / 10;
  const int barH = 18;
  const int barX = (screenW - barW) / 2;
  const int barY = top + areaH * 4 / 5;
  renderer.drawRect(barX, barY, barW, barH, 2, true);
  const uint32_t total = phaseMs();
  const uint32_t done = state == State::Ready ? 0 : total - remainingMs();
  const int fillW = total == 0 ? 0 : static_cast<int>(static_cast<uint64_t>(barW - 8) * done / total);
  if (fillW > 0) renderer.fillRect(barX + 4, barY + 4, fillW, barH - 8, true);
}

void ClockTimerActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int screenW = renderer.getScreenWidth();
  const int top = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const int bottom = renderer.getScreenHeight() - metrics.buttonHintsHeight - metrics.verticalSpacing;
  const int areaH = bottom - top;

  renderer.clearScreen();
  const char* title = view == View::Clock ? tr(STR_CLOCK_TIMER_CLOCK) : tr(STR_CLOCK_TIMER_TIMER);
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, screenW, metrics.headerHeight}, title);

  const char* backLabel = tr(STR_BACK);
  const char* confirmLabel = "";
  const char* prevLabel = "";
  const char* nextLabel = "";
  if (view == View::Clock) {
    renderClock(top, areaH);
    confirmLabel = tr(STR_CLOCK_TIMER_TIMER);
  } else {
    renderTimer(top, areaH);
    if (clockAvailable) backLabel = tr(STR_CLOCK_TIMER_CLOCK);
    confirmLabel = tr(STR_POMO_START);
    if (state == State::Running) confirmLabel = tr(STR_POMO_PAUSE);
    if (state == State::Paused) confirmLabel = tr(STR_RESUME);
    if (state == State::Ready) {
      prevLabel = "-";
      nextLabel = "+";
    } else if (state == State::Paused) {
      prevLabel = tr(STR_POMO_RESET);
      nextLabel = tr(STR_POMO_SKIP);
    }
  }
  const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, prevLabel, nextLabel);
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  if (alertPending) {
    // Flash the panel so the end of a phase is noticeable without a buzzer.
    alertPending = false;
    for (int i = 0; i < 3; ++i) {
      renderer.invertScreen();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      renderer.invertScreen();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    }
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    fastRefreshes = 0;
  } else if (fullRefreshPending || fastRefreshes >= FAST_REFRESH_LIMIT) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    fastRefreshes = 0;
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    fastRefreshes++;
  }
  fullRefreshPending = false;
  shownKey = frameKey();
}
