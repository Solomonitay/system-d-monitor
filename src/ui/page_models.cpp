// MODELS page (local addition, not upstream). See models.h.
#include "models.h"
#include "nav.h"

#include <stdio.h>
#include <string.h>

namespace {

// Layout (48 x 20):
//   row 0:     title "MODELS" + clock
//   row 1:     Spark serving/switching/idle/down banner
//   row 2:     active agents strip ("Agents  ●codex · !claude")
//   row 3:     divider rule with loaded / need-you summary
//   rows 4-14: four model cards, each 46 x 2 cells with a 1-row gap (rows 4-5, 7-8, 10-11, 13-14)
//   row 17:    tap status or two-tap confirmation prompt
//   rows 18-19: footer (need-you / model count, settings corner, pager or "tap: next")
constexpr int STATE_ROW = 1, AGENTS_ROW = 2, RULE_ROW = 3;
constexpr int FIRST_COL = 1, FIRST_ROW = 4, ROW_W = GRID_COLS - 2, ROW_H = 2, ROW_STEP = ROW_H + 1;
constexpr int TEXT_COL = FIRST_COL + 2;              // icon at col 1, space at col 2, label/note from col 3
constexpr int NOTE_MAX_COLS = FIRST_COL + ROW_W - TEXT_COL;  // 44 cols inside right margin
constexpr int SWAP_ROW = 15, SWAP_DETAIL_ROW = 16, STATUS_ROW = 17, FOOT_ROW = GRID_ROWS - 2, MSG_ROW = 9;
// Pager (only with more than one page): the agents grid's (page_agents.cpp), cols 27-47 in thirds of 7.
constexpr int PAGER_COL = 27, ARROW_W = 7, PAGER_W = 3 * ARROW_W;
static_assert(TEXT_COL + sizeof(ModelsView::label[0]) - 1 + 1 + sizeof(ModelsView::st[0]) - 1 + 2 <= FIRST_COL + ROW_W,
              "icon, label, a space and state pill fit a row");
static_assert(sizeof(ModelsView::state) - 1 <= ROW_W, "the state line fits");

// A field: printable ASCII without the bar that separates fields.
bool field(const char* s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (s[i] < ' ' || s[i] > '~' || s[i] == '|') return false;
  return true;
}

// Line [p, end) without a trailing CR.
size_t lineLen(const char* p, const char* end) { return end > p && end[-1] == '\r' ? (size_t)(end - p - 1) : (size_t)(end - p); }

bool isServing(const char* st) { return strcmp(st, "serving") == 0; }
bool isLoaded(const char* st) { return strcmp(st, "loaded") == 0; }
bool isTransitioning(const char* st) { return strncmp(st, "loading", 7) == 0 || strncmp(st, "switching", 9) == 0; }
bool isErrorText(const char* s) {
  return strstr(s, "down") || strstr(s, "error") || strstr(s, "fail") || strstr(s, "unavailable") ||
         strstr(s, "clock off") || strstr(s, "wrong token") || strstr(s, "expired");
}

void drawPill(Grid& g, int col, int row, const char* text, uint8_t bg) {
  char pill[16];
  snprintf(pill, sizeof pill, " %s ", text);
  const int end = g.text(col, row, pill, theme::inkOn(bg), ATTR_BOLD);
  g.shade(col, row, end - col, bg);
}

void drawPillRight(Grid& g, int end_col, int row, const char* text, uint8_t bg) {
  char pill[16];
  snprintf(pill, sizeof pill, " %s ", text);
  const int at = g.textRight(end_col, row, pill, theme::inkOn(bg), ATTR_BOLD);
  g.shade(at, row, end_col - at, bg);
}

void drawClippedNote(Grid& g, int col, int row, const char* note, uint8_t fg) {
  const size_t n = strlen(note);
  if ((int)n <= NOTE_MAX_COLS) {
    g.text(col, row, note, fg);
    return;
  }
  char cut[NOTE_MAX_COLS + 4];
  snprintf(cut, sizeof cut, "%.*s\xE2\x80\xA6", NOTE_MAX_COLS - 1, note);  // …
  g.text(col, row, cut, fg);
}

void drawStateBanner(Grid& g, const ModelsView& v) {
  if (!v.state[0]) {
    if (v.n > 0) g.text(FIRST_COL, STATE_ROW, "no data", theme::DIM);
    return;
  }
  if (strncmp(v.state, "serving ", 8) == 0) {
    drawPill(g, FIRST_COL, STATE_ROW, "SERVING", theme::STATE_OK);
    g.text(FIRST_COL + 10, STATE_ROW, v.state + 8, theme::TITLE, ATTR_BOLD, GRID_COLS - 1);
  } else if (strncmp(v.state, "switching ", 10) == 0) {
    drawPill(g, FIRST_COL, STATE_ROW, "SWITCH", theme::STATE_WAIT);
    g.text(FIRST_COL + 9, STATE_ROW, v.state + 10, theme::STATE_WAIT, ATTR_BOLD, GRID_COLS - 1);
  } else if (strncmp(v.state, "loading ", 8) == 0) {
    drawPill(g, FIRST_COL, STATE_ROW, "LOADING", theme::STATE_WAIT);
    g.text(FIRST_COL + 10, STATE_ROW, v.state + 8, theme::STATE_WAIT, ATTR_BOLD, GRID_COLS - 1);
  } else if (strncmp(v.state, "no model", 8) == 0) {
    drawPill(g, FIRST_COL, STATE_ROW, "IDLE", theme::DIM);
    g.text(FIRST_COL + 7, STATE_ROW, v.state, theme::DIM, ATTR_NONE, GRID_COLS - 1);
  } else if (isErrorText(v.state)) {
    drawPill(g, FIRST_COL, STATE_ROW, "DOWN", theme::STATE_BAD);
    g.text(FIRST_COL + 7, STATE_ROW, v.state, theme::STATE_BAD, ATTR_BOLD, GRID_COLS - 1);
  } else {
    g.text(FIRST_COL, STATE_ROW, v.state, theme::VALUE, ATTR_BOLD, GRID_COLS - 1);
  }
}

void drawActiveAgents(Grid& g, const ModelsView& v) {
  int col = g.text(FIRST_COL, AGENTS_ROW, "Agents ", theme::LABEL);
  if (!v.agents_known) {
    g.text(col + 1, AGENTS_ROW, "no data", theme::DIM);
    return;
  }
  if (v.agents_active == 0) {
    g.text(col + 1, AGENTS_ROW, "none active", theme::DIM);
    return;
  }
  col++;  // one space after "Agents "
  int drawn = 0;
  for (int i = 0; i < v.agents_shown; i++) {
    const ModelsAgent& a = v.active[i];
    const int rem_after = (int)v.agents_active - (drawn + 1);
    int tail = 0;
    if (rem_after > 0) {
      char buf[10];
      tail = snprintf(buf, sizeof buf, " +%d", rem_after);
    }
    const int sep = drawn > 0 ? 3 : 0;  // " · "
    const int item = 1 + (int)strlen(a.name);
    if (drawn > 0 && col + sep + item + tail > GRID_COLS - 1) break;
    if (drawn > 0) col = g.text(col, AGENTS_ROW, " \xC2\xB7 ", theme::DIM);
    const char* glyph = a.state == 'B' ? "!" : a.state == 'Q' ? "?" : "\xE2\x97\x8F";  // ●
    const uint8_t g_role = a.state == 'B' ? theme::STATE_BAD : a.state == 'Q' ? theme::STATE_WAIT : theme::STATE_OK;
    const uint8_t n_role = a.state == 'B' ? theme::STATE_BAD : a.state == 'Q' ? theme::STATE_WAIT : theme::VALUE;
    col = g.text(col, AGENTS_ROW, glyph, g_role, ATTR_BOLD, GRID_COLS - 1 - tail);
    col = g.text(col, AGENTS_ROW, a.name, n_role, ATTR_BOLD, GRID_COLS - 1 - tail);
    drawn++;
  }
  if ((int)v.agents_active > drawn) {
    char more[12];
    snprintf(more, sizeof more, " +%u", (unsigned)(v.agents_active - drawn));
    g.text(col, AGENTS_ROW, more, theme::DIM, ATTR_NONE, GRID_COLS - 1);
  }
}

void drawRule(Grid& g, const ModelsView& v) {
  g.fill(FIRST_COL, RULE_ROW, ROW_W, 0x2500, theme::BORDER);
  int loaded = 0;
  for (int i = 0; i < v.n; i++)
    if (isServing(v.st[i]) || isLoaded(v.st[i])) loaded++;
  int end = GRID_COLS - 2;  // leave one ─ at the right end, matching page_agents detail
  if (v.agents_known && v.agents_working > 0) {
    char wk[20];
    snprintf(wk, sizeof wk, " %u working ", (unsigned)v.agents_working);
    end = g.textRight(end, RULE_ROW, wk, theme::DECODE, ATTR_BOLD) - 1;
  }
  if (loaded > 0) {
    char ld[20];
    snprintf(ld, sizeof ld, " %d loaded ", loaded);
    g.textRight(end, RULE_ROW, ld, theme::STATE_OK, ATTR_BOLD);
  }
}

}  // namespace

