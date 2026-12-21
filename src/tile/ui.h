// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

#include "gfx/theme.h"
#include "tile/scene.h"
#include "ui/agents.h"
#include "ui/view.h"

// The tiled interface (local addition): a status bar and three panes in a
// master / stack layout, a launcher overlay for pages, themes and settings,
// and short eased animations. It replaces the Overview when Settings →
// Interface is "tiled"; every other page stays the classic one. It draws
// with the same theme roles as the classic screens, so every theme (the six
// original ones included) colours it too. Arduino-free: the host tests and
// the preview renderer drive it with a fake clock.
namespace tile {

// Screen layout (px).
constexpr int SCREEN = 480;
constexpr int BAR_H = 32;  // status bar
constexpr int GAP = 8;
constexpr int RADIUS = 12;
constexpr Rect BAR_LAUNCH{8, 4, 34, 24};
constexpr Rect PANE_ACTIVITY{8, 40, 464, 208};
constexpr Rect PANE_MODEL{8, 256, 228, 216};
constexpr Rect PANE_GPU{244, 256, 228, 216};
constexpr Rect PANE_FULL{8, 40, 464, 432};
constexpr Rect LAUNCHER{24, 46, 432, 410};

enum class Pane : uint8_t { NONE, ACTIVITY, MODEL, GPU };

// Launcher buttons, in grid order (3 x 3).
enum class Item : uint8_t { GRAPHS, HEALTH, AGENTS, MODELS, KEYS, ASK, SETTINGS, CLASSIC, SLEEP, COUNT };

// Colours of the interface, derived from a theme's roles.
struct Palette {
  uint16_t bg, pane0, pane1, raised, border, accent, text, label, dim, title;
  uint16_t good, warn, bad, decode, prefill;
  uint16_t ok, wait, fail;           // fixed state colours
  uint16_t ok_ink, wait_ink, fail_ink;  // text on a filled state colour
  uint16_t ink;                      // text on the accent
};
Palette palette(const theme::Theme& t);

// What one frame shows. Pointers stay owned by the caller.
struct Model {
  const View* v = nullptr;
  const AgentsView* agents = nullptr;  // nullptr: no agent bridge configured
  const theme::Theme* theme = nullptr;
  uint8_t brightness_pct = 100;
  uint8_t page_mask = 0;  // classic pages reachable (ui/nav.h pageBit)
  uint32_t now = 0;       // ms
};

// What a touch asks main.cpp to do.
struct Action {
  enum Kind : uint8_t { NONE, REDRAW, SERVER, LAUNCH, THEME, BRIGHTNESS } kind = NONE;
  int arg = 0;  // SERVER: index; LAUNCH: Item; THEME / BRIGHTNESS: -1 / +1
};

// How loud the server's state is in the interface.
enum class Loud : uint8_t { CALM, WAIT, FAIL };

class Ui {
 public:
  // Input (pixel coordinates). press: finger down (highlight only); tap: finger lifted as a tap.
  void press(int x, int y, const Model& m);
  void release() { pressed_ = -1; }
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

}  // namespace tile
