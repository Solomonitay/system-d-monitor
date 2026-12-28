// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Renders both pages from the demo view and compares the text dump with the
// golden files (SPEC.md §7 layout). On mismatch the actual dump is printed.
#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>

#include "net/http_get.h"
#include "golden.h"
#include "gfx/grid.h"
#include "gfx/raster.h"
#include "hw/backlight.h"
#include "hw/touch_gt911.h"
#include "ui/alerts.h"
#include "ui/demo_view.h"
#include "gfx/theme.h"
#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"
#include "ui/nav.h"
#include "ui/ota_ui.h"
#include "gfx/themes_original.h"  // ORIGINAL_COUNT
#include "ui/pages.h"
#include "ui/swap.h"
#include "ui/widgets.h"

static std::string render(pages::Page p, const View& v = demoView()) {
  Grid g;
  pages::draw(p, g, v);
  return g.dump();
}

// Display width of a UTF-8 line: fullwidth forms (the 2× hero) count as 2.
static int displayCols(const std::string& line) {
  int cols = 0;
  const char* s = line.c_str();
  while (uint32_t c = utf8Next(s)) cols += (c >= 0xFF01 && c <= 0xFF5E) || c == 0x3000 ? 2 : 1;
  return cols;
}

static void expectPage(const char* golden, const std::string& actual, const char* name) {
  if (actual != golden) printf("\n--- actual %s ---\n%s", name, actual.c_str());
  TEST_ASSERT_EQUAL_STRING_MESSAGE(golden, actual.c_str(), name);
}

void setUp() {}
void tearDown() {}

static void test_overview_matches_golden() {
  expectPage(GOLDEN_OVERVIEW, render(pages::Page::OVERVIEW), "overview");
}

static void test_graphs_matches_golden() {
  expectPage(GOLDEN_GRAPHS, render(pages::Page::GRAPHS), "graphs");
}

static void test_every_row_is_48_columns() {
  for (auto p : {pages::Page::OVERVIEW, pages::Page::GRAPHS}) {
    std::istringstream in(render(p));
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) {
      TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
      rows++;
    }
    TEST_ASSERT_EQUAL_INT(GRID_ROWS, rows);
  }
}

// Row 10 of the dump (the KV row) as a string.
static std::string kvRow(const View& v) {
  std::istringstream in(render(pages::Page::OVERVIEW, v));
  std::string line;
  for (int r = 0; r <= 9 && std::getline(in, line); r++) {}
  return line;
}

static void test_kv_row_and_graphs_peak() {
  View v = demoView();
  for (int i = 0; i < RING_LEN; i++) v.kv_hist[i] = 0;
  v.kv_hist[20] = 12.6f;  // a request that has since finished
  v.kv_pct = 0;
  v.kv_tokens = 0;
  std::string row = kvRow(v);
  TEST_ASSERT_TRUE_MESSAGE(row.find("KV 0.0%") != std::string::npos, row.c_str());
  TEST_ASSERT_TRUE_MESSAGE(row.find("peak 12.6%") != std::string::npos, row.c_str());
  // The peak marker: exactly one "│" over the bar, coloured by the peak.
  {
    Grid g;
    pages::overview(g, v);
    // The bar starts at col 2 + 8 ("KV 0.0% "); ignore the box borders.
    int marks = 0;
    for (int c = 10; c <= 46; c++) {
      if (g.at(c, 9).ch == 0x2502) {
        TEST_ASSERT_EQUAL_UINT8(widgets::fillRole(12.6f), g.at(c, 9).fg);
        marks++;
      }
    }
    TEST_ASSERT_EQUAL_INT(1, marks);
  }
  // Worst case still fits in the box: the bar gives way.
  for (int i = 0; i < RING_LEN; i++) v.kv_hist[i] = 100;
  v.kv_pct = 100;
  v.kv_tokens = v.kv_capacity = 1.0e6f;
  row = kvRow(v);
  TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(row), row.c_str());
  TEST_ASSERT_TRUE_MESSAGE(row.find("peak 100.0% \xC2\xB7 1.0M/1.0M tok \xE2\x94\x82") != std::string::npos, row.c_str());
}

// "Streams (n)" counts every reported slot (not just the 4 rows drawn) and
// never touches the right-aligned "ctx" label.
static void test_overview_streams_count_title() {
  const struct { int n; const char* title; } cases[] = {{0, "\xE2\x94\x90Streams\xE2\x94\x8C"},
                                                      {4, "Streams (4)"}, {7, "Streams (7)"}, {8, "Streams (8)"}};
  for (const auto& c : cases) {
    View v = demoView();
    v.n_streams = (uint8_t)c.n;
    for (int i = 4; i < c.n; i++) v.streams[i] = v.streams[2];
    const std::string d = render(pages::Page::OVERVIEW, v);
    TEST_ASSERT_TRUE_MESSAGE(d.find(c.title) != std::string::npos, d.c_str());
    if (c.n == 0) TEST_ASSERT_TRUE_MESSAGE(d.find("Streams (") == std::string::npos, d.c_str());
    std::istringstream in(d);
    std::string line;
    for (int r = 0; r <= 11 && std::getline(in, line); r++) {}
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
    TEST_ASSERT_TRUE_MESSAGE(line.find("ctx") != std::string::npos, line.c_str());
  }
}

// Overview keeps the stuck alert band (PR #12) and the dash cells (PR #8) on
// the upstream tokens/second layout.
static void test_overview_stuck_band_and_dash_cells() {
  View v = demoView();
  v.state = ServerState::STUCK;
  v.activity = Activity::STUCK;
  v.tg_live = 0;
  v.prefilling_s = NAN;
  v.stuck_s = 74;
  v.streams[0].ctx_pct = NAN;
  v.streams[0].tokens = NAN;
  v.streams[0].ttft_s = 1.2f;
  v.streams[0].tg = NAN;
  const std::string d = render(pages::Page::OVERVIEW, v);
  TEST_ASSERT_TRUE_MESSAGE(d.find("REQUEST STUCK") != std::string::npos, d.c_str());
  TEST_ASSERT_TRUE(d.find("nan") == std::string::npos);
  TEST_ASSERT_TRUE_MESSAGE(d.find("no datano data") == std::string::npos, d.c_str());
  std::istringstream in(d);
  std::string line;
  int rows = 0;
  while (std::getline(in, line)) {
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
    if (rows == 12) TEST_ASSERT_TRUE_MESSAGE(line.find("  -") != std::string::npos, line.c_str());
    rows++;
  }
  TEST_ASSERT_EQUAL_INT(GRID_ROWS, rows);
}

static void test_empty_view_says_no_data() {
  View v;  // nothing received yet
  std::string ov = render(pages::Page::OVERVIEW, v);
  TEST_ASSERT_TRUE(ov.find("no data") != std::string::npos);
  TEST_ASSERT_TRUE(ov.find("UNKNOWN") != std::string::npos);
  TEST_ASSERT_TRUE(ov.find("nan") == std::string::npos);  // never a raw NaN
  std::string gp = render(pages::Page::GRAPHS, v);
  TEST_ASSERT_TRUE(gp.find("no data") != std::string::npos);
  TEST_ASSERT_TRUE(gp.find("nan") == std::string::npos);
}

// The theme menu titles each page by its section, and prev / next name the
// section they lead into.
static void test_settings_theme_sections() {
  Grid g;
  pages::Settings s{2000, 100, theme::find("cyanotype"), 0, nullptr};
  pages::settings(g, s);
  std::string d = g.dump();
  printf("\n--- settings: Original section ---\n%s", d.c_str());
  TEST_ASSERT_TRUE(d.find("Original themes") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("\xE2\x96\xB6" "cyanotype") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("nord") == std::string::npos);
  TEST_ASSERT_TRUE(d.find("btop \xE2\x80\xBA") != std::string::npos);  // next › leads to btop
  s.list_page = 1;
  pages::settings(g, s);
  d = g.dump();
  TEST_ASSERT_TRUE(d.find("btop themes") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("\xE2\x80\xB9 Original") != std::string::npos);  // ‹ prev goes back to it
  TEST_ASSERT_TRUE(d.find("dark-cockpit") == std::string::npos);
  s.list_page = 2;
  pages::settings(g, s);
  d = g.dump();
  TEST_ASSERT_TRUE(d.find("\xE2\x80\xB9 prev") != std::string::npos);  // within btop
}

static void test_settings_screen() {
  Grid g;
  const int nord = theme::find("nord");
  pages::Settings s{2000, 80, nord, pages::themePageOf(nord), "v9.9"};
  pages::settings(g, s);
  std::string d = g.dump();
  printf("\n--- settings ---\n%s", d.c_str());
  TEST_ASSERT_TRUE(d.substr(0, d.find('\n')).find("v9.9") != std::string::npos);  // version, top row
  std::istringstream in(d);
  std::string line;
  int rows = 0;
  while (std::getline(in, line)) {
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
    rows++;
  }
  TEST_ASSERT_EQUAL_INT(GRID_ROWS, rows);
  TEST_ASSERT_TRUE(d.find("2 s") != std::string::npos);
  // ‹ in the left half, › in the right half of the refresh row
  TEST_ASSERT_EQUAL_UINT16(0x2039, g.at(14, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(0x203A, g.at(33, 1).ch);
  // … and of the brightness row
  TEST_ASSERT_TRUE(d.find("Brightness") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("80%") != std::string::npos);
  TEST_ASSERT_EQUAL_UINT16(0x2039, g.at(14, 2).ch);
  TEST_ASSERT_EQUAL_UINT16(0x203A, g.at(33, 2).ch);
  TEST_ASSERT_TRUE(d.find("\xE2\x96\xB6nord") != std::string::npos);  // ▶ marks the current theme
}

static void test_pixel_sparkline() {
  // One bar per sample at pixel resolution: 0 → 1 px baseline, NaN → gap,
  // the max → the full 48 px over two rows.
  float d[6] = {NAN, 0, 10, 20, 40, 80};
  Grid g;
  widgets::sparkline(g, 0, 0, 2, 2, d, theme::DECODE);
  TEST_ASSERT_EQUAL_UINT8(ATTR_PIXBARS, g.at(0, 1).attr);
  TEST_ASSERT_EQUAL_INT(0, pixBar(g.at(0, 1).ch, 0));   // gap
  TEST_ASSERT_EQUAL_INT(1, pixBar(g.at(0, 1).ch, 1));   // baseline
  TEST_ASSERT_EQUAL_INT(6, pixBar(g.at(0, 1).ch, 2));   // 10/80 × 48
  TEST_ASSERT_EQUAL_INT(24, pixBar(g.at(1, 1).ch, 1));  // 40/80 × 48 fills the bottom row …
  TEST_ASSERT_EQUAL_INT(0, pixBar(g.at(1, 0).ch, 1));   // … exactly
  TEST_ASSERT_EQUAL_INT(24, pixBar(g.at(1, 0).ch, 2));  // max: top row full too
  // Raster: bars are 3, 3, 4 px wide and fill up from the cell bottom.
  const theme::Theme& t = theme::get(0);
  uint16_t px[raster::CELL_H * raster::CELL_W];
  raster::cell(g.at(0, 1), t, px, raster::CELL_W);
  const uint16_t fg = t.rgb565[theme::DECODE], bg = t.rgb565[theme::BG];
  const int last = (raster::CELL_H - 1) * raster::CELL_W;
  TEST_ASSERT_EQUAL_HEX16(bg, px[last + 0]);                           // gap
  TEST_ASSERT_EQUAL_HEX16(fg, px[last + 3]);                           // baseline …
  TEST_ASSERT_EQUAL_HEX16(bg, px[last - raster::CELL_W + 3]);          // … 1 px high
  TEST_ASSERT_EQUAL_HEX16(fg, px[(raster::CELL_H - 6) * raster::CELL_W + 9]);  // 6 px bar, top
  TEST_ASSERT_EQUAL_HEX16(bg, px[(raster::CELL_H - 7) * raster::CELL_W + 9]);
}

static void test_brightness_duty() {
  TEST_ASSERT_EQUAL_UINT8(0, pages::brightnessDuty(0));
  TEST_ASSERT_EQUAL_UINT8(255, pages::brightnessDuty(100));
  TEST_ASSERT_EQUAL_UINT8(47, pages::brightnessDuty(50));  // perceptual: half as bright, not half duty
  int prev = 0;
  for (int i = 0; i < pages::BRIGHTNESS_OPTION_COUNT; i++) {
    const int duty = pages::brightnessDuty(pages::BRIGHTNESS_OPTIONS_PCT[i]);
    TEST_ASSERT_GREATER_THAN_INT(prev, duty);  // every step is brighter, and the lowest isn't off
    prev = duty;
  }
}

static void test_brand_is_red_in_every_theme() {
  Grid g;
  pages::overview(g, demoView());
  TEST_ASSERT_EQUAL_UINT8(theme::BRAND, g.at(3, 0).fg);  // the "S" of SYSTEM-D
  for (int i = 0; i < theme::count(); i++)
    TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::BRAND_RED, theme::get(i).rgb565[theme::BRAND], theme::get(i).name);
}

// Server state colours are fixed across themes (user request, 2026-11-08):
// OK IDLE / BUSY / WARM green, OK RESTART / CONNECTING / STALE orange,
// DOWN / NO WIFI / UNKNOWN red.
static void test_state_colours_in_every_theme() {
  const struct { ServerState state; uint8_t role; uint16_t rgb; } want[] = {
      {ServerState::IDLE, theme::STATE_OK, theme::STATE_GREEN},
      {ServerState::BUSY, theme::STATE_OK, theme::STATE_GREEN},
      {ServerState::WARMING, theme::STATE_OK, theme::STATE_GREEN},
      {ServerState::STUCK, theme::STATE_WAIT, theme::STATE_ORANGE},
      {ServerState::RESTART, theme::STATE_WAIT, theme::STATE_ORANGE},
      {ServerState::CONNECTING, theme::STATE_WAIT, theme::STATE_ORANGE},
      {ServerState::STALE, theme::STATE_WAIT, theme::STATE_ORANGE},
      {ServerState::DOWN, theme::STATE_BAD, theme::STATE_RED},
      {ServerState::NO_WIFI, theme::STATE_BAD, theme::STATE_RED},
      {ServerState::UNKNOWN, theme::STATE_BAD, theme::STATE_RED},
  };
  for (const auto& w : want) {
    View v = demoView();
    v.state = w.state;
    Grid g;
    pages::overview(g, v);
    if (w.state == ServerState::DOWN || w.state == ServerState::STUCK) {
      // The alert band replaces the state on row 2 (SPEC.md §7.1.1).
      std::istringstream in(g.dump());
      std::string line;
      std::getline(in, line);
      std::getline(in, line);
      TEST_ASSERT_TRUE_MESSAGE(
          line.find(w.state == ServerState::DOWN ? "SERVER DOWN" : "REQUEST STUCK") != std::string::npos,
          line.c_str());
    } else {
      // Last letter of the state, row 2: drawn in the state's badge roles.
      TEST_ASSERT_EQUAL_UINT8(theme::badgeFg(w.role), g.at(GRID_COLS - 3, 1).fg);
      TEST_ASSERT_EQUAL_UINT8(theme::badgeBg(w.role), g.at(GRID_COLS - 3, 1).bg);
    }
    for (int i = 0; i < theme::count(); i++) {
      const theme::Theme& t = theme::get(i);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(w.rgb, t.rgb565[w.role], t.name);
      // The fixed colour is what shows: as the text, or as a badge's fill.
      const bool text = t.rgb565[theme::badgeFg(w.role)] == w.rgb && t.rgb565[theme::badgeBg(w.role)] == t.rgb565[theme::BG];
      const bool badge = t.rgb565[theme::badgeBg(w.role)] == w.rgb;
      TEST_ASSERT_TRUE_MESSAGE(text || badge, t.name);
    }
  }
}

// PAUSED: its own blue in every theme, the header row and box, apart from DOWN and STUCK.
static void test_paused_header_in_every_theme() {
  View v = demoView();
  v.state = ServerState::PAUSED;
  Grid g;
  pages::overview(g, v);
  std::string d = g.dump();
  TEST_ASSERT_NOT_EQUAL(std::string::npos, d.find("PAUSED \xC2\xB7 planned GPU job"));
  TEST_ASSERT_EQUAL(std::string::npos, d.find("SERVER DOWN"));
  TEST_ASSERT_EQUAL_UINT8(theme::STATE_PAUSED, g.at(1, 1).bg);
  TEST_ASSERT_EQUAL_UINT8(theme::STATE_PAUSED, g.at(GRID_COLS - 2, 1).bg);
  TEST_ASSERT_EQUAL_UINT8(theme::STATE_PAUSED, g.at(0, 0).fg);  // ╭
  for (int i = 0; i < theme::count(); i++) {
    const uint16_t* c = theme::get(i).rgb565;
    TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_BLUE, c[theme::STATE_PAUSED], theme::get(i).name);
    TEST_ASSERT_TRUE_MESSAGE(c[theme::FILL_INK] != c[theme::STATE_PAUSED], theme::get(i).name);
  }
}

// State emphasis (SPEC.md §6): the btop themes keep the header exactly as
// before (frame = BORDER, state word = state colour on BG); the original
// themes light the header frame and badge a waiting / failing state.
static void test_state_emphasis() {
  for (int i = 0; i < theme::count(); i++) {
    const theme::Theme& t = theme::get(i);
    const uint16_t* c = t.rgb565;
    const bool original = !strcmp(theme::section(theme::sectionOf(i)).name, "Original");
    if (!original) {
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BORDER], c[theme::FRAME_BUSY], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BORDER], c[theme::FRAME_WAIT], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BORDER], c[theme::FRAME_BAD], t.name);
      for (uint8_t s : {theme::STATE_OK, theme::STATE_WAIT, theme::STATE_BAD}) {
        TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[s], c[theme::badgeFg(s)], t.name);
        TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BG], c[theme::badgeBg(s)], t.name);
      }
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::WARN], c[theme::ALERT_WARN_FG], t.name);  // alert band as before
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BG], c[theme::ALERT_WARN_BG], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BAD], c[theme::ALERT_CRIT_FG], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(c[theme::BG], c[theme::ALERT_CRIT_BG], t.name);
    } else {
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_ORANGE, c[theme::ALERT_WARN_BG], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_RED, c[theme::ALERT_CRIT_BG], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_ORANGE, c[theme::BADGE_WAIT_BG], t.name);
      TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_RED, c[theme::BADGE_BAD_BG], t.name);
    }
  }
  // Header frame follows the state.
  const struct { ServerState state; uint8_t frame; } want[] = {
      {ServerState::IDLE, theme::BORDER},         {ServerState::BUSY, theme::FRAME_BUSY},
      {ServerState::WARMING, theme::BORDER},      {ServerState::STALE, theme::FRAME_WAIT},
      {ServerState::CONNECTING, theme::FRAME_WAIT}, {ServerState::DOWN, theme::FRAME_BAD},
      {ServerState::STUCK, theme::FRAME_WAIT},
  };
  for (const auto& w : want) {
    View v = demoView();
    v.state = w.state;
    Grid g;
    pages::overview(g, v);
    TEST_ASSERT_EQUAL_UINT8(w.frame, g.at(0, 0).fg);  // ╭
    TEST_ASSERT_EQUAL_UINT8(w.frame, g.at(GRID_COLS - 1, 1).fg);  // │
    TEST_ASSERT_EQUAL_UINT8(w.frame, g.at(0, 3).fg);  // ╰
    TEST_ASSERT_EQUAL_UINT8(theme::BOX2, g.at(0, 4).fg);  // the next box keeps its colour
  }
  // The alert band: alert roles over the whole content row, frame by level.
  View v = demoView();
  v.state = ServerState::STUCK;
  v.stuck_s = 74.0f;
  Grid g;
  pages::overview(g, v);
  TEST_ASSERT_EQUAL_UINT8(theme::ALERT_WARN_BG, g.at(1, 1).bg);
  TEST_ASSERT_EQUAL_UINT8(theme::ALERT_WARN_BG, g.at(GRID_COLS - 2, 1).bg);
  TEST_ASSERT_EQUAL_UINT8(theme::FRAME_WAIT, g.at(GRID_COLS - 1, 1).fg);
  v.state = ServerState::DOWN;
  pages::overview(g, v);
  TEST_ASSERT_EQUAL_UINT8(theme::ALERT_CRIT_BG, g.at(1, 1).bg);
  TEST_ASSERT_EQUAL_UINT8(theme::FRAME_BAD, g.at(0, 0).fg);
}

// Wi-Fi bars: lit bars green at 3–4, orange at 2, red at 1 (user request,
// 2026-11-08); unlit bars dim.
static void test_wifi_bar_colours() {
  const uint8_t want[5] = {0, theme::STATE_BAD, theme::STATE_WAIT, theme::STATE_OK, theme::STATE_OK};
  for (int bars = 0; bars <= 4; bars++) {
    View v = demoView();
    v.wifi_bars = (int8_t)bars;
    Grid g;
    pages::overview(g, v);
    int first = -1;  // the ⣀ bar
    for (int c = 0; c < GRID_COLS; c++)
      if (g.at(c, 0).ch == 0x28C0) first = c;
    TEST_ASSERT_TRUE(first >= 0);
    for (int i = 0; i < 4; i++)
      TEST_ASSERT_EQUAL_UINT8(i < bars ? want[bars] : theme::DIM, g.at(first + i, 0).fg);
  }
}

// The Settings preview shows the same fixed state colours as the header
// (it used the theme's GOOD / WARN / BAD before, user report 2026-11-08).
static void test_settings_preview_state_colours() {
  pages::Settings s{2000, 100, 0, 0};
  Grid g;
  pages::settings(g, s);
  const int row = 3;  // the preview row, below Refresh and Brightness
  int ok = -1, stale = -1, down = -1;
  for (int c = 0; c + 4 < GRID_COLS; c++) {
    if (g.at(c, row).ch == 'O' && g.at(c + 1, row).ch == 'K' && ok < 0) ok = c;
    if (g.at(c, row).ch == 'S' && g.at(c + 1, row).ch == 'T') stale = c;
    if (g.at(c, row).ch == 'D' && g.at(c + 1, row).ch == 'O') down = c;
  }
  TEST_ASSERT_TRUE(ok >= 0 && stale == ok + 3 && down == stale + 6);  // "OK STALE DOWN"
  TEST_ASSERT_EQUAL_UINT8(theme::BADGE_OK_FG, g.at(ok, row).fg);
  TEST_ASSERT_EQUAL_UINT8(theme::BADGE_WAIT_FG, g.at(stale, row).fg);
  TEST_ASSERT_EQUAL_UINT8(theme::BADGE_BAD_FG, g.at(down, row).fg);
  TEST_ASSERT_EQUAL_UINT8(theme::BADGE_BAD_BG, g.at(down + 3, row).bg);
  TEST_ASSERT_EQUAL_UINT8(theme::BG, g.at(down + 4, row).bg);  // the badge ends with the word
}

static void test_themes_and_hits() {
  TEST_ASSERT_EQUAL_INT(42 + theme::ORIGINAL_COUNT, theme::count());  // btop Default + 41 bundled + originals
  TEST_ASSERT_EQUAL_STRING("SYSTEM-D", theme::get(0).name);  // btop's Default, renamed
  TEST_ASSERT_EQUAL_STRING("adapta", theme::get(1).name);  // btop's keep their indices
  TEST_ASSERT_EQUAL_STRING("dark-cockpit", theme::get(42).name);  // the originals follow them
  for (int i = 0; i < theme::count(); i++)  // names are unique, so the saved name finds the theme
    TEST_ASSERT_EQUAL_INT_MESSAGE(i, theme::find(theme::get(i).name), theme::get(i).name);
  TEST_ASSERT_TRUE(theme::find("tokyo-night") > 0);
  // Unknown names (first boot, the removed EngineMetrics theme, the old
  // "Default" name) → SYSTEM-D.
  TEST_ASSERT_EQUAL_INT(0, theme::find("no-such-theme"));
  TEST_ASSERT_EQUAL_INT(0, theme::find("EngineMetrics"));
  TEST_ASSERT_EQUAL_INT(0, theme::find("Default"));
  TEST_ASSERT_EQUAL_INT(0, theme::find("System-D"));  // before it was capitalized
  // The menu has two sections, each on its own pages: the fork's "Original"
  // themes first (1 page), then SYSTEM-D + btop (2 pages).
  TEST_ASSERT_EQUAL_INT(2, theme::sectionCount());
  TEST_ASSERT_EQUAL_STRING("Original", theme::section(0).name);
  TEST_ASSERT_EQUAL_INT(theme::ORIGINAL_COUNT, theme::section(0).count);
  TEST_ASSERT_EQUAL_STRING("btop", theme::section(1).name);
  TEST_ASSERT_EQUAL_INT(42, theme::section(1).count);
  TEST_ASSERT_EQUAL_INT(3, pages::themePages());
  TEST_ASSERT_EQUAL_INT(0, pages::themePageOf(theme::find("okabe-ito")));
  TEST_ASSERT_EQUAL_INT(1, pages::themePageOf(0));                 // SYSTEM-D
  TEST_ASSERT_EQUAL_INT(2, pages::themePageOf(theme::find("nord")));
  int listed = 0;  // every theme is on exactly one page, in its own section
  for (int p = 0; p < pages::themePages(); p++)
    for (int slot = 0; slot < pages::THEMES_PER_PAGE; slot++) {
      const int i = pages::themeAt(p, slot);
      if (i < 0) continue;
      listed++;
      TEST_ASSERT_EQUAL_INT(p, pages::themePageOf(i));
      TEST_ASSERT_EQUAL_INT(pages::themePageSection(p), theme::sectionOf(i));
    }
  TEST_ASSERT_EQUAL_INT(theme::count(), listed);

  pages::Settings s{2000, 100, 0, 1};  // first btop page
  using H = pages::SettingsHit;
  // The visible ‹ and › must fall in their own zones (this was wrong: both
  // sat in the left half, so tapping › lowered the rate).
  TEST_ASSERT_EQUAL(H::POLL_PREV, pages::settingsHit(14 * 10 + 5, 30, s).kind);  // on ‹
  TEST_ASSERT_EQUAL(H::POLL_NEXT, pages::settingsHit(33 * 10 + 5, 30, s).kind);  // on ›
  TEST_ASSERT_EQUAL(H::POLL_PREV, pages::settingsHit(50, 5, s).kind);    // top edge, left
  TEST_ASSERT_EQUAL(H::POLL_NEXT, pages::settingsHit(400, 47, s).kind);  // … right, bottom of the row
  TEST_ASSERT_EQUAL(H::BRIGHT_PREV, pages::settingsHit(14 * 10 + 5, 2 * 24 + 10, s).kind);  // on ‹
  TEST_ASSERT_EQUAL(H::BRIGHT_NEXT, pages::settingsHit(33 * 10 + 5, 2 * 24 + 10, s).kind);  // on ›
  TEST_ASSERT_EQUAL(H::BRIGHT_PREV, pages::settingsHit(50, 3 * 24 + 5, s).kind);   // preview row
  TEST_ASSERT_EQUAL(H::BRIGHT_NEXT, pages::settingsHit(400, 4 * 24 + 20, s).kind);  // box bottom edge
  TEST_ASSERT_EQUAL(H::NONE, pages::settingsHit(30, 5 * 24 + 5, s).kind);         // Themes top edge
  H h = pages::settingsHit(30, 6 * 24 + 5, s);                            // first list row, left column
  TEST_ASSERT_EQUAL(H::THEME, h.kind);
  TEST_ASSERT_EQUAL_INT(0, h.theme);
  TEST_ASSERT_EQUAL_INT(12 + 2, pages::settingsHit(300, 8 * 24, s).theme);  // right column, 3rd row
  s.list_page = 0;  // the Original section: its themes, then nothing
  TEST_ASSERT_EQUAL_STRING("dark-cockpit", theme::get(pages::settingsHit(30, 6 * 24, s).theme).name);
  TEST_ASSERT_EQUAL(H::NONE, pages::settingsHit(30, (6 + theme::ORIGINAL_COUNT) * 24, s).kind);
  s.list_page = 2;
  TEST_ASSERT_EQUAL_INT(24, pages::settingsHit(30, 6 * 24, s).theme);
  TEST_ASSERT_EQUAL(H::NONE, pages::settingsHit(300, 17 * 24, s).kind);  // past the last btop theme
  TEST_ASSERT_EQUAL(H::PAGE_PREV, pages::settingsHit(20, 18 * 24 + 3, s).kind);
  TEST_ASSERT_EQUAL(H::DONE, pages::settingsHit(240, 18 * 24 + 3, s).kind);
  TEST_ASSERT_EQUAL(H::PAGE_NEXT, pages::settingsHit(470, 18 * 24 + 3, s).kind);
  TEST_ASSERT_EQUAL(H::PAGE_NEXT, pages::settingsHit(442, 475, s).kind);   // a little low: bottom edge
  TEST_ASSERT_EQUAL(H::DONE, pages::settingsHit(27, 468, s).kind);         // ≡ corner
  TEST_ASSERT_EQUAL(H::PAGE_PREV, pages::settingsHit(140, 470, s).kind);   // bottom edge, left third
  TEST_ASSERT_TRUE(pages::isSettingsCorner(20, 470));
  TEST_ASSERT_FALSE(pages::isSettingsCorner(20, 440));   // row above the footer
  TEST_ASSERT_FALSE(pages::isSettingsCorner(300, 470));
}