bool parseModelsPage(const char* body, ModelsView& v) {
  const char* end = strchr(body, '\n');
  if (!end) end = body + strlen(body);
  const size_t hl = lineLen(body, end);
  // "#M1|id=8HEX|state=TEXT"
  constexpr size_t ID = 7, STATE = ID + 8 + 7;  // where the id and the state text start
  if (hl < STATE || hl - STATE > sizeof v.state - 1 || strncmp(body, "#M1|id=", ID) != 0 || strncmp(body + ID + 8, "|state=", 7) != 0 ||
      !field(body + STATE, hl - STATE))
    return false;
  for (size_t i = ID; i < ID + 8; i++)
    if (!strchr("0123456789abcdef", body[i])) return false;  // never the NUL: the line is at least STATE long
  static ModelsView t;  // the list, whole or not at all. Static: about 4 KB, and the agents task's stack is 8 KB
  t.n = 0;
  memset(t.label, 0, sizeof t.label);
  memset(t.st, 0, sizeof t.st);
  memset(t.note, 0, sizeof t.note);
  for (const char* p = *end ? end + 1 : end; *p;) {
    const char* e = strchr(p, '\n');
    if (!e) e = p + strlen(p);
    const size_t len = lineLen(p, e);
    if (len) {
      // "n|label|state|flags|note": five fields, so four bars; field i is f[i], fl[i] long
      const char* f[6] = {p};
      int nf = 1;
      for (const char* c = p; c < p + len; c++) {
        if (*c != '|') continue;
        if (nf == 5) return false;
        f[nf++] = c + 1;
      }
      if (nf != 5 || t.n >= MODELS_MAX) return false;
      f[5] = p + len + 1;
      size_t fl[5];
      for (int i = 0; i < 5; i++) fl[i] = (size_t)(f[i + 1] - f[i] - 1);
      char num[4];
      const size_t nl = (size_t)snprintf(num, sizeof num, "%d", t.n + 1);  // rows count from 1, in order
      const bool flags = fl[3] == 0 || (f[3][0] == 'C' && (fl[3] == 1 || (fl[3] == 2 && f[3][1] == 'F')));
      if (fl[0] != nl || memcmp(f[0], num, nl) != 0 || fl[1] < 1 || fl[1] > sizeof t.label[0] - 1 || !field(f[1], fl[1]) ||
          fl[2] < 1 || fl[2] > sizeof t.st[0] - 1 || !flags || fl[4] > sizeof t.note[0] - 1 || !field(f[4], fl[4]))
        return false;
      for (size_t i = 0; i < fl[2]; i++)
        if (f[2][i] != ' ' && (f[2][i] < 'a' || f[2][i] > 'z')) return false;
      memcpy(t.label[t.n], f[1], fl[1]);
      memcpy(t.st[t.n], f[2], fl[2]);
      memcpy(t.note[t.n], f[4], fl[4]);
      t.act[t.n] = fl[3] >= 1;
      t.force[t.n++] = fl[3] == 2;
    }
    p = *e ? e + 1 : e;
  }
  memcpy(v.id, body + ID, 8);
  v.id[8] = '\0';
  snprintf(v.state, sizeof v.state, "%.*s", (int)(hl - STATE), body + STATE);
  v.n = t.n;
  memcpy(v.label, t.label, sizeof v.label);
  memcpy(v.st, t.st, sizeof v.st);
  memcpy(v.act, t.act, sizeof v.act);  // act and force past n are never read
  memcpy(v.force, t.force, sizeof v.force);
  memcpy(v.note, t.note, sizeof v.note);
  snprintf(v.msg, sizeof v.msg, "%s", t.n ? "" : "no models");
  return true;
}

