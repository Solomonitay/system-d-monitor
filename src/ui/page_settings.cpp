// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Settings screen (SPEC.md §7.3): refresh rate, brightness and theme picker.
// Opened by tapping the ≡ notch in the bottom-left corner of the dashboard.
//
//   ╭─┐Settings┌────────────────────────┐v0.1┌─╮
//   │ Refresh     ‹         2 s          ›        │   tap left / right half
//   │ Brightness  ‹        100%          ›        │   tap left / right half
//   │ TG 101.3 · PP 3,354 · KV ██░ · OK STALE DOWN │   live preview
//   ╰─────────────────────────────────────────────╯
//   ╭─┐Original themes┌────────────────────┐1/3┌─╮   one section per page run
//   │ ▶SYSTEM-D             everforest-dark-medium │   12 rows × 2 columns
//   │ …                                            │
//   │ ‹ prev           done            next ›      │
//   ╰─┘≡└─┘tap a theme to apply└───────────────────╯
//
// With an interface choice (Settings::ui), row 4 holds an Interface stepper
// (classic / tiled) instead of the box's bottom edge, and the theme box's top
// edge joins it (├ … ┤); every other row is unchanged.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fmt.h"
#include "nav.h"
#include "pages.h"
#include "widgets.h"

namespace pages {

using namespace widgets;

namespace {
constexpr int REFRESH_ROW = 1, BRIGHT_ROW = 2, PREVIEW_ROW = 3, UI_ROW = 4;
constexpr int LIST_TOP = 6;     // first theme row
constexpr int LIST_ROWS = 12;
constexpr int NAV_ROW = 18;
static_assert(LIST_TOP + LIST_ROWS == NAV_ROW && THEMES_PER_PAGE == 2 * LIST_ROWS, "settings layout");
constexpr int COL_W = 22;       // per theme column
constexpr int ARROW_PREV_COL = 14;  // ‹, left half (x 140)
constexpr int ARROW_NEXT_COL = 33;  // ›, right half (x 330)
const char* SEP = " \xC2\xB7 ";

// "▶name": the marker sits in the gap before the name, so names get 21 columns.
void themeCell(Grid& g, int row, int col, int index, bool current) {
  const theme::Theme& t = theme::get(index);
  char name[32];
  const int room = COL_W - 1;
  if ((int)strlen(t.name) > room) snprintf(name, sizeof name, "%.*s\xE2\x80\xA6", room - 1, t.name);
  else snprintf(name, sizeof name, "%s", t.name);
  if (current) g.put(col, row, 0x25B6, theme::TITLE);  // ▶
  g.text(col + 1, row, name, current ? theme::TITLE : theme::VALUE, current ? ATTR_BOLD : ATTR_NONE);
}

// "Label  ‹  value  ›": ‹ sits in the left half and › in the right half,
// matching the tap zones (settingsHit): left half = less, right half = more.
// An arrow at the end of its range is dim (like prev/next below): the tap does nothing there.
void stepper(Grid& g, int row, const char* label, const char* value, bool has_prev, bool has_next) {
  g.text(CONTENT_COL, row, label, theme::LABEL);
  g.put(ARROW_PREV_COL, row, 0x2039, has_prev ? theme::TITLE : theme::DIM, ATTR_BOLD);  // ‹
  g.text(GRID_COLS / 2 - utf8Columns(value) / 2, row, value, theme::VALUE, ATTR_BOLD);
  g.put(ARROW_NEXT_COL, row, 0x203A, has_next ? theme::TITLE : theme::DIM, ATTR_BOLD);  // ›
}
}  // namespace

int pollStep(uint32_t poll_ms, int dir) {
  int i = 0;
  while (i < POLL_OPTION_COUNT && POLL_OPTIONS_MS[i] < poll_ms) i++;
  // A value between two options (config.h, an old save) steps to the option beyond it, not past it.
  const bool exact = i < POLL_OPTION_COUNT && POLL_OPTIONS_MS[i] == poll_ms;
  return dir > 0 ? (exact ? i + 1 : i) : i - 1;
}

bool settingsPress(Grid& g, int x, int y, const Settings& s) {
  const SettingsHit h = settingsHit(x, y, s);
  const bool poll = h.kind == SettingsHit::POLL_PREV || h.kind == SettingsHit::POLL_NEXT;
  const bool ui = h.kind == SettingsHit::UI_PREV || h.kind == SettingsHit::UI_NEXT;
  if (!poll && !ui && h.kind != SettingsHit::BRIGHT_PREV && h.kind != SettingsHit::BRIGHT_NEXT) return false;
  const int col = h.kind == SettingsHit::POLL_PREV || h.kind == SettingsHit::BRIGHT_PREV || h.kind == SettingsHit::UI_PREV
                      ? ARROW_PREV_COL : ARROW_NEXT_COL;
  pressSpan(g, poll ? REFRESH_ROW : ui ? UI_ROW : BRIGHT_ROW, col - 1, col + 1);  // the whole half is the button: flash its arrow
  return true;
}

const uint32_t POLL_OPTIONS_MS[POLL_OPTION_COUNT] = {1000, 2000, 3000, 5000, 10000, 30000};
// 5 % steps from 60 %: below that the panel is too dark to read (user).
const uint8_t BRIGHTNESS_OPTIONS_PCT[BRIGHTNESS_OPTION_COUNT] = {60, 65, 70, 75, 80, 85, 90, 95, 100};

uint8_t brightnessDuty(int pct) {
  if (pct <= 0) return 0;
  if (pct >= 100) return 255;
  // CIE 1976: L* → relative luminance Y.
  const double l = pct, y = l > 8 ? pow((l + 16) / 116, 3) : l / 903.3;
  const long duty = lround(y * 255);
  return (uint8_t)(duty < 1 ? 1 : duty);
}

uint8_t nightBrightness(uint8_t user_pct, int hour, bool touched, int start_h, int end_h, uint8_t cap_pct) {
  const bool night = start_h < end_h ? hour >= start_h && hour < end_h : hour >= start_h || hour < end_h;
  return hour < 0 || start_h == end_h || touched || !night || user_pct < cap_pct ? user_pct : cap_pct;
}

namespace {
int sectionPages(int s) { return (theme::section(s).count + THEMES_PER_PAGE - 1) / THEMES_PER_PAGE; }
int firstPage(int s) {
  int p = 0;
  for (int i = 0; i < s; i++) p += sectionPages(i);
  return p;
}
}  // namespace

int themePages() { return firstPage(theme::sectionCount()); }

int themePageSection(int list_page) {
  for (int s = 0; s < theme::sectionCount(); s++)
    if (list_page < firstPage(s + 1)) return s;
  return theme::sectionCount() - 1;
}

int themePageOf(int theme_index) {
  const int s = theme::sectionOf(theme_index);
  return firstPage(s) + (theme_index - theme::section(s).first) / THEMES_PER_PAGE;
}

int themeAt(int list_page, int slot) {
  const int s = themePageSection(list_page);
  const theme::Section& sec = theme::section(s);
  const int k = (list_page - firstPage(s)) * THEMES_PER_PAGE + slot;
  return slot >= 0 && slot < THEMES_PER_PAGE && k < sec.count ? sec.first + k : -1;
}

void settings(Grid& g, const Settings& s) {
  g.clear();
  const uint8_t box = theme::BORDER, list_box = theme::BOX2;

  boxTop(g, 0, box, "Settings", s.version);
  char value[16];
  boxRow(g, REFRESH_ROW, box);
  snprintf(value, sizeof value, "%u s", (unsigned)(s.poll_ms / 1000));
  stepper(g, REFRESH_ROW, "Refresh", value, s.poll_ms > POLL_OPTIONS_MS[0], s.poll_ms < POLL_OPTIONS_MS[POLL_OPTION_COUNT - 1]);
  boxRow(g, BRIGHT_ROW, box);
  snprintf(value, sizeof value, "%u%%", (unsigned)s.brightness_pct);
  stepper(g, BRIGHT_ROW, "Brightness", value, s.brightness_pct > BRIGHTNESS_OPTIONS_PCT[0],
          s.brightness_pct < BRIGHTNESS_OPTIONS_PCT[BRIGHTNESS_OPTION_COUNT - 1]);
  // Live preview of the current theme's roles. The three state words use
  // the fixed state colours (green, orange, red) and badges, as in the header.
  boxRow(g, PREVIEW_ROW, box);
  {
    // "TG 101.3 · PP 3,354 · KV ██░ · OK STALE DOWN" (exactly 44 columns)
    Writer w(g, PREVIEW_ROW, CONTENT_COL);
    w.put("TG ", theme::DECODE, ATTR_BOLD).put("101.3", theme::DECODE).put(SEP, theme::DIM);
    w.put("PP ", theme::PREFILL, ATTR_BOLD).put("3,354", theme::PREFILL).put(SEP, theme::DIM);
    w.put("KV ", theme::LABEL);
    bar(g, w.col(), PREVIEW_ROW, 3, 50, theme::GOOD);
    w.to(w.col() + 3).put(SEP, theme::DIM).put("OK", theme::STATE_OK, ATTR_BOLD).put(" ", theme::BG);
    w.put("STALE", theme::STATE_WAIT, ATTR_BOLD).put(" ", theme::BG).put("DOWN", theme::STATE_BAD, ATTR_BOLD);    // … each as its badge, as in the header (plain text in the btop themes).
    const int ok = w.col() - 13;  // "OK STALE DOWN"
    stateBadge(g, ok, PREVIEW_ROW, 2, theme::STATE_OK);
    stateBadge(g, ok + 3, PREVIEW_ROW, 5, theme::STATE_WAIT);
    stateBadge(g, ok + 9, PREVIEW_ROW, 4, theme::STATE_BAD);
  }
  if (s.ui) {  // Interface: classic ‹ › tiled, in place of the box's bottom edge
    boxRow(g, UI_ROW, box);
    const bool tiled = !strcmp(s.ui, "tiled");
    stepper(g, UI_ROW, "Interface", s.ui, tiled, !tiled);
  } else {
    boxBottom(g, PREVIEW_ROW + 1, box);
  }

  // One section per page run: "Original themes" (this fork's), then
  // "btop themes" (SYSTEM-D + btop's). The box is titled by its section;
  // prev / next name the section they cross into.
  char title[32], pages_label[24];
  const int sec = themePageSection(s.list_page);
  snprintf(title, sizeof title, "%s themes", theme::section(sec).name);
  snprintf(pages_label, sizeof pages_label, "%d/%d", s.list_page + 1, themePages());
  boxTop(g, LIST_TOP - 1, list_box, title, pages_label);
  if (s.ui) {  // joined to the box above, which has no bottom edge now
    g.put(0, LIST_TOP - 1, 0x251C, list_box);              // ├
    g.put(GRID_COLS - 1, LIST_TOP - 1, 0x2524, list_box);  // ┤
  }
  for (int r = 0; r < LIST_ROWS; r++) {
    boxRow(g, LIST_TOP + r, list_box);
    for (int c = 0; c < 2; c++) {
      const int i = themeAt(s.list_page, c * LIST_ROWS + r);
      if (i >= 0) themeCell(g, LIST_TOP + r, CONTENT_COL + c * COL_W, i, i == s.theme);
    }
  }
  boxRow(g, NAV_ROW, list_box);
  const bool has_prev = s.list_page > 0, has_next = s.list_page + 1 < themePages();
  char prev[24] = "\xE2\x80\xB9 prev", next[24] = "next \xE2\x80\xBA";
  if (has_prev && themePageSection(s.list_page - 1) != sec)
    snprintf(prev, sizeof prev, "\xE2\x80\xB9 %s", theme::section(sec - 1).name);
  if (has_next && themePageSection(s.list_page + 1) != sec)
    snprintf(next, sizeof next, "%s \xE2\x80\xBA", theme::section(sec + 1).name);
  g.text(CONTENT_COL, NAV_ROW, prev, has_prev ? theme::TITLE : theme::DIM, ATTR_BOLD);
  g.text(21, NAV_ROW, "done", theme::TITLE, ATTR_BOLD);
  g.textRight(CONTENT_END, NAV_ROW, next, has_next ? theme::TITLE : theme::DIM, ATTR_BOLD);

  int col = edgeStart(g, GRID_ROWS - 1, Edge::BOTTOM, list_box);
  col = notch(g, GRID_ROWS - 1, col, Edge::BOTTOM, list_box, "\xE2\x89\xA1", theme::TITLE, ATTR_BOLD);
  g.put(col++, GRID_ROWS - 1, 0x2500, list_box);
  col = notch(g, GRID_ROWS - 1, col, Edge::BOTTOM, list_box, "tap a theme to apply", theme::DIM);
  edgeEnd(g, GRID_ROWS - 1, col, Edge::BOTTOM, list_box);
}

SettingsHit settingsHit(int x, int y, const Settings& s) {
  const int row = y / CELL_PX_H, w = GRID_PX_W;
  // The Settings box is split between the two steppers so both are easy to
  // hit: top edge + Refresh (48 px), Brightness + preview + bottom edge
  // (72 px). Left half = ‹, right half = ›.
  if (row <= REFRESH_ROW) return {x < w / 2 ? SettingsHit::POLL_PREV : SettingsHit::POLL_NEXT, 0};
  // With the Interface row: Brightness + preview (48 px), Interface + the joint below it (48 px).
  if (s.ui && (row == UI_ROW || row == LIST_TOP - 1)) return {x < w / 2 ? SettingsHit::UI_PREV : SettingsHit::UI_NEXT, 0};
  if (row < LIST_TOP - 1) return {x < w / 2 ? SettingsHit::BRIGHT_PREV : SettingsHit::BRIGHT_NEXT, 0};
  if (row >= LIST_TOP && row < LIST_TOP + LIST_ROWS) {
    const int i = themeAt(s.list_page, (x >= w / 2 ? LIST_ROWS : 0) + (row - LIST_TOP));
    if (i >= 0) return {SettingsHit::THEME, i};
    return {SettingsHit::NONE, 0};
  }
  // Nav: the nav row and the bottom edge below it (48 px), so a tap that
  // lands a little low still counts. The ≡ corner closes Settings, as it
  // opened them.
  if (row == NAV_ROW || row == GRID_ROWS - 1) {
    if (row == GRID_ROWS - 1 && x < w / 4) return {SettingsHit::DONE, 0};
    if (x < w / 3) return {SettingsHit::PAGE_PREV, 0};
    if (x >= w * 2 / 3) return {SettingsHit::PAGE_NEXT, 0};
    return {SettingsHit::DONE, 0};
  }
  return {SettingsHit::NONE, 0};
}

}  // namespace pages