// Refresh "next" (the owner's stiff-tap report): every step lands on the next option, off-grid values
// step to the option beyond them, the ends do nothing, and the finger-down flash reaches the whole zone.
static void test_settings_refresh_next() {
  using P = uint32_t;
  const P opt[] = {1000, 2000, 3000, 5000, 10000, 30000};
  for (int i = 0; i < 6; i++) {
    TEST_ASSERT_EQUAL_INT(i + 1, pages::pollStep(opt[i], +1));
    TEST_ASSERT_EQUAL_INT(i - 1, pages::pollStep(opt[i], -1));
  }
  TEST_ASSERT_EQUAL_INT(6, pages::pollStep(30000, +1));  // last step: out of range, no wrap-around
  TEST_ASSERT_EQUAL_INT(1, pages::pollStep(1500, +1));   // between 1 s and 2 s: next is 2 s, not 3 s
  TEST_ASSERT_EQUAL_INT(0, pages::pollStep(1500, -1));
  TEST_ASSERT_EQUAL_INT(2, pages::pollStep(4000, -1));   // between 3 s and 5 s: prev is 3 s
  TEST_ASSERT_EQUAL_INT(3, pages::pollStep(4000, +1));

  // The press flash: tapping the empty right half of the Refresh row inverts its › (it used to flash nothing),
  // and the version text on the top edge is not inverted any more.
  pages::Settings s{2000, 100, 0, 0, "v0.1.8 16b5d5d"};
  Grid g;
  pages::settings(g, s);
  const Cell before = g.at(33, 1), ver = g.at(40, 0);
  TEST_ASSERT_TRUE(pages::settingsPress(g, 400, 30, s));
  TEST_ASSERT_TRUE(g.at(33, 1).bg != before.bg);
  TEST_ASSERT_TRUE(g.at(14, 1).bg == theme::BG);  // not the ‹
  g.clear();
  pages::settings(g, s);
  TEST_ASSERT_TRUE(pages::settingsPress(g, 440, 5, s));  // top edge, right: also POLL_NEXT
  TEST_ASSERT_TRUE(g.at(40, 0).bg == ver.bg && g.at(40, 0).fg == ver.fg);
  TEST_ASSERT_FALSE(pages::settingsPress(g, 30, 6 * 24 + 5, s));  // a theme row: the run flash handles it
  // The ends are dim: 30 s has no live ›, 1 s no live ‹.
  s.poll_ms = 30000;
  pages::settings(g, s);
  TEST_ASSERT_EQUAL(theme::DIM, g.at(33, 1).fg);
  TEST_ASSERT_EQUAL(theme::TITLE, g.at(14, 1).fg);
}

// Agent grid (local addition): parsing, layout and which taps act.
// parseAgents wants a "#3|..." meta line first. Bodies without one get a meta line saying what the old
// fallback counted: every line is an agent, and B and Q lines need the user.
static int pa(const char* body, AgentsView& v) {
  if (*body == '#') return parseAgents(body, v);
  int total = 0, need = 0;
  for (const char* l = body; *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l)) {
    total++;
    const char* st = strchr(l, '|');
    need += st && (st[1] == 'B' || st[1] == 'Q');
  }
  char meta[64];
  snprintf(meta, sizeof meta, "#3|total=%d|need=%d|health=\n", total, need);
  return parseAgents((meta + std::string(body)).c_str(), v);
}

void test_agents_grid() {
  AgentsView v;
  const int n = pa("aaaa1111|B|claude|sac|X|720|||tidy up|Bash {\"command\": \"rm x\"}\n"
                            "bad line\n"
                            "bbbb2222|W|codex|spark/feat||240|||a|b text with a bar\n"
                            "cccc3333|D|omp|notes||259200|Red;No thanks;Yes, a longer answer|||\n"
                            "eeee5555|Q|pi|x||45||||\n"
                            "gggg7777|W|codex|old format||a|b\n"            // too few fields
                            "hhhh8888|W|codex|old format||a|b|with|bars\n"  // enough bars, but no age
                            "iiii9999|W|codex|no age||||||\n"
                            "dddd4444|X|pi|skipped||1||unknown state|\n", v);
  TEST_ASSERT_EQUAL(4, n);
  TEST_ASSERT_TRUE(v.a[0].risky);
  TEST_ASSERT_FALSE(v.a[1].risky);
  TEST_ASSERT_EQUAL_UINT32(720, v.a[0].age_s);
  TEST_ASSERT_EQUAL_UINT32(259200, v.a[2].age_s);
  TEST_ASSERT_EQUAL_STRING("eeee5555", v.a[3].key);
  TEST_ASSERT_EQUAL(3, v.a[2].nchoice);
  TEST_ASSERT_EQUAL_STRING("No thanks", v.a[2].choices[1]);
  TEST_ASSERT_EQUAL(0, v.a[3].nchoice);
  TEST_ASSERT_EQUAL_STRING("aaaa1111", v.a[0].key);
  TEST_ASSERT_EQUAL_STRING("tidy up", v.a[0].task);
  TEST_ASSERT_EQUAL_STRING("b text with a bar", v.a[1].text);
  TEST_ASSERT_EQUAL_STRING("", v.a[2].text);

  auto check = [](const Grid& g) {
    std::istringstream in(g.dump());
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) { TEST_ASSERT_EQUAL(GRID_COLS, displayCols(line)); rows++; }
    TEST_ASSERT_EQUAL(GRID_ROWS, rows);
  };
  // Grid: coloured tiles, no buttons; a tap opens the agent and never acts.
  Grid g;
  pages::agents(g, v, "3:04 PM");
  check(g);
  std::string d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "APPROVE?"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "2 need you"));
  // The age joins the short state word only when both fit the tile's 8 padded columns.
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), " APPROVE? "));
  TEST_ASSERT_NULL(strstr(d.c_str(), "12m"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), " WORK 4m "));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "DONE 3d"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "WAIT 45s"));
  TEST_ASSERT_NULL(strstr(d.c_str(), "RISKY"));
  TEST_ASSERT_NULL(strstr(d.c_str(), "rm x"));
  TEST_ASSERT_TRUE(g.at(5, 1).attr & ATTR_SPRITE);  // creature in the agent's own colour
  TEST_ASSERT_TRUE(g.at(5, 1).fg < theme::SPRITE_COLOURS);
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(5, 3).bg);  // state label
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(17, 3).bg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(0, 3).bg);
  TEST_ASSERT_EQUAL(0xC0, g.at(3, 0).ch);  // only the arm row reaches the edge
  TEST_ASSERT_EQUAL(0x5F, g.at(4, 1).ch);  // two body rows, then one leg
  TEST_ASSERT_EQUAL(0x78, g.at(17, 0).ch);  // codex gets the rocket: nose, then the left of its window
  Cell sc;
  sc.ch = 0x01;  // top-left block only
  sc.attr = ATTR_SPRITE;
  static uint16_t px[10 * 24];
  raster::cell(sc, theme::get(0), px, 10);
  sc.fg = 1;
  raster::cell(sc, theme::get(0), px, 10);
  TEST_ASSERT_EQUAL(theme::SPRITE_RGB[1], px[4 + 5 * 10]);
  TEST_ASSERT_EQUAL(theme::get(0).rgb565[sc.bg], px[5]);
  TEST_ASSERT_EQUAL(theme::get(0).rgb565[sc.bg], px[6 * 10]);
  AgentsHit h = agentsHit(130, 30, v);
  TEST_ASSERT_EQUAL(AgentsHit::OPEN, h.kind);
  TEST_ASSERT_EQUAL(1, h.index);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(60, 5 * 24, v).kind);  // empty slot
  TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(240, 18 * 24 + 5, v).kind);

  // Detail: the command is readable and only the buttons act.
  v.quiet = true;  // no tap result on the status line: the risky warning may show
  pages::agents(g, v, "3:04 PM", 0);
  check(g);
  d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "rm x"));
  TEST_ASSERT_EQUAL(theme::DIM, g.at(20, 18).bg);  // the BACK bar
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "tidy up"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), " 12m  APPROVE? "));  // age beside the state label
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "RISKY COMMAND: tap twice to approve"));
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(1, 17).fg);  // the warning sits on the status row
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(5, 15).bg);
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(40, 16).bg);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(60, 4 * 24, v, 0).kind);
  TEST_ASSERT_EQUAL_STRING("ok", agentsHit(60, 15 * 24, v, 0).action);
  TEST_ASSERT_EQUAL_STRING("no", agentsHit(400, 16 * 24, v, 0).action);
  TEST_ASSERT_EQUAL_STRING("stop", agentsHit(60, 15 * 24, v, 1).action);
  TEST_ASSERT_EQUAL_STRING("go", agentsHit(60, 16 * 24, v, 3).action);
  // Three choices sit in one row of three; the gaps and everything off the two button rows are inert.
  TEST_ASSERT_EQUAL_STRING("1", agentsHit(60, 15 * 24, v, 2).action);
  TEST_ASSERT_EQUAL_STRING("2", agentsHit(240, 16 * 24, v, 2).action);
  TEST_ASSERT_EQUAL_STRING("3", agentsHit(400, 15 * 24, v, 2).action);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(150, 15 * 24, v, 2).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(60, 14 * 24, v, 2).kind);
  pages::agents(g, v, "3:04 PM", 2);
  check(g);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "RISKY"));  // only a risky agent is warned about
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(5, 15).bg);
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(20, 15).bg);
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(40, 16).bg);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "Yes, a longer"));  // 13 letters fit a third button
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "longer answer"));
  // Two long answers stack full-width in one letter size; the header carries a state label.
  AgentsView v2;
  pa("ffff6666|Q|claude|api||5|No, exit;Yes, I accept||write the docs for the api|"
              "Claude Code is waiting for you to accept Bypass Permissions mode before it can start the task you gave it "
              "and it will keep waiting here until somebody answers the question on the screen right now please\n", v2);
  pages::agents(g, v2, "3:04 PM", 0);
  check(g);
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(5, 15).bg);  // side by side now
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(40, 15).bg);
  TEST_ASSERT_FALSE(g.at(35, 15).attr & ATTR_BIG);  // "Yes, I accept" is too long for 2x: both labels are bold
  TEST_ASSERT_FALSE(g.at(10, 15).attr & ATTR_BIG);
  TEST_ASSERT_EQUAL_STRING("1", agentsHit(60, 15 * 24, v2, 0).action);
  TEST_ASSERT_EQUAL_STRING("2", agentsHit(400, 16 * 24, v2, 0).action);
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(44, 0).bg);
  d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), " write the docs for the api "));
  TEST_ASSERT_NULL(strstr(d.c_str(), "..."));  // 11 rows hold it all
  TEST_ASSERT_NULL(strstr(d.c_str(), "Permis \n"));
  TEST_ASSERT_EQUAL(AgentsHit::BACK, agentsHit(240, 18 * 24 + 1, v, 0).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(240, 17 * 24 + 1, v, 0).kind);
  TEST_ASSERT_EQUAL(AgentsHit::BACK, agentsHit(20, 19 * 24 + 5, v, 0).kind);
  TEST_ASSERT_EQUAL(2, agentIndex(v, "cccc3333"));
  TEST_ASSERT_EQUAL(-1, agentIndex(v, "gone"));
}

// Tile labels: every state word fits the 8-character budget, the age survives when it fits,
// and the grid never draws the long "WAITING"/"WORKING" words (stateLabel keeps them for the
// detail header only).
void test_agent_tile_labels() {
  char label[16];
  // Every state and every age bucket: at most 8 characters and it starts with the state word.
  const char* const STATES = "BQWD";
  const char* const WORDS[] = {"APPROVE?", "WAIT", "WORK", "DONE"};
  const uint32_t AGES[] = {0, 5, 59, 60, 359, 3599, 3600, 43199, 86399, 86400, 999 * 86400u};
  for (int i = 0; i < 4; i++) {
    for (size_t a = 0; a < sizeof(AGES) / sizeof(AGES[0]); a++) {
      agentTileLabel(STATES[i], AGES[a], label, sizeof label);
      TEST_ASSERT_TRUE_MESSAGE(strlen(label) <= 8, "tile label fits the 12-column tile");
      TEST_ASSERT_TRUE_MESSAGE(strncmp(label, WORDS[i], strlen(WORDS[i])) == 0, "label starts with the state word");
    }
  }
  // The age rides along when it fits; "APPROVE? 0s" never does, so the age is dropped.
  agentTileLabel('W', 43200, label, sizeof label);
  TEST_ASSERT_EQUAL_STRING("WORK 12h", label);
  agentTileLabel('Q', 59 * 60, label, sizeof label);
  TEST_ASSERT_EQUAL_STRING("WAIT 59m", label);
  agentTileLabel('Q', 0, label, sizeof label);
  TEST_ASSERT_EQUAL_STRING("WAIT 0s", label);
  agentTileLabel('B', 5, label, sizeof label);
  TEST_ASSERT_EQUAL_STRING("APPROVE?", label);

  // Render: a full grid of the four states and the age buckets keeps the short words only.
  AgentsView v;
  const char* const RENDER_STATES = "QWDB";
  const uint32_t RENDER_AGES[] = {0, 59 * 60, 12 * 3600, 99 * 86400};
  std::string body;
  for (int i = 0; i < AGENT_TILES; i++) {
    char l[64];
    snprintf(l, sizeof l, "key%05d|%c|pi|n%d||%d||||\n", i, RENDER_STATES[i % 4], i,
             RENDER_AGES[i % 4]);
    body += l;
  }
  TEST_ASSERT_EQUAL(AGENT_TILES, pa(body.c_str(), v));
  Grid g;
  pages::agents(g, v, "3:04 PM");
  const std::string d = g.dump();
  TEST_ASSERT_NULL(strstr(d.c_str(), "WAITING"));
  TEST_ASSERT_NULL(strstr(d.c_str(), "WORKING"));
  // The text never touches the bar's end cells: the first and last cell of every bar stay blank.
  for (int i = 0; i < AGENT_TILES; i++) {
    const int col = (i % 4) * 12, row = (i / 4) * 4 + 3;
    TEST_ASSERT_EQUAL_UINT16(' ', g.at(col + 1, row).ch);
    TEST_ASSERT_EQUAL_UINT16(' ', g.at(col + 10, row).ch);
  }
}

// The strip's top row (16) is a lower-half block (▄) in the button colour on the plain background,
// so a 12 px gap separates the buttons from the last tile row; row 17 is a solid shaded row.
static uint8_t stripColour(const Grid& g, int col, int row) {
  return row == 16 && g.at(col, row).ch == 0x2584 ? g.at(col, row).fg : g.at(col, row).bg;
}

// Age text, the grid's bulk buttons, and which taps need a second one.
void test_agents_age_bulk_confirm() {
  char age[8];
  const struct { uint32_t s; const char* want; } ages[] = {{0, "0s"}, {59, "59s"}, {60, "1m"}, {3599, "59m"},
      {3600, "1h"}, {86399, "23h"}, {86400, "1d"}, {259200, "3d"}, {0xFFFFFFFFu, "49710d"}};
  for (const auto& a : ages) {
    agentAge(a.s, age, sizeof age);
    TEST_ASSERT_EQUAL_STRING(a.want, age);
  }
  auto check = [](const Grid& g) {
    std::istringstream in(g.dump());
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) { TEST_ASSERT_EQUAL(GRID_COLS, displayCols(line)); rows++; }
    TEST_ASSERT_EQUAL(GRID_ROWS, rows);
  };
  // Tiles fill rows 0-15 even with all 16 agents; the bulk strip is rows 16-17.
  AgentsView v;
  std::string body;
  for (int i = 0; i < AGENT_TILES; i++) {
    char l[64];
    snprintf(l, sizeof l, "key%05d|%c|pi|n%d||%d||||\n", i, i == 3 ? 'D' : i == 7 ? 'W' : 'Q', i, i * 30);
    body += l;
  }
  TEST_ASSERT_EQUAL(AGENT_TILES, pa(body.c_str(), v));
  Grid g;
  pages::agents(g, v, "3:04 PM");
  check(g);
  std::string d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "+ NEW"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "STOP ALL"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "CLR DONE"));
  for (int row = 16; row < 18; row++) {
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 0, row));
    TEST_ASSERT_EQUAL(theme::VALUE, stripColour(g, 1, row));  // + NEW: the CONTINUE button's colour
    TEST_ASSERT_EQUAL(theme::VALUE, stripColour(g, 10, row));
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 11, row));  // the gaps between the buttons
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 12, row));
    TEST_ASSERT_EQUAL(theme::LABEL, stripColour(g, 13, row));  // the filter: a neutral colour of its own
    TEST_ASSERT_EQUAL(theme::LABEL, stripColour(g, 22, row));
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 23, row));
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 24, row));
    TEST_ASSERT_EQUAL(theme::STATE_WAIT, stripColour(g, 25, row));
    TEST_ASSERT_EQUAL(theme::STATE_WAIT, stripColour(g, 34, row));
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 35, row));
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 36, row));
    TEST_ASSERT_EQUAL(theme::DIM, stripColour(g, 37, row));
    TEST_ASSERT_EQUAL(theme::DIM, stripColour(g, 46, row));
    TEST_ASSERT_EQUAL(theme::BG, stripColour(g, 47, row));
  }
  for (int col : {3, 15, 26, 38}) {  // first letter of each label: dark, bold
    TEST_ASSERT_EQUAL(theme::inkOn(g.at(col, 17).bg), g.at(col, 17).fg);  // BG, or FILL_INK on a state colour
    TEST_ASSERT_TRUE(g.at(col, 17).attr & ATTR_BOLD);
  }
  AgentsHit h = agentsHit(300, 16 * 24 + 5, v);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, h.kind);
  TEST_ASSERT_EQUAL(-1, h.index);
  TEST_ASSERT_EQUAL_STRING("stopall", h.action);
  h = agentsHit(400, 17 * 24 + 20, v);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, h.kind);
  TEST_ASSERT_EQUAL(-1, h.index);
  TEST_ASSERT_EQUAL_STRING("clear", h.action);
  h = agentsHit(60, 16 * 24 + 5, v);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, h.kind);
  TEST_ASSERT_EQUAL(-1, h.index);
  TEST_ASSERT_EQUAL_STRING("new", h.action);
  // Every column of the strip, both rows: four hit boxes (1-10, 13-22, 25-34, 37-46) with inert gaps.
  for (int col = 0; col < GRID_COLS; col++)
    for (int y : {16 * 24, 17 * 24 + 23}) {
      const char* want = col >= 1 && col <= 10 ? "new" : col >= 13 && col <= 22 ? "filter"
                         : col >= 25 && col <= 34 ? "stopall" : col >= 37 && col <= 46 ? "clear" : nullptr;
      h = agentsHit(col * 10 + 9, y, v);
      TEST_ASSERT_EQUAL_MESSAGE(want ? (strcmp(want, "filter") ? AgentsHit::ACT : AgentsHit::FILTER) : AgentsHit::NONE,
                                h.kind, "strip column");
      if (want && strcmp(want, "filter")) TEST_ASSERT_EQUAL_STRING(want, h.action);
    }
  TEST_ASSERT_EQUAL(AgentsHit::OPEN, agentsHit(60, 15 * 24 + 20, v).kind);  // last tile row still opens
  TEST_ASSERT_EQUAL(12, agentsHit(60, 15 * 24 + 20, v).index);
  TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(200, 18 * 24, v).kind);
  // Nothing working or done: only + NEW, and the rest of the strip is inert.
  AgentsView q;
  pa("aaaa1111|B|claude|sac||5||||ls\n"
              "bbbb2222|B|claude|danger|X|5|Yes;yes, and always;No|||rm -rf x\n", q);
  pages::agents(g, q, "3:04 PM");
  check(g);
  d = g.dump();
  TEST_ASSERT_NULL(strstr(d.c_str(), "STOP ALL"));
  TEST_ASSERT_NULL(strstr(d.c_str(), "CLR DONE"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "+ NEW"));
  TEST_ASSERT_EQUAL(theme::VALUE, stripColour(g, 5, 16));
  TEST_ASSERT_EQUAL(theme::BG, g.at(30, 16).bg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(35, 16).bg);
  TEST_ASSERT_EQUAL_STRING("new", agentsHit(60, 16 * 24 + 5, q).action);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(300, 16 * 24 + 5, q).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(400, 17 * 24 + 5, q).kind);
  // Only one kind: + NEW and its button, the other third stays inert.
  AgentsView w;
  pa("cccc3333|W|pi|busy||5||||\n", w);
  pages::agents(g, w, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "+ NEW"));
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "STOP ALL"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "CLR DONE"));
  TEST_ASSERT_EQUAL_STRING("new", agentsHit(60, 17 * 24, w).action);
  TEST_ASSERT_EQUAL_STRING("stopall", agentsHit(300, 17 * 24, w).action);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(400, 17 * 24, w).kind);
  pa("cccc3333|D|pi|idle||5||||\n", w);
  pages::agents(g, w, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "+ NEW"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "STOP ALL"));
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "CLR DONE"));
  TEST_ASSERT_EQUAL_STRING("new", agentsHit(60, 17 * 24, w).action);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(300, 17 * 24, w).kind);
  TEST_ASSERT_EQUAL_STRING("clear", agentsHit(400, 17 * 24, w).action);
  // No agents at all: the message stays and + NEW is still there.
  const AgentsView none{};
  pages::agents(g, none, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "no agents running"));
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "+ NEW"));
  TEST_ASSERT_EQUAL(theme::VALUE, stripColour(g, 1, 16));
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(10, 17).bg);
  h = agentsHit(60, 16 * 24 + 5, none);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, h.kind);
  TEST_ASSERT_EQUAL(-1, h.index);
  TEST_ASSERT_EQUAL_STRING("new", h.action);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(300, 16 * 24 + 5, none).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(60, 17 * 24 + 5, v, 0).kind);  // not on the detail page
  pages::agents(g, v, "3:04 PM", 0);
  check(g);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "+ NEW"));

  // Two taps: a safe approval sends at once, a risky one arms first.
  using T = AgentsTap;
  AgentsArm arm;
  const AgentsHit ok0 = agentsHit(60, 15 * 24, q, 0);
  TEST_ASSERT_EQUAL_STRING("ok", ok0.action);
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(q, ok0, 1000, arm));
  TEST_ASSERT_FALSE(agentsArmed(arm, 1000));
  q.quiet = true;
  pages::agents(g, q, "3:04 PM", 1);
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "RISKY COMMAND"));
  const AgentsHit yes = agentsHit(60, 15 * 24, q, 1), always = agentsHit(240, 15 * 24, q, 1),
                  no = agentsHit(400, 16 * 24, q, 1), miss = agentsHit(60, 4 * 24, q, 1);
  TEST_ASSERT_EQUAL_STRING("1", yes.action);
  TEST_ASSERT_EQUAL_STRING("2", always.action);
  TEST_ASSERT_EQUAL_STRING("3", no.action);
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 1000, arm));  // arms
  TEST_ASSERT_TRUE(agentsArmed(arm, 1000 + AGENTS_CONFIRM_MS));
  TEST_ASSERT_FALSE(agentsArmed(arm, 1001 + AGENTS_CONFIRM_MS));
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(q, yes, 3999, arm));  // same button in time: send
  TEST_ASSERT_FALSE(agentsArmed(arm, 3999));                          // and a third tap starts over
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 4000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 4001 + AGENTS_CONFIRM_MS, arm));  // too late: arms again
  TEST_ASSERT_TRUE(agentsArmed(arm, 4002 + AGENTS_CONFIRM_MS));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, always, 8000, arm));  // another approving button: its own arming
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 8100, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, miss, 8200, arm));    // a tap elsewhere disarms
  TEST_ASSERT_FALSE(agentsArmed(arm, 8200));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 8300, arm));
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(q, no, 8400, arm));      // declining never waits, and disarms
  TEST_ASSERT_FALSE(agentsArmed(arm, 8400));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 0xFFFFFFF0u, arm));              // armed just before millis() wraps
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(q, yes, 0xFFFFFFF0u + 500u, arm));  // confirmed after the wrap
  // Too soon is touch bounce: it neither confirms nor disarms.
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 10000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 10399, arm));
  TEST_ASSERT_TRUE(agentsArmed(arm, 10399));
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(q, yes, 10400, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 20000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 20100, arm));  // the bounce does not restart the 3 s either
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 20001 + AGENTS_CONFIRM_MS, arm));
  // A poll that swaps the prompt between the taps: the second tap is a first tap on the new one.
  AgentsView q2 = q;
  snprintf(q2.a[1].text, sizeof q2.a[1].text, "rm -rf /");
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 30000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q2, yes, 31000, arm));  // new command: not sent, armed on it
  TEST_ASSERT_EQUAL_STRING("rm -rf /", arm.text);
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(q2, yes, 32000, arm));
  q2 = q;
  snprintf(q2.a[1].choices[0], sizeof q2.a[1].choices[0], "Yes, delete all");
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q, yes, 40000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(q2, yes, 41000, arm));  // same index, other label: not sent
  TEST_ASSERT_EQUAL_STRING("Yes, delete all", arm.label);
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(q2, yes, 42000, arm));
  // On a risky agent everything but a whole-word "No" needs two taps; on a safe one nothing does.
  AgentsView r;
  pa("aaaa1111|B|claude|danger|X|5|Approve;No, Exit;Now run it;Always Allow|||sudo x\n"
              "bbbb2222|B|claude|safe||5|Approve;no thanks;Proceed;NO|||ls\n", r);
  static const char* const pick[] = {"1", "2", "3", "4"};
  const T risky_first[] = {T::HOLD, T::SEND, T::HOLD, T::HOLD};
  for (int i = 0; i < 4; i++) {
    arm = {};
    TEST_ASSERT_EQUAL_MESSAGE(risky_first[i], agentsConfirm(r, {AgentsHit::ACT, 0, pick[i]}, 1000, arm), pick[i]);
    if (risky_first[i] == T::HOLD)
      TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(r, {AgentsHit::ACT, 0, pick[i]}, 2000, arm));
    TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(r, {AgentsHit::ACT, 1, pick[i]}, 3000, arm));
  }
  snprintf(r.a[0].choices[1], sizeof r.a[0].choices[0], "no thanks");
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(r, {AgentsHit::ACT, 0, "2"}, 1000, arm));
  snprintf(r.a[0].choices[1], sizeof r.a[0].choices[0], "Notify me");
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(r, {AgentsHit::ACT, 0, "2"}, 1000, arm));
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(r, {AgentsHit::ACT, 0, "no"}, 1000, arm));  // action "no" never arms
  // STOP ALL and CLEAR DONE always take two taps, each on its own, and are not risky approvals.
  arm = {};
  const AgentsHit stop = agentsHit(300, 16 * 24, v), clear = agentsHit(400, 16 * 24, v);
  const AgentsHit fresh = agentsHit(60, 16 * 24, v);
  TEST_ASSERT_EQUAL_STRING("stopall", stop.action);
  TEST_ASSERT_EQUAL_STRING("clear", clear.action);
  // + NEW sends on the first tap, every time, and disarms an armed STOP ALL.
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, fresh, 10, arm));
  TEST_ASSERT_NULL(arm.action);
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, fresh, 20, arm));
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(AgentsView{}, fresh, 30, arm));  // with no agents too
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, stop, 10000, arm));
  TEST_ASSERT_TRUE(agentsArmed(arm, 10500));
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, fresh, 10500, arm));
  TEST_ASSERT_FALSE(agentsArmed(arm, 10500));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, stop, 11000, arm));  // armed again from scratch, not sent
  arm = {};
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, stop, 100, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, clear, 200, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, clear, 599, arm));
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, clear, 600, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, stop, 1000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, agentsHit(60, 30, v), 1500, arm));  // opening a tile disarms
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, stop, 2000, arm));
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, stop, 2500, arm));

  // Ages: at most ten digits, nothing after them, and no wrapping past 2^32.
  AgentsView av;
  TEST_ASSERT_EQUAL(2, pa("aaaa1111|W|pi|a||4294967295||||\n"
                                   "bbbb2222|W|pi|b||9999999999||||\n"
                                   "cccc3333|W|pi|c||12345678901||||\n"
                                   "dddd4444|W|pi|d||12345678901abc||||\n"
                                   "eeee5555|W|pi|e||12abc||||\n"
                                   "ffff6666|W|pi|f||-5||||\n", av));
  TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, av.a[0].age_s);
  TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, av.a[1].age_s);  // saturates
}

