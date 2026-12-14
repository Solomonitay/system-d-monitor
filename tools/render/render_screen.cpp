// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Host renderer for screenshots: draws a page with the firmware's own grid,
// font and rasteriser and writes a 480×480 binary PPM.
//   render_screen <overview|overview-stuck|overview-idle|overview-prefill|overview-queued|overview-noclock|graphs|settings> <theme name> <out.ppm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gfx/grid.h"
#include "gfx/raster.h"
#include "gfx/theme.h"
#include "ui/demo_view.h"
#include "ui/pages.h"

namespace {
View scenarioView(const char* mode) {
  View v = demoView();
  if (!strcmp(mode, "overview-stuck")) {
    v.state = ServerState::STUCK;
    v.activity = Activity::STUCK;
    v.tg_live = 0.0f;
    v.prefilling_s = NAN;
    v.stuck_s = 74.0f;
    v.running = 1;
    v.waiting = 2;
    for (int i = RING_LEN / 2; i < RING_LEN; i++) v.tg_hist[i] = 0.0f;
  } else if (!strcmp(mode, "overview-stuck-power")) {
    v.state = ServerState::STUCK;
    v.activity = Activity::STUCK;
    v.tg_live = 0.0f;
    v.prefilling_s = NAN;
    v.stuck_s = 74.0f;
    v.gpu_power_w = 22.0f;
    v.running = 1;
    v.waiting = 2;
    for (int i = RING_LEN / 2; i < RING_LEN; i++) v.tg_hist[i] = 0.0f;
  } else if (!strcmp(mode, "overview-idle")) {
    v.state = ServerState::IDLE;
    v.activity = Activity::IDLE;
    v.tg_live = 0.0f;
    v.prefilling_s = NAN;
    v.running = 0;
    v.waiting = 0;
    v.kv_pct = 0.0f;
    v.kv_tokens = 0.0f;
    for (int i = 0; i < RING_LEN; i++) v.tg_hist[i] = 0.0f;
  } else if (!strcmp(mode, "overview-prefill")) {
    v.state = ServerState::BUSY;
    v.activity = Activity::PREFILLING;
    v.tg_live = 0.0f;
    v.prefilling_s = 23.0f;
    v.running = 1;
    v.waiting = 0;
  } else if (!strcmp(mode, "overview-queued")) {
    v.state = ServerState::BUSY;
    v.activity = Activity::QUEUED;
    v.tg_live = 0.0f;
    v.prefilling_s = NAN;
    v.running = 0;
    v.waiting = 3;
  } else if (!strcmp(mode, "overview-noclock")) {
    v.clock[0] = '\0';
    v.has_today = false;
    v.tokens_today = NAN;
    v.reqs_today = NAN;
  }
  return v;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: %s <overview|overview-*|graphs|settings> <theme> <out.ppm>\n", argv[0]);
    return 2;
  }
  static uint16_t fb[480 * 480];
  Grid g;
  const int t = theme::find(argv[2]);
  if (!strcmp(argv[1], "settings")) pages::settings(g, {2000, 100, t, t / pages::THEMES_PER_PAGE});
  else pages::draw(!strcmp(argv[1], "graphs") ? pages::Page::GRAPHS : pages::Page::OVERVIEW, g, scenarioView(argv[1]));
  for (int r = 0; r < GRID_ROWS; r++)
    for (int c = 0; c < GRID_COLS; c++)
      raster::cell(g.at(c, r), theme::get(t), fb + r * raster::CELL_H * 480 + c * raster::CELL_W, 480);
  FILE* f = fopen(argv[3], "wb");
  if (!f) return 1;
  fprintf(f, "P6\n480 480\n255\n");
  for (int i = 0; i < 480 * 480; i++) {
    const uint16_t p = fb[i];
    const unsigned char rgb[3] = {(unsigned char)((p >> 11) << 3), (unsigned char)(((p >> 5) & 63) << 2),
                                  (unsigned char)((p & 31) << 3)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
  return 0;
}
