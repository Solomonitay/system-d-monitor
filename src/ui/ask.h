// Quick prompts page (local addition, not upstream): saved prompts the bridge runs on the clipboard with the host's
// own model (agent_grid.py /ask, /askrun, /askres; see docs/plans/2026-12-13-approve-and-quick-prompts-design.md).
// The list is a keypad page (keys.h); the answer is paged like an agent's long text (agents.h). Arduino-free.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "agents.h"
#include "keys.h"

// The screen gives up on a job after this long: a little more than the bridge gives the model (25 s).
constexpr uint32_t ASK_WAIT_MS = 35000;

struct AskView {
  KeysView list;  // the prompt buttons, from /ask
  enum Mode : uint8_t { LIST, WAIT, ANSWER, FAILED } mode = LIST;
  char label[11] = "";  // the prompt that was run
  char id[9] = "";      // the list it was run from: an answer is only fetched for that list
  AgentText ans;        // the page shown, in ANSWER
  int want = 0;         // the page asked for
  char err[28] = "";    // why FAILED
  uint32_t started_ms = 0;
};

// What /askres said: still working ("#|wait"), a page of the answer (the /text format, filled into t for `page`), or junk.
enum class AskRes : uint8_t { WAIT, TEXT, BAD };
AskRes parseAskResult(const char* body, int page, AgentText& t);
bool askTimedOut(uint32_t started_ms, uint32_t now_ms);

struct AskHit {
  // NAV leaves the page (list only), KEY runs prompt `index`, BACK returns to the list, PAGE has index -1/+1.
  enum Kind : uint8_t { NONE, NAV, KEY, BACK, PAGE } kind;
  int index;
};
AskHit askHit(int x, int y, const AskView& v);

namespace pages {
void ask(Grid& g, const AskView& v, const char* clock);
}