// The sprite cells of tile i on the grid page: 6 columns x 2 rows of block bitmaps.
static std::string spriteOf(const Grid& g, int i) {
  std::string s;
  for (int r = 0; r < 2; r++)
    for (int c = 0; c < 6; c++) s += (char)g.at((i % 4) * 12 + 3 + c, (i / 4) * 4 + r).ch;
  return s;
}

void test_agents_alert() {
  TEST_ASSERT_FALSE(agentsAlert(-1, 0));  // the first poll only sets the baseline
  TEST_ASSERT_FALSE(agentsAlert(-1, 3));
  TEST_ASSERT_TRUE(agentsAlert(0, 1));
  TEST_ASSERT_TRUE(agentsAlert(1, 3));
  TEST_ASSERT_FALSE(agentsAlert(2, 2));
  TEST_ASSERT_FALSE(agentsAlert(2, 1));
  TEST_ASSERT_FALSE(agentsAlert(1, 0));
  AgentsView v;
  pa("a1|B|claude|a||1||||\nb2|Q|pi|b||1||||\nc3|W|pi|c||1||||\nd4|D|pi|d||1||||\n", v);
  TEST_ASSERT_EQUAL(2, agentsNeed(v));
  TEST_ASSERT_EQUAL(0, agentsNeed(AgentsView{}));

  // Jump to the grid only from a metrics page left alone for 10 s; otherwise the alert just pulses.
  using P = pages::Page;
  TEST_ASSERT_TRUE(agentsJump(P::OVERVIEW, AGENTS_ALERT_QUIET_MS));
  TEST_ASSERT_TRUE(agentsJump(P::GRAPHS, 3600000));
  TEST_ASSERT_FALSE(agentsJump(P::OVERVIEW, AGENTS_ALERT_QUIET_MS - 1));
  TEST_ASSERT_FALSE(agentsJump(P::GRAPHS, 0));
  TEST_ASSERT_FALSE(agentsJump(P::SETTINGS, 3600000));  // never from settings
  TEST_ASSERT_FALSE(agentsJump(P::AGENTS, 3600000));    // already there
  TEST_ASSERT_TRUE(agentsJump(P::KEYS, AGENTS_ALERT_QUIET_MS));  // the keypad gives way to an alert like a metrics page
  TEST_ASSERT_FALSE(agentsJump(P::KEYS, AGENTS_ALERT_QUIET_MS - 1));
  TEST_ASSERT_TRUE(agentsJump(P::MODELS, AGENTS_ALERT_QUIET_MS));  // and so does the models page
  TEST_ASSERT_FALSE(agentsJump(P::MODELS, AGENTS_ALERT_QUIET_MS - 1));

  // A queued tap is sent for 5 s, then dropped; the age survives millis() wrapping.
  TEST_ASSERT_TRUE(agentsTapFresh(1000, 1000));
  TEST_ASSERT_TRUE(agentsTapFresh(1000, 1000 + AGENTS_TAP_MAX_MS));
  TEST_ASSERT_FALSE(agentsTapFresh(1000, 1001 + AGENTS_TAP_MAX_MS));
  TEST_ASSERT_FALSE(agentsTapFresh(1000, 1000 + 8 * 3600000));
  TEST_ASSERT_TRUE(agentsTapFresh(0xFFFFFFF0u, 0xFFFFFFF0u + AGENTS_TAP_MAX_MS));
  TEST_ASSERT_FALSE(agentsTapFresh(0xFFFFFFF0u, 0xFFFFFFF1u + AGENTS_TAP_MAX_MS));
}

void test_agents_animation() {
  AgentsView v;
  pa("a1|W|claude|a||1||||\nb2|B|claude|b||1||||\nc3|Q|claude|c||1||||\nd4|D|claude|d||1||||\n"
              "e5|W|codex|e||1||||\nf6|W|hermes|f||1||||\n", v);
  Grid f0, f1, f2;
  pages::agents(f0, v, "", -1, 0);
  pages::agents(f1, v, "", -1, 1);
  pages::agents(f2, v, "", -1, 2);
  for (int i = 0; i < v.n; i++) {
    if (v.a[i].state == 'W') TEST_ASSERT_TRUE_MESSAGE(spriteOf(f0, i) != spriteOf(f1, i), v.a[i].name);
    else TEST_ASSERT_TRUE_MESSAGE(spriteOf(f0, i) == spriteOf(f1, i), v.a[i].name);
    TEST_ASSERT_TRUE(spriteOf(f0, i) == spriteOf(f2, i));  // two frames, alternating
  }
  TEST_ASSERT_EQUAL(0x70, f1.at(4, 0).ch);  // the critter's head dropped from block row 1 to 2
  TEST_ASSERT_EQUAL(f0.at(4, 1).ch & 0xC0, f1.at(4, 1).ch & 0xC0);  // feet stay where they were
  // Only the sprites move: every other cell is the same in both frames.
  for (int r = 0; r < GRID_ROWS; r++)
    for (int c = 0; c < GRID_COLS; c++)
      if (!(f0.at(c, r).attr & ATTR_SPRITE)) TEST_ASSERT_EQUAL(f0.at(c, r).ch, f1.at(c, r).ch);
}

void test_agents_sprites() {
  // One creature per type; claude* share the critter, hermes and unknown types the ghost.
  AgentsView v;
  pa("a|D|claude|a||1||||\nb|D|pi|b||1||||\nc|D|omp|c||1||||\nd|D|opencode|d||1||||\n"
              "e|D|codex|e||1||||\nf|D|cursor|f||1||||\ng|D|hermes|g||1||||\n"
              "h|D|claude-x|h||1||||\ni|D|gemini|i||1||||\nj|D|pix|j||1||||\n", v);
  TEST_ASSERT_EQUAL(10, v.n);
  Grid g;
  pages::agents(g, v, "");
  for (int i = 0; i < 7; i++)
    for (int j = i + 1; j < 7; j++) TEST_ASSERT_TRUE_MESSAGE(spriteOf(g, i) != spriteOf(g, j), v.a[j].type);
  TEST_ASSERT_TRUE(spriteOf(g, 7) == spriteOf(g, 0));
  TEST_ASSERT_TRUE(spriteOf(g, 8) == spriteOf(g, 6));
  TEST_ASSERT_TRUE(spriteOf(g, 9) == spriteOf(g, 6));  // an exact name, not a prefix
  // Known shapes (the top-left cell and the one two to its right), so a swapped mapping shows.
  const uint8_t first[7] = {0xC0, 0xA8, 0xE0, 0xE0, 0x00, 0xBC, 0xA0}, third[7] = {0xFC, 0xFE, 0xBC, 0xFC, 0x78, 0x50, 0xFF};
  for (int i = 0; i < 7; i++) {
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(first[i], (uint8_t)spriteOf(g, i)[0], v.a[i].type);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(third[i], (uint8_t)spriteOf(g, i)[2], v.a[i].type);
  }
  // The new ones leave their top block row empty: the gap under the tile above.
  for (int i = 2; i <= 5; i++)
    for (int c = 0; c < 6; c++) TEST_ASSERT_EQUAL_MESSAGE(0, spriteOf(g, i)[c] & 0x03, v.a[i].type);
}

static int rgbDistance(uint16_t a, uint16_t b) {  // RGB565 values, compared as 8-bit channels
  const int dr = ((a >> 11) - (b >> 11)) * 8, dg = (((a >> 5) & 63) - ((b >> 5) & 63)) * 4, db = ((a & 31) - (b & 31)) * 8;
  return (int)sqrt((double)(dr * dr + dg * dg + db * db));
}

void test_sprite_palette() {
  TEST_ASSERT_EQUAL(10, theme::SPRITE_COLOURS);
  const uint16_t state[] = {theme::STATE_RED, theme::STATE_ORANGE, theme::STATE_GREEN};
  for (int i = 0; i < theme::SPRITE_COLOURS; i++) {
    for (uint16_t s : state) TEST_ASSERT_GREATER_THAN_INT_MESSAGE(60, rgbDistance(theme::SPRITE_RGB[i], s), "state colour");
    for (int j = i + 1; j < theme::SPRITE_COLOURS; j++)
      TEST_ASSERT_GREATER_THAN_INT_MESSAGE(60, rgbDistance(theme::SPRITE_RGB[i], theme::SPRITE_RGB[j]), "each other");
  }
}

void test_night_brightness() {
  const auto night = [](uint8_t user, int hour, bool touched = false) {
    return pages::nightBrightness(user, hour, touched, 23, 7, 15);
  };
  TEST_ASSERT_EQUAL_UINT8(15, night(80, 23));  // inside the window, on both sides of midnight
  TEST_ASSERT_EQUAL_UINT8(15, night(80, 0));
  TEST_ASSERT_EQUAL_UINT8(15, night(80, 6));
  TEST_ASSERT_EQUAL_UINT8(80, night(80, 7));  // outside it
  TEST_ASSERT_EQUAL_UINT8(80, night(80, 12));
  TEST_ASSERT_EQUAL_UINT8(80, night(80, 22));
  TEST_ASSERT_EQUAL_UINT8(80, night(80, 2, true));  // recently touched
  TEST_ASSERT_EQUAL_UINT8(80, night(80, -1));       // clock not set
  TEST_ASSERT_EQUAL_UINT8(10, night(10, 2));        // the user's setting is already lower
  TEST_ASSERT_EQUAL_UINT8(15, night(15, 2));
  TEST_ASSERT_EQUAL_UINT8(15, pages::nightBrightness(80, 2, false, 1, 5, 15));  // a window within one day
  TEST_ASSERT_EQUAL_UINT8(80, pages::nightBrightness(80, 5, false, 1, 5, 15));
  TEST_ASSERT_EQUAL_UINT8(80, pages::nightBrightness(80, 0, false, 1, 5, 15));
  for (int h = 0; h < 24; h++) TEST_ASSERT_EQUAL_UINT8(80, pages::nightBrightness(80, h, false, 23, 23, 15));  // disabled
  TEST_ASSERT_GREATER_THAN_INT(0, pages::brightnessDuty(15));  // the cap is dim, not off
}

void test_agents_pages_filter_queue() {
  auto check = [](const Grid& g) {
    std::istringstream in(g.dump());
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) { TEST_ASSERT_EQUAL(GRID_COLS, displayCols(line)); rows++; }
    TEST_ASSERT_EQUAL(GRID_ROWS, rows);
  };
  // Meta line: total/need/health come from the bridge, not the agent lines.
  AgentsView v;
  TEST_ASSERT_EQUAL(1, pa("#3|total=40|need=3|health=orca down\naaaa1111|B|pi|a||5||||\n", v));
  TEST_ASSERT_EQUAL(40, v.total);
  TEST_ASSERT_EQUAL(3, v.need);
  TEST_ASSERT_EQUAL_STRING("orca down", v.health);
  Grid g0;
  // The line format version: only a body opening with "#3|total=N|need=N|health=" gives agents.
  const char* L = "aaaa1111|B|pi|a||5||||\n";
  const std::string bodies[] = {std::string(L),                                   // no meta line
                                "#|total=1|need=1|health=\n" + std::string(L),      // bare meta line
                                "#2|total=1|need=1|health=\n" + std::string(L),     // the old version
                                std::string(L) + "#3|total=1|need=1|health=\n",     // agents before the meta line
                                "#3|total=x|need=1|health=\n" + std::string(L),     // malformed meta line
                                ""};
  for (const auto& body : bodies) {
    AgentsView r;
    TEST_ASSERT_EQUAL_MESSAGE(0, parseAgents(body.c_str(), r), body.c_str());
    TEST_ASSERT_EQUAL_STRING("bridge needs update", r.health);
    TEST_ASSERT_EQUAL(0, r.total);
    r.status[0] = '\0';  // the poller clears "connecting" after a parse
    pages::agents(g0, r, "3:04 PM");
    TEST_ASSERT_NOT_NULL(strstr(g0.dump().c_str(), "bridge needs update"));
  }
  AgentsView ok;
  TEST_ASSERT_EQUAL(1, parseAgents("#3|total=1|need=1|health=\naaaa1111|B|pi|a||5||||\n", ok));
  TEST_ASSERT_EQUAL_STRING("", ok.health);
  // An old 9-field line whose text holds a bar is no longer misread.
  TEST_ASSERT_EQUAL(0, parseAgents("k1|B|claude|a||5||fix build|rm -rf build | tee log\n", ok));
  // Flag letters: P = remote, X = risky.
  AgentsView flag;
  pa("k1|W|pi|a|PZ|5||||\n", flag);
  TEST_ASSERT_TRUE(flag.a[0].remote);
  TEST_ASSERT_FALSE(flag.a[0].risky);
  pa("k1|W|pi|a|X|5||||\n", flag);
  TEST_ASSERT_FALSE(flag.a[0].remote);
  TEST_ASSERT_TRUE(flag.a[0].risky);
  Grid g;
  // Footer "need you" uses the meta count, not the agents on this page.
  AgentsView need7;
  pa("#3|total=9|need=7|health=\nw1|W|pi|a||5||||\n", need7);
  pages::agents(g, need7, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "7 need you"));
  // Page control: the pager only shows past 16 agents; thirds of it act.
  AgentsView p;
  pa("#3|total=40|need=0|health=\naaaa1111|W|pi|a||5||||\n", p);
  pages::agents(g, p, "3:04 PM");
  check(g);
  {
    std::string d = g.dump();
    TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "1/3"));
    TEST_ASSERT_EQUAL('<', g.at(30, 18).ch);  // centres of the three 7-column thirds (27-33, 34-40, 41-47)
    TEST_ASSERT_EQUAL('>', g.at(44, 18).ch);
    TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "AGENTS 40"));
    TEST_ASSERT_NULL(strstr(d.c_str(), "tap: next"));  // dropped while the pager is there
  }
  AgentsHit h = agentsHit(30 * 10 + 5, 18 * 24 + 5, p);
  TEST_ASSERT_EQUAL(AgentsHit::PAGE, h.kind);
  TEST_ASSERT_EQUAL(-1, h.index);
  h = agentsHit(44 * 10 + 5, 19 * 24 + 5, p);
  TEST_ASSERT_EQUAL(AgentsHit::PAGE, h.kind);
  TEST_ASSERT_EQUAL(1, h.index);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(37 * 10 + 5, 18 * 24 + 5, p).kind);  // middle third
  TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(26 * 10 + 5, 18 * 24 + 5, p).kind);
  TEST_ASSERT_EQUAL(AgentsHit::PAGE, agentsHit(27 * 10, 18 * 24, p).kind);   // first and last column of the control
  TEST_ASSERT_EQUAL(AgentsHit::PAGE, agentsHit(47 * 10 + 9, 19 * 24 + 23, p).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(40 * 10 + 5, 18 * 24 + 5, p).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(5 * 10, 19 * 24 + 5, p).kind);
  // The real clock is 20 columns and would run under the pager: with 2+ pages it is not drawn.
  {
    const char* clk = "11-28-26 12:47:33 PM";
    pages::agents(g, p, clk);
    check(g);
    TEST_ASSERT_NULL(strstr(g.dump().c_str(), "12:47"));
    TEST_ASSERT_EQUAL('<', g.at(30, 18).ch);
    TEST_ASSERT_EQUAL('>', g.at(44, 18).ch);
    AgentsView one;
    pa("#3|total=3|need=0|health=\naaaa1111|W|pi|a||5||||\n", one);
    pages::agents(g, one, clk);
    check(g);
    TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), clk));  // one page: the clock as today
    TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "tap: next"));
    TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(30 * 10, 18 * 24, one).kind);
    // Worst-case left side: a 4-digit total and 3-digit need stay clear of col 27.
    AgentsView wide;
    pa("#3|total=9999|need=999|health=\naaaa1111|W|pi|a||5||||\n", wide);
    pages::agents(g, wide, clk);
    TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "999 need you"));
    TEST_ASSERT_TRUE(g.at(26, 18).ch == ' ' || g.at(26, 18).ch == 0);
  }
  AgentsView p16;
  pa("#3|total=16|need=0|health=\naaaa1111|W|pi|a||5||||\n", p16);
  pages::agents(g, p16, "3:04 PM");
  check(g);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "1/1"));
  TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(30 * 10 + 5, 18 * 24 + 5, p16).kind);
  // agentsPageOffset clamps, never wraps.
  TEST_ASSERT_EQUAL(16, agentsPageOffset(0, 40, 1));
  TEST_ASSERT_EQUAL(32, agentsPageOffset(32, 40, 1));
  TEST_ASSERT_EQUAL(0, agentsPageOffset(0, 40, -1));
  TEST_ASSERT_EQUAL(0, agentsPageOffset(16, 40, -1));
  TEST_ASSERT_EQUAL(32, agentsPageOffset(48, 40, 0));
  TEST_ASSERT_EQUAL(0, agentsPageOffset(5, 0, 0));
  // Filter cycling, names, and the footer label.
  TEST_ASSERT_EQUAL(AGENTS_NEED, agentsFilterNext(0));
  TEST_ASSERT_EQUAL(AGENTS_WORK, agentsFilterNext(1));
  TEST_ASSERT_EQUAL(AGENTS_DONE, agentsFilterNext(2));
  TEST_ASSERT_EQUAL(AGENTS_ALL, agentsFilterNext(3));
  TEST_ASSERT_EQUAL_STRING("need", agentsFilterName(1));
  AgentsView fl;
  fl.filter = AGENTS_NEED;
  fl.total = 3;
  char label[16];
  agentsFilterLabel(fl, label, sizeof label);
  TEST_ASSERT_EQUAL_STRING("NEED 3", label);
  // The filter is the second strip button (cols 13-22, rows 16-17): one tap, not a bulk action.
  TEST_ASSERT_EQUAL(AgentsHit::FILTER, agentsHit(13 * 10, 16 * 24, p).kind);
  TEST_ASSERT_EQUAL(AgentsHit::FILTER, agentsHit(22 * 10 + 9, 17 * 24 + 23, p).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NAV, agentsHit(5 * 10 + 5, 18 * 24 + 5, p).kind);  // the footer label is static
  pages::agents(g, fl, "3:04 PM");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "NEED 3"));
  // Empty message per filter.
  for (int f = 0; f <= 3; f++) {
    AgentsView e{};
    e.filter = f;
    pages::agents(g, e, "3:04 PM");
    check(g);
    const char* want = f == AGENTS_NEED ? "nothing needs you" : f == AGENTS_WORK ? "nothing working"
                        : f == AGENTS_DONE ? "nothing finished" : "no agents running";
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(g.dump().c_str(), want), want);
  }
  // agentsNext: the first B, else the first Q, skipping the just-answered.
  AgentsView nv;
  pa("k1|W|pi|a||5||||\nk2|Q|pi|b||5||||\nk3|B|pi|c||5||||\nk4|B|pi|d||5||||\n", nv);
  TEST_ASSERT_EQUAL(2, agentsNext(nv, "k0"));
  TEST_ASSERT_EQUAL(3, agentsNext(nv, "k3"));
  pa("k1|W|pi|a||5||||\nk2|Q|pi|b||5||||\n", nv);
  TEST_ASSERT_EQUAL(-1, agentsNext(nv, "k2"));
  TEST_ASSERT_EQUAL(1, agentsNext(nv, "k9"));
  // Health line: red while there is no tap result; a fresh result hides it.
  AgentsView hv;
  snprintf(hv.health, sizeof hv.health, "%s", "orca down");
  hv.status[0] = '\0';
  pages::agents(g, hv, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "orca down"));
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(10, 19).fg);
  snprintf(hv.status, sizeof hv.status, "%s", "sent");
  pages::agents(g, hv, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "sent"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "orca down"));
  AgentsView ex;
  snprintf(ex.health, sizeof ex.health, "%s", "x");
  snprintf(ex.status, sizeof ex.status, "%s", "sent");
  ex.status_ms = 1000;
  agentsExpireResult(ex, 1000 + AGENTS_RESULT_MS);
  TEST_ASSERT_EQUAL_STRING("sent", ex.status);  // still within the window
  agentsExpireResult(ex, 1000 + AGENTS_RESULT_MS + 1);
  TEST_ASSERT_EQUAL_STRING("", ex.status);
  ex.health[0] = '\0';
  snprintf(ex.status, sizeof ex.status, "%s", "sent");
  agentsExpireResult(ex, 99999);
  TEST_ASSERT_EQUAL_STRING("sent", ex.status);  // no health to give way to
  snprintf(ex.health, sizeof ex.health, "%s", "x");
  ex.status_ms = 0;
  agentsExpireResult(ex, 99999);
  TEST_ASSERT_EQUAL_STRING("sent", ex.status);  // a link state, not a tap result
  // L marks a remote agent's tile.
  AgentsView lp;
  pa("k1|W|pi|a|P|5||||\n", lp);
  pages::agents(g, lp, "3:04 PM");
  check(g);
  TEST_ASSERT_EQUAL('L', g.at(11, 0).ch);
  TEST_ASSERT_EQUAL(theme::DIM, g.at(11, 0).fg);
  AgentsView ln;
  pa("k1|W|pi|a||5||||\n", ln);
  pages::agents(g, ln, "3:04 PM");
  check(g);
  TEST_ASSERT_NOT_EQUAL('L', g.at(11, 0).ch);
}

