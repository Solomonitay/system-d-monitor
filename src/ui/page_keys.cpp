// Keypad page (local addition, not upstream). See keys.h.
#include "keys.h"
#include "nav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

// Buttons: 3 wide, 4 rows, each 14 x 3 cells with 2-column and 1-row gaps, from col 1, row 2. A short list
// keeps the same size. Row 17 shows the tap result; rows 18-19 are the navigation (tap: next) and the
// settings corner, as on the agents grid.
constexpr int PER_ROW = 3, BTN_W = 14, BTN_H = 3, GAP_X = 2, GAP_Y = 1, FIRST_COL = 1, FIRST_ROW = 2;
constexpr int INFO_ROW = 1, STATUS_ROW = 17, FOOT_ROW = GRID_ROWS - 2, MSG_ROW = 8;
constexpr int BIG_FITS = (BTN_W - 2) / 2;  // letters in 2x type: 6

bool printable(const char* s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (s[i] < ' ' || s[i] > '~') return false;
  return true;
}

// Line [p, end) without a trailing CR.
size_t lineLen(const char* p, const char* end) { return end > p && end[-1] == '\r' ? (size_t)(end - p - 1) : (size_t)(end - p); }

}  // namespace

bool parseKeys(const char* body, KeysView& v) {
  const char* end = strchr(body, '\n');
  if (!end) end = body + strlen(body);
  const size_t hl = lineLen(body, end);
  // "#K1|app=NAME|id=8HEX|info=TEXT": four fields, none of which may hold a bar
  const char* bar[3];
  const char* from = body;
  for (const char*& b : bar) {
    b = (const char*)memchr(from, '|', (size_t)(body + hl - from));
    if (!b) return false;
    from = b + 1;
  }
  if (memchr(from, '|', (size_t)(body + hl - from))) return false;
  const size_t al = (size_t)(bar[1] - bar[0] - 5), il = (size_t)(body + hl - bar[2] - 6);
  if (strncmp(body, "#K1|app=", 8) != 0 || bar[1] - bar[0] < 5 || bar[2] - bar[1] != 12 || strncmp(bar[1], "|id=", 4) != 0 ||
      strncmp(bar[2], "|info=", 6) != 0 || al > sizeof(KeysView::app) - 1 || il > sizeof(KeysView::info) - 1 ||
      !printable(bar[0] + 5, al) || !printable(bar[2] + 6, il))
    return false;
  for (int i = 0; i < 8; i++)
    if (!strchr("0123456789abcdef", bar[1][4 + i]) || !bar[1][4 + i]) return false;
  KeysView t;  // the page, whole or not at all
  memcpy(t.app, bar[0] + 5, al);
  memcpy(t.id, bar[1] + 4, 8);
  memcpy(t.info, bar[2] + 6, il);
  for (const char* p = *end ? end + 1 : end; *p;) {
    const char* e = strchr(p, '\n');
    if (!e) e = p + strlen(p);
    const size_t len = lineLen(p, e);
    if (len) {
      // "n|label|flags"
      const char* b1 = (const char*)memchr(p, '|', len);
      const char* b2 = b1 ? (const char*)memchr(b1 + 1, '|', (size_t)(p + len - b1 - 1)) : nullptr;
      if (!b1 || !b2 || b1 - p != (t.n + 1 < 10 ? 1 : 2) || t.n >= KEYS_MAX) return false;
      char num[3] = "";
      memcpy(num, p, (size_t)(b1 - p));
      const size_t ll = (size_t)(b2 - b1 - 1), fl = (size_t)(p + len - b2 - 1);
      if (atoi(num) != t.n + 1 || ll < 1 || ll > sizeof t.label[0] - 1 || !printable(b1 + 1, ll) || memchr(b1 + 1, '|', ll) ||
          fl > 1 || (fl == 1 && b2[1] != 'C'))
        return false;
      memcpy(t.label[t.n], b1 + 1, ll);
      t.confirm[t.n++] = fl == 1;
    }
    p = *e ? e + 1 : e;
  }
  if (!t.n) snprintf(t.msg, sizeof t.msg, "no keys for this app");
  snprintf(v.app, sizeof v.app, "%s", t.app);
  memcpy(v.id, t.id, sizeof v.id);
  memcpy(v.info, t.info, sizeof v.info);
  v.n = t.n;
  memcpy(v.label, t.label, sizeof v.label);
  memcpy(v.confirm, t.confirm, sizeof v.confirm);
  memcpy(v.msg, t.msg, sizeof v.msg);
  return true;
}

void keysClear(KeysView& v, const char* msg) {
  v.app[0] = v.id[0] = v.info[0] = '\0';
  v.n = 0;
  snprintf(v.msg, sizeof v.msg, "%s", msg);
}

void keysError(int status, const char* body, char* out, size_t len, const char* fallback, bool verified) {
  if (status == 403 && !verified) {  // never show an unauthenticated 403 body from the LAN
    snprintf(out, len, "bridge: wrong token");
    return;
  }
  size_t n = strlen(body);
  while (n && (body[n - 1] == '\n' || body[n - 1] == '\r' || body[n - 1] == ' ')) n--;
  if (n > 0 && n < len && n < sizeof(KeysView::msg) && printable(body, n)) snprintf(out, len, "%.*s", (int)n, body);
  else snprintf(out, len, "%s", fallback);
}

