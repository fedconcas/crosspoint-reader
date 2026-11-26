#pragma once

#include <cstdint>

class GfxRenderer;

namespace clockface {
// Persisted in CrossPointSettings::clockFace; append only.
enum Face : uint8_t { BOLD = 0, LIGHT = 1, DIGITAL = 2, FACE_COUNT };

// Draws a short time string ("12:34", "--:--") centred horizontally, with its
// digits maxHeight tall and centred on centerY; shrinks to fit maxWidth.
// Every face uses built-in flash data only, so it works with the SD card off.
void drawTime(const GfxRenderer& renderer, uint8_t face, const char* text, int centerY, int maxHeight, int maxWidth);
}  // namespace clockface
