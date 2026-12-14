// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Host renderer for screenshots: draws a page with the firmware's own grid,
// font and rasteriser and writes a 480×480 binary PPM.
//   render_screen <overview|graphs|settings|keys|keys-agent|keys-model> <theme name> <out.ppm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gfx/grid.h"
#include "gfx/raster.h"
#include "gfx/theme.h"
#include "ui/demo_view.h"
#include "ui/keys.h"
#include "ui/pages.h"

int main(int argc, char** argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: %s <overview|graphs|settings|keys|keys-agent|keys-model> <theme> <out.ppm>\n", argv[0]);
    return 2;
  }
  static uint16_t fb[480 * 480];
  Grid g;
  const int t = theme::find(argv[2]);
  if (!strcmp(argv[1], "settings")) pages::settings(g, {2000, 100, t, t / pages::THEMES_PER_PAGE});
  else if (!strncmp(argv[1], "keys", 4)) {
    static const char* const BODY[] = {
        "#K1|app=Visual Studio Code|id=00000001|info=\n1|Palette|\n2|Open File|\n3|Terminal|\n4|Sidebar|\n5|Find All|\n6|Git|\n"
        "7|Go Def|\n8|Rename|\n9|Comment|\n10|Format|\n11|Save All|C\n12|Close Tab|C\n",
        "#K1|app=!NEEDS YOU|id=00000002|info=2 agents waiting\n1|Orca|\n2|Terminal|\n3|Mute|\n",
        "#K1|app=!MODEL LOADING|id=00000003|info=qwen4\n1|Orca|\n2|Terminal|\n3|Mute|\n"};
    KeysView v;
    parseKeys(BODY[!strcmp(argv[1], "keys-agent") ? 1 : !strcmp(argv[1], "keys-model") ? 2 : 0], v);
    pages::keys(g, v, "3:04 PM");
  } else pages::draw(!strcmp(argv[1], "graphs") ? pages::Page::GRAPHS : pages::Page::OVERVIEW, g, demoView());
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
