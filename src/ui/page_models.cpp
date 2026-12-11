// MODELS page (local addition, not upstream). See models.h.
#include "models.h"

#include <stdio.h>
#include <string.h>

namespace {

// Rows: five a page, each 46 x 2 cells with a 1-row gap, from col 1, row 2 (rows 2-3 ... 14-15). The first line
// is the label and, right-aligned, the state; the second is the note. Row 1 is the Spark's state, row 17 the
// tap result, rows 18-19 the navigation and the settings corner, as on the keypad.
constexpr int FIRST_COL = 1, FIRST_ROW = 2, ROW_W = GRID_COLS - 2, ROW_H = 2, ROW_STEP = ROW_H + 1;
constexpr int STATE_ROW = 1, STATUS_ROW = 17, FOOT_ROW = GRID_ROWS - 2, MSG_ROW = 8;
// Pager (only with more than one page): the agents grid's (page_agents.cpp), cols 27-47 in thirds of 7.
constexpr int PAGER_COL = 27, ARROW_W = 7, PAGER_W = 3 * ARROW_W;
static_assert(sizeof(ModelsView::label[0]) - 1 + 1 + sizeof(ModelsView::st[0]) - 1 <= ROW_W, "label, a space and state fit a row");
static_assert(sizeof(ModelsView::note[0]) - 1 <= ROW_W && sizeof(ModelsView::state) - 1 <= ROW_W, "a note and the state line fit");

// A field: printable ASCII without the bar that separates fields.
bool field(const char* s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (s[i] < ' ' || s[i] > '~' || s[i] == '|') return false;
  return true;
}

// Line [p, end) without a trailing CR.
size_t lineLen(const char* p, const char* end) { return end > p && end[-1] == '\r' ? (size_t)(end - p - 1) : (size_t)(end - p); }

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
  snprintf(v.msg, sizeof v.msg, "%s", msg);
}

void modelsExpireResult(ModelsView& v, uint32_t now_ms) {
  if (v.status_ms && now_ms - v.status_ms > AGENTS_RESULT_MS) v.status[0] = '\0';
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
      col >= FIRST_COL + ROW_W || i >= v.n || !v.act[i])
    return {ModelsHit::NONE, -1};
  return {ModelsHit::ROW, i};
}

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

void pages::models(Grid& g, const ModelsView& v, const char* clock) {
  g.clear();
  g.text(1, 0, "MODELS", theme::TITLE, ATTR_BOLD);
  g.textRight(GRID_COLS - 1, 0, clock, theme::DIM);
  g.text(1, STATE_ROW, v.state, theme::VALUE, ATTR_NONE, GRID_COLS - 1);
  const int page = modelsPage(v.page, v.n, 0);
  if (v.n == 0) g.text(2, MSG_ROW, v.msg, theme::DIM);
  for (int i = page * MODELS_PER_PAGE, row = FIRST_ROW; i < v.n && i < (page + 1) * MODELS_PER_PAGE; i++, row += ROW_STEP) {
    g.text(FIRST_COL, row, v.label[i], theme::BG, ATTR_BOLD);
    g.textRight(FIRST_COL + ROW_W, row, v.st[i], theme::BG);
    g.text(FIRST_COL, row + 1, v.note[i], theme::BG);
    // The shade says what a tap does: a load (orange when it is a force), nothing (dim), nothing as it is serving (green).
    const uint8_t bg = v.act[i] ? (v.force[i] ? theme::STATE_WAIT : theme::VALUE) : strcmp(v.st[i], "serving") == 0 ? theme::STATE_OK : theme::DIM;
    for (int r = 0; r < ROW_H; r++) g.shade(FIRST_COL, row + r, ROW_W, bg);
  }
  g.text(1, STATUS_ROW, v.status, v.prompt ? theme::VALUE : theme::DIM, ATTR_NONE, GRID_COLS - 1);
  g.text(1, FOOT_ROW + 1, "\xE2\x89\xA1", theme::TITLE, ATTR_BOLD);  // settings corner
  if (v.n > MODELS_PER_PAGE) {
    char line[16];  // "8/8" at most; sized for two ints so the compiler sees it fits
    snprintf(line, sizeof line, "%d/%d", page + 1, (v.n + MODELS_PER_PAGE - 1) / MODELS_PER_PAGE);
    g.text(PAGER_COL + ARROW_W / 2, FOOT_ROW, "<", theme::TITLE, ATTR_BOLD);
    g.text(PAGER_COL + PAGER_W / 2 - (int)strlen(line) / 2, FOOT_ROW, line, theme::TITLE, ATTR_BOLD);
    g.text(PAGER_COL + 2 * ARROW_W + ARROW_W / 2, FOOT_ROW, ">", theme::TITLE, ATTR_BOLD);
  } else {
    g.textRight(GRID_COLS - 1, FOOT_ROW + 1, "tap: next", theme::DIM);
  }
}
