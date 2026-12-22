// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

#include "tile/font.h"

// Pixel primitives of the tiled interface: anti-aliased rounded rectangles,
// frames, text and icons, a dithered vertical gradient, an arc gauge and an
// area chart, all drawn into a Surface (a window of the screen held in RAM)
// and clipped to it. Every primitive is a pure function of screen
// coordinates, so drawing a region again gives the same pixels as drawing
// the whole screen (dirty-rectangle redraw relies on it). RGB565, Arduino-free.
namespace tile {

struct Rect {
  int16_t x = 0, y = 0, w = 0, h = 0;
  int right() const { return x + w; }
  int bottom() const { return y + h; }
  bool empty() const { return w <= 0 || h <= 0; }
};
Rect intersect(const Rect& a, const Rect& b);
Rect unite(const Rect& a, const Rect& b);  // bounding box; an empty side is ignored
inline bool overlaps(const Rect& a, const Rect& b) { return !intersect(a, b).empty(); }
Rect inset(const Rect& r, int d);

// The pixels of screen rectangle `area`, row stride in pixels.
struct Surface {
  uint16_t* px;
  Rect area;
  int stride;
};

// Colour helpers. a32: 0 (all bg) … 32 (all fg).
uint16_t blend(uint16_t bg, uint16_t fg, unsigned a32);
inline uint16_t mix(uint16_t a, uint16_t b, int pct) { return blend(a, b, (unsigned)(pct * 32 + 50) / 100); }

void fill(Surface& s, const Rect& r, uint16_t c);
void shade(Surface& s, const Rect& r, uint16_t c, unsigned a32);  // c over what is there
// Rounded rectangle, anti-aliased corners. a32 < 32: translucent.
void roundRect(Surface& s, const Rect& r, int radius, uint16_t c, unsigned a32 = 32);
// The ring between r and r inset by `t` (both rounded), anti-aliased.
void roundFrame(Surface& s, const Rect& r, int radius, int t, uint16_t c);
// Rounded rectangle filled top → bottom from c0 to c1, ordered (4x4 Bayer) dithering so a
// shallow gradient doesn't band in RGB565.
void gradient(Surface& s, const Rect& r, int radius, uint16_t c0, uint16_t c1);
// UTF-8 text with its line's top at y. Clipped at max_w px (… is not added). Returns the pen x after it.
int text(Surface& s, const Font& f, int x, int y, const char* utf8, uint16_t c, int max_w = 1 << 14);
// One of the generated icons (assets::Icon) at size 16 or 22, top-left at (x, y).
void icon(Surface& s, int id, int size, int x, int y, uint16_t c);
// Ring segment of an arc gauge: centre (cx, cy), outer radius ro, thickness t, from angle a0 to a1
// in degrees clockwise from 12 o'clock (a1 > a0), round ends.
void arc(Surface& s, int cx, int cy, int ro, int t, float a0, float a1, uint16_t c);
// A 1-bit picture (the agents' creatures): h rows of w bits (w <= 16), the leftmost pixel in bit w-1,
// each pixel a scale x scale square in c, top-left at (x, y).
void bits(Surface& s, const uint16_t* rows, int w, int h, int x, int y, int scale, uint16_t c);
// Area chart of n samples (NaN = gap) scaled to vmax, in r: a 2 px anti-aliased line in `line`,
// the area under it fading from `fill` (at a32_top) to nothing at the bottom.
void area(Surface& s, const Rect& r, const float* v, int n, float vmax, uint16_t line, uint16_t fill,
          unsigned a32_top);

}  // namespace tile
