// SPDX-License-Identifier: MIT
// Host renderer for the tiled interface: runs the firmware's own tile code
// (src/tile) with a fake clock, presents each frame through the same
// dirty-rectangle presenter as the board, and writes 480x480 PPMs plus a
// stats line per frame (pixels redrawn, host µs). tools/tile/preview.py
// turns them into the HTML preview.
//
//   render_tile <out dir>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "gfx/grid.h"
#include "gfx/raster.h"
#include "gfx/theme.h"
#include "tile/scene.h"
#include "tile/ui.h"
#include "ui/agents.h"
#include "ui/demo_view.h"
#include "ui/nav.h"
#include "ui/pages.h"

#include "../render/demo_pages.h"

namespace {

constexpr int W = 480, H = 480, BAND_PX = W * 24;
uint16_t fb[W * H];
uint16_t band[BAND_PX];
FILE* stats = nullptr;
std::string out_dir;

void writePpm(const std::string& name) {
  FILE* f = fopen((out_dir + "/" + name + ".ppm").c_str(), "wb");
  fprintf(f, "P6\n%d %d\n255\n", W, H);
  for (int i = 0; i < W * H; i++) {
    const uint16_t p = fb[i];
    const unsigned char rgb[3] = {(unsigned char)((p >> 11) << 3 | (p >> 13)), (unsigned char)(((p >> 5) & 63) << 2 | ((p >> 9) & 3)),
                                  (unsigned char)((p & 31) << 3 | ((p >> 2) & 7))};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}

using namespace demo;

View scenario(const std::string& s) {
  View v = demoHealthView();
  v.server_count = 2;
  v.server_index = 0;
  v.activity = Activity::GENERATING;
  v.state = ServerState::BUSY;
  v.health.gpu_temp_c = 71.0f;
  v.health.zone_temp_c = 68.0f;
  if (s == "stuck") {
    v.state = ServerState::STUCK;
    v.activity = Activity::STUCK;
    v.tg_live = 0.0f;
    v.stuck_s = 74.0f;
    v.running = 1;
    v.waiting = 2;
    for (int i = RING_LEN / 2; i < RING_LEN; i++) v.tg_hist[i] = 0.0f;
    v.health.gpu_util_pct = 97.0f;
    v.health.gpu_power_w = 21.0f;
  } else if (s == "stale") {
    v.state = ServerState::STALE;
    strcpy(v.status, "stale 9s \xC2\xB7 timeout");
  } else if (s == "down") {
    v.state = ServerState::DOWN;
    strcpy(v.status, "timeout \xC2\xB7 retry 8s");
    v.health.ok = false;
    v.health.stale = true;
  } else if (s == "paused") {
    return pausedView(v);
  } else if (s == "hot") {
    v.health.gpu_temp_c = 96.0f;
    v.health.gpu_power_w = 112.0f;
    v.health.zone_temp_c = 91.0f;
  } else if (s == "idle") {
    v.state = ServerState::IDLE;
    v.activity = Activity::IDLE;
    v.tg_live = 0.0f;
    v.running = 0;
    v.waiting = 0;
    for (int i = 0; i < RING_LEN; i++) v.tg_hist[i] = i < 40 ? v.tg_hist[i] : 0.0f;
  } else if (s == "prefill") {
    v.activity = Activity::PREFILLING;
    v.tg_live = 0.0f;
    v.prefilling_s = 23.0f;
  }
  return v;
}

// One running interface: a scene pair, a presenter and the frame clock.
struct Run {
  tile::Ui ui;
  tile::Scene* shown = new tile::Scene;
  tile::Scene* next = new tile::Scene;
  tile::Presenter pr{W, H};
  View v;
  AgentsView agents = demoAgents();
  int theme = 0;
  uint32_t now = 100000;
  // The page and what it shows (the dashboard when OVERVIEW).
  pages::Page page = pages::Page::OVERVIEW;
  KeysView keys;
  ModelsView models;
  AskView ask;
  pages::Settings settings{2000, 80, 0, 0, "v0.1.8 preview", "tiled"};
  int agent_sel = -1, step = 0, armed = -1;
  bool presets = false;
  AgentsArm arm;
  bool armed_agent = false;

  tile::Model model() {
    tile::Model m;
    m.v = &v;
    m.agents = &agents;
    m.theme = &theme::get(theme);
    m.brightness_pct = 80;
    m.page_mask = pages::ALL_PAGES;
    m.now = now;
    m.page = page;
    m.keys = &keys;
    m.models = &models;
    m.ask = &ask;
    settings.theme = theme;
    m.settings = &settings;
    m.agent_sel = agent_sel;
    m.presets = presets;
    m.frame = step;
    m.agents_arm = armed_agent ? &arm : nullptr;
    m.armed = armed;
    return m;
  }
  // Builds and presents one frame; logs its cost.
  int frame(const char* tag) {
    const tile::Model m = model();
    auto t0 = std::chrono::steady_clock::now();
    ui.build(*next, m);
    auto t1 = std::chrono::steady_clock::now();
    const int px = pr.present(*next, *shown, fb, band, BAND_PX);
    auto t2 = std::chrono::steady_clock::now();
    std::swap(shown, next);
    const double bus = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const double rus = std::chrono::duration<double, std::micro>(t2 - t1).count();
    if (stats) fprintf(stats, "%s %u %d %d %.1f %.1f %d\n", tag, now, px, pr.dirtyCount(), bus, rus, shown->size());
    return px;
  }
};

void still(const std::string& name, const std::string& sc, const char* theme_name, tile::Pane focus = tile::Pane::NONE,
           bool launcher = false, bool no_agents = false) {
  Run r;
  r.v = scenario(sc);
  r.theme = theme::find(theme_name);
  tile::Model m = r.model();
  if (no_agents) m.agents = nullptr;
  if (focus != tile::Pane::NONE) {
    const tile::Rect p = focus == tile::Pane::ACTIVITY ? tile::PANE_ACTIVITY : focus == tile::Pane::MODEL ? tile::PANE_MODEL : tile::PANE_GPU;
    r.ui.tap(p.x + 20, p.y + 20, m);
    r.now += 1000;
  }
  if (launcher) {
    r.ui.swipeUp(m);
    r.now += 1000;
  }
  r.now += 2000;  // past any entry pulse
  if (no_agents) {
    tile::Model mm = r.model();
    mm.agents = nullptr;
    r.ui.build(*r.next, mm);
    r.pr.present(*r.next, *r.shown, fb, band, BAND_PX);
  } else {
    r.frame("warm");
    r.now += 1500;
    r.frame(("still-" + name).c_str());
  }
  writePpm(name);
}

// Frame sequences of the key animations, 33 ms apart.
void sequence(const std::string& name, const std::string& sc, const char* theme_name, int frames,
              void (*kick)(Run&), void (*each)(Run&, int) = nullptr) {
  Run r;
  r.v = scenario(sc);
  r.theme = theme::find(theme_name);
  r.now += 3000;
  r.frame("warm");
  r.now += 1500;
  r.frame("warm");
  if (kick) kick(r);
  for (int i = 0; i < frames; i++) {
    if (each) each(r, i);
    char tag[64];
    snprintf(tag, sizeof tag, "%s", name.c_str());
    r.frame(tag);
    char fn[64];
    snprintf(fn, sizeof fn, "%s-%02d", name.c_str(), i);
    writePpm(fn);
    r.now += tile::FRAME_MS;
  }
}

// Sets a run up to show one of the pages, by the classic renderer's scenario name (render_screen.cpp), so
// the preview can put each tiled page next to its classic twin. Returns false for an unknown name.
bool pageSetup(Run& r, const std::string& n) {
  using P = pages::Page;
  if (n == "graphs") r.page = P::GRAPHS;
  else if (n == "graphs-stale") {
    r.page = P::GRAPHS;
    r.v = scenario("stale");
  } else if (n == "health" || n == "health-hot" || n == "health-stuck") {
    r.page = P::HEALTH;
    if (n == "health-hot") r.v = scenario("hot");
    if (n == "health-stuck") {  // the classic scenario's numbers
      HealthView& h = r.v.health;
      h.stuck_hint = true;
      h.stuck_s = 22.0f;
      h.gpu_util_pct = 95.0f;
      h.gpu_power_w = 22.0f;
      h.gpu_temp_c = 86.0f;
      h.zone_temp_c = 95.0f;
    }
  } else if (n == "agents" || n == "agents-stuck") {
    r.page = P::AGENTS;
    if (n == "agents-stuck") r.v = scenario("stuck");
  } else if (n == "agents-detail" || n == "agents-detail-q" || n == "agents-armed") {
    r.page = P::AGENTS;
    r.agent_sel = n == "agents-detail-q" ? 1 : 0;
    if (n == "agents-armed") {  // a risky OK waiting for its second tap
      AgentsHit h{AgentsHit::ACT, 0, "ok"};
      agentsConfirm(r.agents, h, r.now, r.arm);
      r.armed_agent = true;
      agentsArmStatus(r.arm, r.agents.status, sizeof r.agents.status);
      r.agents.prompt = true;
      r.agents.quiet = false;
    }
  } else if (n == "agents-presets") {
    r.page = P::AGENTS;
    r.presets = true;
    parsePresets("1|claude\n2|codex\n3|pi\n4|opencode\n5|review\n", r.agents.presets);
  } else if (n == "keys" || n == "keys-agent" || n == "keys-model" || n == "keys-armed") {
    r.page = P::KEYS;
    demoKeys(r.keys, n == "keys-armed" ? "keys" : n.c_str());
    if (n == "keys-armed") {
      r.armed = 10;
      r.keys.prompt = true;
      snprintf(r.keys.status, sizeof r.keys.status, "tap again: %s", r.keys.label[10]);
    }
  } else if (n.rfind("ask-", 0) == 0) {
    r.page = P::ASK;
    demoAsk(r.ask, n.c_str() + 4);
    r.ask.started_ms = r.now - 12000;
  } else if (n == "models" || n == "models-armed" || n == "models-p2" || n.rfind("swap-", 0) == 0 || n == "models-down") {
    r.page = P::MODELS;
    r.models = demoModelsFor(n == "models-down" ? "models" : n.c_str());
    if (n == "models-down") snprintf(r.models.state, sizeof r.models.state, "cockpit down");
  } else if (n == "settings") {
    r.page = P::SETTINGS;
    r.settings.list_page = pages::themePageOf(r.theme);
  } else return false;
  return true;
}

// A page still, named "page-<name>"; launcher: the launcher open over it.
void pageStill(const std::string& name, const char* theme_name, bool launcher = false) {
  Run r;
  r.v = scenario("busy");
  r.theme = theme::find(theme_name);
  if (!pageSetup(r, name)) {
    fprintf(stderr, "unknown page %s\n", name.c_str());
    return;
  }
  if (launcher) r.ui.swipeUp(r.model());
  r.now += 2000;  // past any entry pulse and the launcher's growth
  r.frame("warm");
  r.now += 1000;
  if (r.page == pages::Page::ASK) r.ask.started_ms = r.now - 12000;
  r.frame(("page-" + name).c_str());
  writePpm("page-" + name + (launcher ? "-launcher" : ""));
}

// Full repaint of one page (what a page change costs), averaged.
double pageFullUs(const std::string& name, int* px) {
  Run r;
  r.v = scenario("busy");
  if (name != "home") pageSetup(r, name);
  r.now += 3000;
  double sum = 0;
  const int N = 30;
  for (int k = 0; k < N; k++) {
    r.pr.invalidate();
    auto t0 = std::chrono::steady_clock::now();
    *px = r.frame("bench-page");
    sum += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
  }
  return sum / N;
}

// Calibration: the classic renderer's full repaint on the host, for the same machine's ratio.
double classicFullUs() {
  Grid g;
  View v = demoView();
  pages::overview(g, v);
  const theme::Theme& t = theme::get(0);
  auto t0 = std::chrono::steady_clock::now();
  const int N = 200;
  for (int k = 0; k < N; k++) {
    for (int r = 0; r < GRID_ROWS; r++) {
      for (int c = 0; c < GRID_COLS; c++) raster::cell(g.at(c, r), t, band + c * raster::CELL_W, W);
      memcpy(fb + r * BAND_PX, band, BAND_PX * 2);
    }
  }
  auto t1 = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::micro>(t1 - t0).count() / N;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <out dir>\n", argv[0]);
    return 2;
  }
  out_dir = argv[1];
  stats = fopen((out_dir + "/stats.txt").c_str(), "w");
  fprintf(stats, "# tag now_ms pixels_drawn dirty_rects build_us render_us prims\n");

  const char* T = "dark-cockpit";
  still("normal", "busy", T);
  still("stuck", "stuck", T);
  still("stale", "stale", T);
  still("hot", "hot", T);
  still("down", "down", T);
  still("paused", "paused", T);
  still("idle", "idle", T);
  still("prefill", "prefill", T);
  still("focus-activity", "busy", T, tile::Pane::ACTIVITY);
  still("focus-model", "busy", T, tile::Pane::MODEL);
  still("focus-gpu", "hot", T, tile::Pane::GPU);
  still("launcher", "busy", T, tile::Pane::NONE, true);
  still("noagents", "busy", T, tile::Pane::NONE, false, true);
  for (const char* t : {"dark-cockpit", "cyanotype", "bench-scope", "drafting-film", "night-watch", "okabe-ito", "SYSTEM-D"}) {
    still(std::string("theme-") + t, "busy", t);
    still(std::string("theme-stuck-") + t, "stuck", t);
    still(std::string("theme-paused-") + t, "paused", t);
    still(std::string("theme-down-") + t, "down", t);
  }

  // Token flow while decoding (12 frames).
  sequence("anim-flow", "busy", T, 12, nullptr);
  // Focus: tap the GPU pane, the outline glides out (9 frames), then back.
  sequence("anim-focus", "hot", T, 9, [](Run& r) { r.ui.tap(300, 300, r.model()); });
  sequence("anim-collapse", "hot", T, 9, [](Run& r) {
    r.ui.tap(300, 300, r.model());
    r.now += 1000;
    r.frame("warm");
    r.ui.tap(300, 300, r.model());
  });
  // Launcher: the outline grows from its button.
  sequence("anim-launcher", "busy", T, 9, [](Run& r) { r.ui.swipeUp(r.model()); });
  // Stuck arrives: the frame pulses twice, the flow stops.
  sequence("anim-stuck", "busy", T, 40, nullptr, [](Run& r, int i) {
    if (i == 4) r.v = scenario("stuck");
  });
  // Server switch: the lit chip glides.
  sequence("anim-server", "busy", T, 8, [](Run& r) {
    r.v.server_index = 1;
    strcpy(r.v.server, "dgx-2");
    r.ui.serverChanged(0, 1, r.now);
  });

  // Every page, in the tiled interface (each next to its classic twin in the preview).
  for (const char* n : {"graphs", "graphs-stale", "health", "health-hot", "health-stuck", "agents", "agents-stuck", "agents-detail",
                        "agents-detail-q", "agents-armed", "agents-presets", "keys", "keys-agent", "keys-model", "keys-armed",
                        "ask-list", "ask-wait", "ask-answer", "ask-failed", "models", "models-armed", "models-p2", "models-down",
                        "swap-loading", "swap-ready", "swap-failed", "settings"})
    pageStill(n, T);
  pageStill("agents", T, true);
  for (const char* t : {"cyanotype", "drafting-film", "okabe-ito", "SYSTEM-D"}) {
    Run r;
    r.v = scenario("busy");
    r.theme = theme::find(t);
    pageSetup(r, "agents");
    r.now += 2000;
    r.frame("warm");
    writePpm(std::string("page-agents-theme-") + t);
    Run q;
    q.v = scenario("busy");
    q.theme = theme::find(t);
    pageSetup(q, "settings");
    q.now += 2000;
    q.frame("warm");
    writePpm(std::string("page-settings-theme-") + t);
  }

  // Page motion: a working creature's step (once a second), the stuck band arriving over the Agents
  // page, Ask's progress bar, the launcher over a page.
  {
    Run r;
    r.v = scenario("busy");
    r.theme = theme::find(T);
    pageSetup(r, "agents");
    r.now += 3000;
    r.frame("warm");
    for (int i = 0; i < 4; i++) {
      r.step = i;
      r.now += 1000;
      r.frame("anim-agents");
      char fn[64];
      snprintf(fn, sizeof fn, "anim-agents-%02d", i);
      writePpm(fn);
    }
  }
  {
    Run r;
    r.v = scenario("busy");
    r.theme = theme::find(T);
    pageSetup(r, "agents");
    r.now += 3000;
    r.frame("warm");
    for (int i = 0; i < 36; i++) {
      if (i == 3) r.v = scenario("stuck");
      r.frame("anim-page-stuck");
      char fn[64];
      snprintf(fn, sizeof fn, "anim-page-stuck-%02d", i);
      writePpm(fn);
      r.now += tile::FRAME_MS;
    }
  }
  {
    Run r;
    r.v = scenario("busy");
    r.theme = theme::find(T);
    pageSetup(r, "ask-wait");
    r.ask.started_ms = r.now;
    r.frame("warm");
    for (int i = 0; i < 10; i++) {
      r.now += tile::ASK_FRAME_MS;
      r.frame("anim-ask");
      char fn[64];
      snprintf(fn, sizeof fn, "anim-ask-%02d", i);
      writePpm(fn);
    }
  }
  {
    Run r;
    r.v = scenario("busy");
    r.theme = theme::find(T);
    pageSetup(r, "models");
    r.now += 3000;
    r.frame("warm");
    r.now += 1500;
    r.frame("warm");
    r.ui.swipeUp(r.model());
    for (int i = 0; i < 9; i++) {
      r.frame("anim-page-launcher");
      char fn[64];
      snprintf(fn, sizeof fn, "anim-page-launcher-%02d", i);
      writePpm(fn);
      r.now += tile::FRAME_MS;
    }
  }
  // What a page change costs: a full repaint of each page.
  for (const char* n : {"home", "graphs", "health", "agents", "agents-detail", "keys", "ask-answer", "models", "settings"}) {
    int px = 0;
    const double us = pageFullUs(n, &px);
    fprintf(stats, "# page full %s: %.1f us %d px\n", n, us, px);
  }

  fprintf(stats, "# classic full repaint (host): %.1f us\n", classicFullUs());
  // Full repaint of the tiled dashboard, averaged.
  {
    Run r;
    r.v = scenario("busy");
    r.now += 3000;
    double sum = 0;
    const int N = 50;
    for (int k = 0; k < N; k++) {
      r.pr.invalidate();
      auto t0 = std::chrono::steady_clock::now();
      r.frame("bench-full");
      sum += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    }
    fprintf(stats, "# tiled full repaint (host): %.1f us\n", sum / N);
  }
  fclose(stats);
  return 0;
}
