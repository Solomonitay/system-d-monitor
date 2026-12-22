// SPDX-License-Identifier: MIT
// A character-cell canvas for the terminal dashboard. Cells hold colour *roles* (the firmware's
// theme::Role plus two of our own), so a page is drawn once and any palette, colour depth or no
// colour at all is decided when it is written out.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "gfx/theme.h"

namespace tui {

// Roles beyond the firmware's: what a keyboard interface needs and a touchscreen does not.
enum : uint8_t {
  ACCENT = theme::ROLE_COUNT,  // key hints, the current tab, the selection marker
  SEL_BG,                      // background of the selected row
  NROLES
};

struct Rgb {
  uint8_t r = 0, g = 0, b = 0;
  bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
};

struct Palette {
  std::string name;
  Rgb c[NROLES];
};

enum : uint8_t { A_BOLD = 1, A_REV = 2, A_UL = 4 };

struct Cell {
  char32_t ch = U' ';
  uint8_t fg = theme::VALUE, bg = theme::BG, attr = 0;
};

class Canvas {
 public:
  Canvas(int w, int h);
  int w() const { return w_; }
  int h() const { return h_; }
  const Cell& at(int x, int y) const { return cells_[(size_t)y * w_ + x]; }

  void put(int x, int y, char32_t ch, uint8_t fg, uint8_t attr = 0);
  // Draws UTF-8 text from x; at most maxw columns (-1: to the right edge), cut with an ellipsis.
  // Control characters become spaces and double-width characters '?', so one codepoint is always
  // one column. Returns the column after the last one drawn.
  int text(int x, int y, std::string_view s, uint8_t fg, uint8_t attr = 0, int maxw = -1);
  // Text ending in column xend - 1. Returns its first column.
  int textRight(int xend, int y, std::string_view s, uint8_t fg, uint8_t attr = 0);
  void fill(int x, int y, int w, char32_t ch, uint8_t fg);
  // Sets the background (and, if fg is a role, the foreground) of w cells.
  void shade(int x, int y, int w, uint8_t bg, int fg = -1, int attr = -1);
  // Marks a w x h block as no longer current: every cell on the page background goes to theme::DIM and
  // loses bold, except those in the two roles given (the words that say why).
  void fade(int x, int y, int w, int h, uint8_t keep1, uint8_t keep2);
  // A rounded box. The title sits in the top edge, `right` in the top edge at the right.
  void box(int x, int y, int w, int h, uint8_t role, std::string_view title = {}, uint8_t title_role = theme::TITLE,
           std::string_view right = {}, uint8_t right_role = theme::DIM, uint8_t right_attr = 0);
  // A horizontal meter of w cells, pct of 100 filled (eighth-cell steps), on a dotted track.
  void bar(int x, int y, int w, float pct, uint8_t role);
  // n samples (NaN = gap) as block columns over h rows, scaled to vmax; newest at the right.
  void spark(int x, int y, int w, int h, const float* d, int n, float vmax, uint8_t role);
  // The same as a filled braille graph: two samples' worth of dots per column, four per row.
  void braille(int x, int y, int w, int h, const float* d, int n, float vmax, uint8_t role);

  // The text alone, one line per row, trailing spaces removed.
  std::string plain() const;

 private:
  int w_, h_;
  std::vector<Cell> cells_;
};

enum class ColorMode { TRUECOLOR, C256, NONE };

// The canvas as terminal output. absolute: each row is addressed with a cursor move starting at
// (row0, col0), for the live screen; otherwise rows end in "\n", for --once.
// TRUECOLOR: 24-bit SGR. C256: the nearest xterm-256 colour. NONE: no colour codes at all; bold stays,
// and any cell whose background is not the page background is drawn in reverse video, so a filled
// badge or band is still a filled badge or band.
std::string render(const Canvas& c, const Palette& p, ColorMode mode, bool absolute, int row0 = 1, int col0 = 1);

int xterm256(Rgb c);  // nearest xterm-256 index (16-255)

// Columns a string takes when drawn by Canvas::text.
int columns(std::string_view s);
// The next codepoint of s from byte i (advancing i), sanitised as Canvas::text draws it; 0 for one that
// takes no column (a combining mark).
char32_t nextGlyph(std::string_view s, size_t& i);
void appendUtf8(std::string& out, char32_t cp);

}  // namespace tui
