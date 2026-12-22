// SPDX-License-Identifier: MIT
// The tiled Keys, Ask and Models pages: the bridge's buttons as rounded keys (a two-tap key wears the
// wait colour, an armed one is filled), the Ask prompt's progress against its time limit and its paged
// answer, the Spark's models as rows with the swap ladder. The two-tap rules and the guards are the
// classic pages' (ui/keys.h, ask.h, models.h); main.cpp applies them to these hit tests' results.
#include <stdio.h>
#include <string.h>

#include "tile/kit.h"
#include "tile/pages.h"

namespace tile {

using namespace kit;

namespace {

constexpr Rect KEYS_HEAD{8, 40, 464, 52};
constexpr int KEY_COLS = 3, KEY_W = 149, KEY_H = 66, KEY_GAP = 8, KEY_GAP_Y = 6, KEY_Y = 100;
constexpr Rect KEYS_STATUS{8, 400, 464, 36};
// Ask, after a prompt ran.
constexpr Rect ASK_BACK{8, 40, 56, 52};
constexpr Rect ASK_HEAD{72, 40, 400, 52};
constexpr Rect ASK_CARD{8, 100, 464, 250};
constexpr Rect ASK_PAGER{20, 312, 440, 32};
constexpr Rect ASK_STATUS{8, 360, 464, 36};
// Models.
constexpr Rect MODELS_HEAD{8, 40, 464, 64};
constexpr int ROW_Y = 112, ROW_H = 52, ROW_STEP = 58;
constexpr Rect SWAP_CARD{8, 346, 464, 52};
constexpr Rect MODELS_STATUS{8, 404, 464, 30};
constexpr Rect MODELS_PAGER{232, 440, 240, 32};

Rect keyRect(int i) {
  return Rect{(int16_t)(8 + (i % KEY_COLS) * (KEY_W + KEY_GAP)), (int16_t)(KEY_Y + (i / KEY_COLS) * (KEY_H + KEY_GAP_Y)), KEY_W, KEY_H};
}

bool errorText(const char* s) {
  return strstr(s, "down") || strstr(s, "error") || strstr(s, "fail") || strstr(s, "unavailable") || strstr(s, "clock off") ||
         strstr(s, "wrong token") || strstr(s, "expired") || strstr(s, "unseen") || strncmp(s, "bridge", 6) == 0;
}

Tone toneOf(const char* s, bool prompt) {
  if (prompt) return strncmp(s, "FORCE:", 6) == 0 ? Tone::WAIT : Tone::PROMPT;
  if (errorText(s)) return Tone::FAIL;
  if (strncmp(s, "busy", 4) == 0 || strncmp(s, "sending", 7) == 0) return Tone::WAIT;
  return Tone::INFO;
}

void backButton(Ctx& c, const Rect& r) {
  const bool down = c.down(r);
  c.s.roundRect(r, 12, down ? c.p.accent : c.p.raised);
  c.s.textCentre(r.x + r.w / 2, r.y + (r.h - 29) / 2 - 1, F_L, "\xE2\x80\xB9", down ? c.p.ink : c.p.title);
}

}  // namespace

namespace kit {

void keysPage(Ctx& c, const KeysView& v, const char* title, int icon_id) {
  // Header: the app in front, or a context page ("!NEEDS YOU") as a filled wait band.
  const bool ctx = v.app[0] == '!';
  const char* app = title ? title : v.app + ctx;
  if (ctx) c.s.roundRect(KEYS_HEAD, RADIUS, c.p.wait);
  else panel(c, KEYS_HEAD, c.p.border, 1);
  const uint16_t ink = ctx ? c.p.wait_ink : c.p.title;
  c.s.icon(KEYS_HEAD.x + 14, KEYS_HEAD.y + 15, ctx ? ICON_WARN : icon_id, 22, ctx ? ink : c.p.accent);
  char t[48];
  fit(t, sizeof t, app[0] ? app : "no app", 30);
  c.s.text(KEYS_HEAD.x + 46, KEYS_HEAD.y + (v.info[0] ? 7 : 16), F_MB, t, ink);
  if (v.info[0]) c.s.text(KEYS_HEAD.x + 46, KEYS_HEAD.y + 29, F_S, v.info, ctx ? ink : c.p.label, KEYS_HEAD.w - 60);

  if (v.n == 0) {
    const Rect r{8, KEY_Y, 464, 3 * (KEY_H + KEY_GAP_Y) - KEY_GAP_Y};
    panel(c, r, mix(c.p.pane1, c.p.border, 50), 1);
    if (errorText(v.msg)) statusLine(c, Rect{24, (int16_t)(r.y + r.h / 2 - 18), 432, 36}, v.msg, Tone::FAIL);
    else c.s.textCentre(240, r.y + r.h / 2 - 9, F_M, v.msg[0] ? v.msg : "no buttons", c.p.dim);
  }
  // Big letters when every label fits them, else bold body letters (a label is at most 10 characters).
  bool big = true;
  for (int i = 0; i < v.n; i++) big &= (int)strlen(v.label[i]) <= buttonCols(KEY_W, F_L);
  for (int i = 0; i < v.n && i < KEYS_MAX; i++) {
    const Rect r = keyRect(i);
    if (i == c.m.armed) {
      button(c, r, v.label[i], c.p.wait, c.p.wait_ink, Look::FILL, big ? F_L : F_MB);
      c.s.frame(r, 12, 3, c.p.title);
    } else if (v.confirm[i]) {
      button(c, r, v.label[i], c.p.wait, c.p.text, Look::OUTLINE, big ? F_L : F_MB);
    } else {
      button(c, r, v.label[i], c.p.raised, c.p.title, Look::QUIET, big ? F_L : F_MB);
    }
    if (v.confirm[i] && i != c.m.armed) c.s.textRight(r.right() - 8, r.y + 4, F_S, "2\xC3\x97", c.p.wait);
  }
  statusLine(c, KEYS_STATUS, v.status, toneOf(v.status, v.prompt));
}

void askPage(Ctx& c) {
  if (!c.m.ask) return;
  const AskView& v = *c.m.ask;
  if (v.mode == AskView::LIST) return keysPage(c, v.list, "Quick prompts", ICON_CHAT);
  backButton(c, ASK_BACK);
  panel(c, ASK_HEAD, c.p.border, 1);
  c.s.icon(ASK_HEAD.x + 14, ASK_HEAD.y + 15, ICON_CHAT, 22, c.p.accent);
  c.s.text(ASK_HEAD.x + 46, ASK_HEAD.y + 7, F_MB, v.label, c.p.title);
  const char* sub = v.mode == AskView::WAIT ? "running on the host's model" : v.mode == AskView::FAILED ? "failed" : "answer";
  c.s.text(ASK_HEAD.x + 46, ASK_HEAD.y + 29, F_S, sub, v.mode == AskView::FAILED ? c.p.fail : c.p.label);
  if (v.mode == AskView::WAIT) {
    // Progress against the time limit: the bar fills toward the point where the screen gives up.
    panel(c, ASK_CARD, c.p.border, 1);
    const uint32_t ms = c.m.now - v.started_ms;
    const float frac = ms >= ASK_WAIT_MS ? 1.0f : ms / (float)ASK_WAIT_MS;
    char t[32];
    snprintf(t, sizeof t, "thinking\xE2\x80\xA6 %us", (unsigned)(ms / 1000));
    c.s.text(ASK_CARD.x + 20, ASK_CARD.y + 20, F_L, t, c.p.title);
    meter(c, Rect{(int16_t)(ASK_CARD.x + 20), (int16_t)(ASK_CARD.y + 70), (int16_t)(ASK_CARD.w - 40), 8}, frac,
          frac > 0.75f ? c.p.wait : c.p.accent);
    snprintf(t, sizeof t, "gives up after %us", (unsigned)(ASK_WAIT_MS / 1000));
    c.s.textRight(ASK_CARD.right() - 20, ASK_CARD.y + 86, F_S, t, c.p.dim);
  } else if (v.mode == AskView::FAILED) {
    panel(c, ASK_CARD, c.p.fail, 3, c.p.fail, 12);
    c.s.icon(ASK_CARD.x + 20, ASK_CARD.y + 20, ICON_CROSS, 22, c.p.fail);
    c.s.text(ASK_CARD.x + 52, ASK_CARD.y + 18, F_L, v.err[0] ? v.err : "failed", c.p.fail, ASK_CARD.w - 70);
    c.s.text(ASK_CARD.x + 20, ASK_CARD.y + 60, F_S, "\xE2\x80\xB9 back to the prompts, then try again", c.p.label);
  } else {
    panel(c, ASK_CARD, c.p.border, 1);
    for (int i = 0; i < v.ans.n; i++) c.s.text(22, 112 + i * 18, F_M, v.ans.line[i], c.p.text);
    if (v.ans.pages > 1) pager(c, ASK_PAGER, v.ans.page, v.ans.pages);
  }
  statusLine(c, ASK_STATUS, v.list.status, toneOf(v.list.status, false));
}

void modelsPage(Ctx& c) {
  if (!c.m.models) return;
  const ModelsView& v = *c.m.models;
  // Header: the Spark in one line, loud when it is down or switching; the active agents under it.
  const char* st = v.state;
  const char* word = nullptr;
  const char* rest = st;
  Loud loud = Loud::CALM;
  uint16_t pc = c.p.ok;
  if (!strncmp(st, "serving ", 8)) word = "SERVING", rest = st + 8;
  else if (!strncmp(st, "switching ", 10)) word = "SWITCH", rest = st + 10, loud = Loud::WAIT, pc = c.p.wait;
  else if (!strncmp(st, "loading ", 8)) word = "LOADING", rest = st + 8, loud = Loud::WAIT, pc = c.p.wait;
  else if (!strncmp(st, "no model", 8)) word = "IDLE", pc = c.p.raised;
  else if (st[0] && errorText(st)) word = "DOWN", loud = Loud::FAIL, pc = c.p.fail;
  if (loud == Loud::FAIL) c.s.roundRect(MODELS_HEAD, RADIUS, c.p.fail);
  else panel(c, MODELS_HEAD, loud == Loud::WAIT ? c.p.wait : c.p.border, loud == Loud::WAIT ? 3 : 1, c.p.wait,
             loud == Loud::WAIT ? 12 : 0);
  const uint16_t ink = loud == Loud::FAIL ? c.p.fail_ink : c.p.title;
  int x = MODELS_HEAD.x + 12;
  if (word && loud != Loud::FAIL) {
    x = pillLeft(c, x, MODELS_HEAD.y + 8, F_SB, word, pc, word[0] == 'I' ? c.p.label : c.stateInk(loud), 22) + 8;
  } else if (word) {
    c.s.icon(x, MODELS_HEAD.y + 11, ICON_CROSS, 16, ink);
    x += 22;
  }
  char t[64];
  fit(t, sizeof t, st[0] ? rest : (v.n ? "no data" : ""), (MODELS_HEAD.right() - 12 - x) / 9);
  c.s.text(x, MODELS_HEAD.y + 10, F_MB, t, loud == Loud::WAIT ? c.p.wait : ink);
  // Agents: who is working on the model, as coloured names.
  int ax = c.s.text(MODELS_HEAD.x + 12, MODELS_HEAD.y + 38, F_S, "Agents", loud == Loud::FAIL ? ink : c.p.label) + 8;
  if (!v.agents_known || v.agents_active == 0) {
    c.s.text(ax, MODELS_HEAD.y + 38, F_S, v.agents_known ? "none active" : "no data", loud == Loud::FAIL ? ink : c.p.dim);
  } else {
    int drawn = 0;
    for (int i = 0; i < v.agents_shown; i++) {
      const ModelsAgent& a = v.active[i];
      const int w = textWidth(fontById(F_SB), a.name) + 16;
      if (ax + w > MODELS_HEAD.right() - 40) break;
      const uint16_t col = loud == Loud::FAIL ? ink : a.state == 'B' ? c.p.fail : a.state == 'Q' ? c.p.wait : c.p.ok;
      c.s.roundRect(Rect{(int16_t)ax, (int16_t)(MODELS_HEAD.y + 42), 8, 8}, 4, col);
      ax = c.s.text(ax + 12, MODELS_HEAD.y + 38, F_SB, a.name, loud == Loud::FAIL ? ink : a.state == 'W' ? c.p.text : col) + 12;
      drawn++;
    }
    if (v.agents_active > drawn) {
      char more[12];
      snprintf(more, sizeof more, "+%u", (unsigned)(v.agents_active - drawn));
      c.s.text(ax, MODELS_HEAD.y + 38, F_SB, more, c.p.dim);
    }
  }

  const int page = ::modelsPage(v.page, v.n, 0);
  const bool busy = modelsSwapBusy(v);
  if (v.n == 0) {
    const Rect r{8, ROW_Y, 464, 4 * ROW_STEP - 6};
    panel(c, r, mix(c.p.pane1, c.p.border, 50), 1);
    if (errorText(v.msg)) statusLine(c, Rect{24, (int16_t)(r.y + r.h / 2 - 18), 432, 36}, v.msg, Tone::FAIL);
    else c.s.textCentre(240, r.y + r.h / 2 - 9, F_M, v.msg, c.p.dim);
  }
  for (int i = page * MODELS_PER_PAGE, k = 0; i < v.n && k < MODELS_PER_PAGE; i++, k++) {
    const Rect r{8, (int16_t)(ROW_Y + k * ROW_STEP), 464, ROW_H};
    const bool armed = v.armed == i && v.act[i];
    const bool serving = !strcmp(v.st[i], "serving"), loaded = !strcmp(v.st[i], "loaded");
    const bool moving = !strncmp(v.st[i], "loading", 7) || !strncmp(v.st[i], "switching", 9);
    const bool tappable = v.act[i] && !busy;
    const bool down = tappable && c.down(r);
    uint16_t dot = serving || loaded ? c.p.ok : moving ? c.p.wait : v.act[i] ? (v.force[i] ? c.p.wait : c.p.accent) : c.p.dim;
    uint16_t lc = serving || loaded || moving ? c.p.title : v.act[i] ? c.p.text : c.p.dim;
    uint16_t nc = serving ? c.p.text : moving ? c.p.wait : loaded || v.act[i] ? c.p.label : c.p.dim;
    if (armed) {
      const uint16_t fillc = v.force[i] ? c.p.wait : c.p.accent, ink = v.force[i] ? c.p.wait_ink : c.p.ink;
      c.s.roundRect(r, 12, fillc);
      c.s.frame(r, 12, 3, c.p.title);
      dot = lc = nc = ink;
    } else if (down) {
      c.s.roundRect(r, 12, c.p.accent);
      dot = lc = nc = c.p.ink;
    } else {
      panel(c, r, serving ? c.p.ok : moving ? c.p.wait : c.p.border, serving || moving ? 2 : 1);
    }
    c.s.roundRect(Rect{(int16_t)(r.x + 14), (int16_t)(r.y + 13), 10, 10}, 5, dot);
    // State pill on the right, then the label up to it.
    char s[16];
    snprintf(s, sizeof s, "%s", armed ? "tap again" : v.st[i]);
    uint16_t sf = serving || loaded ? c.p.ok : moving ? c.p.wait : v.act[i] ? (v.force[i] ? c.p.wait : c.p.raised) : c.p.pane1;
    uint16_t si = serving || loaded || moving || v.force[i] ? c.p.ok_ink : v.act[i] ? c.p.title : c.p.dim;
    if (armed) sf = c.p.title, si = v.force[i] ? c.p.wait : c.p.accent;
    const int sx = pill(c, r.right() - 12, r.y + 6, F_SB, s, sf, si, 20);
    char lab[40];
    fit(lab, sizeof lab, v.label[i], (sx - 10 - (r.x + 34)) / 9);
    c.s.text(r.x + 34, r.y + 6, F_MB, lab, lc);
    char note[56];
    fit(note, sizeof note, v.note[i], (r.w - 34 - 14 - (tappable ? 16 : 0)) / 7);
    c.s.text(r.x + 34, r.y + 28, F_S, note, nc);
    if (tappable && !armed) c.s.text(r.right() - 20, r.y + 26, F_MB, "\xE2\x80\xBA", down ? c.p.ink : c.p.label);
  }

  // The swap as it stands: four steps (done, now, to come) and its detail, or why it failed.
  uint8_t step[4];
  char detail[48];
  swapDetail(v.swap, detail, sizeof detail);
  if (v.swap.phase == SwapPhase::FAILED) {
    panel(c, SWAP_CARD, c.p.fail, 3, c.p.fail, 14);
    c.s.icon(SWAP_CARD.x + 12, SWAP_CARD.y + 8, ICON_CROSS, 16, c.p.fail);
    c.s.text(SWAP_CARD.x + 34, SWAP_CARD.y + 7, F_MB, "swap failed", c.p.fail);
    c.s.text(SWAP_CARD.x + 34, SWAP_CARD.y + 28, F_S, detail, c.p.text, SWAP_CARD.w - 48);
  } else if (swapLadder(v.swap, step)) {
    static const char* const STEPS[4] = {"stop old", "load weights", "warm up", "ready"};
    const bool ready = v.swap.phase == SwapPhase::READY;
    panel(c, SWAP_CARD, ready ? c.p.ok : c.p.wait, 2);
    // The detail on top (minutes and model, or the first reply's speed), the ladder under it.
    c.s.text(SWAP_CARD.x + 14, SWAP_CARD.y + 5, F_SB, detail, ready ? c.p.ok : c.p.label, SWAP_CARD.w - 28);
    const int x0 = SWAP_CARD.x + 22, dx = (SWAP_CARD.w - 44) / 3, y = SWAP_CARD.y + 23;
    for (int i = 0; i < 4; i++) {
      const int cx = x0 + i * dx;
      if (i < 3) c.s.fill(Rect{(int16_t)(cx + 7), (int16_t)(y + 3), (int16_t)(dx - 14), 2}, step[i] == 0 ? c.p.ok : mix(c.p.pane1, c.p.dim, 50));
      const uint16_t col = step[i] == 0 ? c.p.ok : step[i] == 1 ? c.p.wait : mix(c.p.pane1, c.p.dim, 60);
      // The current step breathes (one beat a second): the ring grows and shrinks.
      const int rad = step[i] == 1 ? 5 + (int)((c.m.now / 500) % 2) * 2 : 5;
      c.s.roundRect(Rect{(int16_t)(cx - rad + 2), (int16_t)(y + 4 - rad), (int16_t)(2 * rad), (int16_t)(2 * rad)}, rad, col);
      const int tx = i == 0 ? cx - 4 : i == 3 ? cx + 6 - textWidth(fontById(F_S), STEPS[i]) : cx + 2 - textWidth(fontById(F_S), STEPS[i]) / 2;
      c.s.text(tx, y + 10, step[i] == 1 ? F_SB : F_S, STEPS[i], step[i] == 2 ? c.p.dim : col);
    }
  }

  if (!v.status[0] && busy) statusLine(c, MODELS_STATUS, "swap running - one at a time", Tone::INFO);
  else statusLine(c, MODELS_STATUS, v.status, toneOf(v.status, v.prompt));
  char line[24];
  if (v.agents_need > 0) {
    snprintf(line, sizeof line, "%u NEED YOU", (unsigned)v.agents_need);
    pillLeft(c, 12, 444, F_MB, line, c.p.wait, c.p.wait_ink, 26);
  } else if (v.n > 0) {
    snprintf(line, sizeof line, "%u model%s", (unsigned)v.n, v.n == 1 ? "" : "s");
    c.s.text(14, 447, F_MB, line, c.p.label);
  }
  if (v.n > MODELS_PER_PAGE) pager(c, MODELS_PAGER, page, (v.n + MODELS_PER_PAGE - 1) / MODELS_PER_PAGE);
}

}  // namespace kit

KeysHit keysHit(int x, int y, const KeysView& v) {
  for (int i = 0; i < v.n && i < KEYS_MAX; i++)
    if (inside(keyRect(i), x, y)) return {KeysHit::KEY, i};
  return {KeysHit::NONE, -1};
}

AskHit askHit(int x, int y, const AskView& v) {
  if (v.mode == AskView::LIST) {
    const KeysHit h = tile::keysHit(x, y, v.list);
    return {h.kind == KeysHit::KEY ? AskHit::KEY : AskHit::NONE, h.index};
  }
  if (inside(ASK_BACK, x, y)) return {AskHit::BACK, -1};
  if (v.mode == AskView::ANSWER && v.ans.pages > 1) {
    const int d = pagerHit(ASK_PAGER, x, y);
    if (d) return {AskHit::PAGE, d};
  }
  return {AskHit::NONE, -1};
}

ModelsHit modelsHit(int x, int y, const ModelsView& v) {
  if (v.n > MODELS_PER_PAGE && inside(MODELS_PAGER, x, y)) {
    const int d = pagerHit(MODELS_PAGER, x, y);
    return {d ? ModelsHit::PAGE : ModelsHit::NONE, d};
  }
  if (modelsSwapBusy(v)) return {ModelsHit::NONE, -1};
  const int page = ::modelsPage(v.page, v.n, 0);
  for (int k = 0; k < MODELS_PER_PAGE; k++) {
    const int i = page * MODELS_PER_PAGE + k;
    if (i >= v.n) break;
    if (inside(Rect{8, (int16_t)(ROW_Y + k * ROW_STEP), 464, ROW_H}, x, y))
      return v.act[i] ? ModelsHit{ModelsHit::ROW, i} : ModelsHit{ModelsHit::NONE, -1};
  }
  return {ModelsHit::NONE, -1};
}

}  // namespace tile
