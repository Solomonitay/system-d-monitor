// Keypad page (local addition, not upstream): the buttons of whichever Mac app is in front, from
// agent_grid.py's /keys. Arduino-free so the host tests cover it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "agents.h"
#include "gfx/grid.h"

constexpr int KEYS_MAX = 12;  // 3 wide, 4 rows
// The screen ignores a tap this soon after the page (its id) changed: the finger meant the old buttons.
constexpr uint32_t KEYS_CHANGE_GUARD_MS = 500;

struct KeysView {
  // The page, from the last /keys answer (parseKeys fills only this part).
  char app[21] = "";
  char id[9] = "";     // what a tap sends back; empty = no page
  char info[47] = "";  // "artist - track [playing]"; empty = none
  uint8_t n = 0;
  char label[KEYS_MAX][11] = {};
  bool confirm[KEYS_MAX] = {};  // flag C: two taps
  char msg[40] = "";            // shown instead of buttons when n is 0
  // Set by the network task and the caller.
  uint32_t changed_ms = 0;  // when id last changed (millis())
  char status[48] = "";     // the last tap's result
  uint32_t status_ms = 0;
  bool prompt = false;  // set by the caller: status is a confirmation prompt
};

// "#K1|app=NAME|id=8HEX|info=TEXT" then "n|label|flags" lines (n counts 1.., label 1-10 printable
// characters, flags "" or "C", at most 12). False, with v untouched, for anything else: a body
// without the first line, a bad or out-of-order line, or a 13th button.
bool parseKeys(const char* body, KeysView& v);
// No page: v shows `msg` and no buttons (and changed_ms is yours to set).
void keysClear(KeysView& v, const char* msg);
// A failed /keys or /models: the bridge's short printable reason ("laptop unseen"), else `fallback`.
// An unsigned 403 (!verified) never shows its body and maps to "bridge: wrong token".
void keysError(int status, const char* body, char* out, size_t len, const char* fallback = "keys unavailable",
               bool verified = true);
// A tap this soon after the page changed is ignored.
bool keysTapGuard(uint32_t now_ms, uint32_t changed_ms);
void keysExpireResult(KeysView& v, uint32_t now_ms);  // a tap result older than AGENTS_RESULT_MS goes

struct KeysHit {
  enum Kind : uint8_t { NONE, NAV, KEY } kind;  // NAV leaves the page
  int index;                                    // button 0.., for KEY
};
KeysHit keysHit(int x, int y, const KeysView& v);

// Two-tap buttons (flag C), with the agents page's timings: a second tap counts from
// AGENTS_CONFIRM_MIN_MS (sooner is touch bounce) until AGENTS_CONFIRM_MS, on the same button of the same page.
struct KeysArm {
  int index = -1;
  char id[9] = "";
  uint32_t at_ms = 0;
};
bool keysArmed(const KeysArm& arm, uint32_t now_ms);
// An arm that still counts for the page on screen: armed, and armed on this page's id. One from another page is
// dropped, so the prompt never names a label that is not on the screen.
bool keysArmLive(const KeysView& v, const KeysArm& arm, uint32_t now_ms);
// HOLD: nothing to send. SEND: send button hit.index. Every call disarms; a first tap on a C button arms.
AgentsTap keysConfirm(const KeysView& v, const KeysHit& h, uint32_t now_ms, KeysArm& arm);
// The two-tap core, shared with the MODELS page: a tap on button `index` of page `id`. tappable: it is a button
// at all; confirm: it takes two taps.
AgentsTap armTap(bool tappable, bool confirm, int index, const char* id, uint32_t now_ms, KeysArm& arm);
void keysArmStatus(const KeysView& v, const KeysArm& arm, char* out, size_t len);  // "tap again: <label>"

namespace pages {
void keys(Grid& g, const KeysView& v, const char* clock);
}