void test_agents_answer_flow() {
  // 1: the guard after an answer. Back on the grid it judges the release; after an advance, the press.
  TEST_ASSERT_TRUE(agentsTapTooEarly(1000, 1499, 1000, false));
  TEST_ASSERT_FALSE(agentsTapTooEarly(1000, 1500, 1000, false));
  TEST_ASSERT_TRUE(agentsTapTooEarly(1450, 1600, 1000, true));  // pressed 450 ms after: ignored
  TEST_ASSERT_TRUE(agentsTapTooEarly(2499, 2700, 1000, true));
  TEST_ASSERT_FALSE(agentsTapTooEarly(2500, 2600, 1000, true));  // pressed 1500 ms after: allowed
  TEST_ASSERT_TRUE(agentsTapTooEarly(900, 3000, 1000, true));    // went down before the answer
  TEST_ASSERT_TRUE(agentsTapTooEarly(1700, 1900, 1000, true));   // a "did it register?" tap at 700-900 ms
  TEST_ASSERT_FALSE(agentsTapTooEarly(1000, 1600, 1000, false));  // back on the grid: 600 ms is enough
  TEST_ASSERT_TRUE(agentsTapTooEarly(5, 20, 0xFFFFFFF0u, true));  // across the millis() wrap
  // 24.8 days idle after an advancing answer must not swallow taps (a signed gap would).
  TEST_ASSERT_FALSE(agentsTapTooEarly(1000u + 0x80000000u, 1100u + 0x80000000u, 1000, true));
  TEST_ASSERT_FALSE(agentsTapTooEarly(1000u + 0x80000000u + 86400000u, 2000u + 0x80000000u + 86400000u, 1000, true));
  TEST_ASSERT_TRUE(agentsTapTooEarly(1000u - 4000u, 3000, 1000, true));   // held from 4 s before the answer
  // 4: the queue. Others needing the user on this page win; else the NEED filter if more exist elsewhere.
  AgentsView v;
  pa("#3|total=3|need=1|health=\nk1|B|pi|a||5||||\nk2|W|pi|b||5||||\n", v);
  AgentsQueue q = agentsQueue(v, "k1");
  TEST_ASSERT_EQUAL(-1, q.next);
  TEST_ASSERT_FALSE(q.need_filter);  // the one that needed the user was the one answered
  pa("#3|total=40|need=3|health=\nk1|B|pi|a||5||||\nk2|W|pi|b||5||||\n", v);
  q = agentsQueue(v, "k1");
  TEST_ASSERT_EQUAL(-1, q.next);
  TEST_ASSERT_TRUE(q.need_filter);  // two more elsewhere
  q = agentsQueue(v, "k2");         // answered a working one: k1 still needs the user, on this page
  TEST_ASSERT_EQUAL(0, q.next);
  pa("#3|total=2|need=2|health=\nk1|B|pi|a||5||||\nk2|Q|pi|b||5||||\n", v);
  q = agentsQueue(v, "k1");
  TEST_ASSERT_EQUAL(1, q.next);
  TEST_ASSERT_FALSE(q.need_filter);
  // 5: the pending slot never loses an answer.
  TEST_ASSERT_TRUE(AgentsSlot::STORE == agentsSlot(false, false, false));
  TEST_ASSERT_TRUE(AgentsSlot::STORE == agentsSlot(false, false, true));
  TEST_ASSERT_TRUE(AgentsSlot::REJECT == agentsSlot(true, false, false));  // answer over answer
  TEST_ASSERT_TRUE(AgentsSlot::DROP == agentsSlot(true, false, true));     // show never replaces an answer
  TEST_ASSERT_TRUE(AgentsSlot::STORE == agentsSlot(true, true, false));    // a pending show gives way
  TEST_ASSERT_TRUE(AgentsSlot::STORE == agentsSlot(true, true, true));
  // 8: what the status line says about a tap's reply.
  char out[40];
  agentsTapStatus(200, true, "", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("sent", out);
  agentsTapStatus(200, true, "stopped 3\n", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("stopped 3", out);
  agentsTapStatus(200, false, "stopped 3", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("tap failed", out);
  agentsTapStatus(409, true, "stale: revision moved", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("stale: revision moved", out);
  agentsTapStatus(409, true, "stale", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("too late: agent moved on", out);  // a bare "stale" keeps the friendly words
  agentsTapStatus(409, true, "", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("too late: agent moved on", out);
  agentsTapStatus(503, false, "orca: timed out", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("orca: timed out", out);
  agentsTapStatus(503, true, "", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("tap failed", out);
  agentsTapStatus(503, true, "bad\x01text", out, sizeof out);  // not printable: the fixed words
  TEST_ASSERT_EQUAL_STRING("tap failed", out);
  agentsTapStatus(409, true, "0123456789012345678901234567890123456789", out, sizeof out);  // 40: too long
  TEST_ASSERT_EQUAL_STRING("too late: agent moved on", out);
  agentsTapStatus(0, false, "", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("tap failed", out);
  agentsTapStatus(403, true, "replayed", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("sent twice", out);
  agentsTapStatus(403, true, "clock off", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("clock off", out);
  agentsTapStatus(0, false, "bad reply", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("bad reply", out);
  // 7: all 40 characters of health survive parsing; the status line shows as many as fit.
  AgentsView h;
  pa("#3|total=1|need=0|health=0123456789012345678901234567890123456789\nk1|W|pi|a||5||||\n", h);
  TEST_ASSERT_EQUAL_STRING("0123456789012345678901234567890123456789", h.health);
  h.status[0] = '\0';
  Grid g;
  pages::agents(g, h, "3:04 PM");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "012345678901234567890123456"));  // cols 10-36, right of the HOME button
  TEST_ASSERT_EQUAL('0' + 6, g.at(10 + 26, 19).ch);
  TEST_ASSERT_TRUE(g.at(37, 19).ch == ' ' || g.at(37, 19).ch == 0);
}

void test_agents_text_parse() {
  AgentText t;
  {
    std::string body = std::string("#3|pages=3|p=1|w=46|h=11\nhello\n\nworld\n");
    TEST_ASSERT_TRUE(parseText(body.c_str(), 1, t));
    TEST_ASSERT_EQUAL_UINT8(t.state, AgentText::READY);
    TEST_ASSERT_EQUAL(3, t.pages);
    TEST_ASSERT_EQUAL(1, t.page);
    TEST_ASSERT_EQUAL(3, t.n);
    TEST_ASSERT_EQUAL_STRING("hello", t.line[0]);
    TEST_ASSERT_EQUAL_STRING("", t.line[1]);
    TEST_ASSERT_EQUAL_STRING("world", t.line[2]);
  }
  {  // exactly 11 lines parses; 12 lines leaves t untouched
    AgentText a, b;
    std::string ok, full;
    for (int i = 0; i < 11; i++) ok += "l" + std::to_string(i) + "\n";
    ok.insert(0, "#3|pages=3|p=1|w=46|h=11\n");
    full = ok;
    full += "l11\n";
    TEST_ASSERT_TRUE(parseText(ok.c_str(), 1, a));
    TEST_ASSERT_EQUAL(11, a.n);
    TEST_ASSERT_FALSE(parseText(full.c_str(), 1, b));
    TEST_ASSERT_EQUAL_UINT8(b.state, AgentText::NONE);
    TEST_ASSERT_EQUAL(0, b.n);
  }
  {  // 46 chars fits, 47 does not
    AgentText a, b;
    std::string ok = "#3|pages=3|p=1|w=46|h=11\n";
    for (int i = 0; i < 46; i++) ok += 'x';
    TEST_ASSERT_TRUE(parseText(ok.c_str(), 1, a));
    std::string bad = ok;
    bad += 'x';
    TEST_ASSERT_FALSE(parseText(bad.c_str(), 1, b));
  }
  {  // meta problems
    AgentText a;
    TEST_ASSERT_FALSE(parseText("hello\nworld\n", 1, a));
    TEST_ASSERT_FALSE(parseText("#3|pages=3|p=0|w=46|h=11\nline\n", 1, a));
    TEST_ASSERT_FALSE(parseText("#3|pages=3|p=1|w=40|h=11\nline\n", 1, a));
    TEST_ASSERT_FALSE(parseText("#3|pages=3|p=1|w=46|h=10\nline\n", 1, a));
    TEST_ASSERT_FALSE(parseText("#3|pages=0|p=0|w=46|h=11\nline\n", 0, a));
    TEST_ASSERT_FALSE(parseText("#3|pages=33|p=0|w=46|h=11\nline\n", 0, a));
    TEST_ASSERT_TRUE(parseText("#3|pages=32|p=31|w=46|h=11\nline\n", 31, a));
    TEST_ASSERT_FALSE(parseText("#3|pages=3|p=3|w=46|h=11\nline\n", 3, a));
  }
  {  // zero-line body
    AgentText a;
    TEST_ASSERT_TRUE(parseText("#3|pages=1|p=0|w=46|h=11\n", 0, a));
    TEST_ASSERT_EQUAL(0, a.n);
  }
  {  // control char becomes '?'
    AgentText a;
    std::string body = std::string("#3|pages=3|p=1|w=46|h=11\nh\x01llo\n");
    TEST_ASSERT_TRUE(parseText(body.c_str(), 1, a));
    TEST_ASSERT_EQUAL_STRING("h?llo", a.line[0]);
  }
  {  // agentsTextError
    char out[28];
    agentsTextError("request changed\n", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("request changed", out);
    agentsTextError("", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("text unavailable", out);
    agentsTextError("bad\x01line\n", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("text unavailable", out);
  }
}

void test_agents_presets_parse() {
  AgentPresets p;
  TEST_ASSERT_EQUAL(2, parsePresets("1|Claude\n2|Codex x\n", p));
  TEST_ASSERT_EQUAL(1, p.p[0].idx);
  TEST_ASSERT_EQUAL_STRING("Claude", p.p[0].label);
  TEST_ASSERT_EQUAL(2, p.p[1].idx);
  TEST_ASSERT_EQUAL_STRING("Codex x", p.p[1].label);
  {  // label length boundary: 10 kept, 11 skipped
    AgentPresets a, b;
    std::string ten = "1|" + std::string(10, 'a') + "\n";
    std::string eleven = "1|" + std::string(11, 'a') + "\n";
    TEST_ASSERT_EQUAL(1, parsePresets(ten.c_str(), a));
    TEST_ASSERT_EQUAL(0, parsePresets(eleven.c_str(), b));
  }
  {  // malformed lines skipped, valid ones kept
    AgentPresets a;
    TEST_ASSERT_EQUAL(1, parsePresets("x\n9|bad\n0|bad\n3|\n|nolabel\n4noBar\n5|ok\n", a));
    TEST_ASSERT_EQUAL(1, a.n);
    TEST_ASSERT_EQUAL(5, a.p[0].idx);
    TEST_ASSERT_EQUAL_STRING("ok", a.p[0].label);
  }
  {  // ninth line ignored
    AgentPresets a;
    std::string body;
    for (char c = 'a'; c <= 'h'; c++) body += std::to_string(c - 'a' + 1) + "|" + std::string(1, c) + "\n";
    body += "1|i\n2|j\n";
    TEST_ASSERT_EQUAL(8, parsePresets(body.c_str(), a));
    TEST_ASSERT_EQUAL(8, a.n);
    TEST_ASSERT_EQUAL(8, a.p[7].idx);
  }
  {  // empty body
    AgentPresets a;
    TEST_ASSERT_EQUAL(0, parsePresets("", a));
    TEST_ASSERT_EQUAL(0, a.n);
  }
  {  // control char in label skipped
    AgentPresets a;
    TEST_ASSERT_EQUAL(0, parsePresets("1|h\x01\n", a));
  }
}

// Detail page: button rows, paged text, read-to-the-end approvals, risky warning, presets (local addition).
void test_ota_helpers() {
  TEST_ASSERT_FALSE(otaShouldRun("", true, false));
  TEST_ASSERT_FALSE(otaShouldRun(nullptr, true, false));
  TEST_ASSERT_FALSE(otaShouldRun("pw", false, false));
  TEST_ASSERT_TRUE(otaShouldRun("pw", true, false));
  TEST_ASSERT_FALSE(otaShouldRun("pw", true, true));  // trial boot: keep the previous image to roll back to
  char t[32];
  otaProgressText(42, 100, t, sizeof t);
  TEST_ASSERT_EQUAL_STRING("UPDATING  42%", t);
  otaProgressText(1, 3, t, sizeof t);
  TEST_ASSERT_EQUAL_STRING("UPDATING  33%", t);
  otaProgressText(5, 0, t, sizeof t);
  TEST_ASSERT_EQUAL_STRING("UPDATING  0%", t);
  otaProgressText(200, 100, t, sizeof t);
  TEST_ASSERT_EQUAL_STRING("UPDATING  100%", t);
  otaErrorText(3, t, sizeof t);
  TEST_ASSERT_EQUAL_STRING("update failed: receive", t);
  otaErrorText(9, t, sizeof t);
  TEST_ASSERT_EQUAL_STRING("update failed: error", t);
  // An error before the update started (wrong password) changes nothing; after it, the page shows and a
  // screen that was asleep goes back to sleep.
  TEST_ASSERT_FALSE(otaAfterError(false, false).show);
  TEST_ASSERT_FALSE(otaAfterError(false, true).show);
  TEST_ASSERT_FALSE(otaAfterError(false, true).sleep_again);
  TEST_ASSERT_TRUE(otaAfterError(true, false).show);
  TEST_ASSERT_FALSE(otaAfterError(true, false).sleep_again);
  TEST_ASSERT_TRUE(otaAfterError(true, true).show);
  TEST_ASSERT_TRUE(otaAfterError(true, true).sleep_again);
  // Trial boot after an OTA: only a pending image is checked; proof confirms it even late, else roll back at 10 min.
  TEST_ASSERT_TRUE(otaTrialStep(false, false, 0) == OtaTrial::NONE);
  TEST_ASSERT_TRUE(otaTrialStep(false, false, OTA_TRIAL_MS) == OtaTrial::NONE);
  TEST_ASSERT_TRUE(otaTrialStep(true, true, 0) == OtaTrial::CONFIRM);
  TEST_ASSERT_TRUE(otaTrialStep(true, true, OTA_TRIAL_MS + 1) == OtaTrial::CONFIRM);
  TEST_ASSERT_TRUE(otaTrialStep(true, false, 0) == OtaTrial::WAIT);
  TEST_ASSERT_TRUE(otaTrialStep(true, false, OTA_TRIAL_MS - 1) == OtaTrial::WAIT);
  TEST_ASSERT_TRUE(otaTrialStep(true, false, OTA_TRIAL_MS) == OtaTrial::ROLLBACK);
  TEST_ASSERT_TRUE(otaTrialStep(true, false, OTA_TRIAL_MS + 1) == OtaTrial::ROLLBACK);
  Grid g;
  otaDraw(g, "UPDATING  42%", false);
  TEST_ASSERT_EQUAL_UINT16('U', g.at(11, GRID_ROWS / 2 - 1).ch);
  otaDraw(g, "update failed: receive", true);  // widest: 44 columns, fits
  TEST_ASSERT_EQUAL_UINT16('u', g.at(2, GRID_ROWS / 2 - 1).ch);
  TEST_ASSERT_EQUAL_UINT16('e', g.at(2 + 2 * 21, GRID_ROWS / 2 - 1).ch);  // the last letter ends at col 45
}

// The `use` field: display only, drawn inside the rule under the detail header.
void test_agents_usage() {
  AgentsView v;
  TEST_ASSERT_EQUAL(1, pa("k1|W|pi|a||5||ctx 28% 134 turns 67k out|t|x|y\n", v));
  TEST_ASSERT_EQUAL_STRING("ctx 28% 134 turns 67k out", v.a[0].use);
  TEST_ASSERT_EQUAL_STRING("t", v.a[0].task);
  TEST_ASSERT_EQUAL_STRING("x|y", v.a[0].text);
  TEST_ASSERT_EQUAL(1, pa("k1|W|pi|a||5|||t|x\n", v));
  TEST_ASSERT_EQUAL_STRING("", v.a[0].use);
  // Longer than 30 or not printable ASCII: empty, the line is still taken. Exactly 30 is kept.
  TEST_ASSERT_EQUAL(1, pa("k1|W|pi|a||5||0123456789012345678901234567890|t|x\n", v));
  TEST_ASSERT_EQUAL_STRING("", v.a[0].use);
  TEST_ASSERT_EQUAL_STRING("x", v.a[0].text);
  TEST_ASSERT_EQUAL(1, pa("k1|W|pi|a||5||bad\x01\xc3\xa9|t|x\n", v));
  TEST_ASSERT_EQUAL_STRING("", v.a[0].use);
  TEST_ASSERT_EQUAL(1, pa("k1|W|pi|a||5||012345678901234567890123456789|t|x\n", v));
  TEST_ASSERT_EQUAL_STRING("012345678901234567890123456789", v.a[0].use);
  // The old 9-field line is malformed.
  TEST_ASSERT_EQUAL(0, pa("k1|W|pi|a||5||t|x\n", v));

  Grid g;
  pages::agents(g, v, "", 0);  // v is empty now: parse a real one
  pa("k1|W|pi|a||5||ctx 28%|t|x\n", v);
  pages::agents(g, v, "", 0);
  // " ctx 28% " is 9 cells ending at col 45; the rule runs on to col 46 and starts at col 1.
  TEST_ASSERT_EQUAL_UINT16(' ', g.at(37, 1).ch);
  TEST_ASSERT_EQUAL_UINT16('c', g.at(38, 1).ch);
  TEST_ASSERT_EQUAL_UINT16('%', g.at(45 - 1, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(' ', g.at(45, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(0x2500, g.at(46, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(0x2500, g.at(36, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(0x2500, g.at(1, 1).ch);
  // No usage: the plain rule from col 1 to 46.
  pa("k1|W|pi|a||5|||t|x\n", v);
  pages::agents(g, v, "", 0);
  for (int c = 1; c <= 46; c++) TEST_ASSERT_EQUAL_UINT16(0x2500, g.at(c, 1).ch);
  // Longest: 32 cells, cols 14-45.
  pa("k1|W|pi|a||5||012345678901234567890123456789|t|x\n", v);
  pages::agents(g, v, "", 0);
  TEST_ASSERT_EQUAL_UINT16(0x2500, g.at(13, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(' ', g.at(14, 1).ch);
  TEST_ASSERT_EQUAL_UINT16(0x2500, g.at(46, 1).ch);
  // Not part of any hit target: the rule row is no button.
  TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsHit(40 * 10 + 5, 1 * 24 + 5, v, 0).kind);
}

void test_agents_detail_layout() {
  auto check = [](const Grid& g) {
    std::istringstream in(g.dump());
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) { TEST_ASSERT_EQUAL(GRID_COLS, displayCols(line)); rows++; }
    TEST_ASSERT_EQUAL(GRID_ROWS, rows);
  };
  Grid g;
  const auto px = [](int col) { return col * 10 + 5; };
  const auto py = [](int row) { return row * 24 + 5; };
  const auto hitAt = [&](const AgentsView& v, int col, int row) { return agentsHit(px(col), py(row), v, 0); };
  // Buttons are in rows 15-16 for 1..4 answers: boxes, letter size per group, label cut.
  struct { const char* line; int n; int cols[4][2]; bool big; } cases[] = {
      {"k1|Q|pi|a||5|Continue||t|x\n", 1, {{1, 46}}, true},
      {"k1|Q|pi|a||5|Yes;No||t|x\n", 2, {{1, 22}, {25, 46}}, true},
      {"k1|Q|pi|a||5|Yes, I accept;No||t|x\n", 2, {{1, 22}, {25, 46}}, false},
      {"k1|Q|pi|a||5|One;Two;Three||t|x\n", 3, {{1, 14}, {17, 30}, {33, 46}}, true},
      {"k1|Q|pi|a||5|One;Two;Three-ish||t|x\n", 3, {{1, 14}, {17, 30}, {33, 46}}, false},
      {"k1|Q|pi|a||5|Aaaa;Bbbb;Cccc;Dddd||t|x\n", 4, {{1, 10}, {13, 22}, {25, 34}, {37, 46}}, true},
      {"k1|Q|pi|a||5|Aaaa;Bbbb;Cccc;Ddddd||t|x\n", 4, {{1, 10}, {13, 22}, {25, 34}, {37, 46}}, false},
  };
  for (const auto& c : cases) {
    AgentsView v;
    pa(c.line, v);
    if (c.n == 1) v.a[0].nchoice = 1, snprintf(v.a[0].choices[0], 22, "Continue");  // one answer on offer
    TEST_ASSERT_EQUAL(c.n, v.a[0].nchoice);
    pages::agents(g, v, "", 0);
    check(g);
    for (int i = 0; i < c.n; i++) {
      char act[2] = {(char)('1' + i), 0};
      for (int row = 15; row <= 16; row++) {
        TEST_ASSERT_EQUAL_STRING(act, hitAt(v, c.cols[i][0], row).action);
        TEST_ASSERT_EQUAL_STRING(act, hitAt(v, c.cols[i][1], row).action);
      }
      TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(v, c.cols[i][0] - 1, 15).kind);  // before the button: the gap or margin
      TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(v, c.cols[i][1] + 1, 16).kind);
      TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(v, c.cols[i][0] + 1, 14).kind);  // text above, status below
      TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(v, c.cols[i][0] + 1, 17).kind);
      bool any_big = false;
      for (int col = c.cols[i][0]; col <= c.cols[i][1]; col++) any_big |= (g.at(col, 15).attr & ATTR_BIG) != 0;
      TEST_ASSERT_EQUAL_MESSAGE(c.big, any_big, c.line);
    }
  }
  // A label too long for its button is cut with no ellipsis: three buttons keep 13 bold letters, four keep 9.
  AgentsView v3;
  pa("k1|Q|pi|a||5|Yes, a longer answer;No;Maybe||t|x\n", v3);
  pages::agents(g, v3, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "Yes, a longer"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "Yes, a longer a"));
  AgentsView v4;
  pa("k1|Q|pi|a||5|Abcdefghijkl;B;C;D||t|x\n", v4);
  pages::agents(g, v4, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "Abcdefghi"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "Abcdefghij"));

  // An agent whose text fits: the task in the label colour on rows 2-3, the wrapped text follows.
  AgentsView f;
  pa("k1|B|pi|a||5|||do the task|run this command now\n", f);
  pages::agents(g, f, "", 0);
  TEST_ASSERT_EQUAL(theme::LABEL, g.at(1, 2).fg);
  TEST_ASSERT_EQUAL('r', g.at(1, 3).ch);
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(1, 3).fg);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "page "));  // no pager without flag M

  // Flag M: paged text in rows 2-12 as given, the pager in rows 13-14 only with several pages.
  AgentsView m;
  pa("mmmm0001|B|claude|big|MX|5|Yes;No||the task|a short text\n", m);
  TEST_ASSERT_TRUE(m.a[0].more);
  pages::agents(g, m, "", 0);  // nothing fetched yet
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "loading..."));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "the task"));
  snprintf(m.text.key, sizeof m.text.key, "mmmm0001");
  m.text.state = AgentText::READY;
  m.text.pages = 3, m.text.page = 0, m.text.n = 2;
  snprintf(m.text.line[0], sizeof m.text.line[0], "first line of text");
  snprintf(m.text.line[1], sizeof m.text.line[1], "  indented, kept as given");
  pages::agents(g, m, "", 0);
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), " first line of text"));
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(1, 2).fg);
  TEST_ASSERT_EQUAL(' ', g.at(1, 3).ch);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "page 1/3"));
  TEST_ASSERT_TRUE(g.at(7, 13).attr & ATTR_BIG);  // "<" drawn two rows tall
  TEST_ASSERT_EQUAL(theme::DIM, g.at(7, 13).fg);  // at the first page it is dead
  TEST_ASSERT_EQUAL(theme::TITLE, g.at(39, 13).fg);
  TEST_ASSERT_EQUAL(AgentsHit::TEXT, hitAt(m, 0, 13).kind);
  TEST_ASSERT_EQUAL(-1, hitAt(m, 0, 13).index);
  TEST_ASSERT_EQUAL(-1, hitAt(m, 15, 14).index);  // left third: 16 columns wide
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(m, 16, 13).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(m, 31, 14).kind);
  TEST_ASSERT_EQUAL(1, hitAt(m, 32, 13).index);
  TEST_ASSERT_EQUAL(1, hitAt(m, 47, 14).index);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(m, 0, 12).kind);  // text above: nothing to tap
  m.text.pages = 1;  // one page: rows 13-14 are blank margin and inert
  pages::agents(g, m, "", 0);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "page 1/1"));
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(m, 0, 13).kind);
  m.text.pages = 3;
  // Lines fetched for another key are never drawn; a failed fetch shows its reason.
  snprintf(m.text.key, sizeof m.text.key, "other");
  pages::agents(g, m, "", 0);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "first line"));
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "loading..."));
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(m, 0, 13).kind);  // and no pager for it
  snprintf(m.text.key, sizeof m.text.key, "mmmm0001");
  m.text.state = AgentText::FAILED;
  snprintf(m.text.err, sizeof m.text.err, "unavailable now");
  pages::agents(g, m, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "unavailable now"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "first line"));
  m.text.state = AgentText::READY;

  // The pager never wraps.
  TEST_ASSERT_EQUAL(0, agentsTextPage(0, 5, -1));
  TEST_ASSERT_EQUAL(1, agentsTextPage(0, 5, 1));
  TEST_ASSERT_EQUAL(3, agentsTextPage(2, 5, 1));
  TEST_ASSERT_EQUAL(4, agentsTextPage(4, 5, 1));
  TEST_ASSERT_EQUAL(3, agentsTextPage(4, 5, -1));

  // Approving waits for every page; a new key starts over; No never waits.
  AgentsRead r;
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0001", 3));
  agentsMarkRead(r, "mmmm0001", 0);
  agentsMarkRead(r, "mmmm0001", 1);
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0001", 3));
  agentsMarkRead(r, "mmmm0001", -1);  // following the key marks nothing
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0001", 3));
  agentsMarkRead(r, "mmmm0001", 2);
  TEST_ASSERT_TRUE(agentsMayApprove(r, "mmmm0001", 3));
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0001", 4));  // more pages than seen
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0001", 0));  // length unknown
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0002", 3));  // other key
  agentsMarkRead(r, "mmmm0002", 0);                        // key change: starts over
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0001", 3));
  TEST_ASSERT_FALSE(agentsMayApprove(r, "mmmm0002", 3));
  AgentsRead big;
  for (int p = 0; p < AGENT_TEXT_PAGES; p++) agentsMarkRead(big, "k", p);
  TEST_ASSERT_TRUE(agentsMayApprove(big, "k", AGENT_TEXT_PAGES));

  pages::agents(g, m, "", 0);  // before the last page: Yes dimmed, No normal
  check(g);
  TEST_ASSERT_EQUAL(theme::DIM, g.at(5, 15).bg);
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(40, 15).bg);
  AgentsHit yes = hitAt(m, 5, 15), no = hitAt(m, 40, 16);
  TEST_ASSERT_EQUAL(AgentsHit::LOCKED, yes.kind);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, no.kind);
  TEST_ASSERT_EQUAL_STRING("2", no.action);
  AgentsArm arm;
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(m, yes, 1000, arm));
  TEST_ASSERT_FALSE(agentsArmed(arm, 1000));  // a locked tap does not arm
  TEST_ASSERT_EQUAL(AgentsTap::SEND, agentsConfirm(m, no, 1100, arm));
  AgentsView okm;  // an agent with no choices: OK is locked, NO is not
  pa("mmmm0003|B|claude|plain|M|5||||x\n", okm);
  pages::agents(g, okm, "", 0);
  TEST_ASSERT_EQUAL(AgentsHit::LOCKED, hitAt(okm, 5, 15).kind);
  TEST_ASSERT_EQUAL_STRING("no", hitAt(okm, 40, 15).action);
  m.read = r = AgentsRead{};
  for (int p = 0; p < 3; p++) agentsMarkRead(m.read, "mmmm0001", p);  // all pages shown
  pages::agents(g, m, "", 0);
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(5, 15).bg);
  yes = hitAt(m, 5, 15);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, yes.kind);  // risky: still two taps
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(m, yes, 2000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::CONFIRMED, agentsConfirm(m, yes, 3000, arm));

  // The risky warning takes the status row only while nothing else is on it.
  m.quiet = false;
  snprintf(m.status, sizeof m.status, "sent");
  pages::agents(g, m, "", 0);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "RISKY"));
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "sent"));
  m.quiet = true;
  pages::agents(g, m, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "RISKY COMMAND: tap twice to approve"));
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(1, 17).fg);
  AgentsView qv;
  TEST_ASSERT_FALSE(agentsQuiet(qv, 1000));  // "connecting"
  qv.status[0] = '\0';
  TEST_ASSERT_TRUE(agentsQuiet(qv, 1000));
  snprintf(qv.status, sizeof qv.status, "sent");
  qv.status_ms = 1000;
  TEST_ASSERT_FALSE(agentsQuiet(qv, 1000 + AGENTS_RESULT_MS));
  TEST_ASSERT_TRUE(agentsQuiet(qv, 1001 + AGENTS_RESULT_MS));

  // An answer always goes before a text fetch.
  TEST_ASSERT_TRUE(agentsNextReq(true, true) == AgentsReq::ANSWER);
  TEST_ASSERT_TRUE(agentsNextReq(true, false) == AgentsReq::ANSWER);
  TEST_ASSERT_TRUE(agentsNextReq(false, true) == AgentsReq::TEXT);
  TEST_ASSERT_TRUE(agentsNextReq(false, false) == AgentsReq::NONE);
}

// + NEW: without presets it still launches the default; with them it opens the preset page.
void test_agents_presets_page() {
  auto check = [](const Grid& g) {
    std::istringstream in(g.dump());
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) { TEST_ASSERT_EQUAL(GRID_COLS, displayCols(line)); rows++; }
    TEST_ASSERT_EQUAL(GRID_ROWS, rows);
  };
  Grid g;
  AgentsView v;
  pa("aaaa1111|W|pi|a||5||||x\n", v);
  AgentsHit h = agentsHit(60, 16 * 24 + 5, v);
  TEST_ASSERT_EQUAL(AgentsHit::ACT, h.kind);
  TEST_ASSERT_EQUAL_STRING("new", h.action);
  AgentsArm arm;
  TEST_ASSERT_EQUAL(AgentsTap::SEND, agentsConfirm(v, h, 1000, arm));  // plain new, sent at once
  parsePresets("1|Claude\n2|Codex\n3|Pi\n4|Omp\n5|Cursor\n6|Hermes\n7|Opencode\n8|Review\n", v.presets);
  for (int n : {1, 5, 8}) {
    v.presets.n = (uint8_t)n;
    h = agentsHit(60, 16 * 24 + 5, v);
    TEST_ASSERT_EQUAL(AgentsHit::PRESETS, h.kind);
    TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h, 1000, arm));
    TEST_ASSERT_EQUAL_STRING("stopall", agentsHit(300, 16 * 24 + 5, v).action);  // the rest of the strip is unchanged
    pages::agents(g, v, "", -1, 0, true);
    check(g);
    TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "START A NEW AGENT"));
    TEST_ASSERT_NULL(strstr(g.dump().c_str(), "+ NEW"));
    TEST_ASSERT_EQUAL(AgentsHit::BACK, agentsPresetHit(240, 18 * 24 + 1, v).kind);
    TEST_ASSERT_EQUAL(AgentsHit::BACK, agentsPresetHit(5, 19 * 24 + 20, v).kind);
    TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsPresetHit(240, 17 * 24 + 1, v).kind);
    for (int i = 0; i < 8; i++) {  // two columns, two rows each, every 3 rows; the gaps are inert
      const int col = i % 2 ? 25 : 1, row = 2 + i / 2 * 3;
      const AgentsHit p = agentsPresetHit(col * 10 + 5, row * 24 + 30, v);  // second row of the button
      TEST_ASSERT_EQUAL(i < n ? AgentsHit::PRESET : AgentsHit::NONE, p.kind);
      if (i < n) {
        TEST_ASSERT_EQUAL(i + 1, p.index);
        TEST_ASSERT_EQUAL(theme::VALUE, g.at(col + 2, row).bg);
        TEST_ASSERT_TRUE(g.at(col + 11, row).attr & ATTR_BIG);  // large letters
        TEST_ASSERT_EQUAL(AgentsHit::PRESET, agentsPresetHit((col + 21) * 10, row * 24, v).kind);  // last column
      }
      TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsPresetHit(col * 10 + 5, (row + 2) * 24 + 5, v).kind);  // gap rows
    }
    TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsPresetHit(235, 2 * 24 + 5, v).kind);  // gap column
  }
  TEST_ASSERT_EQUAL(8, agentsPresetHit(400, 11 * 24 + 5, v).index);
  for (int row = 14; row <= 17; row++)  // rows 14-17 (where + NEW sits on the grid) launch nothing
    for (int col = 0; col < GRID_COLS; col++)
      TEST_ASSERT_EQUAL(AgentsHit::NONE, agentsPresetHit(col * 10 + 5, row * 24 + 5, v).kind);
}

// Truncated tap replies, quiet shows, and the open-guard: bodyShort,
// agentsShowQuiet, the RISKY line only while the tile's status is quiet,
// and agentsTapTooEarly right after opening a preset.
void test_agents_truncation_show_guard() {
  TEST_ASSERT_FALSE(http::bodyShort(-1, 5));   // no Content-Length: a close is not a truncation
  TEST_ASSERT_FALSE(http::bodyShort(10, 10));  // read to the end
  TEST_ASSERT_TRUE(http::bodyShort(10, 9));    // one byte short
  TEST_ASSERT_FALSE(http::bodyShort(0, 0));    // empty body, empty read
  TEST_ASSERT_TRUE(http::bodyShort(100, 0));   // nothing read of a 100-byte body

  TEST_ASSERT_TRUE(agentsShowQuiet(true, true));
  TEST_ASSERT_FALSE(agentsShowQuiet(true, false));
  TEST_ASSERT_FALSE(agentsShowQuiet(false, true));

  AgentsView v;
  pa("rrrr0001|B|claude|danger|X|5||||sudo x\n", v);
  v.status[0] = '\0';
  v.quiet = agentsQuiet(v, 1000);
  TEST_ASSERT_TRUE(v.quiet);
  Grid g;
  pages::agents(g, v, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "RISKY COMMAND: tap twice to approve"));
  snprintf(v.status, sizeof v.status, "tap failed");
  v.status_ms = 1000;
  v.quiet = agentsQuiet(v, 2000);
  TEST_ASSERT_FALSE(v.quiet);
  pages::agents(g, v, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "tap failed"));
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "RISKY"));

  TEST_ASSERT_TRUE(agentsTapTooEarly(10100, 10100, 10000, false));  // 100 ms after opening
  TEST_ASSERT_TRUE(agentsTapTooEarly(10499, 10499, 10000, false));
  TEST_ASSERT_FALSE(agentsTapTooEarly(10500, 10500, 10000, false));
}

