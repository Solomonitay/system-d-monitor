// SPDX-License-Identifier: MIT
// The tiled interface (src/tile): its pixels, its dirty-rectangle redraw, its motion and its
// touch targets, on the host with a fake clock.
#include <unity.h>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "gfx/grid.h"
#include "gfx/theme.h"
#include "gfx/themes_original.h"
#include "tile/assets.h"
#include "tile/canvas.h"
#include "tile/pages.h"
#include "tile/scene.h"
#include "tile/ui.h"
#include "ui/agents.h"
#include "ui/demo_view.h"
#include "ui/nav.h"
#include "ui/pages.h"
#include "../../tools/render/demo_pages.h"

using namespace tile;

namespace {
constexpr int W = 480, H = 480, BAND = W * 24;
uint16_t band[BAND];

View busy() {
  View v = demoHealthView();
  v.server_count = 2;
  v.state = ServerState::BUSY;
  v.activity = Activity::GENERATING;
  v.health.gpu_temp_c = 71.0f;  // under the warning thresholds: no GPU HOT alert
  v.health.zone_temp_c = 68.0f;
  return v;
}
View stuck() {
  View v = busy();
  v.state = ServerState::STUCK;
  v.activity = Activity::STUCK;
  v.tg_live = 0.0f;
  v.stuck_s = 74.0f;
  return v;
}

Model model(const View& v, uint32_t now, int theme_index = 0, const AgentsView* a = nullptr) {
  Model m;
  m.v = &v;
  m.agents = a;
  m.theme = &theme::get(theme_index);
  m.page_mask = pages::ALL_PAGES;
  m.brightness_pct = 80;
  m.now = now;
  return m;
}

// Two framebuffers: one updated frame by frame through the presenter's dirty rectangles, one
// repainted in full each frame. They must always match.
struct Pair {
  std::vector<uint16_t> inc = std::vector<uint16_t>(W * H), full = std::vector<uint16_t>(W * H);
  Scene* shown = new Scene;
  Scene* next = new Scene;
  Scene* empty = new Scene;
  Presenter pi{W, H}, pf{W, H};
  Ui ui;
  int last_px = 0;
  ~Pair() {
    delete shown;
    delete next;
    delete empty;
  }
  void frame(const Model& m) {
    ui.build(*next, m);
    last_px = pi.present(*next, *shown, inc.data(), band, BAND);
    pf.invalidate();
    pf.present(*next, *empty, full.data(), band, BAND);
    std::swap(shown, next);
  }
  bool same() const { return inc == full; }
};
}  // namespace

void setUp() {}
void tearDown() {}

static void test_blend_and_ease() {
  TEST_ASSERT_EQUAL_HEX16(0x1234, blend(0x1234, 0xFFFF, 0));
  TEST_ASSERT_EQUAL_HEX16(0xFFFF, blend(0x1234, 0xFFFF, 32));
  TEST_ASSERT_EQUAL_HEX16(0x0000, blend(0x0000, 0x0000, 16));
  const uint16_t half = blend(0x0000, 0xFFFF, 16);  // ~50 % grey: r 15, g 31, b 15
  TEST_ASSERT_EQUAL_INT(15, half >> 11);
  TEST_ASSERT_EQUAL_INT(31, (half >> 5) & 63);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, easeOut(0.0f));
  TEST_ASSERT_EQUAL_FLOAT(1.0f, easeOut(1.0f));
  float prev = 0.0f;
  for (int i = 1; i <= 20; i++) {
    const float e = easeOut(i / 20.0f);
    TEST_ASSERT_TRUE(e > prev);  // monotonic, decelerating
    prev = e;
  }
  TEST_ASSERT_TRUE(easeOut(0.5f) > 0.8f);
}