bool keysTapGuard(uint32_t now_ms, uint32_t changed_ms) { return now_ms - changed_ms < KEYS_CHANGE_GUARD_MS; }

void keysExpireResult(KeysView& v, uint32_t now_ms) {
  if (v.status_ms && now_ms - v.status_ms > AGENTS_RESULT_MS) v.status[0] = '\0';
}

KeysHit keysHit(int x, int y, const KeysView& v) {
  const int row = y / 24, col = x / 10;
  if (row >= FOOT_ROW) return {KeysHit::NAV, -1};
  const int r = (row - FIRST_ROW) / (BTN_H + GAP_Y), c = (col - FIRST_COL) / (BTN_W + GAP_X);
  if (row < FIRST_ROW || col < FIRST_COL || (row - FIRST_ROW) % (BTN_H + GAP_Y) >= BTN_H ||
      (col - FIRST_COL) % (BTN_W + GAP_X) >= BTN_W || c >= PER_ROW)
    return {KeysHit::NONE, -1};
  const int i = r * PER_ROW + c;
  return i < v.n ? KeysHit{KeysHit::KEY, i} : KeysHit{KeysHit::NONE, -1};
}

bool keysArmed(const KeysArm& arm, uint32_t now_ms) { return arm.index >= 0 && now_ms - arm.at_ms <= AGENTS_CONFIRM_MS; }

bool keysArmLive(const KeysView& v, const KeysArm& arm, uint32_t now_ms) {
  return keysArmed(arm, now_ms) && arm.index < v.n && strcmp(arm.id, v.id) == 0;
}

AgentsTap armTap(bool tappable, bool confirm, int index, const char* id, uint32_t now_ms, KeysArm& arm) {
  const KeysArm was = arm;
  arm = {};
  if (!tappable) return AgentsTap::HOLD;
  if (!confirm) return AgentsTap::SEND;
  if (keysArmed(was, now_ms) && was.index == index && strcmp(was.id, id) == 0) {
    if (now_ms - was.at_ms >= AGENTS_CONFIRM_MIN_MS) return AgentsTap::SEND;
    arm = was;  // touch bounce: still waiting for the real second tap
    return AgentsTap::HOLD;
  }
  arm.index = index;
  snprintf(arm.id, sizeof arm.id, "%s", id);
  arm.at_ms = now_ms;
  return AgentsTap::HOLD;
}

AgentsTap keysConfirm(const KeysView& v, const KeysHit& h, uint32_t now_ms, KeysArm& arm) {
  const bool key = h.kind == KeysHit::KEY && h.index < v.n;
  return armTap(key, key && v.confirm[h.index], h.index, v.id, now_ms, arm);
}

void keysArmStatus(const KeysView& v, const KeysArm& arm, char* out, size_t len) {
  if (arm.index < 0 || arm.index >= v.n) snprintf(out, len, "tap again to confirm");
  else snprintf(out, len, "tap again: %s", v.label[arm.index]);
}

void pages::keys(Grid& g, const KeysView& v, const char* clock) {
  g.clear();
  // A context page (the bridge's "!NEEDS YOU", "!MODEL LOADING") wears the wait colour and drops the "!".
  const bool ctx = v.app[0] == '!';
  g.text(1, 0, v.app + ctx, ctx ? theme::STATE_WAIT : theme::TITLE, ATTR_BOLD, GRID_COLS - 22);
  g.textRight(GRID_COLS - 1, 0, clock, theme::DIM);
  g.text(1, INFO_ROW, v.info, theme::VALUE, ATTR_NONE, GRID_COLS - 1);
  if (v.n == 0) {
    g.text(2, MSG_ROW, v.msg, theme::DIM);
  } else {
    bool big = true;
    for (int i = 0; i < v.n; i++) big &= (int)strlen(v.label[i]) <= BIG_FITS;
    for (int i = 0; i < v.n; i++) {
      const int col = FIRST_COL + i % PER_ROW * (BTN_W + GAP_X), row = FIRST_ROW + i / PER_ROW * (BTN_H + GAP_Y);
      const int len = (int)strlen(v.label[i]);  // at most 10: fits in 14 columns when not big
      const uint8_t fill = v.confirm[i] ? theme::STATE_WAIT : theme::VALUE;
      if (big) g.big(col + (BTN_W - 2 * len) / 2, row, v.label[i], theme::inkOn(fill));
      else g.text(col + (BTN_W - len) / 2, row + BTN_H / 2, v.label[i], theme::inkOn(fill), ATTR_BOLD, col + BTN_W);
      for (int r = 0; r < BTN_H; r++) g.shade(col, row + r, BTN_W, fill);
    }
  }
  g.text(1, STATUS_ROW, v.status, v.prompt ? theme::VALUE : theme::DIM, ATTR_NONE, GRID_COLS - 1);
  g.text(1, FOOT_ROW + 1, "\xE2\x89\xA1", theme::TITLE, ATTR_BOLD);  // settings corner
  drawHomeButton(g);
  g.textRight(GRID_COLS - 1, FOOT_ROW + 1, "tap: next", theme::DIM);
}
