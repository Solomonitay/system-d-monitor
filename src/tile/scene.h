// SPDX-License-Identifier: MIT
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "tile/canvas.h"

// A frame of the tiled interface as a display list: the builder (ui.cpp)
// adds primitives back to front; the presenter compares the list with the
// one on screen, redraws only the rectangles where something changed, and
// copies them into the framebuffer. Arduino-free.
namespace tile {

enum class Op : uint8_t { FILL, SHADE, RRECT, FRAME, GRAD, TEXT, ICON, ARC, AREA, BITS };

struct Prim {
  Op op;
  uint8_t font;   // TEXT: font id (fontById); ICON: icon id
  uint8_t a32;    // SHADE / RRECT / AREA: opacity
  uint8_t size;   // ICON size
  Rect r;         // bounds: what it may touch (TEXT: its line box)
  uint16_t c0, c1;
  int16_t p0, p1;   // RRECT/FRAME/GRAD: radius, FRAME thickness; ARC: ro, t; BITS: scale, width in bits
  float f0, f1;     // ARC: angles; AREA: vmax
  uint16_t off, len;  // payload in the scene's arena: TEXT bytes, AREA floats, BITS rows
  uint32_t hash;
};

// Font ids used in TEXT prims.
enum FontId : uint8_t { F_S, F_SB, F_M, F_MB, F_L, F_XL, F_COUNT };
const Font& fontById(uint8_t id);

class Scene {
 public:
  static constexpr int MAX_PRIMS = 384;
  static constexpr int ARENA = 8192;

  void clear() { n_ = used_ = 0; }
  int size() const { return n_; }
  const Prim& at(int i) const { return p_[i]; }
  const uint8_t* arena() const { return arena_; }
  bool overflowed() const { return overflow_; }

  void fill(const Rect& r, uint16_t c);
  void shade(const Rect& r, uint16_t c, unsigned a32);
  void roundRect(const Rect& r, int radius, uint16_t c, unsigned a32 = 32);
  void frame(const Rect& r, int radius, int t, uint16_t c);
  void gradient(const Rect& r, int radius, uint16_t c0, uint16_t c1);
  // Text with its line's top at (x, y), at most max_w px wide. Returns the x after it.
  int text(int x, int y, uint8_t font, const char* utf8, uint16_t c, int max_w = 480);
  int textRight(int right, int y, uint8_t font, const char* utf8, uint16_t c);  // ends at `right`; returns its x
  int textCentre(int cx, int y, uint8_t font, const char* utf8, uint16_t c);
  void icon(int x, int y, int id, int size, uint16_t c);
  void arc(int cx, int cy, int ro, int t, float a0, float a1, uint16_t c);
  void area(const Rect& r, const float* v, int n, float vmax, uint16_t line, uint16_t fillc, unsigned a32_top);
  void bits(int x, int y, const uint16_t* rows, int w, int h, int scale, uint16_t c);

  // Draws every primitive that touches s.area, in order.
  void render(Surface& s) const;

 private:
  Prim* add(Op op, const Rect& r);
  uint16_t store(const void* data, size_t len);
  void seal(Prim& p);

  Prim p_[MAX_PRIMS];
  uint8_t arena_[ARENA];
  int n_ = 0, used_ = 0;
  bool overflow_ = false;
};

// Redraws what changed between frames. The band buffer (in fast internal RAM) holds one
// strip of the screen at a time; each strip is copied row by row into the framebuffer.
class Presenter {
 public:
  static constexpr int MAX_DIRTY = 48;
  Presenter(int w, int h) : w_(w), h_(h) {}
  void invalidate() { full_ = true; }
  // Returns the number of pixels drawn. `shown` keeps the scene now on screen (swap after).
  int present(const Scene& next, const Scene& shown, uint16_t* fb, uint16_t* band, int band_px);
  // The dirty rectangles of the last present (for tests and the frame log).
  int dirtyCount() const { return nd_; }
  const Rect& dirty(int i) const { return d_[i]; }

 private:
  struct Key {
    uint32_t h;
    int16_t i;
    bool from_b;
  };
  void diff(const Scene& a, const Scene& b);
  void addDirty(const Rect& r);
  Key* keys_ = nullptr;  // sort space for diff(), allocated on first use (PSRAM on the board)
  int w_, h_;
  bool full_ = true;
  Rect d_[MAX_DIRTY];
  int nd_ = 0;
};

}  // namespace tile
