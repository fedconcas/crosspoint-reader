#include "LargeText.h"

#include <GfxRenderer.h>

#include <cstdint>

void drawLargeText(const GfxRenderer& renderer, const int fontId, const char* text, const int centerY,
                   const int maxHeight, const int maxWidth, const EpdFontFamily::Style style) {
  int32_t advanceFP = 0;
  int digitTop = 0;
  if (!renderer.getCodepointMetrics(fontId, '0', style, advanceFP, digitTop) || digitTop <= 0) {
    renderer.drawCenteredText(fontId, centerY, text, true, style);
    return;
  }

  int64_t textAdvanceFP = 0;
  for (const char* c = text; *c; ++c) {
    int top = 0;
    if (renderer.getCodepointMetrics(fontId, static_cast<unsigned char>(*c), style, advanceFP, top)) {
      textAdvanceFP += advanceFP;
    }
  }
  if (textAdvanceFP <= 0) return;

  // Advances are 12.4 fixed point; scale256 is the size multiplier * 256.
  const auto widthAt = [textAdvanceFP](const int scale) {
    return static_cast<int>((textAdvanceFP * scale / 256) >> 4);
  };
  int scale256 = maxHeight * 256 / digitTop;
  if (widthAt(scale256) > maxWidth) scale256 = scale256 * maxWidth / widthAt(scale256);
  if (scale256 <= 0) return;

  int x = (renderer.getScreenWidth() - widthAt(scale256)) / 2;
  const int baseline = centerY + digitTop * scale256 / 256 / 2;
  for (const char* c = text; *c; ++c) {
    x += renderer.drawScaledCodepoint(fontId, static_cast<unsigned char>(*c), style, x, baseline, scale256,
                                      /*crisp=*/true);
  }
}
