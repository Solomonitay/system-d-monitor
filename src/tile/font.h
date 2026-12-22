// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Anti-aliased fonts of the tiled interface (generated into tile/assets.h by
// tools/tile/mkassets.py). Arduino-free.
namespace tile {

struct Glyph {
  uint16_t cp;
  int8_t x, y;     // ink box offset from the pen (x) and the top of the line (y)
  uint8_t w, h;    // ink box size; 0 for a blank glyph
  uint16_t off;    // byte offset of its 4-bit rows in Font::data
};

struct Font {
  const Glyph* glyphs;  // sorted by codepoint
  uint16_t count;
  const uint8_t* data;
  uint8_t adv;     // monospace advance, px
  uint8_t line;    // line height, px
  uint8_t ascent;  // baseline, px below the top of the line
};

// The glyph for a codepoint, or '?' (nullptr if the font has neither).
const Glyph* glyph(const Font& f, uint32_t cp);

// Width in px of UTF-8 text (codepoints × advance).
int textWidth(const Font& f, const char* utf8);

}  // namespace tile
