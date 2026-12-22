// SPDX-License-Identifier: MIT
// The tiled Agents page: a 4 x 4 grid of agent cards (the creature, its state as a filled bar, a thick
// frame in the state colour when it needs the user), the bulk buttons and the pager; an agent's detail
// with its text, the answer buttons and the two-tap prompt; the preset list behind + NEW. The answers,
// the two-tap rules and the lock until a long text was read are the classic page's (ui/agents.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tile/kit.h"
#include "tile/pages.h"

namespace tile {

using namespace kit;

namespace {

constexpr int TILE_W = 110, TILE_H = 72, TILE_GAP_X = 8, TILE_GAP_Y = 6;
constexpr int BULK_Y = 354, BULK_H = 44;
constexpr Rect GRID_STATUS{8, 404, 464, 30};
constexpr Rect GRID_PAGER{232, 440, 240, 32};
// Detail page.
constexpr Rect HEAD{72, 40, 400, 52};
constexpr Rect TEXT_CARD{8, 100, 464, 250};
constexpr int TEXT_X = 22, TEXT_Y = 112, TEXT_LINE = 18;
constexpr Rect TEXT_PAGER{20, 312, 440, 32};
constexpr int ANSWER_Y = 358, ANSWER_H = 56;
constexpr Rect DETAIL_STATUS{8, 424, 464, 40};
// Preset page.
constexpr int PRESET_Y = 100, PRESET_H = 54, PRESET_STEP = 62;

struct Btn {
  Rect r;
  const char* label;
  const char* action;
  uint8_t role;
};

// The grid's strip: + NEW and the filter always, STOP ALL and CLR DONE only when some agent is in the
// state they act on; each in its own column (as the classic strip).
int bulkButtons(const AgentsView& v, Btn out[4]) {
  bool working = false, done = false;
  for (int i = 0; i < v.n; i++) working |= v.a[i].state == 'W', done |= v.a[i].state == 'D';
  static char filter[16];  // "NEED 3"; drawn and hit-tested on one thread
  agentsFilterLabel(v, filter, sizeof filter);
  const auto at = [](int col) { return Rect{(int16_t)(8 + col * (TILE_W + TILE_GAP_X)), BULK_Y, TILE_W, BULK_H}; };
  int n = 0;
  out[n++] = {at(0), "+ NEW", "new", theme::VALUE};
  out[n++] = {at(1), filter, "filter", theme::LABEL};
  if (working) out[n++] = {at(2), "STOP ALL", "stopall", theme::STATE_WAIT};
  if (done) out[n++] = {at(3), "CLR DONE", "clear", theme::DIM};
  return n;
}

// The answer buttons of the open agent, in one row of equal width.
int answerButtons(const Agent& a, Btn out[4]) {
  AgentAnswer ans[4];
  const int n = agentAnswers(a, ans);
  const int w = (464 - 8 * (n - 1)) / (n < 1 ? 1 : n);
  for (int i = 0; i < n; i++)
    out[i] = {Rect{(int16_t)(8 + i * (w + 8)), ANSWER_Y, (int16_t)w, ANSWER_H}, ans[i].label, ans[i].action, ans[i].role};
  return n;
}

int presetButtons(const AgentsView& v, Btn out[AGENT_PRESETS]) {
  static const char* const DIGIT[] = {"1", "2", "3", "4", "5", "6", "7", "8"};
  for (int i = 0; i < v.presets.n; i++)
    out[i] = {Rect{(int16_t)(i % 2 ? 244 : 8), (int16_t)(PRESET_Y + i / 2 * PRESET_STEP), 228, PRESET_H}, v.presets.p[i].label,
              DIGIT[v.presets.p[i].idx - 1], theme::VALUE};
  return v.presets.n;
}

const char* hitButton(const Btn* b, int n, int x, int y) {
  for (int i = 0; i < n; i++)
    if (inside(b[i].r, x, y)) return b[i].action;
  return nullptr;
}

uint16_t roleColour(const Ctx& c, uint8_t role) { return c.m.theme->rgb565[role]; }
uint16_t roleInk(const Ctx& c, uint8_t role) { return c.m.theme->rgb565[theme::inkOn(role)]; }

// A bridge line's tone: a link state (no tap result) that is not merely starting is a failure; a tap result
// that reads like an error is one too.
bool errorish(const char* s) {
  return strstr(s, "fail") || strstr(s, "down") || strstr(s, "error") || strstr(s, "unavailable") || strstr(s, "clock off") ||
         strstr(s, "wrong token") || strstr(s, "expired") || strstr(s, "too late") || strstr(s, "unseen") ||
         strncmp(s, "bridge", 6) == 0;
}
bool starting(const char* s) {
  return strncmp(s, "connecting", 10) == 0 || strncmp(s, "waiting", 7) == 0 || strncmp(s, "syncing", 7) == 0 ||
         strncmp(s, "loading", 7) == 0 || strncmp(s, "sending", 7) == 0 || strncmp(s, "busy", 4) == 0;
}

void creature(Ctx& c, int x, int y, const Agent& a, int scale) {
  const uint16_t* sprite = agentSprite(a.type);
  uint16_t rows[AGENT_SPRITE_H];
  // A working creature squats on odd steps: everything above the feet drops one row.
  const bool squat = a.state == 'W' && c.m.frame % 2;
  for (int r = 0; r < AGENT_SPRITE_H; r++) {
    const int src = squat && r < AGENT_SPRITE_H - 1 ? r - 1 : r;
    rows[r] = src < 0 ? 0 : sprite[src];
  }
  uint16_t col = theme::SPRITE_RGB[agentSpriteColour(a.key)];
  if (a.state == 'D') col = mix(c.p.pane1, col, 50);
  c.s.bits(x, y, rows, AGENT_SPRITE_W, AGENT_SPRITE_H, scale, col);
}

uint8_t stateRole(char s) {
  return s == 'B' ? theme::STATE_BAD : s == 'Q' ? theme::STATE_WAIT : s == 'W' ? theme::STATE_OK : theme::DIM;
}

void agentCard(Ctx& c, const Rect& r, const Agent& a) {
  const bool need = a.state == 'B' || a.state == 'Q';
  const uint16_t sc = roleColour(c, stateRole(a.state));
  const bool down = c.down(r);
  // Needs the user: a thick frame and a tint in the state colour. Done: receded.
  const uint16_t fr = down ? c.p.accent : need ? sc : a.state == 'D' ? mix(c.p.pane1, c.p.border, 40) : c.p.border;
  panel(c, r, fr, need ? 3 : down ? 2 : 1, sc, need ? 12 : 0);
  creature(c, r.x + 9, r.y + 9, a, 3);
  char age[8];
  agentAge(a.age_s, age, sizeof age);
  c.s.text(r.x + 52, r.y + 22, F_SB, age, need ? sc : c.p.label);
  // Corner badges: a risky approval, an agent on the laptop; the type takes what is left of the row.
  int bx = r.right() - 8;
  if (a.remote) {
    c.s.roundRect(Rect{(int16_t)(bx - 16), (int16_t)(r.y + 6), 16, 16}, 8, c.p.raised);
    c.s.textCentre(bx - 8, r.y + 6, F_SB, "L", c.p.label);
    bx -= 20;
  }
  if (a.state == 'B' && a.risky) {
    c.s.roundRect(Rect{(int16_t)(bx - 16), (int16_t)(r.y + 6), 16, 16}, 8, c.p.fail);
    c.s.textCentre(bx - 8, r.y + 6, F_SB, "!", c.p.fail_ink);
    bx -= 20;
  }
  char t[16];
  fit(t, sizeof t, a.type, (bx + 2 - (r.x + 52)) / 7);
  c.s.text(r.x + 52, r.y + 8, F_S, t, c.p.dim);
  char name[24];
  fit(name, sizeof name, a.name, (r.w - 16) / 7);
  c.s.text(r.x + 8, r.y + 36, F_SB, name, a.state == 'D' ? c.p.label : c.p.title);
  // The state as a filled bar along the bottom, as on the classic tile.
  char label[24];
  agentTileLabel(a.state, a.age_s, label, sizeof label);
  const Rect bar{(int16_t)(r.x + 6), (int16_t)(r.bottom() - 21), (int16_t)(r.w - 12), 16};
  if (a.state == 'D') {
    c.s.roundRect(bar, 8, c.p.raised);
    c.s.textCentre(bar.x + bar.w / 2, bar.y, F_SB, label, c.p.dim);
  } else {
    c.s.roundRect(bar, 8, sc);
    c.s.textCentre(bar.x + bar.w / 2, bar.y, F_SB, label, roleInk(c, stateRole(a.state)));
  }
}

void backButton(Ctx& c) {
  const Rect& r = AGENT_BACK;
  const bool down = c.down(r);
  c.s.roundRect(r, 12, down ? c.p.accent : c.p.raised);
  c.s.textCentre(r.x + r.w / 2, r.y + (r.h - 29) / 2 - 1, F_L, "\xE2\x80\xB9", down ? c.p.ink : c.p.title);
}

// The status line under a bridge page: a prompt, a failure, or a quiet tap result.
void bridgeStatus(Ctx& c, const Rect& r, const AgentsView& v) {
  const bool unwell = !v.status[0] && v.health[0];
  if (unwell) {
    char t[64];
    snprintf(t, sizeof t, "bridge: %s", v.health);
    return statusLine(c, r, t, Tone::FAIL);
  }
  if (!v.status[0]) return;
  const Tone tone = v.prompt ? Tone::PROMPT : errorish(v.status) ? Tone::FAIL : starting(v.status) ? Tone::WAIT : Tone::INFO;
  statusLine(c, r, v.status, tone);
}

void grid(Ctx& c, const AgentsView& v) {
  for (int i = 0; i < v.n && i < AGENT_TILES; i++) agentCard(c, agentTile(i), v.a[i]);
  if (v.n == 0) {
    const char* msg = v.filter == AGENTS_NEED ? "nothing needs you"
                      : v.filter == AGENTS_WORK ? "nothing working"
                      : v.filter == AGENTS_DONE ? "nothing finished" : "no agents running";
    const Rect r{8, 40, 464, 306};
    panel(c, r, mix(c.p.pane1, c.p.border, 50), 1);
    c.s.icon(240 - 11, 150, ICON_BOT, 22, c.p.dim);
    c.s.textCentre(240, 182, F_M, msg, c.p.dim);
  }
  Btn b[4];
  const AgentsArm* arm = c.m.agents_arm;
  for (int i = 0, n = bulkButtons(v, b); i < n; i++) {
    const bool armed = arm && arm->action && !arm->key[0] && !strcmp(arm->action, b[i].action);
    const bool filter = !strcmp(b[i].action, "filter");
    if (armed) button(c, b[i].r, b[i].label, c.p.wait, c.p.wait_ink, Look::FILL, F_SB);
    else button(c, b[i].r, b[i].label, filter ? c.p.label : roleColour(c, b[i].role), c.p.text, Look::OUTLINE, F_SB);
  }
  bridgeStatus(c, GRID_STATUS, v);
  // Bottom row: how many, and how many need the user (filled, loud); the pager with more than 16.
  char line[32];
  snprintf(line, sizeof line, "%d agent%s", v.total, v.total == 1 ? "" : "s");
  int x = c.s.text(14, 447, F_MB, line, c.p.label);
  if (v.need) {
    snprintf(line, sizeof line, "%d NEED YOU", v.need);
    pillLeft(c, x + 12, 444, F_MB, line, c.p.wait, c.p.wait_ink, 26);
  }
  if (v.total > AGENT_TILES) pager(c, GRID_PAGER, v.offset / AGENT_TILES, (v.total + AGENT_TILES - 1) / AGENT_TILES);
}

void detail(Ctx& c, const AgentsView& v, const Agent& a) {
  backButton(c);
  const uint8_t role = stateRole(a.state);
  const bool need = a.state == 'B' || a.state == 'Q';
  panel(c, HEAD, need ? roleColour(c, role) : c.p.border, need ? 2 : 1, roleColour(c, role), need ? 12 : 0);
  creature(c, HEAD.x + 10, HEAD.y + 10, a, 4);
  const char* word = a.state == 'B' ? "APPROVE?" : a.state == 'Q' ? "WAITING" : a.state == 'W' ? "WORKING" : "DONE";
  const int px = pill(c, HEAD.right() - 10, HEAD.y + 8, F_SB, word, roleColour(c, role), roleInk(c, role), 22);
  char age[8];
  agentAge(a.age_s, age, sizeof age);
  const int ax = c.s.textRight(px - 8, HEAD.y + 11, F_S, age, c.p.dim);
  char name[48];
  fit(name, sizeof name, a.name, (ax - 8 - (HEAD.x + 64)) / 9);
  const int nx = c.s.text(HEAD.x + 64, HEAD.y + 8, F_MB, name, c.p.title);
  if (nx + 8 + 7 * 3 < ax - 8) {
    char t[16];
    fit(t, sizeof t, a.type, (ax - 16 - nx) / 7);
    c.s.text(nx + 8, HEAD.y + 11, F_S, t, c.p.dim);
  }
  if (a.use[0]) c.s.text(HEAD.x + 64, HEAD.y + 30, F_S, a.use, c.p.label, HEAD.right() - 12 - (HEAD.x + 64));
  else if (a.remote) c.s.text(HEAD.x + 64, HEAD.y + 30, F_S, "on the laptop", c.p.dim);

  // The text: what it was asked and what it is doing or needs, or the paged long text.
  const AgentText& t = v.text;
  const bool mine = !strcmp(t.key, a.key);
  const bool failed = a.more && mine && t.state == AgentText::FAILED;
  panel(c, TEXT_CARD, failed ? c.p.fail : c.p.border, failed ? 2 : 1);
  const int cols = AGENT_TEXT_W;
  if (!a.more) {
    if (!a.task[0] && !a.text[0]) {
      c.s.text(TEXT_X, TEXT_Y, F_M, "no data", c.p.dim);
    } else {
      const int used = wrap(c, TEXT_X, TEXT_Y, cols, 2, F_M, TEXT_LINE, a.task, c.p.label);
      wrap(c, TEXT_X, TEXT_Y + used * TEXT_LINE + (used ? 6 : 0), cols, AGENT_TEXT_H - used, F_M, TEXT_LINE, a.text,
           a.state == 'B' ? c.p.title : c.p.text);
    }
  } else if (!mine || t.state == AgentText::NONE || t.state == AgentText::LOADING) {
    c.s.text(TEXT_X, TEXT_Y, F_M, "loading\xE2\x80\xA6", c.p.dim);
  } else if (failed) {
    c.s.text(TEXT_X, TEXT_Y, F_MB, t.err, c.p.fail);
    c.s.text(TEXT_X, TEXT_Y + 24, F_S, "tap here to try again", c.p.label);
  } else {
    for (int i = 0; i < t.n; i++) c.s.text(TEXT_X, TEXT_Y + i * TEXT_LINE, F_M, t.line[i], c.p.text);
  }
  if (agentPagerShown(v, a)) pager(c, TEXT_PAGER, t.page, t.pages);

  // The answers. An approving one waits (dimmed) until every page of a long text was shown.
  Btn b[4];
  const bool locked = !agentMayApprove(v, a);
  const AgentsArm* arm = c.m.agents_arm;
  for (int i = 0, n = answerButtons(a, b); i < n; i++) {
    const bool armed = arm && arm->action && !strcmp(arm->key, a.key) && !strcmp(arm->action, b[i].action);
    if (armed) {
      button(c, b[i].r, b[i].label, c.p.wait, c.p.wait_ink, Look::FILL, F_MB);
      c.s.frame(b[i].r, 12, 3, c.p.title);
    } else if (locked && agentApproving(a, b[i].action)) {
      button(c, b[i].r, b[i].label, c.p.raised, mix(c.p.raised, c.p.dim, 70), Look::FILL, F_MB);
    } else {
      button(c, b[i].r, b[i].label, roleColour(c, b[i].role), roleInk(c, b[i].role), Look::FILL, F_MB);
    }
  }
  // The warning waits for a quiet status line: a tap result or the confirmation prompt matters more.
  if (a.risky && v.quiet) statusLine(c, DETAIL_STATUS, "RISKY COMMAND: tap twice to approve", Tone::FAIL);
  else if (a.reply && v.quiet) statusLine(c, DETAIL_STATUS, "tap a reply twice to send it", Tone::INFO);
  else if (locked && v.quiet) statusLine(c, DETAIL_STATUS, "read to the last page to approve", Tone::INFO);
  else bridgeStatus(c, DETAIL_STATUS, v);
}

void presetPage(Ctx& c, const AgentsView& v) {
  backButton(c);
  panel(c, HEAD, c.p.border, 1);
  c.s.icon(HEAD.x + 14, HEAD.y + 15, ICON_BOT, 22, c.p.accent);
  c.s.text(HEAD.x + 46, HEAD.y + 9, F_MB, "Start a new agent", c.p.title);
  c.s.text(HEAD.x + 46, HEAD.y + 29, F_S, "pick what it runs", c.p.label);
  Btn b[AGENT_PRESETS];
  for (int i = 0, n = presetButtons(v, b); i < n; i++) button(c, b[i].r, b[i].label, c.p.raised, c.p.title, Look::QUIET, F_MB);
  bridgeStatus(c, GRID_STATUS, v);
}

}  // namespace

Rect agentTile(int i) {
  return Rect{(int16_t)(8 + (i % AGENT_COLS) * (TILE_W + TILE_GAP_X)), (int16_t)(40 + (i / AGENT_COLS) * (TILE_H + TILE_GAP_Y)), TILE_W,
              TILE_H};
}

namespace kit {
void agentsPage(Ctx& c) {
  if (!c.m.agents) return;
  const AgentsView& v = *c.m.agents;
  const int sel = c.m.agent_sel;
  if (sel >= 0 && sel < v.n) return detail(c, v, v.a[sel]);
  if (c.m.presets) return presetPage(c, v);
  grid(c, v);
}
}  // namespace kit

AgentsHit agentsHit(int x, int y, const AgentsView& v, int sel) {
  if (sel >= 0 && sel < v.n) {
    if (inside(AGENT_BACK, x, y)) return {AgentsHit::BACK, -1, nullptr};
    const Agent& a = v.a[sel];
    if (a.more && v.text.state == AgentText::FAILED && !strcmp(v.text.key, a.key) && inside(TEXT_CARD, x, y) &&
        !(agentPagerShown(v, a) && inside(TEXT_PAGER, x, y)))
      return {AgentsHit::RETRY, sel, nullptr};  // a tap on the error asks for that page again
    if (agentPagerShown(v, a) && inside(TEXT_PAGER, x, y)) {
      const int d = pagerHit(TEXT_PAGER, x, y);
      return {d ? AgentsHit::TEXT : AgentsHit::NONE, d, nullptr};
    }
    // Only the buttons act, so brushing the text cannot answer anything.
    Btn b[4];
    if (const char* action = hitButton(b, answerButtons(a, b), x, y))
      return {agentApproving(a, action) && !agentMayApprove(v, a) ? AgentsHit::LOCKED : AgentsHit::ACT, sel, action};
    return {AgentsHit::NONE, -1, nullptr};
  }
  if (v.total > AGENT_TILES && inside(GRID_PAGER, x, y)) {
    const int d = pagerHit(GRID_PAGER, x, y);
    return {d ? AgentsHit::PAGE : AgentsHit::NONE, d, nullptr};
  }
  Btn bulk[4];
  if (const char* action = hitButton(bulk, bulkButtons(v, bulk), x, y)) {
    if (!strcmp(action, "new") && v.presets.n) return {AgentsHit::PRESETS, -1, nullptr};  // pick one first
    return !strcmp(action, "filter") ? AgentsHit{AgentsHit::FILTER, -1, nullptr} : AgentsHit{AgentsHit::ACT, -1, action};
  }
  for (int i = 0; i < v.n && i < AGENT_TILES; i++)
    if (inside(agentTile(i), x, y)) return {AgentsHit::OPEN, i, nullptr};
  return {AgentsHit::NONE, -1, nullptr};
}

AgentsHit agentsPresetHit(int x, int y, const AgentsView& v) {
  if (inside(AGENT_BACK, x, y)) return {AgentsHit::BACK, -1, nullptr};
  Btn b[AGENT_PRESETS];
  const char* action = hitButton(b, presetButtons(v, b), x, y);
  return action ? AgentsHit{AgentsHit::PRESET, atoi(action), nullptr} : AgentsHit{AgentsHit::NONE, -1, nullptr};
}

}  // namespace tile
