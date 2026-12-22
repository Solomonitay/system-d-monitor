// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include "alerts.h"
#include "gfx/grid.h"
#include "view.h"

// The two screens of SPEC.md §7. Each clears the grid and draws the whole
// page from the View. Arduino-free.
namespace pages {

enum class Page : uint8_t { OVERVIEW, GRAPHS, HEALTH, SETTINGS, AGENTS, KEYS, MODELS, ASK };  // HEALTH, AGENTS, KEYS, MODELS, ASK: local additions (health_prom.h, agents.h, keys.h, models.h, ask.h)

void overview(Grid& g, const View& v);
void graphs(Grid& g, const View& v);
void health(Grid& g, const View& v);

// Settings screen (page_settings.cpp): refresh rate, brightness, theme picker.
struct Settings {
  uint32_t poll_ms;
  uint8_t brightness_pct;
  int theme;      // current theme index
  int list_page;  // which page of the theme list is shown
  const char* version;  // firmware version, top-right of the screen (nullptr: none)
  // Interface choice (local addition): "classic" or "tiled". nullptr: no Interface row, the
  // screen is drawn exactly as before it existed.
  const char* ui = nullptr;
};
constexpr int THEMES_PER_PAGE = 24;  // 12 rows × 2 columns
constexpr int POLL_OPTION_COUNT = 6;
extern const uint32_t POLL_OPTIONS_MS[POLL_OPTION_COUNT];  // 1, 2, 3, 5, 10, 30 s
constexpr int BRIGHTNESS_OPTION_COUNT = 9;
extern const uint8_t BRIGHTNESS_OPTIONS_PCT[BRIGHTNESS_OPTION_COUNT];  // 60 … 100 % in 5 % steps
// Backlight PWM duty (0–255) for a perceived brightness in percent: the
// percentage is CIE L* lightness, so 50 % looks half as bright (duty 47).
uint8_t brightnessDuty(int pct);
// Night dimming (local addition): the brightness to show for the user's setting.
// From start_h to end_h (local hours, may span midnight; equal = off) it is
// capped at cap_pct, unless the screen was touched recently. hour < 0: clock not set.
uint8_t nightBrightness(uint8_t user_pct, int hour, bool touched, int start_h, int end_h, uint8_t cap_pct);
// The theme list is paged per section (theme::section): each section starts
// on its own page, so the original themes never share a page with btop's.
int themePages();
int themePageOf(int theme_index);  // the list page that shows this theme
int themePageSection(int list_page);
// Theme index in `slot` (0–23, column by column) of a list page, -1 if empty.
int themeAt(int list_page, int slot);
void settings(Grid& g, const Settings& s);

// Touch → action on the settings screen (pixel coordinates).
constexpr int CELL_PX_H = 24, GRID_PX_W = 480;
struct SettingsHit {
  enum Kind : uint8_t { NONE, POLL_PREV, POLL_NEXT, BRIGHT_PREV, BRIGHT_NEXT, THEME, PAGE_PREV, PAGE_NEXT, DONE, UI_PREV, UI_NEXT } kind;
  int theme;
};
SettingsHit settingsHit(int x, int y, const Settings& s);
// Option index a Refresh step lands on (dir ±1; out of 0..POLL_OPTION_COUNT-1 = at the end).
int pollStep(uint32_t poll_ms, int dir);
// Finger-down flash for a stepper tap: inverts the arrow of the pressed half. False elsewhere.
bool settingsPress(Grid& g, int x, int y, const Settings& s);

// True for a tap on the ≡ notch area (bottom-left corner) of the dashboard.
inline bool isSettingsCorner(int x, int y) { return y / CELL_PX_H == GRID_ROWS - 1 && x < GRID_PX_W / 4; }

inline void draw(Page p, Grid& g, const View& v) {
  if (p == Page::GRAPHS) graphs(g, v);
  else if (p == Page::HEALTH) health(g, v);
  else overview(g, v);
}

// Shared chrome (chrome.cpp), SPEC.md §7. chrome() draws the header box
// (rows 1–4) and returns the first free row; footer() draws the bottom edge
// of the last box (row 20) with the ≡ settings notch, the status and the hint.
int chrome(Grid& g, const View& v, const alerts::Alert* alert = nullptr);
// `here` is the page being drawn. The footer shows one dot per page in the swipe cycle (the
// filled one is `here`) and "tap: <next page>", both from setCycleMask() and nav.h.
void footer(Grid& g, const View& v, uint8_t box, Page here);
// Pages in the cycle (nav.h pageBit); default: overview, graphs, health. Health counts only
// while the view has it enabled. main.cpp sets this from config + what the board can reach.
void setCycleMask(uint8_t mask);
// Recolours `width` cells of `row` from `col` as the badge of a state role
// (theme::badgeFg / badgeBg), keeping their text.
void stateBadge(Grid& g, int col, int row, int width, uint8_t state_role);

}  // namespace pages
