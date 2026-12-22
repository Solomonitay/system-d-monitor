// Agent grid (local addition, not upstream): one tile per coding agent,
// fed by agent_grid.py. Tapping a tile opens that agent full-screen, where the
// approve/stop/continue buttons live. Arduino-free so the host tests cover it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "gfx/grid.h"
#include "pages.h"

constexpr int AGENT_TILES = 16;  // 4 x 4 tiles of 12x4 cells

// The largest /agents line the bridge sends (every field at its cap, 9 bars and the newline): choices are
// 4 x 40 + 3 = 163 of it. 16 of them plus the meta line must fit the reply buffer.
constexpr int AGENTS_MAX_ROW = 538;
constexpr int AGENTS_BODY_BYTES = 9216;
// Columns the confirmation line may use while a button is armed (the foot row less its settings corner).
constexpr int AGENTS_ARM_COLS = 43;

struct Agent {
  char key[12];   // id the bridge accepts back in /act
  char state;     // B blocked on approval, Q waiting for input, W working, D done
  char type[10];  // claude, codex, ...
  char name[20];
  bool risky;      // this approval is risky: approving takes two taps
  bool remote;     // flag P: it lives on the laptop, not on the Spark
  bool reply;      // flag T: its buttons are text replies a chat bot receives as typed; every one takes two taps
  bool more;       // flag M: its text is longer than the field below; the full text is paged via /text
  uint32_t age_s;  // seconds in the current state
  char choices[4][41];  // up to 40 characters each: answers it is offering (a menu, or replies to its question)
  uint8_t nchoice;
  char use[31];    // usage line for the detail page, display only ("ctx 28% 134 turns 67k out"); empty = none
  char task[96];   // what it was asked to do
  char text[188];  // pending command, or a one-line summary of what it is doing or needs
};

// Paged full text of the open agent (flag M), laid out by the bridge: 46 columns x 11 rows per page.
constexpr int AGENT_TEXT_W = 46, AGENT_TEXT_H = 11, AGENT_TEXT_PAGES = 32;
struct AgentText {
  enum State : uint8_t { NONE, LOADING, READY, FAILED } state = NONE;
  char key[sizeof(Agent::key)] = "";  // the tile these lines were fetched for; never draw them for another
  int page = 0, pages = 0;            // page shown (or being fetched) of `pages`; 0 = not known yet
  uint8_t n = 0;                      // lines on this page
  char line[AGENT_TEXT_H][AGENT_TEXT_W + 1] = {};
  char err[28] = "";                  // why FAILED
};
// Parses a /text reply for the page asked: "#|pages=N|p=P|w=46|h=11" then at most 11 lines of at most 46
// printable characters (blank ones count). Worst case 16 lines x 61 bytes + the meta line, all well within
// the bridge reply buffer. false (and `t` untouched) for anything else; fills pages/page/n/line, state READY.
bool parseText(const char* body, int page, AgentText& t);
void agentsTextError(const char* body, char* out, size_t len);  // the bridge's short reason, else "text unavailable"
int agentsTextPage(int page, int pages, int dir);                // page after an arrow (dir -1/+1): never wraps
// Pages the user has had on screen for the open agent: approving waits until all of them were.
struct AgentsRead {
  char key[sizeof(Agent::key)] = "";
  uint32_t seen = 0;  // bit p set = page p was displayed
};
void agentsMarkRead(AgentsRead& r, const char* key, int page);  // page < 0: just follow the key; a new key starts over
bool agentsMayApprove(const AgentsRead& r, const char* key, int pages);  // every page 0..pages-1 seen for this key
// The network task's next request: an answer always goes before a text fetch.
enum class AgentsReq : uint8_t { NONE, ANSWER, TEXT };
AgentsReq agentsNextReq(bool answer_pending, bool text_pending);

// Launchable agent presets from /presets: "<1..8>|<label up to 10 chars>" lines.
constexpr int AGENT_PRESETS = 8;
struct AgentPresets {
  uint8_t n = 0;
  struct { uint8_t idx; char label[11]; } p[AGENT_PRESETS];
};
// Valid lines only (a malformed or over-long one is skipped, the ninth and later ignored); returns the count.
int parsePresets(const char* body, AgentPresets& out);

struct AgentsView {
  Agent a[AGENT_TILES];
  int n = 0;
  char status[48] = "connecting";  // bottom line: link state or the last tap's result
  uint32_t status_ms = 0;          // when status became a tap result (millis()); 0 = a link state
  int total = 0;                   // agents matching the filter on all pages
  int need = 0;                    // agents in B or Q, whatever the filter
  char health[41] = "";            // why the bridge is unwell; empty = fine
  uint8_t filter = 0;              // AGENTS_FILTER_* shown (set by the caller, not parsed)
  int offset = 0;                  // first agent of the page shown (ditto)
  AgentText text;                  // the open M agent's page (from the network task)
  AgentPresets presets;            // what + NEW can launch (ditto); none = + NEW launches the default
  AgentsRead read;                 // set by the caller: pages shown so far
  bool prompt = false;             // set by the caller: the status line is a confirmation prompt
  bool quiet = false;              // set by the caller: no tap result or confirmation prompt is showing
};

