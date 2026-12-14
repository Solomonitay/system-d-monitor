// MODELS page (local addition, not upstream): the models the DGX Spark can serve, from the hub bridge's
// /models, and a two-tap load. It mirrors the keypad page (keys.h). Arduino-free so the host tests cover it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "agents.h"
#include "gfx/grid.h"
#include "keys.h"
#include "swap.h"

constexpr int MODELS_MAX = 40, MODELS_PER_PAGE = 4;
constexpr int MODELS_AGENTS_MAX = 8;

struct ModelsAgent {
  char name[sizeof(Agent::name)] = "";
  char state = 0;       // 'W' working, 'B' approve, 'Q' waiting
  bool remote = false;  // laptop (flag P)
};

struct ModelsView {
  // The list, from the last /models answer (parseModelsPage fills only this part).
  char id[9] = "";      // what a tap sends back; empty = no list
  char state[47] = "";  // the Spark in one line: "serving <label>", "switching <label> 2m", "cockpit down"
  uint8_t n = 0;
  char label[MODELS_MAX][31] = {};
  char st[MODELS_MAX][11] = {};    // "serving", "loaded", "ready", "absent", ...
  bool act[MODELS_MAX] = {};       // flag C: a tap acts, always with two taps; without it the row is display only
  bool force[MODELS_MAX] = {};     // flag F: agents are working, so the second tap is a force (the request carries x=1)
  char note[MODELS_MAX][47] = {};
  char msg[40] = "";               // shown instead of rows when n is 0
  // Active agents snapshot (from /agents, filled by the network task / caller; parseModelsPage leaves it alone).
  bool agents_known = false;   // false until /agents has answered (shows "no data", never a fake 0)
  uint8_t agents_active = 0;   // total active (W/B/Q) agents
  uint8_t agents_working = 0;  // working (W) agents
  uint8_t agents_need = 0;     // agents needing approval/input (B/Q, from bridge meta)
  uint8_t agents_shown = 0;    // entries filled in active[] (working first, then approve, then waiting)
  ModelsAgent active[MODELS_AGENTS_MAX] = {};
  // Set by the network task and the caller.
  int page = 0;             // page shown, 0..; one past the end shows the last
  int armed = -1;           // armed row index (0..n-1) waiting for its second tap, or -1
  uint32_t changed_ms = 0;  // when id last changed (millis())
  char status[48] = "";     // the last tap's result
  uint32_t status_ms = 0;
  bool prompt = false;  // set by the caller: status is a confirmation prompt
  SwapView swap;        // from /swap, polled by the network task while a swap runs (parseModelsPage leaves it alone)
};

// "#M1|id=8HEX|state=TEXT" (TEXT 0-46 printable characters) then at most 40 lines "n|label|state|flags|note":
// n counts 1.., label 1-30 printable, state 1-10 of a-z and space, flags "", "C" or "CF", note 0-46 printable;
// no field holds a bar. Blank lines between rows are skipped, and a line may end in CR LF. False, with v untouched,
// for anything else. An empty list sets msg to "no models".
// Not reentrant (its scratch view is static, to stay off the caller's stack): one task calls it.
// (Not parseModels: that is metrics/server_info.h's parser for a metrics server's /v1/models.)
bool parseModelsPage(const char* body, ModelsView& v);
// No list: v shows `msg` and no rows (and changed_ms is yours to set). For a failed /models, take the text from
// keysError(status, body, out, len, "models unavailable").
void modelsClear(ModelsView& v, const char* msg);
void modelsExpireResult(ModelsView& v, uint32_t now_ms);  // a tap result older than AGENTS_RESULT_MS goes
// Copy active (W/B/Q) agents from an unfiltered /agents snapshot into v. known=false marks them "no data".
void modelsSetAgents(ModelsView& dst, const AgentsView& src, bool known);

// Which endpoint the agents task polls next. On fresh page entry (KEYS or MODELS), fetch that page first
// instead of making the user wait a full poll interval behind /agents; once tried, /agents still gets its turn.
enum class AgentsPoll : uint8_t { AGENTS, KEYS, MODELS };
AgentsPoll agentsNextPoll(bool keys_on, bool models_on, bool fresh_entry, uint32_t since_agents_ms,
                          uint32_t agents_every_ms);

// A swap runs (the bridge's /swap says so, or /models' state says "switching ..."): a row tap does nothing, as the
// bridge would refuse it ("switch running") anyway.
bool modelsSwapBusy(const ModelsView& v);

struct ModelsHit {
  enum Kind : uint8_t { NONE, NAV, ROW, PAGE } kind;  // NAV leaves the page
  int index;                                          // model 0.. (in the whole list) for ROW; -1/+1 for PAGE
};
// Only a row with flag C is a ROW, and not while a swap runs; a display-only row is NONE.
ModelsHit modelsHit(int x, int y, const ModelsView& v);
// The page after an arrow (dir -1/+1; 0 just clamps to the n rows there are): never wraps.
int modelsPage(int page, int n, int dir);

// Two taps for every row, with the keypad's arm and timings (keysArmed, keysTapGuard, AGENTS_CONFIRM_*).
// Call for every tap on the page: a first tap on a row arms it, its second tap sends, anything else disarms.
// HOLD: nothing to send. SEND: load (or unload) model h.index, with x=1 if force[h.index].
AgentsTap modelsConfirm(const ModelsView& v, const ModelsHit& h, uint32_t now_ms, KeysArm& arm);
// An arm that still counts for the list on screen: armed, and armed on this list's id.
bool modelsArmLive(const ModelsView& v, const KeysArm& arm, uint32_t now_ms);
// "tap again: <label>", or "FORCE: agents working - tap again" for an F row.
void modelsArmStatus(const ModelsView& v, const KeysArm& arm, char* out, size_t len);

namespace pages {
void models(Grid& g, const ModelsView& v, const char* clock);
}