// Cut labels never send on the first tap; a failed text page is retried by tapping the text area.
void test_agents_reply_flag_and_two_taps() {
  using T = AgentsTap;
  Grid g;
  auto check = [](const Grid& g) {
    std::istringstream in(g.dump());
    std::string line;
    int rows = 0;
    while (std::getline(in, line)) { TEST_ASSERT_EQUAL(GRID_COLS, displayCols(line)); rows++; }
    TEST_ASSERT_EQUAL(GRID_ROWS, rows);
  };
  const auto hitAt = [](const AgentsView& v, int col, int row) { return agentsHit(col * 10 + 5, row * 24 + 5, v, 0); };
  AgentsView f;
  pa("ffff0001|Q|claude|a|CXMTP|5|Yes||t|x\n"
              "ffff0002|Q|claude|b|TPMCXZ|5|Yes||t|x\n"       // 6 letters, one unknown
              "ffff0003|Q|claude|c|ZZZZZZZ|5|Yes||t|x\n"      // 7 letters, none known
              "ffff0004|Q|claude|d|ZZZZZZZZZT|5|Yes||t|x\n", f);  // 10: only the first 7 are kept, the T is dropped
  TEST_ASSERT_EQUAL(4, f.n);
  for (int i = 0; i < 2; i++) {
    TEST_ASSERT_TRUE(f.a[i].reply && f.a[i].risky && f.a[i].more && f.a[i].remote);
  }
  TEST_ASSERT_FALSE(f.a[2].reply || f.a[2].risky || f.a[2].more || f.a[2].remote);
  TEST_ASSERT_FALSE(f.a[3].reply);
  TEST_ASSERT_EQUAL_STRING("t", f.a[3].task);  // the following fields are intact

  AgentsView v;
  pa("rrrr0001|Q|claude|a|T|5|Yes, go ahead;No, stop and wait for me;Yes, and always allow in the repo||t|x\n"
              "nnnn0002|Q|claude|b||5|Yes, go ahead;No, stop||t|x\n", v);
  const AgentsHit plain = hitAt(v, 5, 15), no = hitAt(v, 17, 15), cut = hitAt(v, 40, 16);
  AgentsArm arm;
  char st[48];
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, plain, 1000, arm));  // plain label: arms, not sent
  agentsArmStatus(arm, st, sizeof st);
  TEST_ASSERT_EQUAL_STRING("send \"Yes, go ahead\"? tap again", st);
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, plain, 1200, arm));  // bounce
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(v, plain, 1500, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 2000, arm));     // "No..." too
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, plain, 2500, arm));  // another button re-arms on that one
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 3000, arm));
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(v, no, 3500, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 4000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 4000 + AGENTS_CONFIRM_MS + 1, arm));  // too late: arms again
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, hitAt(v, 5, 4), 9000, arm));  // a tap elsewhere disarms
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 9100, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, hitAt(v, 5, 4), 9200, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 9600, arm));
  // A cut label: two taps in all, the status shows the full label cut to the row.
  TEST_ASSERT_NOT_NULL(agentsCutLabel(v.a[0], "3"));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, cut, 10000, arm));
  agentsArmStatus(arm, st, sizeof st);
  TEST_ASSERT_EQUAL_STRING("send \"Yes, and always allow in the repo\"?", st);  // too long for "tap again": the label wins
  TEST_ASSERT_TRUE(strlen(st) <= AGENTS_ARM_COLS);
  TEST_ASSERT_EQUAL(T::CONFIRMED, agentsConfirm(v, cut, 10500, arm));
  // The same buttons on a non-reply tile: as before.
  v.a[0].reply = false;
  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, plain, 20000, arm));
  TEST_ASSERT_EQUAL(T::HOLD, agentsConfirm(v, no, 20100, arm));  // cut label: the old rule, armed, no more

  TEST_ASSERT_EQUAL(T::SEND, agentsConfirm(v, no, 20600, arm));  // second tap: plain send, not confirmed
  // The hint: only while the status line is quiet.
  v.a[0].reply = true;
  v.quiet = true;
  pages::agents(g, v, "", 0);
  check(g);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "tap a reply twice to send it"));
  TEST_ASSERT_EQUAL(theme::DIM, g.at(1, 17).fg);
  v.quiet = false;
  snprintf(v.status, sizeof v.status, "sent");
  pages::agents(g, v, "", 0);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "tap a reply twice"));
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "sent"));
  v.prompt = true;
  snprintf(v.status, sizeof v.status, "send \"Yes\"? tap again");
  pages::agents(g, v, "", 0);
  check(g);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "tap a reply twice"));
  v.quiet = true;  // a non-reply tile never shows it
  v.prompt = false;
  pages::agents(g, v, "", 1);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "tap a reply twice"));
  pages::agents(g, v, "", -1);  // grid unchanged
  check(g);
}

// Labels of up to 40 characters survive parsing, a 41st is cut, and the arm line always fits what the screen shows.
void test_agents_long_labels() {
  const std::string l40(40, 'a'), l41(41, 'b');
  AgentsView v;
  pa(("lll00001|Q|claude|a|T|5|" + l40 + ";" + std::string(40, 'b') + ";" + std::string(40, 'c') + ";" +
      std::string(40, 'd') + "||t|x\n").c_str(), v);
  TEST_ASSERT_EQUAL(4, v.a[0].nchoice);
  TEST_ASSERT_EQUAL_STRING(l40.c_str(), v.a[0].choices[0]);
  TEST_ASSERT_EQUAL_STRING(std::string(40, 'd').c_str(), v.a[0].choices[3]);  // four of 40 fit the field whole
  pa(("lll00002|Q|claude|a|T|5|" + l41 + "||t|x\n").c_str(), v);
  TEST_ASSERT_EQUAL_STRING(l41.substr(0, 40).c_str(), v.a[0].choices[0]);   // the 41st character is dropped, not misplaced
  AgentsArm arm;
  char st[48];
  for (int len : {3, 25, 26, 35, 36, 37, 40}) {
    arm = {};
    snprintf(arm.label, sizeof arm.label, "%s", std::string(len, 'q').c_str());
    arm.reply = true;
    agentsArmStatus(arm, st, sizeof st);
    TEST_ASSERT_TRUE_MESSAGE(strlen(st) <= AGENTS_ARM_COLS, st);
    if (len <= 35) TEST_ASSERT_NOT_NULL(strstr(st, std::string(len, 'q').c_str()));        // whole
    else TEST_ASSERT_NOT_NULL_MESSAGE(strstr(st, ".."), st);                              // cut: marked
    arm.reply = false, arm.cut = true;
    snprintf(arm.key, sizeof arm.key, "k");
    agentsArmStatus(arm, st, sizeof st);
    TEST_ASSERT_TRUE_MESSAGE(strlen(st) <= AGENTS_ARM_COLS, st);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(st, std::string(len, 'q').c_str()), st);          // always whole
  }
  // 16 rows of the largest row the bridge sends fit the reply buffer.
  TEST_ASSERT_TRUE(16 * AGENTS_MAX_ROW + 64 <= AGENTS_BODY_BYTES);
}

void test_agents_cut_label_and_retry() {
  Grid g;
  const auto hitAt = [](const AgentsView& v, int col, int row) { return agentsHit(col * 10 + 5, row * 24 + 5, v, 0); };
  AgentsView v;
  pa("kkkk0001|Q|claude|a||5|Yes;Yes, and don't ask again for npm;Yes, and always allow in repo;"
              "No, and tell Claude what to do||t|run npm\n", v);
  TEST_ASSERT_EQUAL(4, v.a[0].nchoice);
  const AgentsHit h1 = hitAt(v, 5, 15), h2 = hitAt(v, 17, 15), h4 = hitAt(v, 40, 16);
  TEST_ASSERT_NULL(agentsCutLabel(v.a[0], "1"));  // "Yes" fits
  TEST_ASSERT_EQUAL_STRING("Yes, and don't ask again for npm", agentsCutLabel(v.a[0], "2"));  // the whole label
  TEST_ASSERT_EQUAL_STRING("No, and tell Claude what to do", agentsCutLabel(v.a[0], "4"));
  AgentsArm arm;
  TEST_ASSERT_EQUAL(AgentsTap::SEND, agentsConfirm(v, h1, 1000, arm));  // uncut: at once
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h2, 2000, arm));  // cut: arms, sends nothing
  char st[48];
  agentsArmStatus(arm, st, sizeof st);
  TEST_ASSERT_EQUAL_STRING("tap again: Yes, and don't ask again for npm", st);
  TEST_ASSERT_TRUE(strlen(st) <= AGENTS_ARM_COLS);
  v.prompt = true;
  snprintf(v.status, sizeof v.status, "%s", st);
  pages::agents(g, v, "", 0);
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "tap again: Yes, and don't ask again for npm"));
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(1, 17).fg);
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h2, 2100, arm));       // bounce: still waiting
  TEST_ASSERT_EQUAL(AgentsTap::SEND, agentsConfirm(v, h2, 2500, arm));       // second tap sends (not risky: no x=1)
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h2, 3000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h4, 3500, arm));       // another button in between: arms that one
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h2, 4000, arm));       // so h2 starts over
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h2, 4000 + AGENTS_CONFIRM_MS + 1, arm));  // too late
  TEST_ASSERT_EQUAL(AgentsTap::SEND, agentsConfirm(v, h2, 4000 + AGENTS_CONFIRM_MS + 600, arm));
  // A declining cut label is held as well; a bulk or uncut button is unchanged.
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(v, h4, 9000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::SEND, agentsConfirm(v, h4, 9500, arm));
  // Risky + cut approving: exactly two taps, the second confirmed.
  AgentsView r;
  pa("kkkk0002|B|claude|b|X|5|Yes;Yes, and don't ask again for npm;No||t|sudo x\n", r);
  const AgentsHit rh = hitAt(r, 17, 15);
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(r, rh, 1000, arm));
  agentsArmStatus(arm, st, sizeof st);
  TEST_ASSERT_NOT_NULL(strstr(st, "tap again: Yes, and don't"));
  TEST_ASSERT_EQUAL(AgentsTap::CONFIRMED, agentsConfirm(r, rh, 2000, arm));
  // Risky and uncut keeps its old prompt.
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(r, hitAt(r, 1, 15), 5000, arm));
  agentsArmStatus(arm, st, sizeof st);
  TEST_ASSERT_EQUAL_STRING("tap again to confirm", st);
  // A cut label on a locked M button stays locked.
  AgentsView m;
  pa("kkkk0003|B|claude|c|M|5|Yes;Yes, and don't ask again for npm;No||t|x\n", m);
  snprintf(m.text.key, sizeof m.text.key, "kkkk0003");
  m.text.state = AgentText::READY, m.text.pages = 2, m.text.n = 0;
  TEST_ASSERT_EQUAL(AgentsHit::LOCKED, hitAt(m, 17, 15).kind);
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, agentsConfirm(m, hitAt(m, 17, 15), 1000, arm));
  TEST_ASSERT_FALSE(agentsArmed(arm, 1000));

  // Retry: tapping the text area re-fetches a failed page only.
  AgentsView t;
  pa("kkkk0003|B|claude|c|M|5|Yes;No||t|x\n", t);
  snprintf(t.text.key, sizeof t.text.key, "kkkk0003");
  t.text.pages = 2;
  t.text.state = AgentText::FAILED;
  for (int row : {2, 7, 12}) TEST_ASSERT_EQUAL(AgentsHit::RETRY, hitAt(t, 20, row).kind);
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(t, 20, 1).kind);
  TEST_ASSERT_EQUAL(AgentsHit::TEXT, hitAt(t, 1, 13).kind);  // the pager stays
  TEST_ASSERT_EQUAL(AgentsHit::LOCKED, hitAt(t, 5, 15).kind);  // approving stays locked
  t.text.state = AgentText::READY;
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(t, 20, 7).kind);
  t.text.state = AgentText::LOADING;
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(t, 20, 7).kind);
  t.text.state = AgentText::FAILED;
  snprintf(t.text.key, sizeof t.text.key, "other");  // an error for another tile is not this one's
  TEST_ASSERT_EQUAL(AgentsHit::NONE, hitAt(t, 20, 7).kind);
}

// A "clock off" refusal: the bridge (when its reply is MAC-verified) says its own time, and the screen shows
// how far its clock is from it.
static void test_agents_clock_off() {
  const uint32_t bridge = 1796955596u;
  char out[24] = "untouched";
  int32_t off = 7;
  TEST_ASSERT_TRUE(agentsClockOff("clock off 1796955596", true, bridge + 42, out, sizeof out, &off));  // the screen is ahead
  TEST_ASSERT_EQUAL_STRING("clock off +42s", out);
  TEST_ASSERT_EQUAL(42, off);
  TEST_ASSERT_TRUE(agentsClockOff("clock off 1796955596\n", true, bridge - 42, out, sizeof out, &off));  // behind; a newline is fine
  TEST_ASSERT_EQUAL_STRING("clock off -42s", out);
  TEST_ASSERT_EQUAL(-42, off);
  TEST_ASSERT_TRUE(agentsClockOff("clock off 1796955596\r\n", true, bridge + 99999, out, sizeof out, &off));
  TEST_ASSERT_EQUAL_STRING("clock off +99999s", out);
  TEST_ASSERT_EQUAL(99999, off);
  TEST_ASSERT_TRUE(agentsClockOff("clock off 1796955596", true, bridge - 99999, out, sizeof out, &off));
  TEST_ASSERT_EQUAL_STRING("clock off -99999s", out);
  TEST_ASSERT_EQUAL(-99999, off);
  // A clock days off still gets its offset (it must be set), but the line stays short.
  TEST_ASSERT_TRUE(agentsClockOff("clock off 1796955596", true, bridge + 100000, out, sizeof out, &off));
  TEST_ASSERT_EQUAL_STRING("clock off", out);
  TEST_ASSERT_EQUAL(100000, off);
  // A board with no clock signs with AGENTS_PROBE_TS: the refusal still gives the bridge's time back.
  TEST_ASSERT_TRUE(agentsClockOff("clock off 1796955596", true, AGENTS_PROBE_TS, out, sizeof out, &off));
  TEST_ASSERT_TRUE(clockFallback(true, off));
  TEST_ASSERT_EQUAL_UINT32(bridge, AGENTS_PROBE_TS - (uint32_t)off);
  // No offset (0): an older bridge that says no time, a reply without a valid MAC whatever number follows,
  // or a number that is not ten digits.
  struct { const char* body; bool verified; uint32_t my_ts; } plain[] = {
      {"clock off", true, bridge + 42},
      {"clock off\n", true, bridge + 42},
      {"clock off 1796955596", false, bridge + 42},
      {"clock off 12x", true, bridge + 42},
      {"clock off 179695559", true, bridge + 42},          // 9 digits
      {"clock off 1796955596123", true, bridge + 42},      // 13 digits
      {"clock off 1796955596 x", true, bridge + 42},
      {"clock off  1796955596", true, bridge + 42},
      {"clock off -796955596", true, bridge + 42},
      {"clock off 9999999999", true, UINT32_MAX},          // past 32 bits: not wrapped into a small offset
  };
  for (const auto& c : plain) {
    off = 7;
    TEST_ASSERT_TRUE_MESSAGE(agentsClockOff(c.body, c.verified, c.my_ts, out, sizeof out, &off), c.body);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("clock off", out, c.body);
    TEST_ASSERT_EQUAL_MESSAGE(0, off, c.body);
  }
  // Any other refusal is not this one: nothing is written.
  snprintf(out, sizeof out, "untouched");
  off = 7;
  for (const char* b : {"forbidden", "replayed", "", "clock", "clock offset", "the clock off 1796955596"}) {
    TEST_ASSERT_FALSE_MESSAGE(agentsClockOff(b, true, bridge + 42, out, sizeof out, &off), b);
    TEST_ASSERT_EQUAL_STRING("untouched", out);
    TEST_ASSERT_EQUAL(7, off);
  }
  // Every page shows the rewritten text as it is: a tap result, the keypad and the models page.
  char shown[48];
  agentsTapStatus(403, true, "clock off +42s", shown, sizeof shown);
  TEST_ASSERT_EQUAL_STRING("clock off +42s", shown);
  // Unsigned 403 replies (no verified MAC) never display their body on screen.
  agentsTapStatus(403, true, "spoofed body", shown, sizeof shown, false);
  TEST_ASSERT_EQUAL_STRING("bridge: wrong token", shown);
  agentsTapStatus(403, true, "replayed", shown, sizeof shown, false);
  TEST_ASSERT_EQUAL_STRING("bridge: wrong token", shown);
  agentsTapStatus(403, true, "clock off", shown, sizeof shown, false);
  TEST_ASSERT_EQUAL_STRING("bridge: wrong token", shown);
  keysError(403, "spoofed body", shown, 40, "keys unavailable", false);
  TEST_ASSERT_EQUAL_STRING("bridge: wrong token", shown);
  keysError(403, "spoofed body", shown, 40, "models unavailable", false);
  TEST_ASSERT_EQUAL_STRING("bridge: wrong token", shown);
  keysError(403, "clock off -99999s", shown, 40, "models unavailable", true);
  TEST_ASSERT_EQUAL_STRING("clock off -99999s", shown);
  // The bridge's time is used when the reply was verified and the clock really is outside its 30 s window.
  TEST_ASSERT_TRUE(clockFallback(true, 42));
  TEST_ASSERT_TRUE(clockFallback(true, -42));
  TEST_ASSERT_TRUE(clockFallback(true, 31));
  TEST_ASSERT_TRUE(clockFallback(true, -31));
  TEST_ASSERT_FALSE(clockFallback(false, 42));
  TEST_ASSERT_FALSE(clockFallback(true, 30));
  TEST_ASSERT_FALSE(clockFallback(true, -30));
  TEST_ASSERT_FALSE(clockFallback(true, 0));    // no offset known
  TEST_ASSERT_TRUE(clockFallback(true, INT32_MIN));  // no overflow taking its size
}

static const char* KEYS_BODY =
    "#K1|app=Spotify|id=0123abcd|info=Artist - Song [playing]\n1|Prev|\n2|Play/Pause|\n3|Next|\n4|Vol -|\n5|Vol +|\n6|Quit|C\n";

static void test_keys_parse() {
  KeysView v;
  TEST_ASSERT_TRUE(parseKeys(KEYS_BODY, v));
  TEST_ASSERT_EQUAL_STRING("Spotify", v.app);
  TEST_ASSERT_EQUAL_STRING("0123abcd", v.id);
  TEST_ASSERT_EQUAL_STRING("Artist - Song [playing]", v.info);
  TEST_ASSERT_EQUAL(6, v.n);
  TEST_ASSERT_EQUAL_STRING("Play/Pause", v.label[1]);
  TEST_ASSERT_FALSE(v.confirm[0]);
  TEST_ASSERT_TRUE(v.confirm[5]);
  // An empty page, an empty info, CRLF and a missing final newline all parse; an empty page says so.
  TEST_ASSERT_TRUE(parseKeys("#K1|app=Finder|id=89abcdef|info=\r\n", v));
  TEST_ASSERT_EQUAL(0, v.n);
  TEST_ASSERT_EQUAL_STRING("no keys for this app", v.msg);
  TEST_ASSERT_EQUAL_STRING("", v.info);
  TEST_ASSERT_TRUE(parseKeys("#K1|app=|id=89abcdef|info=\n1|A|C", v));
  TEST_ASSERT_EQUAL(1, v.n);
  TEST_ASSERT_TRUE(v.confirm[0]);
  // Twelve are the most; a bad body leaves the page as it was.
  std::string twelve = "#K1|app=X|id=89abcdef|info=\n";
  for (int i = 1; i <= 12; i++) twelve += std::to_string(i) + "|B" + std::to_string(i) + "|\n";
  TEST_ASSERT_TRUE(parseKeys(twelve.c_str(), v));
  TEST_ASSERT_EQUAL(12, v.n);
  TEST_ASSERT_EQUAL_STRING("B12", v.label[11]);
  const std::string snapshot = v.id;
  const char* bad[] = {
      "",
      "no header\n1|A|\n",
      "1|A|\n#K1|app=X|id=89abcdef|info=\n",                 // the header must come first
      "#3|total=1|need=0|health=\n",                         // another page's body
      "#K2|app=X|id=89abcdef|info=\n",                       // another version
      "#K1|app=X|id=89ABCDEF|info=\n",                       // lower-case hex only
      "#K1|app=X|id=89abcde|info=\n",                        // 7 digits
      "#K1|app=X|id=89abcdef0|info=\n",                      // 9 digits
      "#K1|app=X|id=89abcdef\n",                             // no info field
      "#K1|app=X|id=89abcdef|info=a|b\n",                    // a bar in info
      "#K1|app=123456789012345678901|id=89abcdef|info=\n",   // app over 20
      "#K1|app=X|id=89abcdef|info=12345678901234567890123456789012345678901234567\n",  // info over 46
      "#K1|app=X|id=89abcdef|info=\x01\n",
      "#K1|app=X|id=89abcdef|info=\n2|A|\n",                 // numbers count from 1
      "#K1|app=X|id=89abcdef|info=\n1|A|\n3|B|\n",
      "#K1|app=X|id=89abcdef|info=\n1|A\n",                  // no flags field
      "#K1|app=X|id=89abcdef|info=\n1||\n",                  // empty label
      "#K1|app=X|id=89abcdef|info=\n1|12345678901|\n",       // label over 10
      "#K1|app=X|id=89abcdef|info=\n1|A|X\n",                // unknown flag
      "#K1|app=X|id=89abcdef|info=\n1|A|CC\n",
      "#K1|app=X|id=89abcdef|info=\n1|A|C|x\n",
      "#K1|app=X|id=89abcdef|info=\n1|\x7f|\n",
      "#K1|app=X|id=89abcdef|info=\n1|A|\njunk\n",
  };
  for (const char* b : bad) {
    TEST_ASSERT_FALSE_MESSAGE(parseKeys(b, v), b);
    TEST_ASSERT_EQUAL_STRING(snapshot.c_str(), v.id);
    TEST_ASSERT_EQUAL(12, v.n);
  }
  TEST_ASSERT_FALSE(parseKeys((twelve + "13|B13|\n").c_str(), v));
  char out[40];
  keysError(503, "laptop unseen", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("laptop unseen", out);
  keysError(404, "", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("keys unavailable", out);
  keysError(0, "\x1b[31m", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("keys unavailable", out);
  keysError(503, "a very long reason that would not fit the message line", out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("keys unavailable", out);
  keysClear(v, "laptop unseen");
  TEST_ASSERT_EQUAL(0, v.n);
  TEST_ASSERT_EQUAL_STRING("", v.id);
  TEST_ASSERT_EQUAL_STRING("laptop unseen", v.msg);
}

static void test_ask_result_and_hits() {
  AgentText t;
  TEST_ASSERT_EQUAL(AskRes::WAIT, parseAskResult("#|wait\n", 0, t));
  TEST_ASSERT_EQUAL(AskRes::BAD, parseAskResult("", 0, t));
  TEST_ASSERT_EQUAL(AskRes::BAD, parseAskResult("#|wait\nextra\n", 0, t));
  TEST_ASSERT_EQUAL(AskRes::BAD, parseAskResult("model down", 0, t));
  TEST_ASSERT_EQUAL(AskRes::BAD, parseAskResult("#|pages=2|p=1|w=46|h=11\n a\n", 0, t));  // a page that was not asked for
  TEST_ASSERT_EQUAL(AskRes::TEXT, parseAskResult("#|pages=2|p=1|w=46|h=11\n Hello\n+ world\n", 1, t));
  TEST_ASSERT_EQUAL(2, t.pages);
  TEST_ASSERT_EQUAL(2, t.n);
  TEST_ASSERT_EQUAL_STRING(" Hello", t.line[0]);
  TEST_ASSERT_FALSE(askTimedOut(1000, 1000 + ASK_WAIT_MS));
  TEST_ASSERT_TRUE(askTimedOut(1000, 1001 + ASK_WAIT_MS));
  TEST_ASSERT_FALSE(askTimedOut(0xFFFFFF00u, 100));  // across the millis() wrap
  // The list is the keypad's: a button, the nav corner, and a gap.
  AskView v;
  TEST_ASSERT_TRUE(parseKeys("#K1|app=QUICK PROMPTS|id=0123abcd|info=\n1|Sum|\n2|Fix|C\n", v.list));
  TEST_ASSERT_EQUAL(AskHit::KEY, askHit(20 * 10, 3 * 24, v).kind);
  TEST_ASSERT_EQUAL(1, askHit(20 * 10, 3 * 24, v).index);
  TEST_ASSERT_EQUAL(AskHit::NAV, askHit(5 * 10, 19 * 24, v).kind);
  TEST_ASSERT_EQUAL(AskHit::NONE, askHit(15 * 10, 3 * 24, v).kind);
  // While waiting or failed: only BACK (rows 18-19) does anything; an answer with pages has its arrows too.
  v.mode = AskView::WAIT;
  TEST_ASSERT_EQUAL(AskHit::BACK, askHit(5 * 10, 19 * 24, v).kind);
  TEST_ASSERT_EQUAL(AskHit::NONE, askHit(5 * 10, 3 * 24, v).kind);  // no button under the finger from the list
  v.mode = AskView::ANSWER;
  v.ans.pages = 1;
  TEST_ASSERT_EQUAL(AskHit::NONE, askHit(5 * 10, 13 * 24, v).kind);
  v.ans.pages = 3;
  TEST_ASSERT_EQUAL(AskHit::PAGE, askHit(5 * 10, 13 * 24, v).kind);
  TEST_ASSERT_EQUAL(-1, askHit(5 * 10, 13 * 24, v).index);
  TEST_ASSERT_EQUAL(1, askHit(45 * 10, 14 * 24, v).index);
  TEST_ASSERT_EQUAL(AskHit::NONE, askHit(24 * 10, 13 * 24, v).kind);  // the middle third
  v.mode = AskView::FAILED;
  TEST_ASSERT_EQUAL(AskHit::NONE, askHit(5 * 10, 13 * 24, v).kind);
}

static void test_ask_page_draws() {
  Grid g;
  AskView v;
  TEST_ASSERT_TRUE(parseKeys("#K1|app=QUICK PROMPTS|id=0123abcd|info=\n1|Sum|\n2|Fix|C\n", v.list));
  pages::ask(g, v, "10:00");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "QUICK PROMPTS"));
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(2, 2).bg);
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(20, 3).bg);  // the copying prompt needs two taps
  snprintf(v.label, sizeof v.label, "Sum");
  v.mode = AskView::WAIT;
  pages::ask(g, v, "10:00");
  std::string d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "thinking..."));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "< BACK"));
  TEST_ASSERT_NULL(strstr(d.c_str(), "Fix"));
  v.mode = AskView::FAILED;
  snprintf(v.err, sizeof v.err, "model down");
  pages::ask(g, v, "10:00");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "model down"));
  v.mode = AskView::ANSWER;
  TEST_ASSERT_EQUAL(AskRes::TEXT, parseAskResult("#|pages=3|p=1|w=46|h=11\n Second page\n", 1, v.ans));
  pages::ask(g, v, "10:00");
  d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "Second page"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "page 2/3"));
}