static void test_fonts_cover_the_text_they_draw() {
  for (const char* s = "0123456789.,:-%/ ABCDEFGHIJKLMNOPQRSTUVWXYZ"; *s; s++)
    TEST_ASSERT_EQUAL_INT((int)*s, glyph(assets::FONT_XL, (uint8_t)*s)->cp);
  for (int c = 0x20; c < 0x7F; c++) {
    TEST_ASSERT_EQUAL_INT(c, glyph(assets::FONT_S, c)->cp);
    TEST_ASSERT_EQUAL_INT(c, glyph(assets::FONT_MB, c)->cp);
  }
  TEST_ASSERT_EQUAL_INT(0xB0, glyph(assets::FONT_L, 0xB0)->cp);  // °
  TEST_ASSERT_EQUAL_INT('?', glyph(assets::FONT_S, 0x4E00)->cp);  // missing → '?'
  TEST_ASSERT_EQUAL_INT(7 * 5, textWidth(assets::FONT_S, "AGENT"));
}

static void test_round_rect_is_anti_aliased_and_symmetric() {
  std::vector<uint16_t> px(64 * 64, 0);
  Surface s{px.data(), Rect{0, 0, 64, 64}, 64};
  roundRect(s, Rect{8, 8, 48, 48}, 12, 0xFFFF);
  TEST_ASSERT_EQUAL_HEX16(0xFFFF, px[32 * 64 + 32]);  // inside
  TEST_ASSERT_EQUAL_HEX16(0x0000, px[8 * 64 + 8]);    // the cut corner
  TEST_ASSERT_EQUAL_HEX16(0xFFFF, px[8 * 64 + 32]);   // straight top edge
  int partial = 0;
  for (int i = 0; i < 64 * 64; i++) partial += px[i] != 0 && px[i] != 0xFFFF;
  TEST_ASSERT_TRUE(partial > 16);  // the corners have in-between coverage
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 64; x++) TEST_ASSERT_EQUAL_HEX16(px[y * 64 + x], px[y * 64 + (63 - x)]);  // mirror
}

static void test_gradient_dither_breaks_up_bands() {
  // A shallow gradient over 200 rows spans few RGB565 steps: without dithering whole rows
  // share one colour; with the Bayer pattern, rows mix two neighbouring values.
  std::vector<uint16_t> px(16 * 200);
  Surface s{px.data(), Rect{0, 0, 16, 200}, 16};
  gradient(s, Rect{0, 0, 16, 200}, 0, theme::rgb565(0x202830), theme::rgb565(0x101418));
  int mixed_rows = 0;
  for (int y = 0; y < 200; y++) {
    bool mixed = false;
    for (int x = 1; x < 16; x++) mixed |= px[y * 16 + x] != px[y * 16];
    mixed_rows += mixed;
  }
  TEST_ASSERT_TRUE(mixed_rows > 100);
}

// The core promise of the presenter: redrawing only the dirty rectangles gives exactly the
// pixels of a full repaint, through state changes, a focus glide, the launcher and a theme change.
static void test_incremental_redraw_matches_full_repaint() {
  Pair p;
  View v = busy();
  AgentsView a;
  uint32_t t = 100000;
  for (int i = 0; i < 8; i++, t += FRAME_MS) {
    p.frame(model(v, t, 0, &a));
    TEST_ASSERT_TRUE_MESSAGE(p.same(), "token flow");
  }
  p.ui.tap(300, 300, model(v, t));  // focus the GPU pane
  for (int i = 0; i < 10; i++, t += FRAME_MS) {
    p.frame(model(v, t));
    TEST_ASSERT_TRUE_MESSAGE(p.same(), "focus glide");
  }
  p.ui.tap(300, 300, model(v, t));  // and back
  for (int i = 0; i < 10; i++, t += FRAME_MS) {
    p.frame(model(v, t));
    TEST_ASSERT_TRUE_MESSAGE(p.same(), "collapse glide");
  }
  v = stuck();
  for (int i = 0; i < 40; i++, t += FRAME_MS) {
    p.frame(model(v, t));
    TEST_ASSERT_TRUE_MESSAGE(p.same(), "stuck pulse");
  }
  p.ui.swipeUp(model(v, t));
  for (int i = 0; i < 10; i++, t += FRAME_MS) {
    p.frame(model(v, t));
    TEST_ASSERT_TRUE_MESSAGE(p.same(), "launcher");
  }
  p.ui.press(LAUNCHER.x + 12 + 82 + 30, LAUNCHER.y + 80, model(v, t));
  p.frame(model(v, t));
  TEST_ASSERT_TRUE_MESSAGE(p.same(), "pressed button");
  p.frame(model(v, t, theme::find("drafting-film")));
  TEST_ASSERT_TRUE_MESSAGE(p.same(), "theme change");
}