// Grid filter, cycled by tapping its label; the names are what the bridge takes as f=.
enum : uint8_t { AGENTS_ALL, AGENTS_NEED, AGENTS_WORK, AGENTS_DONE };
const char* agentsFilterName(uint8_t f);                 // "all", "need", "work", "done"
uint8_t agentsFilterNext(uint8_t f);                     // ALL -> NEED -> WORK -> DONE -> ALL
void agentsFilterLabel(const AgentsView& v, char* out, size_t len);  // "NEED 3"
// Page offset after a tap on an arrow (dir -1/+1; 0 just clamps): never wraps.
int agentsPageOffset(int offset, int total, int dir);
// The agent to open after answering `answered`: the first B, else the first Q, on
// this page; -1 if none. The list is stale after an answer, hence the exclusion.
int agentsNext(const AgentsView& v, const char* answered);
// Taps after an answer: back on the grid, a tap is ignored for ANSWER ms after the answer; when the
// answer opened the next agent, any touch that went down within ADVANCE ms of it is ignored.
constexpr uint32_t AGENTS_ANSWER_GUARD_MS = 500, AGENTS_ADVANCE_GUARD_MS = 1500;
bool agentsTapTooEarly(uint32_t press_ms, uint32_t now_ms, uint32_t answered_ms, bool advanced);
// Where an answer leads: open agent `next` (>= 0); else the grid, on the NEED filter at page 0 if
// need_filter (others still need the user, on another page or outside this filter).
struct AgentsQueue { int next; bool need_filter; };
AgentsQueue agentsQueue(const AgentsView& v, const char* answered);
// The network task has one pending slot: STORE the new tap, REJECT it (an answer is pending), or DROP
// it (a show must never replace a pending answer). A pending show gives way to anything.
enum class AgentsSlot : uint8_t { STORE, REJECT, DROP };
AgentsSlot agentsSlot(bool pending, bool pending_show, bool show);
// Status text for a tap's reply: the bridge's short printable body if it sent one, else fixed words.
// status 0 = no reply; complete = the 200 body was read to the end; verified = reply carried a valid MAC
// (an unsigned 403 never shows its body and always maps to "bridge: wrong token").
void agentsTapStatus(int status, bool complete, const char* body, char* out, size_t len, bool verified = true);
// A "clock off" refusal (a 403): the bridge tells a caller whose signature verified its own time ("clock off
// 1796955596"; an older bridge says only "clock off"). True for one: out is "clock off +42s" and *offset is my_ts
// (the time the request was signed with) minus the bridge's, in seconds, when that is known: the reply carried a
// valid MAC (verified), the time is ten digits, and the two differ by less than 2^31 s; out says "+42s" only up
// to 99999 s (it would not fit the line), else plain "clock off" with *offset still set. Otherwise out is
// "clock off" and *offset is 0. False, with out and *offset untouched, for any other body.
bool agentsClockOff(const char* body, bool verified, uint32_t my_ts, char* out, size_t len, int32_t* offset);
// The bridge refuses a timestamp further than this from its own clock.
constexpr int32_t AGENTS_CLOCK_WINDOW_S = 30;
// What a board with no clock signs its requests with: the bridge refuses it ("clock off <its time>") and that sets the clock.
constexpr uint32_t AGENTS_PROBE_TS = 1704067200;  // 2024-01-01, the earliest time the board takes as set
// Set the clock from the bridge's time? When this refusal was verified (its MAC covers our signature, so it cannot
// be replayed) and its offset is known and outside the window. NTP still refines it at its next sync.
bool clockFallback(bool verified, int32_t offset);
// A tap result older than this gives way to the health line (only while there is one).
constexpr uint32_t AGENTS_RESULT_MS = 5000;
void agentsExpireResult(AgentsView& v, uint32_t now_ms);
// A successful "show" (opening a tile) leaves the status line alone; only its failure is worth showing.
inline bool agentsShowQuiet(bool show, bool ok) { return show && ok; }
// Nothing worth reading on the status line: empty, or a tap result older than AGENTS_RESULT_MS.
bool agentsQuiet(const AgentsView& v, uint32_t now_ms);

// Parses a required meta line "#3|total=N|need=N|health=..." then "key|state|type|name|flags|age|choices|task|text\n"
// (choices joined by ';') lines; returns the number of agents. Without a meta line total/need are counted here.
int parseAgents(const char* body, AgentsView& v);
void agentAge(uint32_t s, char* out, size_t len);  // "45s", "4m", "2h", "3d"
void agentTileLabel(char state, uint32_t age_s, char* out, size_t len);  // the grid tile's status text: at most 8 characters
int agentIndex(const AgentsView& v, const char* key);  // -1 if it is no longer listed
int agentsNeed(const AgentsView& v);  // how many are B or Q (all pages): waiting on the user
// Should this poll alert? prev_need is the count at the previous successful
// poll, or -1 before the first one (which only sets the baseline).
bool agentsAlert(int prev_need, int need);
// An alert shows the grid only from a metrics page, the keypad or the models page the user is not busy with
// (no touch for QUIET); otherwise, and always from settings, it only pulses.
constexpr uint32_t AGENTS_ALERT_QUIET_MS = 10000;
bool agentsJump(pages::Page page, uint32_t since_touch_ms);
// A queued tap is sent only while this fresh: never long after the finger left.
constexpr uint32_t AGENTS_TAP_MAX_MS = 5000;
bool agentsTapFresh(uint32_t queued_ms, uint32_t now_ms);

