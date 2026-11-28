// Agent grid (local addition, not upstream): one tile per coding agent,
// fed by agent_grid.py. Tapping a tile opens that agent full-screen, where the
// approve/stop/continue buttons live. Arduino-free so the host tests cover it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "gfx/grid.h"
#include "pages.h"

constexpr int AGENT_TILES = 16;  // 4 x 4 tiles of 12x4 cells

struct Agent {
  char key[12];   // id the bridge accepts back in /act
  char state;     // B blocked on approval, Q waiting for input, W working, D done
  char type[10];  // claude, codex, ...
  char name[20];
  bool risky;      // this approval is risky: approving takes two taps
  uint32_t age_s;  // seconds in the current state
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

// Parses "key|state|type|name|flags|age|choices|task|text\n" (choices joined by ';') lines; returns the number of agents.
int parseAgents(const char* body, AgentsView& v);
void agentAge(uint32_t s, char* out, size_t len);  // "45s", "4m", "2h", "3d"
int agentIndex(const AgentsView& v, const char* key);  // -1 if it is no longer listed
int agentsNeed(const AgentsView& v);  // how many are B or Q: waiting on the user
// Should this poll alert? prev_need is the count at the previous successful
// poll, or -1 before the first one (which only sets the baseline).
bool agentsAlert(int prev_need, int need);
// An alert shows the grid only from a metrics page the user is not busy with
// (no touch for QUIET); otherwise, and always from settings, it only pulses.
constexpr uint32_t AGENTS_ALERT_QUIET_MS = 10000;
bool agentsJump(pages::Page page, uint32_t since_touch_ms);
// A queued tap is sent only while this fresh: never long after the finger left.
constexpr uint32_t AGENTS_TAP_MAX_MS = 5000;
bool agentsTapFresh(uint32_t queued_ms, uint32_t now_ms);

struct AgentsHit {
  // NAV leaves the page, OPEN shows a tile's agent, BACK returns to the grid.
  enum Kind : uint8_t { NONE, NAV, ACT, OPEN, BACK } kind;
  int index;           // agent, for ACT and OPEN; -1 for the grid's bulk buttons
  const char* action;  // "ok", "no", "go", "stop", "1".."4" for a choice, or "new"/"stopall"/"clear", for ACT
};
// Touch -> action (pixel coordinates). sel is the agent shown full-screen, or -1
// for the grid. The grid never acts on an agent: approving takes a second tap.
AgentsHit agentsHit(int x, int y, const AgentsView& v, int sel = -1);

// Two-tap confirmation for risky approvals and the bulk buttons (not + NEW).
struct AgentsArm {
  char key[sizeof(Agent::key)] = "";  // empty for a bulk button
  const char* action = nullptr;       // the button waiting for its second tap, or none
  uint32_t at_ms = 0;
  // What was on screen when it was armed: the second tap only confirms that.
  char label[sizeof(Agent::choices[0])] = "";
  char text[sizeof(Agent::text)] = "";
};
// A second tap counts from MIN (sooner is touch bounce) until CONFIRM.
constexpr uint32_t AGENTS_CONFIRM_MS = 3000, AGENTS_CONFIRM_MIN_MS = 400;
bool agentsArmed(const AgentsArm& arm, uint32_t now_ms);
// HOLD: nothing to send. SEND: send this ACT. CONFIRMED: send it, and it is a
// risky approval that got its second tap (the bridge wants to be told).
enum class AgentsTap : uint8_t { HOLD, SEND, CONFIRMED };
// Call for every tap on the page: an ACT that needs confirming arms, its
// second tap sends, anything else disarms.
AgentsTap agentsConfirm(const AgentsView& v, const AgentsHit& h, uint32_t now_ms, AgentsArm& arm);

namespace pages {
// frame: animation step; working creatures on the grid alternate on its parity.
void agents(Grid& g, const AgentsView& v, const char* clock, int sel = -1, int frame = 0);
}