static void test_motion_costs_little_and_stuck_is_still() {
  Pair p;
  View v = busy();
  uint32_t t = 100000;
  p.frame(model(v, t));
  t += 2000;
  p.frame(model(v, t));
  // Decoding: each frame moves the token flow, and only its lane is redrawn.
  for (int i = 0; i < 5; i++) {
    t += FRAME_MS;
    p.frame(model(v, t));
    TEST_ASSERT_TRUE(p.last_px > 0);
    TEST_ASSERT_TRUE(p.last_px < 6000);
  }
  TEST_ASSERT_EQUAL_UINT32(FRAME_MS, p.ui.frameDue(model(v, t)));
  // Stuck: after the arrival pulse nothing moves; frames redraw nothing and none are asked for.
  v = stuck();
  for (int i = 0; i < 60; i++, t += FRAME_MS) p.frame(model(v, t));
  TEST_ASSERT_EQUAL_UINT32(0, p.ui.frameDue(model(v, t)));
  t += 500;
  p.frame(model(v, t));
  TEST_ASSERT_EQUAL_INT(0, p.last_px);
  // Stale: the numbers freeze too.
  View s = busy();
  s.state = ServerState::STALE;
  TEST_ASSERT_EQUAL_UINT32(0, p.ui.frameDue(model(s, t)));
}

static void test_outline_glide_redraws_edges_only() {
  Pair p;
  View v = busy();
  uint32_t t = 100000;
  p.frame(model(v, t));
  t += 2000;
  p.frame(model(v, t));
  p.ui.tap(PANE_GPU.x + 30, PANE_GPU.y + 30, model(v, t));
  int worst = 0;
  for (int i = 0; i < 6; i++) {  // the glide frames, before the full pane lands
    t += FRAME_MS;
    p.frame(model(v, t));
    if (p.last_px > worst) worst = p.last_px;
  }
  TEST_ASSERT_TRUE_MESSAGE(worst < 16000, "an outline frame redraws its perimeter, not its area");
}