void modelsClear(ModelsView& v, const char* msg) {
  v.id[0] = v.state[0] = '\0';
  v.n = 0;
  v.armed = -1;
  snprintf(v.msg, sizeof v.msg, "%s", msg);
}

void modelsExpireResult(ModelsView& v, uint32_t now_ms) {
  if (v.status_ms && now_ms - v.status_ms > AGENTS_RESULT_MS) v.status[0] = '\0';
}

void modelsSetAgents(ModelsView& dst, const AgentsView& src, bool known) {
  dst.agents_known = known;
  dst.agents_active = dst.agents_working = dst.agents_need = dst.agents_shown = 0;
  if (!known) return;
  int active = 0, working = 0, seen_need = 0;
  for (const char want : {'W', 'B', 'Q'}) {
    for (int i = 0; i < src.n; i++) {
      if (src.a[i].state != want) continue;
      active++;
      if (want == 'W') working++;
      else seen_need++;
      if (dst.agents_shown < MODELS_AGENTS_MAX) {
        ModelsAgent& a = dst.active[dst.agents_shown++];
        snprintf(a.name, sizeof a.name, "%s", src.a[i].name);
        a.state = want;
        a.remote = src.a[i].remote;
      }
    }
  }
  // Meta `need` spans all pages; include any B/Q agents beyond page 0 so "+N" reflects them.
  const int meta_need = src.need > 0 ? src.need : 0;
  if (meta_need > seen_need) active += meta_need - seen_need;
  dst.agents_active = (uint8_t)(active > 255 ? 255 : active);
  dst.agents_working = (uint8_t)(working > 255 ? 255 : working);
  dst.agents_need = (uint8_t)(meta_need > 255 ? 255 : meta_need);
}