static void test_keys_hit_confirm_guard() {
  KeysView v;
  TEST_ASSERT_TRUE(parseKeys(KEYS_BODY, v));
  // Three wide, 14 x 3 cells, gaps of 2 columns and 1 row, from col 1, row 2: columns 1-14, 17-30, 33-46; rows 2-4, 6-8.
  KeysHit h = keysHit(5 * 10, 3 * 24, v);
  TEST_ASSERT_EQUAL(KeysHit::KEY, h.kind);
  TEST_ASSERT_EQUAL(0, h.index);
  TEST_ASSERT_EQUAL(1, keysHit(20 * 10, 2 * 24, v).index);
  TEST_ASSERT_EQUAL(2, keysHit(46 * 10 - 1, 4 * 24 + 23, v).index);
  TEST_ASSERT_EQUAL(3, keysHit(1 * 10, 6 * 24, v).index);
  TEST_ASSERT_EQUAL(5, keysHit(40 * 10, 8 * 24, v).index);
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(15 * 10, 3 * 24, v).kind);   // gap between columns
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(5 * 10, 5 * 24, v).kind);    // gap between rows
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(0, 3 * 24, v).kind);         // left margin
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(47 * 10, 3 * 24, v).kind);   // right margin
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(5 * 10, 1 * 24, v).kind);    // the info row
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(5 * 10, 10 * 24, v).kind);   // no seventh button
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(5 * 10, 17 * 24, v).kind);   // the status row
  TEST_ASSERT_EQUAL(KeysHit::NAV, keysHit(240, 18 * 24, v).kind);
  TEST_ASSERT_EQUAL(KeysHit::NAV, keysHit(240, 19 * 24 + 23, v).kind);
  // Four rows, twelve buttons: the last one is at row 14-16.
  std::string twelve = "#K1|app=X|id=89abcdef|info=\n";
  for (int i = 1; i <= 12; i++) twelve += std::to_string(i) + "|B|\n";
  KeysView w;
  TEST_ASSERT_TRUE(parseKeys(twelve.c_str(), w));
  TEST_ASSERT_EQUAL(11, keysHit(40 * 10, 16 * 24, w).index);
  // Two taps: a plain button sends at once; a C button arms, then sends on the second tap only.
  KeysArm arm;
  const KeysHit plain{KeysHit::KEY, 0}, ask{KeysHit::KEY, 5}, other{KeysHit::KEY, 4};
  TEST_ASSERT_EQUAL(AgentsTap::SEND, keysConfirm(v, plain, 1000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 2000, arm));
  TEST_ASSERT_TRUE(keysArmed(arm, 2100));
  char s[48];
  keysArmStatus(v, arm, s, sizeof s);
  TEST_ASSERT_EQUAL_STRING("tap again: Quit", s);
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 2000 + AGENTS_CONFIRM_MIN_MS - 1, arm));  // bounce: still armed
  TEST_ASSERT_TRUE(keysArmed(arm, 2100));
  TEST_ASSERT_EQUAL(AgentsTap::SEND, keysConfirm(v, ask, 2000 + AGENTS_CONFIRM_MIN_MS, arm));
  TEST_ASSERT_FALSE(keysArmed(arm, 2500));                                                         // a send disarms
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 5000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 5000 + AGENTS_CONFIRM_MS + 1, arm));      // too late: arms again
  TEST_ASSERT_EQUAL(AgentsTap::SEND, keysConfirm(v, ask, 5000 + AGENTS_CONFIRM_MS + 1 + 500, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 9000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::SEND, keysConfirm(v, other, 9600, arm));                            // another button: sent, and disarmed
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 9700, arm));                              // so this one starts over
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, KeysHit{KeysHit::NONE, -1}, 9800, arm));       // a stray tap disarms
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 10500, arm));
  TEST_ASSERT_FALSE(keysArmed(KeysArm{}, 0));
  // The page changed while armed: the prompt is dropped, not shown with another page's label.
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 10600, arm));
  TEST_ASSERT_TRUE(keysArmLive(v, arm, 10700));
  KeysView moved = v;
  snprintf(moved.id, sizeof moved.id, "eeeeeeee");
  TEST_ASSERT_FALSE(keysArmLive(moved, arm, 10700));
  KeysView shorter = v;
  shorter.n = 2;
  TEST_ASSERT_FALSE(keysArmLive(shorter, arm, 10700));
  TEST_ASSERT_FALSE(keysArmLive(v, arm, 10600 + AGENTS_CONFIRM_MS + 1));
  // The page changed under the finger: the second tap does not count.
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 14000, arm));
  snprintf(v.id, sizeof v.id, "ffffffff");
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, ask, 14600, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, keysConfirm(v, KeysHit{KeysHit::KEY, 9}, 14700, arm));         // past the last button
  // A tap within 500 ms of the page changing is ignored, wrap-safe.
  TEST_ASSERT_TRUE(keysTapGuard(1499, 1000));
  TEST_ASSERT_FALSE(keysTapGuard(1500, 1000));
  TEST_ASSERT_TRUE(keysTapGuard(100, UINT32_MAX - 100));
  TEST_ASSERT_FALSE(keysTapGuard(5000, 0));
  // A tap result goes after the agents page's time.
  snprintf(v.status, sizeof v.status, "ok");
  v.status_ms = 1000;
  keysExpireResult(v, 1000 + AGENTS_RESULT_MS);
  TEST_ASSERT_EQUAL_STRING("ok", v.status);
  keysExpireResult(v, 1001 + AGENTS_RESULT_MS);
  TEST_ASSERT_EQUAL_STRING("", v.status);
}

static void test_keys_page() {
  KeysView v;
  TEST_ASSERT_TRUE(parseKeys(KEYS_BODY, v));
  Grid g;
  snprintf(v.status, sizeof v.status, "ok");
  pages::keys(g, v, "3:04 PM");
  const std::string d = g.dump();
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "Spotify"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "3:04 PM"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "Artist - Song [playing]"));
  TEST_ASSERT_NOT_NULL(strstr(d.c_str(), "tap: next"));
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(2, 2).bg);       // button 1, plain
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(33, 2).bg);      // button 3: the right-hand column ends at col 46
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(46, 4).bg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(47, 4).bg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(15, 3).bg);         // the gap
  TEST_ASSERT_EQUAL(theme::BG, g.at(2, 5).bg);          // and the row gap
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(40, 6).bg); // button 6 (needs two taps): col 33-46, row 6
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(46, 8).bg);
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(20, 6).bg);      // button 5, plain
  TEST_ASSERT_EQUAL(theme::BG, g.at(2, 10).bg);         // no seventh button
  TEST_ASSERT_EQUAL(theme::DIM, g.at(1, 17).fg);        // the result line
  v.prompt = true;
  pages::keys(g, v, "3:04 PM");
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(1, 17).fg);
  // Short labels are drawn in 2x letters (all of them must fit 6), a 10-letter one drops them all to normal letters.
  TEST_ASSERT_EQUAL_STRING("Play/Pause", v.label[1]);
  pages::keys(g, v, "x");
  // Fewer buttons are the same size, not stretched.
  KeysView few;
  TEST_ASSERT_TRUE(parseKeys("#K1|app=Notes|id=89abcdef|info=\n1|Go|\n2|Stop|C\n", few));
  // A context page: "!" is not drawn and the title takes the wait colour; an app name keeps the title colour.
  KeysView ctx;
  TEST_ASSERT_TRUE(parseKeys("#K1|app=!NEEDS YOU|id=89abcdef|info=2 agents waiting\n1|Orca|\n", ctx));
  pages::keys(g, ctx, "x");
  TEST_ASSERT_EQUAL('N', g.at(1, 0).ch);
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(1, 0).fg);
  pages::keys(g, few, "x");
  TEST_ASSERT_EQUAL(theme::TITLE, g.at(1, 0).fg);
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(2, 2).bg);
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(20, 3).bg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(33, 3).bg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(2, 6).bg);
  TEST_ASSERT_TRUE(g.at(6, 2).ch != ' ');               // "Go" in 2x letters, centred in 14 columns (cols 6-9)
  // No buttons: a plain message and nothing to tap.
  keysClear(few, "laptop unseen");
  pages::keys(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "laptop unseen"));
  TEST_ASSERT_EQUAL(theme::BG, g.at(2, 2).bg);
  TEST_ASSERT_EQUAL(KeysHit::NONE, keysHit(50, 60, few).kind);
  TEST_ASSERT_TRUE(parseKeys("#K1|app=Finder|id=89abcdef|info=\n", few));
  pages::keys(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "no keys for this app"));
  // Every row is 48 columns and a ten-letter label fits its button.
  TEST_ASSERT_TRUE(parseKeys("#K1|app=Spotify|id=89abcdef|info=\n1|Play/Pause|\n", few));
  pages::keys(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "Play/Pause"));
}

// Seven rows, two pages: a serving lane, two lanes whose load stops agents (CF), one not downloaded, two Ollama
// models (C) and a beside lane that is display only.
static const char* MODELS_BODY =
    "#M1|id=0123abcd|state=serving Qwen4-35B-A3B\n"
    "1|Qwen4-35B-A3B|serving||chat\n"
    "2|Qwen3.8-27B|ready|CF|chat - stops Qwen4-35B-A3B\n"
    "3|Nemotron 3.5 Bolt|ready|CF|chat - stops Qwen4-35B-A3B\n"
    "4|Qwen3.8-Flash-Next 176B|absent||chat - not downloaded\n"
    "5|gpt-oss:20b|idle|C|ollama 13 GB\n"
    "6|gemma4:27b|loaded|C|ollama 17 GB - tap: unload\n"
    "7|bge-m3|off||embed\n";

static std::string modelsBody(int rows) {  // every field at its cap
  std::string b = "#M1|id=89abcdef|state=" + std::string(46, 's') + "\n";
  for (int i = 1; i <= rows; i++) {
    std::string label = "L" + std::to_string(i);
    label += std::string(30 - label.size(), 'x');
    b += std::to_string(i) + "|" + label + "|loading  x||" + std::string(46, 'n') + "\n";
  }
  return b;
}

static std::string dumpRow(const Grid& g, int row) {
  std::istringstream in(g.dump());
  std::string line;
  for (int r = 0; r <= row; r++) std::getline(in, line);
  return line;
}

// Cheap fuzz: mutations of a valid /models body either parse to bounded,
// printable fields or leave the view untouched, and every result draws.
static void test_models_parse_fuzz() {
  uint32_t seed = 4242;
  auto rnd = [&]() { return seed = seed * 1103515245u + 12345u, (seed >> 16) & 0x7FFF; };
  const char junk[] = "|\n\r#CF0aZ ~\x7F\x80\xC3\x01";
  static ModelsView v;
  Grid g;
  int parsed = 0;
  for (int iter = 0; iter < 3000; iter++) {
    std::string b = MODELS_BODY;
    for (int m = 0, n = 1 + rnd() % 4; m < n; m++) {
      const size_t at = rnd() % b.size();
      switch (rnd() % 3) {
        case 0: b[at] = junk[rnd() % (sizeof junk - 1)]; break;
        case 1: b.erase(at, 1 + rnd() % 4); break;
        default: b.insert(at, std::string(1 + rnd() % 50, junk[rnd() % (sizeof junk - 1)]));
      }
      if (b.empty()) b = "#";
    }
    modelsClear(v, "before");
    if (!parseModelsPage(b.c_str(), v)) {
      TEST_ASSERT_EQUAL_STRING("before", v.msg);  // untouched
      continue;
    }
    parsed++;
    TEST_ASSERT_TRUE(v.n <= MODELS_MAX);
    TEST_ASSERT_EQUAL(8, (int)strlen(v.id));
    for (int i = 0; i < v.n; i++) {
      TEST_ASSERT_TRUE(v.label[i][0] && strlen(v.label[i]) < sizeof v.label[0]);
      for (const char* c = v.label[i]; *c; c++) TEST_ASSERT_TRUE(*c >= ' ' && *c <= '~' && *c != '|');
      for (const char* c = v.note[i]; *c; c++) TEST_ASSERT_TRUE(*c >= ' ' && *c <= '~' && *c != '|');
      for (const char* c = v.st[i]; *c; c++) TEST_ASSERT_TRUE(*c == ' ' || (*c >= 'a' && *c <= 'z'));
    }
    v.page = rnd() % 12;
    v.armed = v.n ? (int)(rnd() % v.n) : -1;
    pages::models(g, v, "12-13-26 9:41:07 PM");
  }
  TEST_ASSERT_TRUE(parsed > 100);  // the mutations do reach the row checks
}

// The widest fields the parser allows keep each row's label and state pill apart.
static void test_models_widest_row() {
  std::string body = "#M1|id=0123abcd|state=serving " + std::string(38, 'S') + "\n";
  for (int i = 1; i <= 4; i++)
    body += std::to_string(i) + "|" + std::string(30, 'A' + i) + "|abcdefghij|" + (i % 2 ? "CF" : "C") + "|" +
            std::string(46, 'n') + "\n";
  static ModelsView v;
  TEST_ASSERT_TRUE(parseModelsPage(body.c_str(), v));
  for (int armed = -1; armed < 4; armed++) {
    v.armed = armed;
    Grid g;
    pages::models(g, v, "12-13-26 12:41:07 PM");
    const std::string d = g.dump();
    for (int i = 1; i <= 4; i++) {
      TEST_ASSERT_TRUE(d.find(std::string(30, 'A' + i)) != std::string::npos);
      TEST_ASSERT_TRUE(d.find(std::string(30, 'A' + i) + "   abcdefghij") != std::string::npos);  // pill keeps its pad
    }
    TEST_ASSERT_TRUE(d.find("nnn\xE2\x80\xA6") != std::string::npos);  // 46-char notes are cut with an ellipsis
  }
}

static void test_models_parse() {
  ModelsView v;
  v.page = 1;
  snprintf(v.status, sizeof v.status, "switching");
  TEST_ASSERT_TRUE(parseModelsPage(MODELS_BODY, v));
  TEST_ASSERT_EQUAL_STRING("0123abcd", v.id);
  TEST_ASSERT_EQUAL_STRING("serving Qwen4-35B-A3B", v.state);
  TEST_ASSERT_EQUAL(7, v.n);
  TEST_ASSERT_EQUAL_STRING("Qwen3.8-27B", v.label[1]);
  TEST_ASSERT_EQUAL_STRING("ready", v.st[1]);
  TEST_ASSERT_EQUAL_STRING("chat - stops Qwen4-35B-A3B", v.note[1]);
  TEST_ASSERT_FALSE(v.act[0]);
  TEST_ASSERT_TRUE(v.act[1]);
  TEST_ASSERT_TRUE(v.force[1]);
  TEST_ASSERT_TRUE(v.act[4]);
  TEST_ASSERT_FALSE(v.force[4]);
  TEST_ASSERT_FALSE(v.force[6]);
  TEST_ASSERT_EQUAL_STRING("embed", v.note[6]);
  TEST_ASSERT_EQUAL_STRING("", v.msg);
  TEST_ASSERT_EQUAL(1, v.page);  // the caller's part is left alone
  TEST_ASSERT_EQUAL_STRING("switching", v.status);
  // CRLF line ends and a missing final newline parse the same.
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=no model serving\r\n1|A b|idle|C|\r\n2|B|off||embed", v));
  TEST_ASSERT_EQUAL(2, v.n);
  TEST_ASSERT_EQUAL_STRING("no model serving", v.state);
  TEST_ASSERT_EQUAL_STRING("A b", v.label[0]);
  TEST_ASSERT_EQUAL_STRING("", v.note[0]);
  TEST_ASSERT_TRUE(v.act[0]);
  TEST_ASSERT_FALSE(v.act[1]);  // nothing left over from the page before
  TEST_ASSERT_EQUAL_STRING("embed", v.note[1]);
  // An empty list says so; the meta state may be empty too.
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=cockpit down\n", v));
  TEST_ASSERT_EQUAL(0, v.n);
  TEST_ASSERT_EQUAL_STRING("no models", v.msg);
  TEST_ASSERT_EQUAL_STRING("cockpit down", v.state);
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=", v));
  TEST_ASSERT_EQUAL_STRING("", v.state);
  // Forty rows with every field at its cap are the most; a bad body leaves the page as it was.
  const std::string forty = modelsBody(40);
  TEST_ASSERT_TRUE(parseModelsPage(forty.c_str(), v));
  TEST_ASSERT_EQUAL(40, v.n);
  TEST_ASSERT_EQUAL(46, strlen(v.state));
  TEST_ASSERT_EQUAL(30, strlen(v.label[39]));
  TEST_ASSERT_EQUAL(0, strncmp(v.label[39], "L40x", 4));
  TEST_ASSERT_EQUAL_STRING("loading  x", v.st[39]);
  TEST_ASSERT_EQUAL(46, strlen(v.note[39]));
  TEST_ASSERT_EQUAL_STRING("", v.msg);
#define H "#M1|id=0123abcd|state=x\n"
  const char* bad[] = {
      "",
      "no header\n1|A|idle|C|\n",
      "1|A|idle|C|\n" H,                                      // the header must come first
      "#K1|app=X|id=0123abcd|info=\n",                         // another page's body
      "#M2|id=0123abcd|state=x\n",                             // another version
      "#M1|id=0123ABCD|state=x\n",                             // lower-case hex only
      "#M1|id=0123abc|state=x\n",                              // 7 digits
      "#M1|id=0123abcd0|state=x\n",                            // 9 digits
      "#M1|id=0123abcd\n",                                     // no state field
      "#M1|id=0123abcd|state=a|b\n",                           // a bar in the state
      "#M1|id=0123abcd|state=12345678901234567890123456789012345678901234567\n",  // state over 46
      "#M1|id=0123abcd|state=\x01\n",
      H "2|A|idle|C|\n",                                       // numbers count from 1
      H "1|A|idle|C|\n3|B|idle|C|\n",                          // and in order
      H "1|A|idle|C|\n1|B|idle|C|\n",
      H "01|A|idle|C|\n",
      H "1|A|idle|C\n",                                        // no note field
      H "1||idle|C|\n",                                        // empty label
      H "1|A|B|idle|C|\n",                                     // a bar in the label
      H "1|1234567890123456789012345678901|idle|C|\n",         // label over 30
      H "1|A\x7f|idle||\n",                                    // DEL
      H "1|caf\xc3\xa9|idle||\n",                               // ASCII only
      H "1|A\x1b[31m|idle||\n",                                // not printable
      H "1|A||C|\n",                                           // empty state
      H "1|A|loading   x||\n",                                 // state over 10
      H "1|A|Idle||\n",                                        // state is a-z and spaces
      H "1|A|idle2||\n",
      H "1|A|idle|F|\n",                                       // flags are "", C or CF
      H "1|A|idle|X|\n",
      H "1|A|idle|CC|\n",
      H "1|A|idle|FC|\n",
      H "1|A|idle|CFC|\n",
      H "1|A|idle|c|\n",
      H "1|A|idle|C|12345678901234567890123456789012345678901234567\n",  // note over 46
      H "1|A|idle|C|a|b\n",                                    // a bar in the note
      H "1|A|idle|C|\x01\n",
      H "1|A|idle|C|\njunk\n",
  };
#undef H
  for (const char* b : bad) {
    TEST_ASSERT_FALSE_MESSAGE(parseModelsPage(b, v), b);
    TEST_ASSERT_EQUAL_STRING("89abcdef", v.id);
    TEST_ASSERT_EQUAL(40, v.n);
    TEST_ASSERT_EQUAL_STRING("loading  x", v.st[0]);
  }
  TEST_ASSERT_FALSE(parseModelsPage((forty + "41|B|idle|C|\n").c_str(), v));  // a 41st row
  TEST_ASSERT_EQUAL_STRING("89abcdef", v.id);
  TEST_ASSERT_EQUAL(40, v.n);
  // A failed /models shows the bridge's own short reason, else this page's words.
  char out[40];
  keysError(503, "cockpit down\n", out, sizeof out, "models unavailable");
  TEST_ASSERT_EQUAL_STRING("cockpit down", out);
  keysError(403, "", out, sizeof out, "models unavailable");
  TEST_ASSERT_EQUAL_STRING("models unavailable", out);
  keysError(0, "a very long reason that would not fit the message line", out, sizeof out, "models unavailable");
  TEST_ASSERT_EQUAL_STRING("models unavailable", out);
  modelsClear(v, "loading...");
  TEST_ASSERT_EQUAL(0, v.n);
  TEST_ASSERT_EQUAL_STRING("", v.id);
  TEST_ASSERT_EQUAL_STRING("", v.state);
  TEST_ASSERT_EQUAL_STRING("loading...", v.msg);
}

static void test_models_hit_confirm() {
  ModelsView v;
  TEST_ASSERT_TRUE(parseModelsPage(MODELS_BODY, v));
  // Four rows a page, each two grid rows over columns 1-46: rows 4-5, 7-8, 10-11, 13-14.
  ModelsHit h = modelsHit(5 * 10, 7 * 24, v);
  TEST_ASSERT_EQUAL(ModelsHit::ROW, h.kind);
  TEST_ASSERT_EQUAL(1, h.index);
  TEST_ASSERT_EQUAL(1, modelsHit(1 * 10, 8 * 24 + 23, v).index);            // the corners of the row
  TEST_ASSERT_EQUAL(1, modelsHit(47 * 10 - 1, 7 * 24, v).index);
  TEST_ASSERT_EQUAL(2, modelsHit(20 * 10, 10 * 24, v).index);
  TEST_ASSERT_EQUAL(2, modelsHit(20 * 10, 11 * 24 + 23, v).index);
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(20 * 10, 4 * 24, v).kind);   // serving: display only
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(20 * 10, 13 * 24, v).kind);  // not downloaded: display only
  for (int row : {0, 1, 2, 3, 6, 9, 12, 15, 16, 17})                        // header, banner, agents, rule, gaps, status
    TEST_ASSERT_EQUAL_MESSAGE(ModelsHit::NONE, modelsHit(20 * 10, row * 24, v).kind, std::to_string(row).c_str());
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(0, 7 * 24, v).kind);         // left margin
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(47 * 10, 7 * 24, v).kind);   // right margin
  // The footer leaves the page, except the pager arrows (the agents grid's: columns 27-33 and 41-47).
  TEST_ASSERT_EQUAL(ModelsHit::NAV, modelsHit(100, 18 * 24, v).kind);
  TEST_ASSERT_EQUAL(ModelsHit::NAV, modelsHit(26 * 10 + 9, 19 * 24 + 23, v).kind);
  h = modelsHit(27 * 10, 18 * 24, v);
  TEST_ASSERT_EQUAL(ModelsHit::PAGE, h.kind);
  TEST_ASSERT_EQUAL(-1, h.index);
  TEST_ASSERT_EQUAL(-1, modelsHit(33 * 10 + 9, 19 * 24, v).index);
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(34 * 10, 18 * 24, v).kind);  // the page number does nothing
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(40 * 10 + 9, 18 * 24, v).kind);
  h = modelsHit(41 * 10, 19 * 24, v);
  TEST_ASSERT_EQUAL(ModelsHit::PAGE, h.kind);
  TEST_ASSERT_EQUAL(1, h.index);
  TEST_ASSERT_EQUAL(1, modelsHit(479, 18 * 24, v).index);
  // Page 2: slots are rows 5 (idx 4), 6 (idx 5), 7 (idx 6); a page past the end shows the last one.
  v.page = 1;
  h = modelsHit(20 * 10, 4 * 24, v);
  TEST_ASSERT_EQUAL(ModelsHit::ROW, h.kind);
  TEST_ASSERT_EQUAL(4, h.index);
  h = modelsHit(20 * 10, 7 * 24, v);
  TEST_ASSERT_EQUAL(ModelsHit::ROW, h.kind);
  TEST_ASSERT_EQUAL(5, h.index);
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(20 * 10, 10 * 24, v).kind);  // row 7: display only
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(20 * 10, 13 * 24, v).kind);  // no eighth row
  v.page = 9;
  TEST_ASSERT_EQUAL(4, modelsHit(20 * 10, 4 * 24, v).index);
  v.page = -1;
  TEST_ASSERT_EQUAL(1, modelsHit(20 * 10, 7 * 24, v).index);
  v.page = 0;
  // Four rows or fewer: no pager, the whole footer leaves the page.
  ModelsView few;
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=\n1|A|idle|C|\n2|B|idle|C|\n3|C|idle|C|\n4|D|idle|C|\n", few));
  TEST_ASSERT_EQUAL(ModelsHit::NAV, modelsHit(28 * 10, 18 * 24, few).kind);
  TEST_ASSERT_EQUAL(ModelsHit::NAV, modelsHit(45 * 10, 19 * 24, few).kind);
  TEST_ASSERT_EQUAL(3, modelsHit(20 * 10, 13 * 24, few).index);
  modelsClear(few, "cockpit down");
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(20 * 10, 4 * 24, few).kind);
  // The page after an arrow: never wraps, and clamps when the list got shorter.
  TEST_ASSERT_EQUAL(1, modelsPage(0, 7, 1));
  TEST_ASSERT_EQUAL(1, modelsPage(1, 7, 1));
  TEST_ASSERT_EQUAL(0, modelsPage(1, 7, -1));
  TEST_ASSERT_EQUAL(0, modelsPage(0, 7, -1));
  TEST_ASSERT_EQUAL(1, modelsPage(3, 7, 0));
  TEST_ASSERT_EQUAL(0, modelsPage(0, 4, 1));
  TEST_ASSERT_EQUAL(1, modelsPage(0, 5, 1));
  TEST_ASSERT_EQUAL(9, modelsPage(9, 40, 1));
  TEST_ASSERT_EQUAL(0, modelsPage(2, 0, 1));

  // Two taps, always: the first arms, the second sends, with the keypad's timings.
  KeysArm arm;
  const ModelsHit ask{ModelsHit::ROW, 4}, forced{ModelsHit::ROW, 1};
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 2000, arm));
  TEST_ASSERT_TRUE(keysArmed(arm, 2100));
  TEST_ASSERT_EQUAL(4, arm.index);
  char s[48];
  modelsArmStatus(v, arm, s, sizeof s);
  TEST_ASSERT_EQUAL_STRING("tap again: gpt-oss:20b", s);
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 2000 + AGENTS_CONFIRM_MIN_MS - 1, arm));  // bounce: still armed
  TEST_ASSERT_TRUE(keysArmed(arm, 2100));
  TEST_ASSERT_EQUAL(AgentsTap::SEND, modelsConfirm(v, ask, 2000 + AGENTS_CONFIRM_MIN_MS, arm));
  TEST_ASSERT_FALSE(keysArmed(arm, 2500));                                                           // a send disarms
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 5000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 5000 + AGENTS_CONFIRM_MS + 1, arm));        // too late: arms again
  TEST_ASSERT_EQUAL(AgentsTap::SEND, modelsConfirm(v, ask, 5000 + AGENTS_CONFIRM_MS + 1 + 500, arm));
  // A tap on another row never sends: it drops the first arm and arms that row.
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 9000, arm));
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, forced, 9600, arm));
  TEST_ASSERT_EQUAL(1, arm.index);
  modelsArmStatus(v, arm, s, sizeof s);
  TEST_ASSERT_EQUAL_STRING("FORCE: agents working - tap again", s);  // an F row: the second tap is a force
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 10200, arm));                              // so this one starts over
  TEST_ASSERT_EQUAL(AgentsTap::SEND, modelsConfirm(v, ask, 10800, arm));
  // Anything that is not a tappable row disarms: a stray tap, an arrow, a display-only row, a row that is not there.
  for (const ModelsHit other : {ModelsHit{ModelsHit::NONE, -1}, ModelsHit{ModelsHit::PAGE, 1}, ModelsHit{ModelsHit::NAV, -1},
                                ModelsHit{ModelsHit::ROW, 0}, ModelsHit{ModelsHit::ROW, 7}, ModelsHit{ModelsHit::ROW, -1}}) {
    TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 20000, arm));
    TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, other, 20600, arm));
    TEST_ASSERT_FALSE(keysArmed(arm, 20700));
    TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 20800, arm));
    arm = {};
  }
  modelsArmStatus(v, KeysArm{}, s, sizeof s);
  TEST_ASSERT_EQUAL_STRING("tap again to confirm", s);
  // The page changed while armed: the prompt is dropped, not shown with another page's label.
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 30000, arm));
  TEST_ASSERT_TRUE(modelsArmLive(v, arm, 30100));
  ModelsView moved = v;
  snprintf(moved.id, sizeof moved.id, "eeeeeeee");
  TEST_ASSERT_FALSE(modelsArmLive(moved, arm, 30100));
  ModelsView shorter = v;
  shorter.n = 2;
  TEST_ASSERT_FALSE(modelsArmLive(shorter, arm, 30100));
  TEST_ASSERT_FALSE(modelsArmLive(v, arm, 30000 + AGENTS_CONFIRM_MS + 1));
  // The page changed under the finger: the second tap does not count.
  snprintf(v.id, sizeof v.id, "ffffffff");
  TEST_ASSERT_EQUAL(AgentsTap::HOLD, modelsConfirm(v, ask, 30600, arm));
  TEST_ASSERT_EQUAL(AgentsTap::SEND, modelsConfirm(v, ask, 31200, arm));
  // A tap result goes after the agents page's time.
  snprintf(v.status, sizeof v.status, "switching");
  v.status_ms = 1000;
  modelsExpireResult(v, 1000 + AGENTS_RESULT_MS);
  TEST_ASSERT_EQUAL_STRING("switching", v.status);
  modelsExpireResult(v, 1001 + AGENTS_RESULT_MS);
  TEST_ASSERT_EQUAL_STRING("", v.status);
}

static void test_swap_parse() {
  SwapView v;
  TEST_ASSERT_TRUE(parseSwap("#W1|phase=loading|label=Qwen3.8 27B|min=3|ttft=|tps=|why=\n", v));
  TEST_ASSERT_EQUAL(SwapPhase::LOADING, v.phase);
  TEST_ASSERT_EQUAL_STRING("Qwen3.8 27B", v.label);
  TEST_ASSERT_EQUAL(3, v.minutes);
  TEST_ASSERT_EQUAL(0, v.ttft_ms);
  TEST_ASSERT_EQUAL(0, v.tps10);
  // No final newline, and CR LF, parse the same.
  TEST_ASSERT_TRUE(parseSwap("#W1|phase=ready|label=X|min=4|ttft=420|tps=412|why=", v));
  TEST_ASSERT_EQUAL(420, v.ttft_ms);
  TEST_ASSERT_EQUAL(412, v.tps10);
  TEST_ASSERT_TRUE(parseSwap("#W1|phase=ready|label=X|min=4|ttft=420|tps=412|why=\r\n", v));
  TEST_ASSERT_EQUAL(420, v.ttft_ms);
  TEST_ASSERT_TRUE(parseSwap("#W1|phase=failed|label=|min=0|ttft=|tps=|why=could not start", v));
  TEST_ASSERT_EQUAL_STRING("could not start", v.why);
  TEST_ASSERT_TRUE(parseSwap("#W1|phase=idle|label=|min=0|ttft=|tps=|why=\n", v));
  TEST_ASSERT_EQUAL(SwapPhase::IDLE, v.phase);
  // Anything else: false, with the view untouched.
  v.phase = SwapPhase::READY;
  strcpy(v.label, "keep");
  const char* bad[] = {
      "#W1|phase=loading|label=A|B|min=3|ttft=|tps=|why=\n",       // a bar in the label
      "#W1|phase=loading|label=0123456789012345678901234567890|min=3|ttft=|tps=|why=\n",  // 31 characters
      "#W1|phase=ready|label=X|min=0|ttft=70000|tps=|why=\n",      // a number over 65535
      "#W1|phase=bogus|label=|min=0|ttft=|tps=|why=\n",
      "#W1|phase=idle|label=|min=0|ttft=|tps=\n",                  // no why field
      "#W1|phase=idle|min=0|label=|ttft=|tps=|why=\n",             // fields out of order
      "#W1|phase=idle|label=|min=0|ttft=|tps=|why=\nextra\n",      // a second line
      "#W2|phase=idle|label=|min=0|ttft=|tps=|why=\n",             // another version
      "#W1|phase=idle|label=|min=|ttft=|tps=|why=\n",              // empty min
  };
  for (const char* b : bad) {
    TEST_ASSERT_FALSE_MESSAGE(parseSwap(b, v), b);
    TEST_ASSERT_EQUAL(SwapPhase::READY, v.phase);
    TEST_ASSERT_EQUAL_STRING("keep", v.label);
  }
}

