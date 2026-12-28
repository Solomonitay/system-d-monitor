// SPDX-License-Identifier: MIT
// The six pages, the help and theme overlays, and the keys that move between them. Pure functions of
// a Frame (what the sources last said) and a Ui (what the user is looking at): no I/O, so the tests
// draw them from fixtures.
#pragma once
#include <string>
#include <vector>

#include "canvas.h"
#include "source.h"

namespace tui {

enum Page : int { P_DASH, P_STREAMS, P_GRAPHS, P_HEALTH, P_AGENTS, P_MODELS, P_COUNT };
const char* pageName(int page);

constexpr int MIN_COLS = 60, MIN_ROWS = 16;

struct Frame {
  ServerSnap server;
  int nservers = 1;
  BridgeSnap bridge;
  std::string clock;    // "9:14:05 PM"
  uint32_t now_ms = 0;  // nowMs(), for ages and the activity pulse
};

struct Ui {
  int page = P_DASH;
  int server = 0;
  uint8_t filter = AGENTS_ALL;  // agents page: all / need / work / done
  int agent_sel = 0;            // row in the filtered list
  int model_sel = 0;
  bool help = false;
  bool picker = false;
  int picker_sel = 0;
  int picker_from = 0;                    // the theme the picker was opened on; Esc goes back to it
  bool nerd = false;                      // Nerd Font icons in the tab bar
  std::vector<std::string> theme_names;   // the picker's list; entry 0 is "auto"
  int theme_index = 0;                    // the one in use
  std::string theme_label;                // what the footer shows ("omarchy: tokyo-night")
};

enum class Action { NONE, QUIT, REFRESH, THEME };  // THEME: ui.theme_index changed, apply it

// One key press. Moves pages, selections and overlays in `ui`; anything needing the outside world comes
// back as an Action. `f` is only read for list lengths.
Action handleKey(int key, Ui& ui, const Frame& f);

// Draws the whole screen. Clamps the selections in `ui` to what is there to select.
void draw(Canvas& c, const Frame& f, Ui& ui);

// The agents the agents page lists for a filter, most urgent first: approve, waiting, working, done.
std::vector<Agent> agentsFor(const BridgeSnap& b, uint8_t filter);

// A server state as this program words it: the screen's own word, with a marker in front of the ones
// that must not be missed, so they read without colour.
struct StateWord {
  const char* text;  // "OK BUSY", "! STUCK", "!! DOWN", "~ STALE"
  uint8_t role;      // theme::STATE_OK / STATE_WAIT / STATE_BAD
  uint8_t frame;     // the header rule's role
};
StateWord stateWord(ServerState s);

// Text broken into lines of at most `width` columns at spaces (a longer word is cut), at most `max_lines`
// lines; the last ends in an ellipsis if text is left over.
std::vector<std::string> wrap(const std::string& text, int width, int max_lines);

}  // namespace tui