AgentsPoll agentsNextPoll(bool keys_on, bool models_on, bool fresh_entry, uint32_t since_agents_ms,
                          uint32_t agents_every_ms) {
  if (models_on && (fresh_entry || since_agents_ms < agents_every_ms)) return AgentsPoll::MODELS;
  if (keys_on && (fresh_entry || since_agents_ms < agents_every_ms)) return AgentsPoll::KEYS;
  return AgentsPoll::AGENTS;
}

int modelsPage(int page, int n, int dir) {
  const int last = n > 0 ? (n - 1) / MODELS_PER_PAGE : 0, p = page + dir;
  return p < 0 ? 0 : p > last ? last : p;
}

ModelsHit modelsHit(int x, int y, const ModelsView& v) {
  const int row = y / 24, col = x / 10;
  if (row >= FOOT_ROW) {
    if (v.n > MODELS_PER_PAGE && col >= PAGER_COL && col < PAGER_COL + PAGER_W) {
      const int third = (col - PAGER_COL) / ARROW_W;  // the middle third does nothing
      return {third == 1 ? ModelsHit::NONE : ModelsHit::PAGE, third - 1};
    }
    return {ModelsHit::NAV, -1};
  }
  const int slot = (row - FIRST_ROW) / ROW_STEP, i = modelsPage(v.page, v.n, 0) * MODELS_PER_PAGE + slot;
  if (row < FIRST_ROW || (row - FIRST_ROW) % ROW_STEP >= ROW_H || slot >= MODELS_PER_PAGE || col < FIRST_COL ||
      col >= FIRST_COL + ROW_W || i >= v.n || !v.act[i] || modelsSwapBusy(v))
    return {ModelsHit::NONE, -1};
  return {ModelsHit::ROW, i};
}

bool modelsSwapBusy(const ModelsView& v) { return swapRunning(v.swap) || strncmp(v.state, "switching", 9) == 0; }

AgentsTap modelsConfirm(const ModelsView& v, const ModelsHit& h, uint32_t now_ms, KeysArm& arm) {
  return armTap(h.kind == ModelsHit::ROW && h.index >= 0 && h.index < v.n && v.act[h.index], true, h.index, v.id, now_ms, arm);
}

