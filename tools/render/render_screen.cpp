// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Host renderer for screenshots: draws a page with the firmware's own grid,
// font and rasteriser and writes a 480×480 binary PPM.
//   render_screen <overview|overview-health|graphs|health|health-stuck|settings|models|models-armed|models-p2|agents|agents-detail> <theme name> <out.ppm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gfx/grid.h"
#include "gfx/raster.h"
#include "gfx/theme.h"
#include "ui/agents.h"
#include "ui/demo_view.h"
#include "ui/models.h"
#include "ui/pages.h"

namespace {

AgentsView demoAgents() {
  AgentsView v;
  parseAgents(
      "#3|total=6|need=2|health=\n"
      "aaaa1111|B|claude|spark-ops|X|185|||Clean build cache before deploy|rm -rf /srv/vllm/cache && systemctl restart vllm\n"
      "bbbb2222|Q|pi|eval-run||45|Run full;Smoke only;Cancel||ctx 28% 41 turns|Eval suite ready for Qwen4-35B-A3B. Which tier should run?\n"
      "cccc3333|W|codex|router-fix||240||ctx 41% 62 turns 18k out|Fix SSE streaming|Patching token flush loop in proxy.py\n"
      "dddd4444|W|hermes|bench-gpu|P|95||ctx 19% 14 turns|Run TG/PP sweep|Sweeping batch sizes 1..4 on Spark\n"
      "eeee5555|D|opencode|docs-sync||1800|||Update API notes|Updated README and changelog\n"
      "ffff6666|D|cursor|lint-pass|P|3600|||Run clang-tidy|All checks passed\n",
      v);
  v.status[0] = '\0';
  v.quiet = true;
  return v;
}

ModelsView demoModels(int page = 0, bool armed = false) {
  ModelsView v;
  parseModelsPage(
      "#M1|id=0123abcd|state=serving Qwen4-35B-A3B\n"
      "1|Qwen4-35B-A3B|serving||chat - 4 streams, 1M ctx\n"
      "2|Qwen3.8-27B|ready|CF|chat - stops Qwen4-35B-A3B\n"
      "3|Nemotron 3.5 Bolt|ready|CF|chat - stops Qwen4-35B-A3B\n"
      "4|Qwen3.8-Flash-Next 176B|absent||chat - not downloaded\n"
      "5|gpt-oss:20b|idle|C|ollama 13 GB\n"
      "6|gemma4:27b|loaded|C|ollama 17 GB - tap: unload\n"
      "7|bge-m3|off||embed\n",
      v);
  const AgentsView av = demoAgents();
  modelsSetAgents(v, av, true);
  v.page = page;
  if (armed) {
    v.armed = 1;
    v.prompt = true;
    snprintf(v.status, sizeof v.status, "FORCE: agents working - tap again");
  }
  return v;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: %s <overview|overview-health|graphs|health|health-stuck|settings|models|models-armed|models-p2|agents|agents-detail> <theme> <out.ppm>\n",
            argv[0]);
    return 2;
  }
  static uint16_t fb[480 * 480];
  Grid g;
  const int t = theme::find(argv[2]);
  if (!strcmp(argv[1], "settings")) pages::settings(g, {2000, 100, t, t / pages::THEMES_PER_PAGE, nullptr});
  else if (!strcmp(argv[1], "models")) pages::models(g, demoModels(0, false), "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "models-armed")) pages::models(g, demoModels(0, true), "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "models-p2")) pages::models(g, demoModels(1, false), "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "agents")) pages::agents(g, demoAgents(), "12-13-26 3:04:12 PM", -1, 0);
  else if (!strcmp(argv[1], "agents-detail")) pages::agents(g, demoAgents(), "12-13-26 3:04:12 PM", 0, 0);
  else if (!strcmp(argv[1], "health")) pages::health(g, demoHealthView());
  else if (!strcmp(argv[1], "health-stuck")) {
    View v = demoHealthView();
    v.health.stuck_hint = true;
    v.health.stuck_s = 22.0f;
    v.health.gpu_util_pct = 95.0f;
    v.health.gpu_power_w = 22.0f;
    v.health.gpu_temp_c = 86.0f;
    v.health.zone_temp_c = 95.0f;
    pages::health(g, v);
  } else if (!strcmp(argv[1], "overview-health")) {
    View v = demoHealthView();
    v.health.zone_temp_c = 70.0f;
    pages::overview(g, v);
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
