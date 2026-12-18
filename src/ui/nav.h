// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "pages.h"

// Page cycling (swipe navigation) and the dot indicator. Arduino-free,
// header-only inline.
namespace pages {

constexpr uint8_t pageBit(Page p) { return (uint8_t)(1u << (uint8_t)p); }

// The swipe-cycled pages, in order. SETTINGS is reached only via the ≡
// corner, never by cycling.
constexpr int CYCLE_LEN = 7;
constexpr Page CYCLE[CYCLE_LEN] = {Page::OVERVIEW, Page::GRAPHS, Page::HEALTH, Page::AGENTS,
                                   Page::KEYS, Page::ASK, Page::MODELS};
constexpr uint8_t ALL_PAGES = pageBit(Page::OVERVIEW) | pageBit(Page::GRAPHS) | pageBit(Page::HEALTH) |
                              pageBit(Page::AGENTS) | pageBit(Page::KEYS) | pageBit(Page::ASK) |
                              pageBit(Page::MODELS);

// Next page in direction dir (+1 or -1, wrapping), starting at cur's CYCLE
// position. avail is the page-availability bitmask; OVERVIEW is always
// available. Pages outside CYCLE (e.g. SETTINGS) cycle to OVERVIEW.
inline Page cycleStep(Page cur, int dir, uint8_t avail) {
  int i = -1;
  for (int k = 0; k < CYCLE_LEN; k++)
    if (CYCLE[k] == cur) {
      i = k;
      break;
    }
  if (i < 0) return Page::OVERVIEW;
  uint8_t can = avail | pageBit(Page::OVERVIEW);
  for (int k = 1; k <= CYCLE_LEN; k++) {
    int j = (i + dir * k) % CYCLE_LEN;
    if (j < 0) j += CYCLE_LEN;
    if (can & pageBit(CYCLE[j])) return CYCLE[j];
  }
  return cur;
}

// Dot indicator for the cycled pages: ● for cur, ○ for the others, one per
// available CYCLE page in CYCLE order (OVERVIEW always available). UTF-8,
// NUL-terminated, never writing past n bytes; returns the number of dots
// (= display columns) written. A cur outside CYCLE shows all dots hollow.
inline int cycleDots(Page cur, uint8_t avail, char* out, size_t n) {
  if (out == nullptr || n == 0) return 0;
  out[0] = '\0';
  uint8_t can = avail | pageBit(Page::OVERVIEW);
  int dots = 0, used = 0;
  for (int k = 0; k < CYCLE_LEN; k++) {
    if (!(can & pageBit(CYCLE[k]))) continue;
    if (n - used < 4) break;  // leave room for the glyph + NUL
    const char* g = (CYCLE[k] == cur) ? "\xE2\x97\x8F" : "\xE2\x97\x8B";
    memcpy(out + used, g, 3);
    used += 3;
    out[used] = '\0';
    dots++;
  }
  return dots;
}

// Quick-home (tap "SYSTEM-D" in the top-left of a dashboard page): the logo notch
// "╭─┐SYSTEM-D┌" is columns 0-11 of row 0. Only the dashboard pages (Graphs, Health) draw
// it; on the bridge pages row 0 holds agent tiles, so nothing there is a home button (use the hold below).
constexpr int HOME_COLS = 12;
inline bool isHomeCorner(int x, int y) { return y / CELL_PX_H == 0 && x * GRID_COLS / GRID_PX_W < HOME_COLS; }

// Hold-home: on every page except Overview, a still press of holdMs..sleepMs (released before the
// screen-off hold fires) goes back to Overview. A hold hits no tile or button, so it collides with
// nothing; `moved` is the finger's travel in px (a drag is not a hold).
inline bool isHomeHold(Page cur, uint32_t held_ms, int moved, uint32_t hold_ms, uint32_t sleep_ms, int max_move) {
  return cur != Page::OVERVIEW && held_ms >= hold_ms && held_ms < sleep_ms && moved < max_move;
}

// Home button: the bridge pages' row 0 holds tiles and no SYSTEM-D notch, and the only way back used to
// be the invisible hold. A filled " HOME " on the bottom row, cols 4-9, right of the ≡ (col 1); the finger
// zone is 68 x 44 px (x 36-103, y 436-479), taller than the glyph row. Overview has none, Settings has its
// own "done", Graphs/Health have the SYSTEM-D tap and a full footer. `sub_view`: a BACK bar covers the
// bottom row (agent detail, presets, an Ask answer), so BACK stays the way out and there is no button.
constexpr int HOME_COL = 4, HOME_W = 6, HOME_ROW = GRID_ROWS - 1;
constexpr int HOME_X0 = 36, HOME_X1 = 104, HOME_Y0 = 436;
inline bool homeButtonShown(Page cur, bool sub_view) {
  return !sub_view && (cur == Page::AGENTS || cur == Page::KEYS || cur == Page::ASK || cur == Page::MODELS);
}
// Checked before every other tap handler, so the tap never also reaches what is underneath.
inline bool isHomeButton(Page cur, bool sub_view, int x, int y) {
  return homeButtonShown(cur, sub_view) && x >= HOME_X0 && x < HOME_X1 && y >= HOME_Y0;
}
inline void drawHomeButton(Grid& g) {
  g.text(HOME_COL, HOME_ROW, " HOME ", theme::BG, ATTR_BOLD);
  g.shade(HOME_COL, HOME_ROW, HOME_W, theme::TITLE);
}

// Tap feedback (~120 ms, main.cpp): inverts cells [c0, c1] of `row` in `g` so a button reads as
// pressed; the next redraw puts everything back. Big letters, pixel bars and sprites are left alone.
inline void pressSpan(Grid& g, int row, int c0, int c1) {
  for (int c = c0 < 0 ? 0 : c0; c <= c1 && c < GRID_COLS; c++) {
    const Cell k = g.at(c, row);
    if (k.attr & (ATTR_BIG | ATTR_PIXBARS | ATTR_SPRITE)) continue;
    if (k.bg != theme::BG) g.put(c, row, k.ch, k.bg, k.attr), g.shade(c, row, 1, k.fg);  // button: swap
    else if (k.ch == ' ') g.shade(c, row, 1, theme::TITLE);
    else g.put(c, row, k.ch, theme::BG, k.attr), g.shade(c, row, 1, k.fg);
  }
}

// The button or text run under (col, row): a run goes on across single blank cells and stops at
// two in a row or at the box borders (columns 0 and 47). False when the cell is empty.
inline bool pressRun(Grid& g, int col, int row) {
  if (col < 1 || col >= GRID_COLS - 1 || row < 0 || row >= GRID_ROWS) return false;
  const auto live = [&](int c) { return c >= 1 && c < GRID_COLS - 1 && (g.at(c, row).ch != ' ' || g.at(c, row).bg != theme::BG); };
  if (!live(col)) return false;
  int a = col, b = col;
  while (live(a - 1) || (live(a - 2) && a - 2 >= 1)) a -= live(a - 1) ? 1 : 2;
  while (live(b + 1) || live(b + 2)) b += live(b + 1) ? 1 : 2;
  pressSpan(g, row, a, b);
  return true;
}

}  // namespace pages