bool modelsArmLive(const ModelsView& v, const KeysArm& arm, uint32_t now_ms) {
  return keysArmed(arm, now_ms) && arm.index < v.n && strcmp(arm.id, v.id) == 0;
}

void modelsArmStatus(const ModelsView& v, const KeysArm& arm, char* out, size_t len) {
  if (arm.index < 0 || arm.index >= v.n) snprintf(out, len, "tap again to confirm");
  else if (v.force[arm.index]) snprintf(out, len, "FORCE: agents working - tap again");
  else snprintf(out, len, "tap again: %s", v.label[arm.index]);
}

// Rows 15-16: the swap as it stands. Running or ready: the four steps (done green, current orange and bold, to come
// dim) over a detail line (minutes and model, or the first reply's speed); failed: the reason in red.
void drawSwap(Grid& g, const ModelsView& v) {
  static const char* const STEPS[4] = {"stopping old", "loading weights", "warming up", "ready"};
  uint8_t step[4];
  char detail[48];
  swapDetail(v.swap, detail, sizeof detail);
  if (v.swap.phase == SwapPhase::FAILED) {
    g.text(FIRST_COL, SWAP_ROW, "swap failed", theme::STATE_BAD, ATTR_BOLD);
    g.text(FIRST_COL, SWAP_DETAIL_ROW, detail, theme::STATE_BAD, ATTR_NONE, GRID_COLS - 1);
  } else if (swapLadder(v.swap, step)) {
    int col = FIRST_COL;
    for (int i = 0; i < 4; i++) {
      if (i) col = g.text(col, SWAP_ROW, "\xC2\xB7", theme::DIM);  // ·
      col = g.text(col, SWAP_ROW, STEPS[i], step[i] == 0 ? theme::STATE_OK : step[i] == 1 ? theme::STATE_WAIT : theme::DIM,
                   step[i] == 1 ? ATTR_BOLD : ATTR_NONE);
    }
    g.text(FIRST_COL, SWAP_DETAIL_ROW, detail, v.swap.phase == SwapPhase::READY ? theme::VALUE : theme::LABEL,
           v.swap.phase == SwapPhase::READY ? ATTR_BOLD : ATTR_NONE, GRID_COLS - 1);
  }
}