static void test_swap_logic() {
  SwapView v;
  v.phase = SwapPhase::STOPPING;
  TEST_ASSERT_TRUE(swapRunning(v));
  v.phase = SwapPhase::LOADING;
  TEST_ASSERT_TRUE(swapRunning(v));
  v.phase = SwapPhase::WARMING;
  TEST_ASSERT_TRUE(swapRunning(v));
  v.phase = SwapPhase::IDLE;
  TEST_ASSERT_FALSE(swapRunning(v));
  v.phase = SwapPhase::READY;
  TEST_ASSERT_FALSE(swapRunning(v));
  v.phase = SwapPhase::FAILED;
  TEST_ASSERT_FALSE(swapRunning(v));
  // Which poll to add after /models.
  v.phase = SwapPhase::IDLE;
  TEST_ASSERT_FALSE(swapWanted("serving X", v, false));
  TEST_ASSERT_TRUE(swapWanted("serving X", v, true));   // on entering the page
  TEST_ASSERT_TRUE(swapWanted("switching Y 2m", v, false));
  v.phase = SwapPhase::LOADING;
  TEST_ASSERT_TRUE(swapWanted("serving X", v, false));
  v.phase = SwapPhase::READY;
  TEST_ASSERT_FALSE(swapWanted("serving X", v, false));
  // The ladder.
  uint8_t step[4];
  v.phase = SwapPhase::STOPPING;
  const uint8_t stopping[4] = {1, 2, 2, 2};
  TEST_ASSERT_TRUE(swapLadder(v, step));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(stopping, step, 4);
  v.phase = SwapPhase::LOADING;
  const uint8_t loading[4] = {0, 1, 2, 2};
  TEST_ASSERT_TRUE(swapLadder(v, step));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(loading, step, 4);
  v.phase = SwapPhase::WARMING;
  const uint8_t warming[4] = {0, 0, 1, 2};
  TEST_ASSERT_TRUE(swapLadder(v, step));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(warming, step, 4);
  v.phase = SwapPhase::READY;
  const uint8_t ready[4] = {0, 0, 0, 0};
  TEST_ASSERT_TRUE(swapLadder(v, step));
  TEST_ASSERT_EQUAL_UINT8_ARRAY(ready, step, 4);
  v.phase = SwapPhase::IDLE;
  TEST_ASSERT_FALSE(swapLadder(v, step));
  v.phase = SwapPhase::FAILED;
  TEST_ASSERT_FALSE(swapLadder(v, step));
  // The detail row.
  char out[64];
  v.phase = SwapPhase::LOADING;
  v.minutes = 3;
  strcpy(v.label, "Qwen3.8 27B");
  swapDetail(v, out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("3m  Qwen3.8 27B", out);
  v.label[0] = '\0';
  swapDetail(v, out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("3m", out);
  v.phase = SwapPhase::READY;
  v.ttft_ms = 420;
  v.tps10 = 412;
  swapDetail(v, out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("41.2 tok/s  first token 0.42 s", out);
  v.ttft_ms = 0;
  v.tps10 = 0;
  swapDetail(v, out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("not measured  first token not measured", out);
  v.phase = SwapPhase::FAILED;
  strcpy(v.why, "boom");
  swapDetail(v, out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("boom", out);
  v.why[0] = '\0';
  swapDetail(v, out, sizeof out);
  TEST_ASSERT_EQUAL_STRING("failed", out);
  // A short buffer: cut, still NUL-terminated.
  char tiny[6];
  v.phase = SwapPhase::READY;
  v.ttft_ms = 420;
  v.tps10 = 412;
  swapDetail(v, tiny, sizeof tiny);
  TEST_ASSERT_LESS_THAN(6, strlen(tiny));
  TEST_ASSERT_EQUAL('\0', tiny[strlen(tiny)]);
}

static void test_swap_page() {
  ModelsView v;
  TEST_ASSERT_TRUE(parseModelsPage(
      "#M1|id=0123abcd|state=switching Qwen3.8 27B 3m loading-weights\n"
      "1|Qwen3.8 27B|ready|C|chat\n", v));
  TEST_ASSERT_TRUE(modelsSwapBusy(v));
  // A tap on the row does nothing while it switches.
  TEST_ASSERT_EQUAL(ModelsHit::NONE, modelsHit(30 * 10, 4 * 24 + 5, v).kind);
  snprintf(v.state, sizeof v.state, "serving Qwen3.8 27B");
  v.swap.phase = SwapPhase::IDLE;
  ModelsHit h = modelsHit(30 * 10, 4 * 24 + 5, v);
  TEST_ASSERT_EQUAL(ModelsHit::ROW, h.kind);
  TEST_ASSERT_EQUAL(0, h.index);
  TEST_ASSERT_FALSE(modelsSwapBusy(v));
  v.swap.phase = SwapPhase::WARMING;
  TEST_ASSERT_TRUE(modelsSwapBusy(v));
  // The swap banner: the ladder and the detail row.
  TEST_ASSERT_TRUE(parseSwap("#W1|phase=loading|label=Qwen3.8 27B|min=3|ttft=|tps=|why=\n", v.swap));
  Grid g;
  pages::models(g, v, "1:00");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 15).c_str(), "stopping old"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 15).c_str(), "loading weights"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 16).c_str(), "3m  Qwen3.8 27B"));
}

static void test_models_page() {
  ModelsView v;
  TEST_ASSERT_TRUE(parseModelsPage(MODELS_BODY, v));
  Grid g;
  snprintf(v.status, sizeof v.status, "switching");
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_EQUAL_STRING(" MODELS", dumpRow(g, 0).substr(0, 7).c_str());
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 0).c_str(), "3:04 PM"));
  // Row 1: serving pill (green) + bold model name.
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 1).c_str(), "SERVING"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 1).c_str(), "Qwen4-35B-A3B"));
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(1, 1).bg);
  TEST_ASSERT_EQUAL(theme::TITLE, g.at(11, 1).fg);
  // Row 2: agents unknown -> honest "no data".
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 2).c_str(), "Agents"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 2).c_str(), "no data"));
  // Row 3: divider rule with loaded count (Qwen4-35B-A3B serving + gemma4:27b loaded = 2 loaded).
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 3).c_str(), "2 loaded"));
  // Four cards per page at rows 4-5, 7-8, 10-11, 13-14: clean dark cards with status pills.
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 4).c_str(), "Qwen4-35B-A3B"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 4).c_str(), "serving"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 5).c_str(), "chat"));
  TEST_ASSERT_EQUAL(theme::BG, g.at(5, 4).bg);           // clean dark card background
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(1, 4).fg);     // green serving dot
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(45, 4).bg);    // green serving pill
  TEST_ASSERT_EQUAL(theme::FILL_INK, g.at(45, 4).fg);  // = BG except in the original themes
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 7).c_str(), "Qwen3.8-27B"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 8).c_str(), "chat - stops Qwen4-35B-A3B"));
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(1, 7).fg);   // orange force-load arrow
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(45, 7).bg);  // orange force-load pill
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 13).c_str(), "Qwen3.8-Flash-Next 176B"));
  TEST_ASSERT_EQUAL(theme::DIM, g.at(1, 13).fg);         // display-only: dim, no pill
  TEST_ASSERT_EQUAL(theme::DIM, g.at(45, 13).fg);
  TEST_ASSERT_EQUAL(theme::BG, g.at(45, 13).bg);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "gpt-oss:20b"));  // row 5 is on page 2
  // Armed row highlights its whole 2-row card; confirmation prompt on row 17 is bold.
  v.armed = 1;
  v.prompt = true;
  snprintf(v.status, sizeof v.status, "FORCE: agents working - tap again");
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(1, 7).bg);
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(46, 8).bg);
  TEST_ASSERT_EQUAL(theme::FILL_INK, g.at(3, 7).fg);  // ink on the orange armed row
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(1, 17).fg);
  TEST_ASSERT_TRUE(g.at(1, 17).attr & ATTR_BOLD);
  // Plain confirmation prompt: TITLE bold.
  v.armed = -1;
  snprintf(v.status, sizeof v.status, "tap again: gpt-oss:20b");
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_EQUAL(theme::TITLE, g.at(1, 17).fg);
  TEST_ASSERT_TRUE(g.at(1, 17).attr & ATTR_BOLD);
  // Normal tap status: LABEL.
  v.prompt = false;
  snprintf(v.status, sizeof v.status, "switching");
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_EQUAL(theme::LABEL, g.at(1, 17).fg);
  // More than four rows: pager on row 18, no "tap: next".
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 18).c_str(), "1/2"));
  TEST_ASSERT_EQUAL('<', g.at(30, 18).ch);
  TEST_ASSERT_EQUAL('>', g.at(44, 18).ch);
  TEST_ASSERT_NULL(strstr(g.dump().c_str(), "tap: next"));
  TEST_ASSERT_TRUE(g.at(1, 19).ch != ' ');               // settings corner
  // Page 2: gpt-oss:20b (idle, VALUE pill), gemma4:27b (loaded, STATE_OK green pill!), bge-m3 (off, dim).
  v.page = 1;
  pages::models(g, v, "x");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 18).c_str(), "2/2"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 4).c_str(), "gpt-oss:20b"));
  TEST_ASSERT_EQUAL(theme::VALUE, g.at(45, 4).bg);       // idle C row: value pill
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 7).c_str(), "gemma4:27b"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 8).c_str(), "ollama 17 GB - tap: unload"));
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(45, 7).bg);    // loaded C row: green pill (distinct from idle!)
  TEST_ASSERT_EQUAL(theme::STATE_OK, g.at(1, 7).fg);
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 10).c_str(), "bge-m3"));
  TEST_ASSERT_EQUAL(theme::BG, g.at(45, 10).bg);         // display-only off: no pill
  TEST_ASSERT_EQUAL(theme::BG, g.at(20, 13).bg);         // no eighth row
  // Eleven rows with every field at its cap: page 2 of 3, loading pill is orange, every row 48 columns.
  ModelsView full;
  TEST_ASSERT_TRUE(parseModelsPage(modelsBody(11).c_str(), full));
  full.page = 1;
  pages::models(g, full, "3:04 PM");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 18).c_str(), "2/3"));
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(45, 4).bg);  // "loading  x": orange transitioning pill
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 4).c_str(), "L5x"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 13).c_str(), "L8x"));
  full.page = 9;  // past the end: the last page (page 3 of 3)
  pages::models(g, full, "x");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 18).c_str(), "3/3"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 4).c_str(), "L9x"));
  std::istringstream in(g.dump());
  std::string line;
  int rows = 0;
  while (std::getline(in, line)) {
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
    rows++;
  }
  TEST_ASSERT_EQUAL_INT(GRID_ROWS, rows);
  // Four rows or fewer: "tap: next" and the clock, no pager; "no model serving" gets IDLE pill.
  ModelsView few;
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=no model serving\n1|A|idle|C|ollama 1 GB\n", few));
  pages::models(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 1).c_str(), "IDLE"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 19).c_str(), "tap: next"));
  TEST_ASSERT_NULL(strstr(dumpRow(g, 18).c_str(), "/"));
  // Switching banner gets orange SWITCH pill; down banner gets red DOWN pill.
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=switching Qwen3.8-27B 2m\n1|A|switching||\n", few));
  pages::models(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 1).c_str(), "SWITCH"));
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(1, 1).bg);
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=cockpit down\n", few));
  pages::models(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 1).c_str(), "DOWN"));
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(1, 1).bg);
  // No rows: the message alone, nothing shaded in the card area.
  modelsClear(few, "cockpit down");
  pages::models(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "cockpit down"));
  TEST_ASSERT_EQUAL_STRING(std::string(48, ' ').c_str(), dumpRow(g, 1).c_str());
  for (int row = 4; row < 17; row++) TEST_ASSERT_EQUAL(theme::BG, g.at(20, row).bg);
  TEST_ASSERT_TRUE(parseModelsPage("#M1|id=89abcdef|state=\n", few));
  pages::models(g, few, "x");
  TEST_ASSERT_NOT_NULL(strstr(g.dump().c_str(), "no models"));
}

static void test_models_agents_and_poll() {
  ModelsView v;
  TEST_ASSERT_TRUE(parseModelsPage(MODELS_BODY, v));
  // Unknown -> "no data"; known with only done agents -> "none active".
  AgentsView av;
  pa("#3|total=2|need=0|health=\nk1|D|claude|done1||10||||\nk2|D|codex|done2||20||||\n", av);
  modelsSetAgents(v, av, true);
  TEST_ASSERT_TRUE(v.agents_known);
  TEST_ASSERT_EQUAL(0, v.agents_active);
  Grid g;
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 2).c_str(), "none active"));
  // Working first, then blocked (approve), then waiting; done excluded.
  pa("#3|total=5|need=2|health=\n"
     "k1|D|omp|old||90||||\n"
     "k2|Q|pi|helper||15||||\n"
     "k3|B|claude|reviewer|X|30||||\n"
     "k4|W|codex|builder||5||||\n"
     "k5|W|hermes|spark||8||||\n", av);
  modelsSetAgents(v, av, true);
  TEST_ASSERT_EQUAL(4, v.agents_active);
  TEST_ASSERT_EQUAL(2, v.agents_working);
  TEST_ASSERT_EQUAL(2, v.agents_need);
  TEST_ASSERT_EQUAL(4, v.agents_shown);
  TEST_ASSERT_EQUAL_STRING("builder", v.active[0].name);
  TEST_ASSERT_EQUAL('W', v.active[0].state);
  TEST_ASSERT_EQUAL_STRING("spark", v.active[1].name);
  TEST_ASSERT_EQUAL_STRING("reviewer", v.active[2].name);
  TEST_ASSERT_EQUAL('B', v.active[2].state);
  TEST_ASSERT_EQUAL_STRING("helper", v.active[3].name);
  TEST_ASSERT_EQUAL('Q', v.active[3].state);
  pages::models(g, v, "3:04 PM");
  const std::string row2 = dumpRow(g, 2);
  TEST_ASSERT_NOT_NULL(strstr(row2.c_str(), "builder"));
  TEST_ASSERT_NOT_NULL(strstr(row2.c_str(), "spark"));
  TEST_ASSERT_NOT_NULL(strstr(row2.c_str(), "!reviewer"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 3).c_str(), "2 working"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 18).c_str(), "2 need you"));
  // Many active agents: overflows cleanly with "+N" and stays 48 columns wide.
  std::string many = "#3|total=12|need=4|health=\n";
  for (int i = 0; i < 10; i++) many += "k" + std::to_string(i) + "|W|codex|worker" + std::to_string(i) + "||5||||\n";
  pa(many.c_str(), av);
  modelsSetAgents(v, av, true);
  TEST_ASSERT_EQUAL(14, v.agents_active);  // 10 working + 4 meta need beyond page 0
  TEST_ASSERT_EQUAL(MODELS_AGENTS_MAX, v.agents_shown);
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 2).c_str(), "+"));
  TEST_ASSERT_EQUAL(GRID_COLS, displayCols(dumpRow(g, 2)));
  // parseModelsPage preserves the active-agents snapshot.
  TEST_ASSERT_TRUE(parseModelsPage(MODELS_BODY, v));
  TEST_ASSERT_TRUE(v.agents_known);
  TEST_ASSERT_EQUAL(14, v.agents_active);
  // Bridge unreachable resets agents_known -> "no data".
  modelsSetAgents(v, av, false);
  TEST_ASSERT_FALSE(v.agents_known);
  pages::models(g, v, "3:04 PM");
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 2).c_str(), "no data"));
  // agentsNextPoll: fresh entry polls MODELS/KEYS immediately even if /agents is overdue; afterwards /agents gets its turn.
  TEST_ASSERT_TRUE(AgentsPoll::MODELS == agentsNextPoll(false, true, true, 99999, 5000));
  TEST_ASSERT_TRUE(AgentsPoll::MODELS == agentsNextPoll(false, true, false, 4999, 5000));
  TEST_ASSERT_TRUE(AgentsPoll::AGENTS == agentsNextPoll(false, true, false, 5000, 5000));
  TEST_ASSERT_TRUE(AgentsPoll::KEYS == agentsNextPoll(true, false, true, 99999, 5000));
  TEST_ASSERT_TRUE(AgentsPoll::KEYS == agentsNextPoll(true, false, false, 1000, 5000));
  TEST_ASSERT_TRUE(AgentsPoll::AGENTS == agentsNextPoll(true, false, false, 5000, 5000));
  TEST_ASSERT_TRUE(AgentsPoll::AGENTS == agentsNextPoll(false, false, true, 0, 5000));
}

static void test_agents_readability() {
  AgentsView v;
  pa("#3|total=3|need=1|health=\n"
     "a1|B|claude|danger|X|120|||rm build|rm -rf build\n"
     "a2|W|codex|active||30||ctx 42% 12 turns|run tests|running\n"
     "a3|D|pi|finished||300||||\n", v);
  Grid g;
  pages::agents(g, v, "3:04 PM");
  // Risky blocked tile shows bold red '!' top-left; done tile name is dimmer than active tiles.
  TEST_ASSERT_EQUAL('!', g.at(1, 0).ch);
  TEST_ASSERT_EQUAL(theme::STATE_BAD, g.at(1, 0).fg);
  TEST_ASSERT_TRUE(g.at(1, 0).attr & ATTR_BOLD);
  TEST_ASSERT_EQUAL(theme::TITLE, g.at(16, 2).fg);      // active tile name: bright bold
  TEST_ASSERT_TRUE(g.at(16, 2).attr & ATTR_BOLD);
  TEST_ASSERT_EQUAL(theme::LABEL, g.at(27, 2).fg);      // done tile name: calmer label colour
  TEST_ASSERT_FALSE(g.at(27, 2).attr & ATTR_BOLD);
  // Grid confirmation prompt is bold orange, not dim.
  v.prompt = true;
  snprintf(v.status, sizeof v.status, "tap again to confirm");
  pages::agents(g, v, "3:04 PM");
  TEST_ASSERT_EQUAL(theme::STATE_WAIT, g.at(10, 19).fg);
  TEST_ASSERT_TRUE(g.at(10, 19).attr & ATTR_BOLD);
  // Detail: usage line uses LABEL, empty task+text shows honest "no data", long name clips before age/pill.
  v.prompt = false;
  pages::agents(g, v, "3:04 PM", 1);
  TEST_ASSERT_EQUAL(theme::LABEL, g.at(35, 1).fg);
  pages::agents(g, v, "3:04 PM", 2);
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 2).c_str(), "no data"));
  AgentsView long_hdr;
  pa("k1|B|opencode|very-long-agent-nam||4294967295|||t|x\n", long_hdr);
  pages::agents(g, long_hdr, "3:04 PM", 0);
  TEST_ASSERT_EQUAL(GRID_COLS, displayCols(dumpRow(g, 0)));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 0).c_str(), "49710d"));
  TEST_ASSERT_NOT_NULL(strstr(dumpRow(g, 0).c_str(), "APPROVE?"));
}

static void assert48x20(const std::string& dump) {
  std::istringstream in(dump);
  std::string line;
  int rows = 0;
  while (std::getline(in, line)) {
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
    rows++;
  }
  TEST_ASSERT_EQUAL_INT(GRID_ROWS, rows);
}

static void test_health_page_layout_and_colours() {
  View v = demoHealthView();
  Grid g;
  pages::draw(pages::Page::HEALTH, g, v);
  std::string dump = g.dump();
  printf("\n--- health (DGX Spark GB10) ---\n%s", dump.c_str());
  assert48x20(dump);
  TEST_ASSERT_TRUE(dump.find("GPU \xC2\xB7 NVIDIA GB10") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("unified") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("GPU W") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("Zone  86\xC2\xB0" "C") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("NIC 54\xC2\xB0" "C") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("94.2G/128G") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("612G/953G") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("WARN: Zone 86\xC2\xB0" "C") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("nan") == std::string::npos);

  // Colour thresholds: GPU 72°C is GOOD (<85), Zone 86°C is WARN (>=85, <95).
  TEST_ASSERT_EQUAL_UINT8(theme::GOOD, g.at(9, 5).fg);
  TEST_ASSERT_EQUAL_UINT8(theme::WARN, g.at(8, 8).fg);

  // Raise GPU temp to 96°C (>= crit 95°C) -> BAD red hero + CRIT status
  v.health.gpu_temp_c = 96.0f;
  pages::health(g, v);
  TEST_ASSERT_EQUAL_UINT8(theme::BAD, g.at(9, 5).fg);
  TEST_ASSERT_TRUE(g.dump().find("CRIT: GPU 96\xC2\xB0" "C") != std::string::npos);
}

static void test_health_page_discrete_vram_and_alerts() {
  constexpr float GiB = 1024.0f * 1024.0f * 1024.0f;
  View v = demoHealthView();
  v.health.unified_mem = false;
  strcpy(v.health.gpu_name, "RTX PRO 6000");
  v.health.gpu_mem_total_b = 96.0f * GiB;
  v.health.gpu_mem_used_b = 88.5f * GiB;
  v.health.gpu_mem_pct = 92.2f;  // >= crit 92%
  v.health.gpu_fan_pct = 75.0f;
  v.health.has_throttle = true;
  v.health.throttle_mask = 0x20u;  // SW thermal
  Grid g;
  pages::health(g, v);
  std::string d = g.dump();
  assert48x20(d);
  TEST_ASSERT_TRUE(d.find("VRAM  88.5G/96.0G") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("THROTTLE: SW thermal") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("Fan 75%") != std::string::npos);

  // Stuck hint takes top priority and flags LOW W!
  v.health.stuck_hint = true;
  v.health.gpu_util_pct = 95.0f;
  v.health.gpu_power_w = 22.0f;
  pages::health(g, v);
  d = g.dump();
  assert48x20(d);
  TEST_ASSERT_TRUE(d.find("STUCK?") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("LOW W!") != std::string::npos);

  // Auth error on health endpoint
  View err = demoView();
  err.health.enabled = true;
  err.health.ok = false;
  strcpy(err.health.error, "http 401");
  pages::health(g, err);
  d = g.dump();
  assert48x20(d);
  TEST_ASSERT_TRUE(d.find("http 401") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("check token") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("no data") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("nan") == std::string::npos);
}

// Widest values the nv-monitor parser lets through still leave every label intact.
static void test_health_page_widest_values() {
  View v = demoHealthView();
  v.health.gpu_temp_c = 999.0f;
  v.health.gpu_power_w = 9999.0f;
  v.health.gpu_util_pct = 100.0f;
  v.health.gpu_clock_mhz = 99999.0f;
  v.health.cpu_util_pct = 100.0f;
  v.health.load_1m = 9999.99f;
  v.health.cpu_freq_mhz = 99999.0f;
  v.health.zone_temp_c = 999.0f;
  v.health.nic_temp_c = 999.0f;
  strcpy(v.health.gpu_name, "NVIDIA RTX PRO 6000 Blackwell Max-Q W");
  Grid g;
  pages::health(g, v);
  const std::string d = g.dump();
  printf("\n--- health (widest) ---\n%s", d.c_str());
  TEST_ASSERT_EQUAL_UINT32(0xB0, g.at(14, 5).ch);  // "°" right after the 3-digit 2x temperature
  TEST_ASSERT_TRUE(d.find("GPU W") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("Util 100.0%") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("CPU  100.0%") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("load 9999.99") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("99999 MHz") != std::string::npos);
}

static void test_overview_health_badge_only_when_enabled() {
  // Disabled -> exact golden, no GPU badge in row 4
  std::string off = render(pages::Page::OVERVIEW, demoView());
  TEST_ASSERT_EQUAL_STRING(GOLDEN_OVERVIEW, off.c_str());

  // Enabled, zone hotter than GPU & >= warn -> ZONE badge
  View v = demoHealthView();
  Grid g;
  pages::overview(g, v);
  std::string d = g.dump();
  assert48x20(d);
  TEST_ASSERT_TRUE(d.find("ZONE 86\xC2\xB0" "C \xC2\xB7 48W") != std::string::npos);

  // Enabled, nominal -> GPU temp · W · util
  v.health.zone_temp_c = 70.0f;
  pages::overview(g, v);
  d = g.dump();
  assert48x20(d);
  TEST_ASSERT_TRUE(d.find("GPU 72\xC2\xB0" "C \xC2\xB7 48W \xC2\xB7 84%") != std::string::npos);

  // Enabled, stuck -> STUCK? badge
  v.health.stuck_hint = true;
  v.health.gpu_power_w = 22.0f;
  v.health.gpu_util_pct = 95.0f;
  pages::overview(g, v);
  d = g.dump();
  assert48x20(d);
  TEST_ASSERT_TRUE(d.find("STUCK? 22W \xC2\xB7 95%") != std::string::npos);

  // Graphs footer names the next page: health only when health is enabled. The
  // three-dot indicator leaves no room for "tap: ", so only the name shows.
  pages::graphs(g, v);
  TEST_ASSERT_TRUE(g.dump().find("\xE2\x97\x8B\xE2\x97\x8F\xE2\x97\x8B") != std::string::npos);  // ○●○
  TEST_ASSERT_TRUE(g.dump().find("\xE2\x94\x98health\xE2\x94\x94") != std::string::npos);
  pages::graphs(g, demoView());
  TEST_ASSERT_TRUE(g.dump().find("\xE2\x94\x98overview\xE2\x94\x94") != std::string::npos);
}


// Alert band (SPEC.md §7.1): the server DOWN shows a CRIT alert in the
// header's status row; up, there is none and the header looks as today.
static void test_alert_band() {
  // DOWN → CRIT alert, shown centred across the status row in the bad colour.
  View v = demoView();
  v.state = ServerState::DOWN;
  alerts::Alert a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::CRIT, a.level);
  TEST_ASSERT_EQUAL_STRING("SERVER DOWN", a.text);
  Grid g;
  pages::overview(g, v);
  std::istringstream in(g.dump());
  std::string line;
  std::getline(in, line);  // row 0: top edge
  std::getline(in, line);  // row 1: the status row
  const int start = 2 + (widgets::CONTENT_END - 2 - utf8Columns("SERVER DOWN")) / 2;  // centred
  for (int i = 0; i < utf8Columns("SERVER DOWN"); i++) {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::ALERT_CRIT_FG, g.at(start + i, 1).fg, line.c_str());
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ATTR_BOLD, g.at(start + i, 1).attr, line.c_str());
  }
  // The rest of the row stays blank.
  TEST_ASSERT_EQUAL_UINT16_MESSAGE(' ', g.at(widgets::CONTENT_END - 1, 1).ch, line.c_str());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::BG, g.at(start + utf8Columns("SERVER DOWN"), 1).fg, line.c_str());
  TEST_ASSERT_TRUE_MESSAGE(line.find("no data") == std::string::npos, line.c_str());
  TEST_ASSERT_TRUE_MESSAGE(line.find("SERVER DOWN") != std::string::npos, line.c_str());
  TEST_ASSERT_TRUE_MESSAGE(line.find("OK ") == std::string::npos, line.c_str());  // state replaced
  // Up → no alert, and the header looks exactly as today.
  v.state = ServerState::IDLE;
  alerts::Alert none = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::NONE, none.level);
  TEST_ASSERT_EQUAL_CHAR('\0', none.text[0]);
  Grid g2;
  pages::overview(g2, demoView());
  std::istringstream in2(g2.dump());
  std::getline(in2, line);
  std::getline(in2, line);
  TEST_ASSERT_TRUE_MESSAGE(line.find("OK BUSY") != std::string::npos, line.c_str());
  TEST_ASSERT_TRUE_MESSAGE(line.find("SERVER DOWN") == std::string::npos, line.c_str());
}

