// SPDX-License-Identifier: MIT
// The tiled Settings page: Refresh and Brightness steppers, the Interface switch, Done, and the theme
// list as swatches, each drawn in its own theme's colours. The list is paged by section as the classic
// one (pages::themeAt), so both pick the same theme for the same page and slot.
#include <stdio.h>
#include <string.h>

#include "tile/kit.h"
#include "tile/pages.h"

namespace tile {

using namespace kit;

namespace {

constexpr Rect REFRESH{8, 40, 228, 44};
constexpr Rect BRIGHT{244, 40, 228, 44};
constexpr Rect UI_ROW{8, 90, 300, 44};
constexpr Rect UI_CLASSIC{98, 96, 100, 32};
constexpr Rect UI_TILED{202, 96, 100, 32};
constexpr Rect DONE{316, 90, 156, 44};
constexpr Rect LIST_HEAD{8, 140, 464, 28};
constexpr Rect LIST_PREV{8, 140, 64, 28};
constexpr Rect LIST_NEXT{408, 140, 64, 28};
constexpr int SW_COLS = 3, SW_ROWS = 8, SW_W = 149, SW_H = 34, SW_GAP = 8, SW_STEP_Y = 38, SW_Y = 172;
static_assert(SW_COLS * SW_ROWS == pages::THEMES_PER_PAGE, "one swatch per slot of a list page");

// Slot → swatch, column by column (as the classic list).
Rect swatch(int slot) {
  return Rect{(int16_t)(8 + (slot / SW_ROWS) * (SW_W + SW_GAP)), (int16_t)(SW_Y + (slot % SW_ROWS) * SW_STEP_Y), SW_W, SW_H};
}

void pollLabel(uint32_t ms, char* out, size_t n) {
  if (ms % 1000) snprintf(out, n, "%.1f s", ms / 1000.0f);
  else snprintf(out, n, "%u s", (unsigned)(ms / 1000));
}

}  // namespace

namespace kit {
void settingsPage(Ctx& c) {
  if (!c.m.settings) return;
  const pages::Settings& s = *c.m.settings;
  char v[24];
  pollLabel(s.poll_ms, v, sizeof v);
  stepper(c, REFRESH, "Refresh", v, s.poll_ms > pages::POLL_OPTIONS_MS[0],
          s.poll_ms < pages::POLL_OPTIONS_MS[pages::POLL_OPTION_COUNT - 1]);
  snprintf(v, sizeof v, "%u%%", s.brightness_pct);
  stepper(c, BRIGHT, "Brightness", v, s.brightness_pct > pages::BRIGHTNESS_OPTIONS_PCT[0],
          s.brightness_pct < pages::BRIGHTNESS_OPTIONS_PCT[pages::BRIGHTNESS_OPTION_COUNT - 1]);

  // Interface: a two-way switch, the current choice filled.
  c.s.roundRect(UI_ROW, 12, c.p.raised);
  c.s.icon(UI_ROW.x + 10, UI_ROW.y + 6, ICON_LAYOUT, 16, c.p.label);
  c.s.text(UI_ROW.x + 10, UI_ROW.y + 24, F_S, "Interface", c.p.label);
  const bool tiled = s.ui && !strcmp(s.ui, "tiled");
  for (int k = 0; k < 2; k++) {
    const Rect& r = k ? UI_TILED : UI_CLASSIC;
    const bool on = k == (int)tiled;
    const bool down = c.down(r);
    c.s.roundRect(r, 10, down ? c.p.accent : on ? c.p.title : c.p.pane1);
    c.s.textCentre(r.x + r.w / 2, r.y + 7, F_MB, k ? "Tiled" : "Classic", down ? c.p.ink : on ? c.p.bg : c.p.label);
  }
  button(c, DONE, "Done", c.p.accent, c.p.ink, Look::FILL, F_MB);

  // Theme list header: section, version, pager.
  const theme::Section& sec = theme::section(pages::themePageSection(s.list_page));
  const int n_pages = pages::themePages();
  const bool can_prev = s.list_page > 0, can_next = s.list_page + 1 < n_pages;
  for (int k = 0; k < 2; k++) {
    const Rect& r = k ? LIST_NEXT : LIST_PREV;
    const bool can = k ? can_next : can_prev;
    const bool down = can && c.down(r);
    c.s.roundRect(r, 10, down ? c.p.accent : can ? c.p.raised : c.p.pane1);
    c.s.textCentre(r.x + r.w / 2, r.y + 5, F_MB, k ? "\xE2\x80\xBA" : "\xE2\x80\xB9",
                   down ? c.p.ink : can ? c.p.title : mix(c.p.pane1, c.p.dim, 50));
  }
  char head[64];
  snprintf(head, sizeof head, "%s themes  %d/%d", sec.name, s.list_page + 1, n_pages);
  c.s.text(LIST_PREV.right() + 12, LIST_HEAD.y + 5, F_MB, head, c.p.title);
  if (s.version) c.s.textRight(LIST_NEXT.x - 12, LIST_HEAD.y + 7, F_S, s.version, c.p.dim);

  // Swatches: each theme in its own colours; the one in use wears this theme's accent frame.
  for (int slot = 0; slot < pages::THEMES_PER_PAGE; slot++) {
    const int i = pages::themeAt(s.list_page, slot);
    if (i < 0) continue;
    const theme::Theme& t = theme::get(i);
    const uint16_t* rgb = t.rgb565;
    const Rect r = swatch(slot);
    const bool cur = i == s.theme;
    const bool down = c.down(r);
    c.s.roundRect(r, 10, rgb[theme::BG]);
    c.s.frame(r, 10, down || cur ? 3 : 1, down ? c.p.title : cur ? c.p.accent : mix(rgb[theme::BG], rgb[theme::BORDER], 70));
    const uint8_t dots[3] = {theme::DECODE, theme::PREFILL, theme::GOOD};
    for (int k = 0; k < 3; k++)
      c.s.roundRect(Rect{(int16_t)(r.x + 10 + k * 9), (int16_t)(r.y + 13), 8, 8}, 4, rgb[dots[k]]);
    char name[24];
    fit(name, sizeof name, t.name, (r.w - 48) / 7);
    c.s.text(r.x + 40, r.y + 10, cur ? F_SB : F_S, name, rgb[theme::TITLE]);
  }
}
}  // namespace kit

pages::SettingsHit settingsHit(int x, int y, const pages::Settings& s) {
  using H = pages::SettingsHit;
  if (inside(REFRESH, x, y)) return {x < REFRESH.x + REFRESH.w / 2 ? H::POLL_PREV : H::POLL_NEXT, 0};
  if (inside(BRIGHT, x, y)) return {x < BRIGHT.x + BRIGHT.w / 2 ? H::BRIGHT_PREV : H::BRIGHT_NEXT, 0};
  if (s.ui && inside(UI_ROW, x, y)) {
    // The two segments, each with the row's full height; the caption does nothing.
    if (x >= UI_CLASSIC.x && x < UI_CLASSIC.right() + 2) return {H::UI_PREV, 0};
    if (x >= UI_TILED.x - 2 && x < UI_ROW.right()) return {H::UI_NEXT, 0};
    return {H::NONE, 0};
  }
  if (inside(DONE, x, y)) return {H::DONE, 0};
  if (inside(LIST_PREV, x, y)) return {H::PAGE_PREV, 0};
  if (inside(LIST_NEXT, x, y)) return {H::PAGE_NEXT, 0};
  for (int slot = 0; slot < pages::THEMES_PER_PAGE; slot++)
    if (inside(swatch(slot), x, y)) {
      const int i = pages::themeAt(s.list_page, slot);
      return i >= 0 ? pages::SettingsHit{H::THEME, i} : pages::SettingsHit{H::NONE, 0};
    }
  return {H::NONE, 0};
}

}  // namespace tile