struct AgentsHit {
  // NAV leaves the page, OPEN shows a tile's agent, BACK returns to the grid.
  // FILTER cycles the filter; PAGE has index -1/+1 for the arrow tapped.
  // TEXT: a pager arrow on the detail page (index -1/+1). LOCKED: an approving button of an M agent not
  // read to the end. RETRY: the text area while its page failed to load. PRESETS: + NEW with presets on offer opens their page; PRESET (there) launches index.
  enum Kind : uint8_t { NONE, NAV, ACT, OPEN, BACK, FILTER, PAGE, TEXT, LOCKED, PRESETS, PRESET, RETRY } kind;
  int index;           // agent, for ACT, OPEN and LOCKED; -1 for the grid's bulk buttons
  const char* action;  // "ok", "no", "go", "stop", "1".."4" for a choice, or "new"/"stopall"/"clear", for ACT
};
// Touch -> action (pixel coordinates). sel is the agent shown full-screen, or -1
// for the grid. The grid never acts on an agent: approving takes a second tap.
AgentsHit agentsHit(int x, int y, const AgentsView& v, int sel = -1);
AgentsHit agentsPresetHit(int x, int y, const AgentsView& v);  // on the preset page: BACK, PRESET or NONE

// Two-tap confirmation for risky approvals and the bulk buttons (not + NEW).
struct AgentsArm {
  char key[sizeof(Agent::key)] = "";  // empty for a bulk button
  const char* action = nullptr;       // the button waiting for its second tap, or none
  uint32_t at_ms = 0;
  // What was on screen when it was armed: the second tap only confirms that.
  char label[sizeof(Agent::choices[0])] = "";
  char text[sizeof(Agent::text)] = "";
  bool cut = false;  // the label is cut on screen: the prompt shows it whole
  bool reply = false;  // a reply tile's button: the prompt shows the reply to be sent
};
// The full label of the button for `action` if the screen cuts it, else nullptr. A cut label never
// sends on the first tap, since two different answers can look the same.
const char* agentsCutLabel(const Agent& a, const char* action);
// Status line while a button is armed: "send \"<label>\"? tap again" for a reply tile, "tap again: <label>" for a cut label, else "tap again to confirm".
void agentsArmStatus(const AgentsArm& arm, char* out, size_t len);
// A second tap counts from MIN (sooner is touch bounce) until CONFIRM.
constexpr uint32_t AGENTS_CONFIRM_MS = 3000, AGENTS_CONFIRM_MIN_MS = 400;
bool agentsArmed(const AgentsArm& arm, uint32_t now_ms);
// HOLD: nothing to send. SEND: send this ACT. CONFIRMED: send it, and it is a
// risky approval that got its second tap (the bridge wants to be told).
enum class AgentsTap : uint8_t { HOLD, SEND, CONFIRMED };
// Call for every tap on the page: an ACT that needs confirming arms, its
// second tap sends, anything else disarms.
AgentsTap agentsConfirm(const AgentsView& v, const AgentsHit& h, uint32_t now_ms, AgentsArm& arm);

// The answer buttons an agent offers, in order; both interfaces draw them and map taps to them. STOP while
// it works; OK and NO for an approval; CONTINUE when it waits with no choices; else one per choice (No* on
// STATE_BAD, Yes* on STATE_OK). role: the button's colour (theme::Role).
struct AgentAnswer {
  const char* label;
  const char* action;
  uint8_t role;
};
int agentAnswers(const Agent& a, AgentAnswer out[4]);
// The label of an answer that could let a risky command run (OK, or any choice that does not decline), or nullptr.
const char* agentApproving(const Agent& a, const char* action);
// An M agent's approving answers wait until every page of its text was on screen (No never waits).
bool agentMayApprove(const AgentsView& v, const Agent& a);
// The open M agent's text has several pages: the pager shows.
bool agentPagerShown(const AgentsView& v, const Agent& a);
// An agent type's creature: AGENT_SPRITE_H rows of AGENT_SPRITE_W bits, the leftmost block in the top bit;
// and the agent's own colour (an index into theme::SPRITE_RGB, from its key).
constexpr int AGENT_SPRITE_W = 12, AGENT_SPRITE_H = 8;
const uint16_t* agentSprite(const char* type);
uint8_t agentSpriteColour(const char* key);

namespace pages {
// frame: animation step; working creatures on the grid alternate on its parity.
// presets: the preset page (opened by + NEW) instead of the grid.
void agents(Grid& g, const AgentsView& v, const char* clock, int sel = -1, int frame = 0, bool presets = false);
}