// Stuck request and hot GPU rules (SPEC.md §7.1.1): the deriver's STUCK
// state shows a WARN alert; the Health page's temperature thresholds drive
// a WARN / CRIT GPU or ZONE alert, only while the health poll is fresh.
static void test_alert_stuck_and_hot_rules() {
  // STUCK (requests running, no token progress for STUCK_AFTER_S) → WARN.
  View v = demoView();
  v.state = ServerState::STUCK;
  v.activity = Activity::STUCK;
  alerts::Alert a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("REQUEST STUCK", a.text);
  // Down beats stuck: the DOWN rule is first.
  v.state = ServerState::DOWN;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::CRIT, a.level);
  TEST_ASSERT_EQUAL_STRING("SERVER DOWN", a.text);

  // Cool health (demoHealthView: GPU 72°C under the 85°C warn, zone 86°C
  // over it) alerts on the zone at WARN; the hotter reading wins.
  v = demoHealthView();
  v.state = ServerState::BUSY;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("ZONE HOT 86C", a.text);
  // Past warn on the GPU, hotter than the zone → WARN "GPU …".
  v.health.gpu_temp_c = 88.0f;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("GPU HOT 88C", a.text);
  // Past crit → CRIT, same text.
  v.health.gpu_temp_c = 96.0f;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::CRIT, a.level);
  TEST_ASSERT_EQUAL_STRING("GPU HOT 96C", a.text);
  // The hotter reading wins: a 97°C zone under a 72°C GPU alerts on ZONE.
  v.health.gpu_temp_c = 72.0f;
  v.health.zone_temp_c = 97.0f;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::CRIT, a.level);
  TEST_ASSERT_EQUAL_STRING("ZONE HOT 97C", a.text);
  // Stale health data never alerts on temperature.
  v.health.stale = true;
  v.health.ok = false;
  TEST_ASSERT_EQUAL_UINT8(alerts::NONE, alerts::top(v).level);
  // No health configured at all → no temperature alert.
  v = demoView();
  TEST_ASSERT_EQUAL_UINT8(alerts::NONE, alerts::top(v).level);
  // The stuck alert is drawn across the row in the warning colour.
  v = demoView();
  v.state = ServerState::STUCK;
  Grid g;
  pages::overview(g, v);
  const int start = widgets::CONTENT_COL +
                    (widgets::CONTENT_END - widgets::CONTENT_COL - utf8Columns("REQUEST STUCK")) / 2;
  for (int i = 0; i < utf8Columns("REQUEST STUCK"); i++)
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::ALERT_WARN_FG, g.at(start + i, 1).fg, "REQUEST STUCK");
}

// The stuck alert names the actionable number (fmt::durWhole), the temperature
// alerts read "GPU/ZONE HOT <temp>C", and no dump ever shows a raw "nan".
static void test_alert_band_numbers() {
  // stuck_s known → the elapsed time rides along.
  View v = demoView();
  v.state = ServerState::STUCK;
  v.activity = Activity::STUCK;
  v.stuck_s = 74;
  alerts::Alert a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("REQUEST STUCK 1m14s", a.text);
  // Same on the overview page, every line still 48 columns wide.
  Grid g;
  pages::overview(g, v);
  const std::string d = g.dump();
  TEST_ASSERT_TRUE_MESSAGE(d.find("REQUEST STUCK 1m14s") != std::string::npos, d.c_str());
  assert48x20(d);
  TEST_ASSERT_TRUE_MESSAGE(d.find("nan") == std::string::npos, d.c_str());
  // stuck_s NaN → the plain text.
  v.stuck_s = NAN;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("REQUEST STUCK", a.text);
  // Temperature alerts: the hotter reading wins, no degree sign.
  v = demoHealthView();
  v.state = ServerState::BUSY;  // demoHealthView: GPU 72°C, zone 86°C
  v.health.gpu_temp_c = 86.0f;
  v.health.zone_temp_c = 70.0f;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("GPU HOT 86C", a.text);
  v.health.gpu_temp_c = 72.0f;
  v.health.zone_temp_c = 91.0f;
  a = alerts::top(v);
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, a.level);
  TEST_ASSERT_EQUAL_STRING("ZONE HOT 91C", a.text);
  // Neither dump ever prints a raw "nan".
  pages::overview(g, v);
  TEST_ASSERT_TRUE_MESSAGE(g.dump().find("nan") == std::string::npos, g.dump().c_str());
  v.state = ServerState::STUCK;
  pages::overview(g, v);
  TEST_ASSERT_TRUE_MESSAGE(g.dump().find("nan") == std::string::npos, g.dump().c_str());
}

// The TG heartbeat cycles through the six block glyphs while the server
// generates or prefills; column 4 stays blank for any other activity.
static void test_tg_heartbeat() {
  static const uint32_t TABLE[6] = {0x2581, 0x2583, 0x2585, 0x2587, 0x2585, 0x2583};
  View v = demoView();
  v.activity = Activity::GENERATING;
  for (int frame = 0; frame <= 5; frame++) {
    widgets::setAnimFrame((uint8_t)frame);
    Grid g;
    pages::overview(g, v);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(TABLE[frame], g.at(4, 5).ch, "heartbeat frame");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::DECODE, g.at(4, 5).fg, "heartbeat colour");
  }
  // Frame 6 wraps to the first glyph.
  widgets::setAnimFrame(6);
  Grid g;
  pages::overview(g, v);
  TEST_ASSERT_EQUAL_UINT32(TABLE[0], g.at(4, 5).ch);
  // Prefilling draws the same cycle in the prefill colour.
  v.activity = Activity::PREFILLING;
  widgets::setAnimFrame(0);
  pages::overview(g, v);
  TEST_ASSERT_EQUAL_UINT32(TABLE[0], g.at(4, 5).ch);
  TEST_ASSERT_EQUAL_UINT8(theme::PREFILL, g.at(4, 5).fg);
  // Any other activity: nothing in column 4.
  v.activity = Activity::IDLE;
  pages::overview(g, v);
  TEST_ASSERT_EQUAL_CHAR(' ', g.at(4, 5).ch);
  widgets::setAnimFrame(0);
}

// The KV row marks the peak with a bold "│" over the bar when the peak is
// above the live fill; nothing is marked when peak == kv_pct.
static void test_kv_peak_marker() {
  View v = demoView();
  v.kv_pct = 0;
  for (int i = 0; i < RING_LEN; i++) v.kv_hist[i] = 0;
  v.kv_hist[20] = 12.6f;  // like test_kv_row_and_graphs_peak
  Grid g;
  pages::overview(g, v);
  // The bar starts at col 2 + 8 ("KV 0.0% ") and is clamped to 3..16 wide;
  // search past its end too, ignoring the box borders at cols 0 and 47.
  int marks = 0;
  for (int c = 3; c <= 46; c++) {
    if (g.at(c, 9).ch == 0x2502) {
      TEST_ASSERT_EQUAL_UINT8(widgets::fillRole(12.6f), g.at(c, 9).fg);
      TEST_ASSERT_EQUAL_UINT8(ATTR_BOLD, g.at(c, 9).attr);
      marks++;
    }
  }
  TEST_ASSERT_EQUAL_INT(1, marks);
  // peak == kv_pct (demoView unchanged): no marker inside the box.
  Grid g2;
  pages::overview(g2, demoView());
  for (int c = 3; c <= 46; c++)
    TEST_ASSERT_NOT_EQUAL_MESSAGE((uint32_t)0x2502, g2.at(c, 9).ch, "no peak mark when peak == kv_pct");
}

// A WARN-level alert is drawn in the theme's warning colour (the synthetic
// alert also covers levels no current rule produces).
static void test_alert_warn_colour() {
  Grid g;
  const alerts::Alert warn = alerts::alertForTest(alerts::WARN, demoView());
  TEST_ASSERT_EQUAL_UINT8(alerts::WARN, warn.level);
  pages::chrome(g, demoView(), &warn);
  const int width = utf8Columns(warn.text);
  const int start = widgets::CONTENT_COL + (widgets::CONTENT_END - widgets::CONTENT_COL - width) / 2;
  for (int i = 0; i < width; i++) {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::ALERT_WARN_FG, g.at(start + i, 1).fg, warn.text);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(ATTR_BOLD, g.at(start + i, 1).attr, warn.text);
  }
  // The rest of the row stays blank, and the level mapping is right: a CRIT
  // alert goes to the bad colour.
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::BG, g.at(start + width, 1).fg, warn.text);
  const alerts::Alert crit = alerts::alertForTest(alerts::CRIT, demoView());
  Grid g2;
  pages::chrome(g2, demoView(), &crit);
  const int start2 = widgets::CONTENT_COL + (widgets::CONTENT_END - widgets::CONTENT_COL - width) / 2;
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::ALERT_CRIT_FG, g2.at(start2, 1).fg, crit.text);
}

// Gesture classification thresholds (touch_gt911.h): taps are short still
// presses; swipes need ≥60 px of dominant horizontal travel within 600 ms.
static void test_gesture_classify() {
  using touch::Gesture;
  TEST_ASSERT_TRUE(touch::classify(3, 2, 120) == Gesture::TAP);
  TEST_ASSERT_TRUE(touch::classify(-80, 10, 300) == Gesture::SWIPE_LEFT);
  TEST_ASSERT_TRUE(touch::classify(90, -20, 300) == Gesture::SWIPE_RIGHT);
  TEST_ASSERT_TRUE(touch::classify(10, 90, 300) == Gesture::NONE);     // vertical
  TEST_ASSERT_TRUE(touch::classify(70, 60, 300) == Gesture::NONE);     // diagonal, not > 1.5×
  TEST_ASSERT_TRUE(touch::classify(50, 0, 300) == Gesture::NONE);      // too short
  TEST_ASSERT_TRUE(touch::classify(80, 0, 700) == Gesture::NONE);      // too slow
  TEST_ASSERT_TRUE(touch::classify(2, 2, 900) == Gesture::NONE);       // long still press
  TEST_ASSERT_TRUE(touch::classify(60, 40, 300) == Gesture::SWIPE_RIGHT);  // exact threshold
  TEST_ASSERT_TRUE(touch::classify(60, 41, 300) == Gesture::NONE);
}

// Page cycling (nav.h): SWIPE steps through the CYCLE pages (wrapping,
// skipping unavailable ones; OVERVIEW always available); SETTINGS is not in
// the cycle. cycleDots draws one ●/○ per available CYCLE page.
static void test_page_cycle() {
  using pages::Page;
  TEST_ASSERT_TRUE(pages::cycleStep(Page::OVERVIEW, 1, pages::ALL_PAGES) == Page::GRAPHS);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::OVERVIEW, -1, pages::ALL_PAGES) == Page::MODELS);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::MODELS, 1, pages::ALL_PAGES) == Page::OVERVIEW);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::SETTINGS, 1, pages::ALL_PAGES) == Page::OVERVIEW);
  const uint8_t avail = pages::pageBit(Page::GRAPHS) | pages::pageBit(Page::MODELS);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::OVERVIEW, 1, avail) == Page::GRAPHS);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::GRAPHS, 1, avail) == Page::MODELS);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::MODELS, 1, avail) == Page::OVERVIEW);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::OVERVIEW, -1, avail) == Page::MODELS);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::OVERVIEW, 1, 0) == Page::OVERVIEW);
  TEST_ASSERT_TRUE(pages::cycleStep(Page::GRAPHS, 1, 0) == Page::OVERVIEW);
  char dots[32];  // 7 dots × 3 bytes + NUL
  TEST_ASSERT_EQUAL_INT(7, pages::cycleDots(Page::GRAPHS, pages::ALL_PAGES, dots, sizeof(dots)));
  TEST_ASSERT_EQUAL_STRING("\xE2\x97\x8B\xE2\x97\x8F\xE2\x97\x8B\xE2\x97\x8B\xE2\x97\x8B\xE2\x97\x8B\xE2\x97\x8B", dots);
  TEST_ASSERT_EQUAL_INT(2, pages::cycleDots(Page::OVERVIEW, pages::pageBit(Page::GRAPHS), dots, sizeof(dots)));
  TEST_ASSERT_EQUAL_STRING("\xE2\x97\x8F\xE2\x97\x8B", dots);
  char small[6];  // never overflows: stops with room for glyph + NUL
  pages::cycleDots(Page::GRAPHS, pages::ALL_PAGES, small, sizeof(small));
  TEST_ASSERT_TRUE(strlen(small) < 6);
}

// The footer's page dots and "tap: <next>" hint: every row stays 48 columns on every
// dashboard page, for every mask, with 1 and 2 servers and long status text.
static void test_footer_dots_fit_every_page() {
  using pages::Page;
  const uint8_t masks[] = {pages::pageBit(Page::OVERVIEW), pages::ALL_PAGES,
                           (uint8_t)(pages::pageBit(Page::GRAPHS) | pages::pageBit(Page::HEALTH)),
                           pages::pageBit(Page::HEALTH) | pages::pageBit(Page::MODELS), 0};
  for (uint8_t mask : masks) {
    pages::setCycleMask(mask);
    for (int servers : {1, 2}) {
      for (bool health : {false, true}) {
        for (const char* status : {"poll 2s \xC2\xB7 ok 0.4s ago", "no data", "connect failed: connection refused by host 192.168.100.200"}) {
          View v = health ? demoHealthView() : demoView();
          v.server_count = (uint8_t)servers;
          snprintf(v.status, sizeof v.status, "%s", status);
          for (Page p : {Page::OVERVIEW, Page::GRAPHS, Page::HEALTH}) {
            const std::string d = render(p, v);
            assert48x20(d);
            TEST_ASSERT_TRUE(d.find("nan") == std::string::npos);
            // The last row is the footer: its ≡ notch stays first.
            const std::string foot = d.substr(d.rfind('\n', d.size() - 2) + 1);
            TEST_ASSERT_TRUE_MESSAGE(foot.find("\xE2\x89\xA1") != std::string::npos, foot.c_str());
          }
        }
      }
    }
  }
  pages::setCycleMask(pages::pageBit(Page::OVERVIEW) | pages::pageBit(Page::GRAPHS) | pages::pageBit(Page::HEALTH));
}

// Dots follow the mask: one per page, the filled one is the page shown; the hint names the
// page a tap opens (a hidden page is skipped); one lone dot draws nothing.
static void test_footer_dots_follow_cycle() {
  using pages::Page;
  const std::string hollow = "\xE2\x97\x8B", solid = "\xE2\x97\x8F";
  pages::setCycleMask(pages::pageBit(Page::GRAPHS) | pages::pageBit(Page::HEALTH) | pages::pageBit(Page::MODELS));
  View v = demoHealthView();  // health enabled
  std::string d = render(Page::GRAPHS, v);
  TEST_ASSERT_TRUE_MESSAGE(d.find(hollow + solid + hollow + hollow + "\xE2\x94\x80") != std::string::npos, d.c_str());  // ○●○○
  TEST_ASSERT_TRUE_MESSAGE(d.find("\xE2\x94\x98health\xE2\x94\x94") != std::string::npos, d.c_str());
  // Health hidden by the view (no health_host): the dot and the hint skip it, on to Models.
  d = render(Page::GRAPHS, demoView());
  TEST_ASSERT_TRUE_MESSAGE(d.find(hollow + solid + hollow + "\xE2\x94\x80") != std::string::npos, d.c_str());  // ○●○
  TEST_ASSERT_TRUE_MESSAGE(d.find("\xE2\x94\x98models\xE2\x94\x94") != std::string::npos, d.c_str());
  // Only Overview left: one dot says nothing, so none is drawn.
  pages::setCycleMask(pages::pageBit(Page::OVERVIEW));
  d = render(Page::OVERVIEW, demoView());
  TEST_ASSERT_TRUE(d.find(solid) == std::string::npos && d.find(hollow) == std::string::npos);
  pages::setCycleMask(pages::pageBit(Page::OVERVIEW) | pages::pageBit(Page::GRAPHS) | pages::pageBit(Page::HEALTH));
}

// The footer's dots and hint colours: filled dot bright, others dim.
static void test_footer_dot_colours() {
  Grid g;
  pages::overview(g, demoView());  // default mask, no health: ●○ on row 19
  int solid = -1;
  for (int c = 0; c < GRID_COLS; c++)
    if (g.at(c, 19).ch == 0x25CF) solid = c;
  TEST_ASSERT_TRUE(solid > 0);
  TEST_ASSERT_EQUAL_UINT8(theme::TITLE, g.at(solid, 19).fg);
  TEST_ASSERT_EQUAL_UINT32(0x25CB, g.at(solid + 1, 19).ch);
  TEST_ASSERT_EQUAL_UINT8(theme::DIM, g.at(solid + 1, 19).fg);
}

// Quick-home zone, press feedback and the backlight ramp (all pure helpers).
static void test_home_press_and_ramp() {
  // "╭─┐SYSTEM-D┌" is columns 0-11 of row 0 and nothing else.
  TEST_ASSERT_TRUE(pages::isHomeCorner(5, 5));
  TEST_ASSERT_TRUE(pages::isHomeCorner(119, 23));
  TEST_ASSERT_FALSE(pages::isHomeCorner(120, 5));
  TEST_ASSERT_FALSE(pages::isHomeCorner(5, 24));
  TEST_ASSERT_FALSE(pages::isSettingsCorner(5, 5));  // the two corners never overlap

  // Hold-home: 700 ms to under 2200 ms, still, any page but Overview.
  const auto hh = [](pages::Page p, uint32_t ms, int mv) { return pages::isHomeHold(p, ms, mv, 700, 2200, 24); };
  TEST_ASSERT_TRUE(hh(pages::Page::AGENTS, 700, 0));
  TEST_ASSERT_TRUE(hh(pages::Page::MODELS, 2199, 23));
  TEST_ASSERT_FALSE(hh(pages::Page::AGENTS, 699, 0));   // a tap or slow tap
  TEST_ASSERT_FALSE(hh(pages::Page::AGENTS, 2200, 0));  // screen-off hold
  TEST_ASSERT_FALSE(hh(pages::Page::KEYS, 1000, 24));   // a drag
  TEST_ASSERT_FALSE(hh(pages::Page::OVERVIEW, 1000, 0));

  // pressRun inverts the button under the finger and nothing else.
  Grid g;
  g.text(3, 5, "STOP ALL", theme::BG, ATTR_BOLD);
  g.shade(3, 5, 8, theme::STATE_WAIT);
  g.text(20, 5, "other", theme::VALUE);
  TEST_ASSERT_TRUE(pages::pressRun(g, 6, 5));
  TEST_ASSERT_EQUAL_UINT8(theme::STATE_WAIT, g.at(3, 5).fg);  // swapped
  TEST_ASSERT_EQUAL_UINT8(theme::BG, g.at(3, 5).bg);
  TEST_ASSERT_EQUAL_UINT32('S', g.at(3, 5).ch);
  TEST_ASSERT_EQUAL_UINT8(theme::VALUE, g.at(20, 5).fg);      // the other text is untouched
  TEST_ASSERT_EQUAL_UINT8(theme::BG, g.at(20, 5).bg);
  Grid h;
  h.text(3, 5, "plain", theme::VALUE);
  TEST_ASSERT_FALSE(pages::pressRun(h, 30, 5));  // empty cell: no feedback
  TEST_ASSERT_TRUE(pages::pressRun(h, 4, 5));
  TEST_ASSERT_EQUAL_UINT8(theme::BG, h.at(4, 5).fg);
  TEST_ASSERT_EQUAL_UINT8(theme::VALUE, h.at(4, 5).bg);
  TEST_ASSERT_FALSE(pages::pressRun(h, 0, 5));    // the box border never counts
  TEST_ASSERT_FALSE(pages::pressRun(h, 47, 5));

  // Backlight ramp: linear, exact at both ends, clamped past the end, either direction.
  TEST_ASSERT_EQUAL_UINT8(0, backlight::rampLevel(0, 200, 0, 250));
  TEST_ASSERT_EQUAL_UINT8(100, backlight::rampLevel(0, 200, 125, 250));
  TEST_ASSERT_EQUAL_UINT8(200, backlight::rampLevel(0, 200, 250, 250));
  TEST_ASSERT_EQUAL_UINT8(200, backlight::rampLevel(0, 200, 9999, 250));
  TEST_ASSERT_EQUAL_UINT8(150, backlight::rampLevel(200, 100, 125, 250));
  TEST_ASSERT_EQUAL_UINT8(0, backlight::rampLevel(47, 0, 250, 250));
  TEST_ASSERT_TRUE(backlight::FADE_MS >= 200 && backlight::FADE_MS <= 300);
}

// Quick-home button on the bridge pages (nav.h): the tap zone and the drawn " HOME ".
static void test_home_button() {
  // The zone is hit on every page that shows the button.
  for (auto p : {pages::Page::AGENTS, pages::Page::KEYS, pages::Page::ASK, pages::Page::MODELS}) {
    TEST_ASSERT_TRUE(pages::homeButtonShown(p, false));
    TEST_ASSERT_TRUE(pages::isHomeButton(p, false, 40, 440));
    TEST_ASSERT_TRUE(pages::isHomeButton(p, false, 103, 479));
    TEST_ASSERT_TRUE(pages::isHomeButton(p, false, 36, 436));
    // Just outside each edge: left of x0, at x1 (exclusive), above y0.
    TEST_ASSERT_FALSE(pages::isHomeButton(p, false, 35, 450));
    TEST_ASSERT_FALSE(pages::isHomeButton(p, false, 104, 450));
    TEST_ASSERT_FALSE(pages::isHomeButton(p, false, 70, 435));
  }

  // No button on the pages without one, and none while a sub-view covers the row.
  TEST_ASSERT_FALSE(pages::homeButtonShown(pages::Page::OVERVIEW, false));
  TEST_ASSERT_FALSE(pages::homeButtonShown(pages::Page::SETTINGS, false));
  TEST_ASSERT_FALSE(pages::homeButtonShown(pages::Page::GRAPHS, false));
  TEST_ASSERT_FALSE(pages::homeButtonShown(pages::Page::HEALTH, false));
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::OVERVIEW, false, 70, 460));
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::SETTINGS, false, 70, 460));
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::GRAPHS, false, 70, 460));
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::HEALTH, false, 70, 460));
  TEST_ASSERT_FALSE(pages::homeButtonShown(pages::Page::AGENTS, true));
  TEST_ASSERT_FALSE(pages::homeButtonShown(pages::Page::ASK, true));
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::AGENTS, true, 70, 460));
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::ASK, true, 70, 460));

  // Comfortably tappable: at least 44 px on both axes, and clear of the tile rows.
  TEST_ASSERT_TRUE(pages::HOME_X1 - pages::HOME_X0 >= 44);
  TEST_ASSERT_TRUE(480 - pages::HOME_Y0 >= 44);
  TEST_ASSERT_FALSE(pages::isHomeButton(pages::Page::AGENTS, false, 70, 431));  // a tile row above

  // drawHomeButton puts 'H' one cell into the run and shades the whole span.
  Grid g;
  pages::drawHomeButton(g);
  TEST_ASSERT_EQUAL_UINT32('H', g.at(pages::HOME_COL + 1, pages::HOME_ROW).ch);
  TEST_ASSERT_EQUAL_UINT8(theme::TITLE, g.at(pages::HOME_COL, pages::HOME_ROW).bg);
}

// Agents grid: the strip's top row is a lower-half block so a gap separates it from the last
// tile row; the hit rows stay 16-17 (rows 16 and 17 both still hit the buttons).
static void test_agents_strip_separation() {
  AgentsView v;
  std::string body;
  for (int i = 0; i < AGENT_TILES; i++) {
    char l[64];
    snprintf(l, sizeof l, "key%05d|%c|pi|n%d||%d||||\n", i, i == 3 ? 'D' : i == 7 ? 'W' : 'Q', i, i * 30);
    body += l;
  }
  TEST_ASSERT_EQUAL(AGENT_TILES, pa(body.c_str(), v));
  Grid g;
  pages::agents(g, v, "3:04 PM");
  for (int c : {1, 5, 10, 13, 22}) {
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0x2584, g.at(c, 16).ch, "half block on the strip's top row");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(theme::BG, g.at(c, 16).bg, "gap above it is plain background");
  }
  TEST_ASSERT_EQUAL_UINT8(theme::BG, g.at(0, 16).bg);   // outside the buttons nothing changes
  TEST_ASSERT_EQUAL_UINT8(theme::BG, g.at(11, 16).bg);
  // The last tile row (15) still ends in its state bar, one row above the strip's half block.
  TEST_ASSERT_NOT_EQUAL((uint8_t)theme::BG, g.at(5, 15).bg);
  // Hit-testing is unchanged: the whole of rows 16 and 17 is the button.
  TEST_ASSERT_EQUAL_STRING("new", agentsHit(60, 16 * 24, v).action);
  TEST_ASSERT_EQUAL_STRING("new", agentsHit(60, 17 * 24 + 23, v).action);
  TEST_ASSERT_EQUAL(AgentsHit::OPEN, agentsHit(60, 15 * 24 + 23, v).kind);  // row 15 is still a tile
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_overview_matches_golden);
  RUN_TEST(test_graphs_matches_golden);
  RUN_TEST(test_every_row_is_48_columns);
  RUN_TEST(test_empty_view_says_no_data);
  RUN_TEST(test_kv_row_and_graphs_peak);
  RUN_TEST(test_overview_stuck_band_and_dash_cells);
  RUN_TEST(test_overview_streams_count_title);

  RUN_TEST(test_settings_screen);
  RUN_TEST(test_settings_refresh_next);
  RUN_TEST(test_brightness_duty);
  RUN_TEST(test_pixel_sparkline);
  RUN_TEST(test_themes_and_hits);
  RUN_TEST(test_brand_is_red_in_every_theme);
  RUN_TEST(test_paused_header_in_every_theme);
  RUN_TEST(test_state_colours_in_every_theme);
  RUN_TEST(test_state_emphasis);
  RUN_TEST(test_settings_theme_sections);
  RUN_TEST(test_settings_preview_state_colours);
  RUN_TEST(test_wifi_bar_colours);
  RUN_TEST(test_agents_grid);
  RUN_TEST(test_agent_tile_labels);
  RUN_TEST(test_agents_age_bulk_confirm);
  RUN_TEST(test_agents_alert);
  RUN_TEST(test_agents_animation);
  RUN_TEST(test_agents_sprites);
  RUN_TEST(test_agents_pages_filter_queue);
  RUN_TEST(test_agents_answer_flow);
  RUN_TEST(test_sprite_palette);
  RUN_TEST(test_night_brightness);
  RUN_TEST(test_agents_text_parse);
  RUN_TEST(test_agents_presets_parse);
  RUN_TEST(test_ota_helpers);
  RUN_TEST(test_agents_usage);
  RUN_TEST(test_agents_detail_layout);
  RUN_TEST(test_agents_presets_page);
  RUN_TEST(test_agents_truncation_show_guard);
  RUN_TEST(test_agents_cut_label_and_retry);
  RUN_TEST(test_agents_long_labels);
  RUN_TEST(test_agents_reply_flag_and_two_taps);
  RUN_TEST(test_agents_clock_off);
  RUN_TEST(test_keys_parse);
  RUN_TEST(test_keys_hit_confirm_guard);
  RUN_TEST(test_keys_page);
  RUN_TEST(test_models_parse);
  RUN_TEST(test_models_parse_fuzz);
  RUN_TEST(test_models_widest_row);
  RUN_TEST(test_models_hit_confirm);
  RUN_TEST(test_models_page);
  RUN_TEST(test_models_agents_and_poll);
  RUN_TEST(test_swap_parse);
  RUN_TEST(test_swap_logic);
  RUN_TEST(test_swap_page);
  RUN_TEST(test_agents_readability);
  RUN_TEST(test_health_page_layout_and_colours);
  RUN_TEST(test_health_page_discrete_vram_and_alerts);
  RUN_TEST(test_health_page_widest_values);
  RUN_TEST(test_overview_health_badge_only_when_enabled);
  RUN_TEST(test_ask_result_and_hits);
  RUN_TEST(test_ask_page_draws);
  RUN_TEST(test_alert_band);
  RUN_TEST(test_alert_stuck_and_hot_rules);
  RUN_TEST(test_alert_warn_colour);
  RUN_TEST(test_gesture_classify);
  RUN_TEST(test_page_cycle);
  RUN_TEST(test_alert_band_numbers);
  RUN_TEST(test_tg_heartbeat);
  RUN_TEST(test_kv_peak_marker);
  RUN_TEST(test_footer_dots_fit_every_page);
  RUN_TEST(test_footer_dots_follow_cycle);
  RUN_TEST(test_footer_dot_colours);
  RUN_TEST(test_home_press_and_ramp);
  RUN_TEST(test_home_button);
  RUN_TEST(test_agents_strip_separation);
  return UNITY_END();
}