void pages::models(Grid& g, const ModelsView& v, const char* clock) {
  g.clear();
  g.text(FIRST_COL, 0, "MODELS", theme::TITLE, ATTR_BOLD);
  g.textRight(GRID_COLS - 1, 0, clock, theme::DIM);
  drawStateBanner(g, v);
  drawActiveAgents(g, v);
  drawRule(g, v);

  const int page = modelsPage(v.page, v.n, 0);
  if (v.n == 0) {
    const int len = (int)strlen(v.msg);
    const int col = len < GRID_COLS ? (GRID_COLS - len) / 2 : 1;
    const bool err = isErrorText(v.msg);
    g.text(col, MSG_ROW, v.msg, err ? theme::STATE_BAD : theme::DIM, err ? ATTR_BOLD : ATTR_NONE, GRID_COLS - 1);
  }
  for (int i = page * MODELS_PER_PAGE, row = FIRST_ROW; i < v.n && i < (page + 1) * MODELS_PER_PAGE; i++, row += ROW_STEP) {
    const bool armed = v.armed == i && v.act[i];
    const bool serving = isServing(v.st[i]);
    const bool loaded = isLoaded(v.st[i]);
    const bool moving = isTransitioning(v.st[i]);
    if (armed) {
      const uint8_t bg = v.force[i] ? theme::STATE_WAIT : theme::VALUE, ink = theme::inkOn(bg);
      g.text(FIRST_COL, row, "\xE2\x96\xB6", ink, ATTR_BOLD);  // ▶
      g.text(TEXT_COL, row, v.label[i], ink, ATTR_BOLD);
      char st_pad[16];
      snprintf(st_pad, sizeof st_pad, " %s ", v.st[i]);
      g.textRight(FIRST_COL + ROW_W, row, st_pad, ink, ATTR_BOLD);
      drawClippedNote(g, TEXT_COL, row + 1, v.note[i], ink);
      for (int r = 0; r < ROW_H; r++) g.shade(FIRST_COL, row + r, ROW_W, bg);
      continue;
    }
    // Unarmed card: clean dark background with status glyph, bold label, and coloured state pill.
    const char* glyph = (serving || loaded || moving) ? "\xE2\x97\x8F" : v.act[i] ? "\xE2\x96\xB6" : "\xE2\x97\x8B";  // ● ▶ ○
    const uint8_t g_role = (serving || loaded) ? theme::STATE_OK
                           : moving ? theme::STATE_WAIT
                           : v.act[i] ? (v.force[i] ? theme::STATE_WAIT : theme::DECODE)
                           : theme::DIM;
    g.text(FIRST_COL, row, glyph, g_role, ATTR_NONE);

    const bool bright = serving || loaded || moving || v.act[i];
    const uint8_t l_role = (serving || loaded || moving) ? theme::TITLE : v.act[i] ? theme::VALUE : theme::DIM;
    g.text(TEXT_COL, row, v.label[i], l_role, bright ? ATTR_BOLD : ATTR_NONE);

    if (serving || loaded) {
      drawPillRight(g, FIRST_COL + ROW_W, row, v.st[i], theme::STATE_OK);
    } else if (moving) {
      drawPillRight(g, FIRST_COL + ROW_W, row, v.st[i], theme::STATE_WAIT);
    } else if (v.act[i]) {
      drawPillRight(g, FIRST_COL + ROW_W, row, v.st[i], v.force[i] ? theme::STATE_WAIT : theme::VALUE);
    } else {
      g.textRight(FIRST_COL + ROW_W, row, v.st[i], theme::DIM);
    }

    const uint8_t n_role = serving ? theme::VALUE : moving ? theme::STATE_WAIT : (loaded || v.act[i]) ? theme::LABEL : theme::DIM;
    drawClippedNote(g, TEXT_COL, row + 1, v.note[i], n_role);
  }

  drawSwap(g, v);
  if (!v.status[0] && modelsSwapBusy(v)) {
    g.text(FIRST_COL, STATUS_ROW, "swap running - one at a time", theme::LABEL, ATTR_NONE, GRID_COLS - 1);
  } else if (v.status[0]) {
    if (v.prompt) {
      const bool forced = strncmp(v.status, "FORCE:", 6) == 0;
      g.text(FIRST_COL, STATUS_ROW, v.status, forced ? theme::STATE_WAIT : theme::TITLE, ATTR_BOLD, GRID_COLS - 1);
    } else {
      const bool err = isErrorText(v.status);
      g.text(FIRST_COL, STATUS_ROW, v.status, err ? theme::STATE_BAD : theme::LABEL, err ? ATTR_BOLD : ATTR_NONE, GRID_COLS - 1);
    }
  }

  if (v.agents_need > 0) {
    char need[20];
    snprintf(need, sizeof need, "%u need you", (unsigned)v.agents_need);
    g.text(FIRST_COL, FOOT_ROW, need, theme::STATE_BAD, ATTR_BOLD);
  } else if (v.n > 0) {
    char cnt[16];
    snprintf(cnt, sizeof cnt, "%u model%s", (unsigned)v.n, v.n == 1 ? "" : "s");
    g.text(FIRST_COL, FOOT_ROW, cnt, theme::DIM);
  }
  g.text(FIRST_COL, FOOT_ROW + 1, "\xE2\x89\xA1", theme::TITLE, ATTR_BOLD);  // settings corner
  drawHomeButton(g);
  if (v.n > MODELS_PER_PAGE) {
    char line[16];  // "10/10" at most; sized for two ints so the compiler sees it fits
    snprintf(line, sizeof line, "%d/%d", page + 1, (v.n + MODELS_PER_PAGE - 1) / MODELS_PER_PAGE);
    g.text(PAGER_COL + ARROW_W / 2, FOOT_ROW, "<", theme::TITLE, ATTR_BOLD);
    g.text(PAGER_COL + PAGER_W / 2 - (int)strlen(line) / 2, FOOT_ROW, line, theme::TITLE, ATTR_BOLD);
    g.text(PAGER_COL + 2 * ARROW_W + ARROW_W / 2, FOOT_ROW, ">", theme::TITLE, ATTR_BOLD);
  } else {
    g.textRight(GRID_COLS - 1, FOOT_ROW + 1, "tap: next", theme::DIM);
  }
}
