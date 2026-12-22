// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

#include "gfx/theme.h"
#include "tile/scene.h"
#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"
#include "ui/pages.h"
#include "ui/view.h"

// The tiled interface (local addition): a status bar and three panes in a
// master / stack layout on the dashboard, the same status bar over tiled
// versions of every other page (graphs, health, agents, keys, ask, models,
// settings), a launcher overlay for pages, themes and settings, and short
// eased animations. Settings → Interface "tiled" switches every page to it.
// It draws with the same theme roles as the classic screens, so every theme
// (the six original ones included) colours it too. Arduino-free: the host
// tests and the preview renderer drive it with a fake clock.
namespace tile {

// Screen layout (px).
constexpr int SCREEN = 480;
constexpr int BAR_H = 32;  // status bar
constexpr int GAP = 8;
constexpr int RADIUS = 12;
constexpr Rect BAR_LAUNCH{8, 4, 34, 24};
constexpr Rect BAR_HOME{46, 4, 34, 24};  // pages other than the dashboard: back to it
constexpr Rect PANE_ACTIVITY{8, 40, 464, 208};
constexpr Rect PANE_MODEL{8, 256, 228, 216};
constexpr Rect PANE_GPU{244, 256, 228, 216};
constexpr Rect PANE_FULL{8, 40, 464, 432};
constexpr Rect CONTENT{8, 40, 464, 432};  // a page's area below the status bar
constexpr Rect LAUNCHER{24, 46, 432, 340};

enum class Pane : uint8_t { NONE, ACTIVITY, MODEL, GPU };

// Launcher buttons, in grid order (5 x 2).
enum class Item : uint8_t { HOME, GRAPHS, HEALTH, AGENTS, MODELS, KEYS, ASK, SETTINGS, CLASSIC, SLEEP, COUNT };

// Colours of the interface, derived from a theme's roles.
struct Palette {
  uint16_t bg, pane0, pane1, raised, border, accent, text, label, dim, title;
  uint16_t good, warn, bad, decode, prefill;
  uint16_t ok, wait, fail, paused;   // fixed state colours
  uint16_t ok_ink, wait_ink, fail_ink, paused_ink;  // text on a filled state colour
  uint16_t ink;                      // text on the accent
};
Palette palette(const theme::Theme& t);

// What one frame shows. Pointers stay owned by the caller.
struct Model {
  const View* v = nullptr;
  const AgentsView* agents = nullptr;  // nullptr: no agent bridge configured
  const theme::Theme* theme = nullptr;
  uint8_t brightness_pct = 100;
  uint8_t page_mask = 0;  // pages reachable (ui/nav.h pageBit)
  uint32_t now = 0;       // ms
  pages::Page page = pages::Page::OVERVIEW;  // the page shown; OVERVIEW is the dashboard
  // What the other pages show (nullptr on every page but their own).
  const KeysView* keys = nullptr;
  const ModelsView* models = nullptr;
  const AskView* ask = nullptr;
  const pages::Settings* settings = nullptr;
  int agent_sel = -1;     // AGENTS: the agent open full-screen, -1 = the grid
  bool presets = false;   // AGENTS: the preset list (+ NEW)
  int frame = 0;          // AGENTS: the creatures' step (main.cpp bumps it once a second)
  const AgentsArm* agents_arm = nullptr;  // AGENTS: the button waiting for its second tap, if armed
  int armed = -1;         // KEYS / ASK: the key waiting for its second tap
  const char* ota = nullptr;  // an update's full-screen message instead of everything else
  bool ota_error = false;
};

// What a touch asks main.cpp to do.
struct Action {
  // PAGE: not the interface's (status bar, launcher): the page's own hit test (tile/pages.h) decides.
  enum Kind : uint8_t { NONE, REDRAW, SERVER, LAUNCH, THEME, BRIGHTNESS, PAGE } kind = NONE;
  int arg = 0;  // SERVER: index; LAUNCH: Item; THEME / BRIGHTNESS: -1 / +1
};

// How loud the server's state is in the interface.
enum class Loud : uint8_t { CALM, PAUSED, WAIT, FAIL };  // quietest first

class Ui {
 public:
  // Input (pixel coordinates). press: finger down (highlight only); tap: finger lifted as a tap.
  void press(int x, int y, const Model& m);
  void release() { pressed_ = -1, press_x_ = press_y_ = -1; }
  Action tap(int x, int y, const Model& m);
  // Swipe up: launcher; swipe down: close it, or collapse a focused pane. Horizontal swipes
  // switch servers in main.cpp, which calls serverChanged for the glide.
  void swipeUp(const Model& m) { openLauncher(m.now); }
  bool swipeDown(const Model& m);  // false: nothing to close
  void toggleLauncher(const Model& m);
  void serverChanged(int from, int to, uint32_t now);
  void reset();  // back to the plain dashboard, no animation (wake, interface switch)

  // Builds the frame for m.now (advances the token flow).
  void build(Scene& s, const Model& m);
  // Closes the launcher without an action (a page change from elsewhere, an alert's jump).
  void closeLauncher() { launcher_ = false; }
  // How soon a time-driven frame is due: 0 = nothing moves (draw on data only), else ms.
  uint32_t frameDue(const Model& m) const;

  bool launcherOpen() const { return launcher_; }
  Pane focus() const { return focus_; }

 private:
  void openLauncher(uint32_t now);
  void focusPane(Pane p, uint32_t now);
  void collapse(uint32_t now);
  bool animating(uint32_t now) const;

  Pane focus_ = Pane::NONE;
  Pane morph_pane_ = Pane::NONE;  // the pane whose outline is gliding
  bool morph_open_ = false;       // gliding out to full size (else back in)
  uint32_t morph_t0_ = 0;
  bool launcher_ = false;
  uint32_t launcher_t0_ = 0;
  int pressed_ = -1;  // 0..2 panes, 10+ launcher items, 30 bar
  int press_x_ = -1, press_y_ = -1;  // pages: where the finger is down (their buttons light up)
  int server_from_ = -1, server_to_ = -1;
  uint32_t server_t0_ = 0;
  // Alarm pulse: the loudest state seen, and when it got louder.
  Loud loud_ = Loud::CALM;
  uint8_t alert_level_ = 0;
  uint32_t pulse_t0_ = 0;
  bool pulsing_ = false;
  // Token flow: phase in px, advanced by build() from the decode speed.
  float flow_phase_ = 0.0f;
  uint32_t flow_ms_ = 0;
  bool flow_started_ = false;
};

// Animation curve (exposed for tests): ease-out cubic of t in 0..1.
float easeOut(float t);
constexpr uint32_t MORPH_MS = 220, LAUNCH_MS = 200, PULSE_MS = 1200, GLIDE_MS = 180;
constexpr uint32_t FRAME_MS = 33;  // ~30 fps while something moves
constexpr uint32_t ASK_FRAME_MS = 200;  // the Ask page's progress bar while a prompt runs

}  // namespace tile
