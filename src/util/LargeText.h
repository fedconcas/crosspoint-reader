#pragma once

#include <EpdFontFamily.h>

class GfxRenderer;

// Draws short ASCII text (digits, ':') scaled up from a built-in bitmap font,
// centred horizontally on the screen and vertically on centerY. maxHeight is
// the digit height; the text shrinks to fit maxWidth. No allocation.
void drawLargeText(const GfxRenderer& renderer, int fontId, const char* text, int centerY, int maxHeight,
                   int maxWidth, EpdFontFamily::Style style = EpdFontFamily::BOLD);
