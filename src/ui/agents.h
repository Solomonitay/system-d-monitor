// Agent grid (local addition, not upstream): one tile per coding agent,
// fed by agent_grid.py. Tapping a tile opens that agent full-screen, where the
// approve/stop/continue buttons live. Arduino-free so the host tests cover it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "gfx/grid.h"

constexpr int AGENT_TILES = 16;  // 4 x 4 tiles of 12x4 cells

struct Agent {
  char key[12];   // id the bridge accepts back in /act
  char state;     // B blocked on approval, Q waiting for input, W working, D done
  char type[10];  // claude, codex, ...
  char name[20];
  char choices[4][22];  // answers it is offering (a menu, or replies to its question)
  uint8_t nchoice;
  char task[96];   // what it was asked to do
  char text[188];  // pending command, or a one-line summary of what it is doing or needs
};

struct AgentsView {
  Agent a[AGENT_TILES];
  int n = 0;
  char status[40] = "connecting";  // bottom line: link state or the last tap's result
};

// Parses "key|state|type|name|choices|task|text\n" (choices joined by ';') lines; returns the number of agents.
int parseAgents(const char* body, AgentsView& v);
int agentIndex(const AgentsView& v, const char* key);  // -1 if it is no longer listed

struct AgentsHit {
  // NAV leaves the page, OPEN shows a tile's agent, BACK returns to the grid.
  enum Kind : uint8_t { NONE, NAV, ACT, OPEN, BACK } kind;
  int index;           // agent, for ACT and OPEN
  const char* action;  // "ok", "no", "go", "stop", or "1".."4" for a choice, for ACT
};
// Touch -> action (pixel coordinates). sel is the agent shown full-screen, or -1
// for the grid. The grid never acts on an agent: approving takes a second tap.
AgentsHit agentsHit(int x, int y, const AgentsView& v, int sel = -1);

namespace pages {
void agents(Grid& g, const AgentsView& v, const char* clock, int sel = -1);
}
