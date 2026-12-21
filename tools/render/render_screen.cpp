// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Host renderer for screenshots: draws a page with the firmware's own grid,
// font and rasteriser and writes a 480×480 binary PPM.
//   render_screen <overview|overview-stuck|overview-stale|overview-down|overview-idle|overview-prefill|overview-queued|overview-noclock|overview-health|overview-hot|graphs|health|health-stuck|settings|ask-list|ask-wait|ask-answer|ask-failed|models|models-armed|models-p2|swap-loading|swap-ready|swap-failed|agents|agents-detail|keys|keys-agent|keys-model> <theme name> <out.ppm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gfx/grid.h"
#include "gfx/raster.h"
#include "gfx/theme.h"
#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/demo_view.h"
#include "ui/keys.h"
#include "ui/nav.h"
#include "ui/models.h"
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

ModelsView demoModels(int page = 0, bool armed = false, const char* swap = nullptr, const char* state = nullptr) {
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
  if (swap) parseSwap(swap, v.swap);
  if (state) snprintf(v.state, sizeof v.state, "%s", state);
  if (armed) {
    v.armed = 1;
    v.prompt = true;
    snprintf(v.status, sizeof v.status, "FORCE: agents working - tap again");
  }
  return v;
}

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
  } else if (!strcmp(mode, "overview-stale")) {  // the server stopped answering: last values, footer says why
    v.state = ServerState::STALE;
    strcpy(v.status, "stale 9s \xC2\xB7 timeout");
  } else if (!strcmp(mode, "overview-down")) {
    v.state = ServerState::DOWN;
    strcpy(v.status, "timeout \xC2\xB7 retry 8s");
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
  }
  return v;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: %s <overview|overview-*|graphs|health|health-stuck|settings|ask-list|ask-wait|ask-answer|ask-failed|models|models-armed|models-p2|swap-loading|swap-ready|swap-failed|agents|agents-detail|keys|keys-agent|keys-model> <theme> <out.ppm>\n",
            argv[0]);
    return 2;
  }
  static uint16_t fb[480 * 480];
  Grid g;
  const int t = theme::find(argv[2]);
  // SETTINGS="poll_ms,bright_pct,list_page,version" overrides the demo values (a "next" tap's result).
  if (!strcmp(argv[1], "settings")) {
    unsigned poll = 2000, bright = 100;
    int lp = pages::themePageOf(t);
    char ver[32] = "";
    if (const char* e = getenv("SETTINGS")) sscanf(e, "%u,%u,%d,%31[^\n]", &poll, &bright, &lp, ver);
    // UI="classic" / "tiled": the Interface row (Settings::ui); unset: the screen without it.
    const pages::Settings st{poll, (uint8_t)bright, t, lp, ver[0] ? ver : nullptr, getenv("UI")};
    pages::settings(g, st);
    // PRESS="x,y": the finger-down flash of a tap at that pixel (as main.cpp pressFeedback does).
    int px, py;
    if (const char* e = getenv("PRESS"); e && sscanf(e, "%d,%d", &px, &py) == 2 && !pages::settingsPress(g, px, py, st))
      pages::pressRun(g, px * GRID_COLS / pages::GRID_PX_W, py / pages::CELL_PX_H);
  }
  else if (!strncmp(argv[1], "ask-", 4)) {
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
  } else if (!strcmp(argv[1], "models")) pages::models(g, demoModels(0, false), "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "models-armed")) pages::models(g, demoModels(0, true), "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "models-p2")) pages::models(g, demoModels(1, false), "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "swap-loading"))
    pages::models(g, demoModels(0, false, "#W1|phase=loading|label=Qwen3.8-27B|min=3|ttft=|tps=|why=\n", "switching Qwen3.8-27B 3m loading-weights"),
                  "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "swap-ready"))
    pages::models(g, demoModels(0, false, "#W1|phase=ready|label=Qwen3.8-27B|min=4|ttft=420|tps=412|why=\n", "serving Qwen3.8-27B"),
                  "12-13-26 3:04:12 PM");
  else if (!strcmp(argv[1], "swap-failed"))
    pages::models(g, demoModels(0, false, "#W1|phase=failed|label=Qwen3.8-27B|min=1|ttft=|tps=|why=spark-qwen: could not start 27b\n",
                                "failed: could not start 27b"),
                  "12-13-26 3:04:12 PM");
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
  } else if (!strcmp(argv[1], "overview-hot")) {  // GPU past its critical temperature (the alert band)
    View v = demoHealthView();
    v.health.gpu_temp_c = 96.0f;
    v.health.gpu_power_w = 112.0f;
    v.health.zone_temp_c = 91.0f;
    pages::overview(g, v);
  } else if (!strncmp(argv[1], "keys", 4)) {
    static const char* const BODY[] = {
        "#K1|app=Visual Studio Code|id=00000001|info=\n1|Palette|\n2|Open File|\n3|Terminal|\n4|Sidebar|\n5|Find All|\n6|Git|\n"
        "7|Go Def|\n8|Rename|\n9|Comment|\n10|Format|\n11|Save All|C\n12|Close Tab|C\n",
        "#K1|app=!NEEDS YOU|id=00000002|info=2 agents waiting\n1|Orca|\n2|Terminal|\n3|Mute|\n",
        "#K1|app=!MODEL LOADING|id=00000003|info=qwen4\n1|Orca|\n2|Terminal|\n3|Mute|\n"};
    KeysView v;
    parseKeys(BODY[!strcmp(argv[1], "keys-agent") ? 1 : !strcmp(argv[1], "keys-model") ? 2 : 0], v);
    pages::keys(g, v, "3:04 PM");
  } else pages::draw(!strcmp(argv[1], "graphs") ? pages::Page::GRAPHS : pages::Page::OVERVIEW, g, scenarioView(argv[1]));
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
