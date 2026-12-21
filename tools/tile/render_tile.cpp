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
  return v;
}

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

  tile::Model model() {
    tile::Model m;
    m.v = &v;
    m.agents = &agents;
    m.theme = &theme::get(theme);
    m.brightness_pct = 80;
    m.page_mask = pages::ALL_PAGES;
    m.now = now;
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