static void test_touch_targets() {
  View v = busy();
  Ui ui;
  const Model m = model(v, 1000);
  TEST_ASSERT_EQUAL(Action::REDRAW, ui.tap(100, 100, m).kind);
  TEST_ASSERT_EQUAL(Pane::ACTIVITY, ui.focus());
  ui.tap(100, 100, m);  // a tap on the focused pane goes back
  TEST_ASSERT_EQUAL(Pane::NONE, ui.focus());
  ui.tap(100, 300, m);
  TEST_ASSERT_EQUAL(Pane::MODEL, ui.focus());
  TEST_ASSERT_TRUE(ui.swipeDown(m));
  TEST_ASSERT_EQUAL(Pane::NONE, ui.focus());
  TEST_ASSERT_FALSE(ui.swipeDown(m));
  // Server chips: the second one.
  const Action sv = ui.tap(BAR_LAUNCH.right() + 8 + 30 + 10, 12, m);
  TEST_ASSERT_EQUAL(Action::SERVER, sv.kind);
  TEST_ASSERT_EQUAL_INT(1, sv.arg);
  // The launcher: its button, then a page, a stepper, and a tap outside closes it.
  ui.tap(20, 12, m);
  TEST_ASSERT_TRUE(ui.launcherOpen());
  const Action g = ui.tap(LAUNCHER.x + 12 + 82 + 30, LAUNCHER.y + 80, m);
  TEST_ASSERT_EQUAL(Action::LAUNCH, g.kind);
  TEST_ASSERT_EQUAL_INT((int)Item::GRAPHS, g.arg);
  TEST_ASSERT_FALSE(ui.launcherOpen());
  ui.toggleLauncher(m);
  TEST_ASSERT_EQUAL(Action::THEME, ui.tap(LAUNCHER.x + 30, LAUNCHER.y + 240, m).kind);
  TEST_ASSERT_EQUAL_INT(+1, ui.tap(LAUNCHER.right() - 30, LAUNCHER.y + 240, m).arg);
  TEST_ASSERT_EQUAL(Action::BRIGHTNESS, ui.tap(LAUNCHER.x + 30, LAUNCHER.y + 298, m).kind);
  TEST_ASSERT_EQUAL_INT(-1, ui.tap(LAUNCHER.x + 30, LAUNCHER.y + 298, m).arg);
  // A page the config leaves out is drawn dim and does nothing.
  Model no_bridge = m;
  no_bridge.page_mask = pages::pageBit(pages::Page::GRAPHS);
  const Rect agents_btn{(int16_t)(LAUNCHER.x + 12 + 3 * 82), (int16_t)(LAUNCHER.y + 50), 76, 72};
  TEST_ASSERT_EQUAL(Action::NONE, ui.tap(agents_btn.x + 10, agents_btn.y + 10, no_bridge).kind);
  TEST_ASSERT_TRUE(ui.launcherOpen());
  ui.tap(2, 470, m);  // outside the panel
  TEST_ASSERT_FALSE(ui.launcherOpen());
}

// Stuck, stale and down are louder than calm: the status bar turns into a band of the state
// colour, and the activity pane's frame takes it, thick.
static void test_loud_states_fill_the_status_bar() {
  for (int k = 0; k < 3; k++) {
    View v = k == 0 ? stuck() : busy();
    if (k == 1) v.state = ServerState::STALE;
    if (k == 2) v.state = ServerState::DOWN;
    Pair p;
    p.frame(model(v, 100000));
    p.frame(model(v, 103000));  // past the pulse
    const uint16_t want = k == 2 ? theme::STATE_RED : theme::STATE_ORANGE;
    TEST_ASSERT_EQUAL_HEX16(want, p.full[4 * W + 300]);  // the status bar, above its text
    TEST_ASSERT_EQUAL_HEX16(want, p.full[(PANE_ACTIVITY.y + 100) * W + PANE_ACTIVITY.x + 1]);  // pane frame
  }
  View calm = busy();
  Pair p;
  p.frame(model(calm, 100000));
  TEST_ASSERT_EQUAL_HEX16(theme::get(0).rgb565[theme::BG], p.full[4 * W + 300]);
}

static void test_paused_is_blue_quiet_and_still() {
  for (int t = 0; t < theme::count(); t++) {
    View v = busy();
    v.state = ServerState::PAUSED;
    Pair p;
    p.frame(model(v, 100000, t));
    p.frame(model(v, 103000, t));
    TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_BLUE, p.full[4 * W + 300], theme::get(t).name);  // status bar
    TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_BLUE, p.full[(PANE_ACTIVITY.y + 100) * W + PANE_ACTIVITY.x + 1],
                                    theme::get(t).name);  // pane frame
  }
  View v = busy();
  v.state = ServerState::PAUSED;
  Pair p;
  p.frame(model(v, 100000));
  TEST_ASSERT_EQUAL_UINT32(0, p.ui.frameDue(model(v, 100000)));  // no alarm pulse on arrival, no token flow
  // The engine is back: the bar is plain again.
  View back = busy();
  p.frame(model(back, 110000));
  TEST_ASSERT_EQUAL_HEX16(theme::get(0).rgb565[theme::BG], p.full[4 * W + 300]);
}

