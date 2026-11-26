#include "ClockFace.h"

#include <EpdFontFamily.h>
#include <GfxRenderer.h>

#include "fontIds.h"
#include "util/LargeText.h"

namespace clockface {
namespace {
// Largest built-in face scales up with the fewest jagged edges.
#ifndef OMIT_FONTS
constexpr int FACE_FONT_ID = NOTOSANS_18_FONT_ID;
#else
constexpr int FACE_FONT_ID = NOTOSANS_14_FONT_ID;
#endif

// Segment bits: a=top, b=top right, c=bottom right, d=bottom, e=bottom left, f=top left, g=middle.
constexpr uint8_t SEG_A = 1, SEG_B = 2, SEG_C = 4, SEG_D = 8, SEG_E = 16, SEG_F = 32, SEG_G = 64;
constexpr uint8_t DIGIT_SEGMENTS[10] = {
    SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F,          // 0
    SEG_B | SEG_C,                                          // 1
    SEG_A | SEG_B | SEG_G | SEG_E | SEG_D,                  // 2
    SEG_A | SEG_B | SEG_G | SEG_C | SEG_D,                  // 3
    SEG_F | SEG_G | SEG_B | SEG_C,                          // 4
    SEG_A | SEG_F | SEG_G | SEG_C | SEG_D,                  // 5
    SEG_A | SEG_F | SEG_G | SEG_E | SEG_D | SEG_C,          // 6
    SEG_A | SEG_B | SEG_C,                                  // 7
    SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F | SEG_G,  // 8
    SEG_A | SEG_B | SEG_C | SEG_D | SEG_F | SEG_G,          // 9
};

struct SegmentMetrics {
  int height, digitWidth, thickness, gap, spacing, colonWidth;
};

SegmentMetrics metricsFor(const int height) {
  SegmentMetrics m{};
  m.height = height;
  m.digitWidth = height * 11 / 20;
  m.thickness = height / 8 > 3 ? height / 8 : 3;
  m.gap = m.thickness / 4 > 1 ? m.thickness / 4 : 1;
  m.spacing = m.thickness;
  m.colonWidth = m.thickness * 3;
  return m;
}

int segmentTextWidth(const char* text, const SegmentMetrics& m) {
  int width = 0;
  for (const char* c = text; *c; ++c) {
    if (c != text) width += m.spacing;
    width += *c == ':' ? m.colonWidth : m.digitWidth;
  }
  return width;
}

void drawSegments(const GfxRenderer& r, const uint8_t segments, const int x, const int y, const SegmentMetrics& m) {
  const int t = m.thickness, g = m.gap, w = m.digitWidth, h = m.height;
  const int mid = y + h / 2 - t / 2;
  const int horizontalW = w - 2 * t - 2 * g;
  const int upperH = mid - (y + t) - 2 * g;
  const int lowerH = (y + h - t) - (mid + t) - 2 * g;
  if (segments & SEG_A) r.fillRect(x + t + g, y, horizontalW, t, true);
  if (segments & SEG_G) r.fillRect(x + t + g, mid, horizontalW, t, true);
  if (segments & SEG_D) r.fillRect(x + t + g, y + h - t, horizontalW, t, true);
  if (segments & SEG_F) r.fillRect(x, y + t + g, t, upperH, true);
  if (segments & SEG_B) r.fillRect(x + w - t, y + t + g, t, upperH, true);
  if (segments & SEG_E) r.fillRect(x, mid + t + g, t, lowerH, true);
  if (segments & SEG_C) r.fillRect(x + w - t, mid + t + g, t, lowerH, true);
}

void drawDigital(const GfxRenderer& r, const char* text, const int centerY, int height, const int maxWidth) {
  SegmentMetrics m = metricsFor(height);
  const int width = segmentTextWidth(text, m);
  if (width > maxWidth && width > 0) m = metricsFor(height * maxWidth / width);
  int x = (r.getScreenWidth() - segmentTextWidth(text, m)) / 2;
  const int y = centerY - m.height / 2;
  for (const char* c = text; *c; ++c) {
    if (c != text) x += m.spacing;
    if (*c == ':') {
      const int dotX = x + (m.colonWidth - m.thickness) / 2;
      r.fillRect(dotX, y + m.height / 3 - m.thickness / 2, m.thickness, m.thickness, true);
      r.fillRect(dotX, y + m.height * 2 / 3 - m.thickness / 2, m.thickness, m.thickness, true);
      x += m.colonWidth;
      continue;
    }
    uint8_t segments = 0;
    if (*c >= '0' && *c <= '9') segments = DIGIT_SEGMENTS[*c - '0'];
    if (*c == '-') segments = SEG_G;
    drawSegments(r, segments, x, y, m);
    x += m.digitWidth;
  }
}
}  // namespace

void drawTime(const GfxRenderer& renderer, const uint8_t face, const char* text, const int centerY,
              const int maxHeight, const int maxWidth) {
  switch (face) {
    case DIGITAL:
      drawDigital(renderer, text, centerY, maxHeight, maxWidth);
      return;
    case LIGHT:
      drawLargeText(renderer, FACE_FONT_ID, text, centerY, maxHeight, maxWidth, EpdFontFamily::REGULAR);
      return;
    default:
      drawLargeText(renderer, FACE_FONT_ID, text, centerY, maxHeight, maxWidth, EpdFontFamily::BOLD);
      return;
  }
}
}  // namespace clockface
