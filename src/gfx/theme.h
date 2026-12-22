// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Colour roles and themes (SPEC.md §6). Grid cells store a Role; the theme
// maps it to RGB565 at blit time, so switching theme is a full repaint with
// no re-layout. The themes are btop's Default + bundled themes
// (https://github.com/aristocratos/btop, Apache-2.0; by aristocratos and the
// theme authors), converted by tools/themes/import_btop.py, plus a few
// original themes of this fork (tools/themes/original_themes.py,
// themes_original.h), which Settings lists in their own "Original" section. The default, "SYSTEM-D", is btop's
// built-in Default palette. Arduino-free.
namespace theme {

enum Role : uint8_t {
  BG,
  BORDER,   // box 1 (btop cpu_box); also the default box colour
  TITLE,
  LABEL,
  VALUE,
  DIM,
  GOOD,
  WARN,
  BAD,
  DECODE,   // TG numbers, sparklines, graphs
  PREFILL,  // PP numbers, graphs
  BOX2,     // btop mem_box
  BOX3,     // btop net_box
  BOX4,     // btop proc_box
  BRAND,    // "SYSTEM-D": the same red in every theme (user request)
  // Server state, the same in every theme (user request, 2026-11-08):
  STATE_OK,    // OK IDLE / BUSY / WARM: green
  STATE_WAIT,  // OK RESTART, CONNECTING, STALE: orange
  STATE_BAD,   // DOWN, NO WIFI, UNKNOWN: red
  // Server-state emphasis (2026-12-20). The header box takes FRAME_* while
  // the server is busy / waiting / failing, and the state word is drawn in
  // BADGE_*_FG on BADGE_*_BG. In the btop themes FRAME_* = BORDER,
  // BADGE_*_FG = STATE_* and BADGE_*_BG = BG, so they look as before; an
  // original theme can light the frame and turn the state word into a filled
  // badge (state colour behind dark ink) so "stuck" reads at a glance.
  FRAME_BUSY,  // header box while OK BUSY
  FRAME_WAIT,  // … while OK RESTART / CONNECTING / STALE
  FRAME_BAD,   // … while DOWN / NO WIFI / UNKNOWN
  BADGE_OK_FG,
  BADGE_OK_BG,
  BADGE_WAIT_FG,
  BADGE_WAIT_BG,
  BADGE_BAD_FG,
  BADGE_BAD_BG,
  // The header's alert band (alerts.h): WARN / BG and BAD / BG in the btop
  // themes; dark ink on the state orange / red in the original ones.
  ALERT_WARN_FG,
  ALERT_WARN_BG,
  ALERT_CRIT_FG,
  ALERT_CRIT_BG,
  // Text on a pill, tile or button filled with a STATE_* colour (Agents,
  // Models, Keys): BG in the btop themes, dark ink in the original ones (so
  // a light theme doesn't put cream text on green). Use inkOn().
  FILL_INK,
  // PAUSED (the engine is down for a planned job): the same blue in every
  // theme, apart from DOWN's red and STUCK's orange. Text on it is FILL_INK.
  STATE_PAUSED,
  ROLE_COUNT
};

struct Theme {
  const char* name;
  uint16_t rgb565[ROLE_COUNT];
};

// btop's built-in Default palette, renamed; used on first boot and for an
// unknown saved name.
constexpr const char* DEFAULT_NAME = "SYSTEM-D";

// Badge roles for a state role (STATE_OK / STATE_WAIT / STATE_BAD).
constexpr uint8_t badgeFg(uint8_t state) {
  return state == STATE_OK ? BADGE_OK_FG : state == STATE_WAIT ? BADGE_WAIT_FG
         : state == STATE_PAUSED ? FILL_INK : BADGE_BAD_FG;
}
constexpr uint8_t badgeBg(uint8_t state) {
  return state == STATE_OK ? BADGE_OK_BG : state == STATE_WAIT ? BADGE_WAIT_BG
         : state == STATE_PAUSED ? STATE_PAUSED : BADGE_BAD_BG;
}

// The text role for a cell filled with `fill`: FILL_INK on the fixed state
// colours, BG on anything else (VALUE, DIM, … are dark in a light theme).
constexpr uint8_t inkOn(uint8_t fill) {
  return fill == STATE_OK || fill == STATE_WAIT || fill == STATE_BAD || fill == STATE_PAUSED ? (uint8_t)FILL_INK
                                                                                          : (uint8_t)BG;
}

int count();

// Theme sections, as the Settings menu groups them (SPEC.md §7.3): this
// fork's original themes, then SYSTEM-D + the btop themes. Each section is a
// contiguous run of indices.
struct Section {
  const char* name;  // "Original", "btop"
  int first;         // index of its first theme
  int count;
};
int sectionCount();
const Section& section(int s);  // in menu order
int sectionOf(int index);
const Theme& get(int index);           // wraps around
int find(const char* name);            // index; DEFAULT_NAME's if unknown

constexpr uint16_t rgb565(uint32_t rgb) {
  return (uint16_t)((((rgb >> 16) & 0xF8) << 8) | (((rgb >> 8) & 0xFC) << 3) |
                    ((rgb & 0xFF) >> 3));
}

constexpr uint16_t BRAND_RED = rgb565(0xFF3B30);  // fixed, not themed
constexpr uint16_t STATE_GREEN = rgb565(0x34C759);
constexpr uint16_t STATE_ORANGE = rgb565(0xFF9500);
constexpr uint16_t STATE_RED = BRAND_RED;
constexpr uint16_t STATE_BLUE = rgb565(0x287CFF);

// Sprite cells (ATTR_SPRITE) take their fg from this fixed palette, not from a
// Role, so creatures keep their colours in every theme. Local addition.
constexpr uint16_t SPRITE_RGB[] = {rgb565(0x32D7FF), rgb565(0x5E8BFF), rgb565(0xBF8CFF),
                                   rgb565(0xFF7AC0), rgb565(0xFFD60A), rgb565(0xEDEDED),
                                   // Kept away from the state red, orange and green: those mean state.
                                   rgb565(0xE040FB), rgb565(0xC8A27A), rgb565(0x8E9BB0), rgb565(0x1A9E9E)};
constexpr int SPRITE_COLOURS = sizeof SPRITE_RGB / sizeof SPRITE_RGB[0];

}  // namespace theme
