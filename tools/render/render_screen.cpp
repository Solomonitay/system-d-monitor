// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Host renderer for screenshots: draws a page with the firmware's own grid,
// font and rasteriser and writes a 480×480 binary PPM.
//   render_screen <overview|graphs|settings|ask-list|ask-wait|ask-answer|ask-failed> <theme name> <out.ppm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gfx/grid.h"
#include "gfx/raster.h"
#include "gfx/theme.h"
#include "ui/ask.h"
#include "ui/demo_view.h"
#include "ui/pages.h"

namespace {

// A /text-format answer of the "Summarize" prompt: the meta line parseAskResult
// wants (page 0 of 2), then 9 marker lines of plausible summary text.
const char* ASK_ANSWER_BODY =
    "#|pages=2|p=0|w=46|h=11\n"
    " Short note, three key points below.\n"
    "\n"
    "- The model read the whole prompt\n"
    "- It picked out the main idea\n"
    "- Three bullets, nothing missed\n"
    "\n"
    "That is the summary of your prompt.\n";

}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: %s <overview|graphs|settings|ask-list|ask-wait|ask-answer|ask-failed> <theme> <out.ppm>\n",
            argv[0]);
    return 2;
  }
  static uint16_t fb[480 * 480];
  Grid g;
  const int t = theme::find(argv[2]);
  if (!strcmp(argv[1], "settings")) {
    pages::settings(g, {2000, 100, t, t / pages::THEMES_PER_PAGE});
  } else if (!strncmp(argv[1], "ask-", 4)) {
    static AskView v;
    parseKeys("#K1|app=QUICK PROMPTS|id=0123abcd|info=\n1|Summarize|\n2|Explain|\n3|Fix text|C\n"
              "4|Translate|\n5|Shorten|\n",
              v.list);
    if (!strcmp(argv[1], "ask-wait")) {
      v.mode = AskView::WAIT;
      snprintf(v.label, sizeof v.label, "Summarize");
    } else if (!strcmp(argv[1], "ask-failed")) {
      v.mode = AskView::FAILED;
      snprintf(v.label, sizeof v.label, "Summarize");
      snprintf(v.err, sizeof v.err, "model loading");
    } else if (!strcmp(argv[1], "ask-answer")) {
      v.mode = AskView::ANSWER;
      snprintf(v.label, sizeof v.label, "Summarize");
      parseAskResult(ASK_ANSWER_BODY, 0, v.ans);
    }
    pages::ask(g, v, "10:42");
  } else {
    pages::draw(!strcmp(argv[1], "graphs") ? pages::Page::GRAPHS : pages::Page::OVERVIEW, g, demoView());
  }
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
