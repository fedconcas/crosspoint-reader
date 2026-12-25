#pragma once

#include <cstdint>

#include "activities/Activity.h"

// Desk clock (HH:MM from the RTC) plus a focus/break timer (25/5 min, long
// break after 4 focus sessions). The timer keeps counting while the clock is
// shown. Boards without an RTC open straight into the timer.
class ClockTimerActivity final : public Activity {
 public:
  explicit ClockTimerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ClockTimer", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == State::Running; }

 private:
  enum class View : uint8_t { Clock, Timer };
  enum class Phase : uint8_t { Focus, ShortBreak, LongBreak };
  enum class State : uint8_t { Ready, Running, Paused, Done };

  View view = View::Clock;
  bool clockAvailable = false;
  // Timer state outlives the screen (until restart), so leaving the app
  // and coming back finds the session still counting.
  static inline Phase phase = Phase::Focus;
  static inline State state = State::Ready;
  static inline uint8_t focusDone = 0;   // Finished focus sessions in the current cycle (0..4).
  static inline uint32_t elapsedMs = 0;  // Time counted before the current run.
  static inline uint32_t runStartMs = 0;
  int shownKey = -1;  // Key of the last drawn frame; repaint only when it changes.
  uint8_t fastRefreshes = 0;
  bool alertPending = false;
  bool fullRefreshPending = true;

  static uint8_t& minutesFor(Phase p);
  Phase nextPhase() const;
  uint32_t phaseMs() const;
  uint32_t remainingMs() const;
  int timerKey() const;
  int clockKey() const;
  int frameKey() const;
  void toggleRun();
  void advancePhase();
  void skipPhase();
  void adjustMinutes(int dir);
  void checkTimerFinished();
  void handleTimerInput();
  void drawBigText(const char* text, int centerY, int maxHeight) const;
  void renderClock(int top, int areaH) const;
  void renderTimer(int top, int areaH) const;
};