// Every original theme colours the interface from its own roles.
static void test_original_themes_drive_the_palette() {
  for (int i = 0; i < theme::ORIGINAL_COUNT; i++) {
    const theme::Theme& t = theme::ORIGINAL_THEMES[i];
    const Palette p = palette(t);
    TEST_ASSERT_EQUAL_HEX16(t.rgb565[theme::BG], p.bg);
    TEST_ASSERT_EQUAL_HEX16(t.rgb565[theme::DECODE], p.accent);
    TEST_ASSERT_EQUAL_HEX16(t.rgb565[theme::STATE_BAD], p.fail);
    TEST_ASSERT_TRUE(p.pane0 != p.bg);  // panes stand off the background
    Pair pr;
    View v = busy();
    pr.frame(model(v, 100000, theme::find(t.name)));
    TEST_ASSERT_EQUAL_HEX16(t.rgb565[theme::BG], pr.full[0]);
  }
}

// Settings: without an interface value the screen is exactly the old one; with it, only rows 4
// and 5 differ, and they hold the Interface stepper.
static void test_settings_interface_row() {
  pages::Settings s{2000, 100, 0, 0, "v0", nullptr};
  Grid a, b;
  pages::settings(a, s);
  s.ui = "tiled";
  pages::settings(b, s);
  for (int r = 0; r < GRID_ROWS; r++)
    for (int c = 0; c < GRID_COLS; c++)
      if (r != 4 && r != 5) TEST_ASSERT_TRUE(a.at(c, r) == b.at(c, r));
  const std::string d = b.dump();
  TEST_ASSERT_NOT_EQUAL(std::string::npos, d.find("Interface"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, d.find("tiled"));
  using H = pages::SettingsHit;
  TEST_ASSERT_EQUAL(H::UI_PREV, pages::settingsHit(50, 4 * 24 + 5, s).kind);
  TEST_ASSERT_EQUAL(H::UI_NEXT, pages::settingsHit(400, 5 * 24 + 5, s).kind);
  TEST_ASSERT_EQUAL(H::BRIGHT_PREV, pages::settingsHit(50, 3 * 24 + 5, s).kind);
  s.ui = nullptr;  // as before: the box edge belongs to Brightness, the theme box top to nothing
  TEST_ASSERT_EQUAL(H::BRIGHT_NEXT, pages::settingsHit(400, 4 * 24 + 20, s).kind);
  TEST_ASSERT_EQUAL(H::NONE, pages::settingsHit(30, 5 * 24 + 5, s).kind);
}

// The tiled pages answer taps with the classic pages' results, at the places they draw them.
static void test_tiled_page_hits() {
  // Agents grid: a tile opens its agent, never acts on it; the bulk row acts; nothing is NAV.
  const AgentsView a = demo::demoAgents();
  const Rect t0 = agentTile(0);
  AgentsHit h = tile::agentsHit(t0.x + t0.w / 2, t0.y + t0.h / 2, a, -1);
  TEST_ASSERT_EQUAL(AgentsHit::OPEN, h.kind);
  TEST_ASSERT_EQUAL_INT(0, h.index);
  TEST_ASSERT_NULL(h.action);
  int bulk = 0;
  for (int x = 10; x < 470; x += 4) {
    const AgentsHit b = tile::agentsHit(x, 376, a, -1);
    TEST_ASSERT_TRUE(b.kind != AgentsHit::NAV && b.kind != AgentsHit::OPEN);
    if (b.kind == AgentsHit::ACT || b.kind == AgentsHit::FILTER || b.kind == AgentsHit::PRESETS) bulk++;
  }
  TEST_ASSERT_TRUE(bulk > 0);
  // Detail: back, and the answers row acts on the agent shown (or locks until it is read).
  TEST_ASSERT_EQUAL(AgentsHit::BACK, tile::agentsHit(AGENT_BACK.x + 10, AGENT_BACK.y + 10, a, 1).kind);
  int acts = 0;
  for (int x = 10; x < 470; x += 4) {
    const AgentsHit b = tile::agentsHit(x, 386, a, 1);
    if (b.kind == AgentsHit::ACT || b.kind == AgentsHit::LOCKED) {
      TEST_ASSERT_EQUAL_INT(1, b.index);
      TEST_ASSERT_NOT_NULL(b.action);
      acts++;
    }
    TEST_ASSERT_TRUE(b.kind != AgentsHit::NAV);
  }
  TEST_ASSERT_TRUE(acts > 0);
  // Keys: twelve keys, each answering with its own index.
  KeysView k;
  demo::demoKeys(k, "keys");
  bool seen[KEYS_MAX] = {};
  for (int y = 40; y < 480; y += 6)
    for (int x = 0; x < 480; x += 6) {
      const KeysHit kh = tile::keysHit(x, y, k);
      TEST_ASSERT_TRUE(kh.kind != KeysHit::NAV);
      if (kh.kind == KeysHit::KEY) seen[kh.index] = true;
    }
  for (int i = 0; i < k.n; i++) TEST_ASSERT_TRUE_MESSAGE(seen[i], "every key is reachable");
  // Ask: the list's keys run prompts; an answer has back and a pager.
  AskView q;
  demo::demoAsk(q, "list");
  bool ran = false;
  for (int y = 100; y < 400 && !ran; y += 8) ran = tile::askHit(80, y, q).kind == AskHit::KEY;
  TEST_ASSERT_TRUE(ran);
  demo::demoAsk(q, "answer");
  TEST_ASSERT_EQUAL(AskHit::BACK, tile::askHit(20, 60, q).kind);
  bool paged = false;
  for (int x = 20; x < 460 && !paged; x += 6) paged = tile::askHit(x, 328, q).kind == AskHit::PAGE;
  TEST_ASSERT_TRUE(paged);
  // Models: only rows that act are ROW, and none while a swap runs.
  const ModelsView mv = demo::demoModels();
  bool row_ok = false;
  for (int y = 112; y < 346; y += 4) {
    const ModelsHit mh = tile::modelsHit(200, y, mv);
    if (mh.kind == ModelsHit::ROW) {
      TEST_ASSERT_TRUE(mv.act[mh.index]);
      row_ok = true;
    }
    TEST_ASSERT_TRUE(mh.kind != ModelsHit::NAV);
  }
  TEST_ASSERT_TRUE(row_ok);
  const ModelsView busy_swap = demo::demoModelsFor("swap-loading");
  for (int y = 112; y < 346; y += 4) TEST_ASSERT_TRUE(tile::modelsHit(200, y, busy_swap).kind != ModelsHit::ROW);
  // Settings: steppers, the interface segments, done, and the swatches by theme index.
  using H = pages::SettingsHit;
  pages::Settings st{2000, 80, 0, 0, "v0", "tiled"};
  TEST_ASSERT_EQUAL(H::POLL_PREV, tile::settingsHit(20, 60, st).kind);
  TEST_ASSERT_EQUAL(H::BRIGHT_NEXT, tile::settingsHit(460, 60, st).kind);
  TEST_ASSERT_EQUAL(H::UI_PREV, tile::settingsHit(140, 110, st).kind);
  TEST_ASSERT_EQUAL(H::UI_NEXT, tile::settingsHit(250, 110, st).kind);
  TEST_ASSERT_EQUAL(H::NONE, tile::settingsHit(40, 110, st).kind);
  TEST_ASSERT_EQUAL(H::DONE, tile::settingsHit(400, 110, st).kind);
  const H sw = tile::settingsHit(80, 190, st);
  TEST_ASSERT_EQUAL(H::THEME, sw.kind);
  TEST_ASSERT_EQUAL_INT(pages::themeAt(0, 0), sw.theme);
  st.ui = nullptr;  // without the interface row, it does nothing
  TEST_ASSERT_EQUAL(H::NONE, tile::settingsHit(140, 110, st).kind);
}

// Every tiled page redraws incrementally to the pixels of a full repaint, and its status bar is the
// loud band when the server is stuck.
static void test_tiled_pages_redraw_and_stay_loud() {
  static const char* const PAGE_NAMES[] = {"overview", "graphs", "health", "settings", "agents", "keys", "models", "ask"};
  Pair p;
  View v = busy();
  AgentsView a = demo::demoAgents();
  KeysView k;
  demo::demoKeys(k, "keys");
  AskView q;
  demo::demoAsk(q, "wait");
  ModelsView mv = demo::demoModelsFor("swap-loading");
  pages::Settings st{2000, 80, 0, 0, "v0", "tiled"};
  const pages::Page order[] = {pages::Page::GRAPHS, pages::Page::HEALTH, pages::Page::AGENTS, pages::Page::KEYS,
                               pages::Page::ASK,    pages::Page::MODELS, pages::Page::SETTINGS};
  uint32_t t = 100000;
  for (const pages::Page pg : order) {
    for (int sel = -1; sel <= (pg == pages::Page::AGENTS ? 1 : -1); sel++)
      for (int i = 0; i < 6; i++, t += 250) {
        Model m = model(i < 3 ? v : stuck(), t, 0, &a);
        m.page = pg;
        m.keys = &k, m.ask = &q, m.models = &mv, m.settings = &st;
        m.agent_sel = sel;
        m.frame = i;
        if (i == 2) p.ui.press(240, 200, m);
        if (i == 3) p.ui.release();
        p.frame(m);
        TEST_ASSERT_TRUE_MESSAGE(p.same(), PAGE_NAMES[(int)pg]);
      }
    Model m = model(stuck(), t + 3000, 0, &a);
    m.page = pg;
    m.keys = &k, m.ask = &q, m.models = &mv, m.settings = &st;
    p.frame(m);
    TEST_ASSERT_EQUAL_HEX16_MESSAGE(theme::STATE_ORANGE, p.full[4 * W + 300], PAGE_NAMES[(int)pg]);
  }
}

// Only small regions move off the dashboard: the Ask wait ticks at 5 Hz, other pages ask for no frames.
static void test_tiled_pages_frame_budget() {
  Ui ui;
  View v = busy();
  AskView q;
  demo::demoAsk(q, "wait");
  Model m = model(v, 100000);
  m.page = pages::Page::ASK;
  m.ask = &q;
  TEST_ASSERT_EQUAL_UINT32(200, ui.frameDue(m));
  demo::demoAsk(q, "answer");
  TEST_ASSERT_EQUAL_UINT32(0, ui.frameDue(m));
  m.page = pages::Page::GRAPHS;
  m.ask = nullptr;
  TEST_ASSERT_EQUAL_UINT32(0, ui.frameDue(m));
  // A tap below the status bar on a page is the page's; the bar's launcher button is the interface's.
  TEST_ASSERT_EQUAL(Action::PAGE, ui.tap(240, 300, m).kind);
  ui.tap(20, 12, m);
  TEST_ASSERT_TRUE(ui.launcherOpen());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_blend_and_ease);
  RUN_TEST(test_fonts_cover_the_text_they_draw);
  RUN_TEST(test_round_rect_is_anti_aliased_and_symmetric);
  RUN_TEST(test_gradient_dither_breaks_up_bands);
  RUN_TEST(test_incremental_redraw_matches_full_repaint);
  RUN_TEST(test_motion_costs_little_and_stuck_is_still);
  RUN_TEST(test_outline_glide_redraws_edges_only);
  RUN_TEST(test_touch_targets);
  RUN_TEST(test_loud_states_fill_the_status_bar);
  RUN_TEST(test_paused_is_blue_quiet_and_still);
  RUN_TEST(test_original_themes_drive_the_palette);
  RUN_TEST(test_settings_interface_row);
  RUN_TEST(test_tiled_page_hits);
  RUN_TEST(test_tiled_pages_redraw_and_stay_loud);
  RUN_TEST(test_tiled_pages_frame_budget);
  return UNITY_END();
}
