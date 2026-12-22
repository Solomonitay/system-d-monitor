// Agent grid page (local addition, not upstream). See agents.h.
#include "agents.h"
#include "nav.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace {

constexpr int PER_ROW = 4, TILE_W = GRID_COLS / PER_ROW, TILE_H = 4;
constexpr int FOOT_ROW = GRID_ROWS - 2, BULK_ROW = FOOT_ROW - 2, BULK_ROWS = 2;
// Pager (only with more than one page): cols 27-47, rows 18-19, thirds of 7. It takes the clock's place
// (the clock string is up to 20 columns, from col 27) and "tap: next"; "need you" ends by col 25.
constexpr int PAGER_COL = 27, ARROW_W = 7, PAGER_W = 3 * ARROW_W;
constexpr int STATUS_END = GRID_COLS - 11;  // the status text stops here (exclusive), before "tap: next"
// Detail page: text rows 2-12, pager 13-14 (only with several pages), buttons 15-16, status 17, BACK 18-19.
// 2x letters are two rows tall, so the two-row buttons hold them exactly.
constexpr int TEXT_W = GRID_COLS - 2, TEXT_ROW = 2, TEXT_ROWS = 11;
static_assert(TEXT_W == AGENT_TEXT_W && TEXT_ROWS == AGENT_TEXT_H, "the text area is what /text is asked for");
constexpr int TPAGER_ROW = 13, THIRD = GRID_COLS / 3;  // arrows: the outer thirds (16 columns), both rows
constexpr int BTN_ROW = 15, BTN_ROWS = 2, STATUS_ROW = 17, BACK_ROW = 18;
// Preset page: title row 0, two columns of two-row buttons at rows 2-3, 5-6, 8-9, 11-12; rows 14-17 stay empty
// (+ NEW sits at rows 16-17 on the grid, so the tap that opened the page cannot launch one), BACK bar.
constexpr int PRESET_ROW = 2, PRESET_STEP = 3;

uint8_t stateRole(char s) {
  return s == 'B' ? theme::STATE_BAD : s == 'Q' ? theme::STATE_WAIT : s == 'W' ? theme::STATE_OK : theme::DIM;
}
const char* stateLabel(char s) {
  return s == 'B' ? "APPROVE?" : s == 'Q' ? "WAITING" : s == 'W' ? "WORKING" : "DONE";
}

// Copies the next '|'-separated field of a line; returns false at end of line.
bool field(const char*& p, const char* end, char* out, size_t len, bool rest = false) {
  if (p > end) return false;
  const char* stop = rest ? end : (const char*)memchr(p, '|', end - p);
  if (!stop) stop = end;
  size_t n = (size_t)(stop - p) < len - 1 ? (size_t)(stop - p) : len - 1;
  memcpy(out, p, n);
  out[n] = '\0';
  p = stop + 1;
  return true;
}

// The agent's creature: 12x8 blocks of 5x6 px, one row per entry, leftmost
// block in bit 11. Each agent keeps one colour (from its key) so several can be
// told apart; the state is the coloured label under the name.
constexpr int SPRITE_W = 12, SPRITE_H = 8;
constexpr uint16_t CRITTER[SPRITE_H] = {0x000, 0x3FC, 0x2F4, 0xFFF, 0x3FC, 0x3FC, 0x294, 0x294};
constexpr uint16_t ROBOT[SPRITE_H] = {0x060, 0x7FE, 0x4F2, 0x7FE, 0x70E, 0x7FE, 0x30C, 0x30C};
constexpr uint16_t GHOST[SPRITE_H] = {0x1F8, 0x3FC, 0x6F6, 0x6F6, 0x7FE, 0x7FE, 0x7FE, 0x5B6};
constexpr uint16_t SNAIL[SPRITE_H] = {0x000, 0x3C5, 0x7E5, 0xE77, 0xDB7, 0xE77, 0xFFF, 0x7FF};
constexpr uint16_t MUSHROOM[SPRITE_H] = {0x000, 0x1F8, 0x7FE, 0xEF7, 0xFFF, 0x168, 0x1F8, 0x1F8};
constexpr uint16_t ROCKET[SPRITE_H] = {0x000, 0x060, 0x0F0, 0x198, 0x1F8, 0x3FC, 0x76E, 0x462};
constexpr uint16_t CRAB[SPRITE_H] = {0x000, 0xC03, 0xC93, 0x492, 0x7FE, 0x3FC, 0x5FA, 0x909};

// One creature per kind of agent; hermes and anything unknown share the ghost.
const uint16_t* spriteFor(const char* type) {
  static const struct { const char* type; const uint16_t* sprite; } KINDS[] = {
      {"pi", ROBOT}, {"omp", SNAIL}, {"opencode", MUSHROOM}, {"codex", ROCKET}, {"cursor", CRAB}};
  if (strncmp(type, "claude", 6) == 0) return CRITTER;
  for (const auto& k : KINDS)
    if (strcmp(type, k.type) == 0) return k.sprite;
  return GHOST;
}

void centred(Grid& g, int col, int row, const char* s, uint8_t fg, uint8_t attr) {
  char line[TILE_W - 1];
  snprintf(line, sizeof line, "%s", s);
  g.text(col + (TILE_W - (int)strlen(line)) / 2, row, line, fg, attr);
}

void tile(Grid& g, int col, int row, const Agent& a, int frame) {
  const uint8_t role = stateRole(a.state);
  const uint16_t* sprite = spriteFor(a.type);
  uint8_t colour = 0;
  for (const char* k = a.key; *k; k++) colour += (uint8_t)*k;
  colour %= theme::SPRITE_COLOURS;
  // A working creature squats on its second frame: everything above the feet
  // drops one row (the row above the feet is lost), so the feet stay planted.
  const bool squat = a.state == 'W' && frame % 2;
  for (int cy = 0; cy < SPRITE_H / 4; cy++)
    for (int cx = 0; cx < SPRITE_W / 2; cx++) {
      uint16_t ch = 0;
      for (int bit = 0; bit < 8; bit++) {
        const int r = cy * 4 + bit / 2, src = squat && r < SPRITE_H - 1 ? r - 1 : r;
        ch |= (((src < 0 ? 0 : sprite[src]) >> (SPRITE_W - 1 - (cx * 2 + bit % 2))) & 1) << bit;
      }
      g.put(col + (TILE_W - SPRITE_W / 2) / 2 + cx, row + cy, ch, colour, ATTR_SPRITE);
    }
  if (a.state == 'B' && a.risky) g.text(col + 1, row, "!", theme::STATE_BAD, ATTR_BOLD);
  if (a.remote) g.text(col + TILE_W - 1, row, "L", theme::DIM);  // laptop; the sprite spans cols 3-8
  centred(g, col, row + 2, a.name, a.state == 'D' ? theme::LABEL : theme::TITLE,
          a.state == 'D' ? ATTR_NONE : ATTR_BOLD);
  char label[24];
  agentTileLabel(a.state, a.age_s, label, sizeof label);
  centred(g, col, row + 3, label, theme::inkOn(role), ATTR_BOLD);
  g.shade(col + 1, row + 3, TILE_W - 2, role);
}

struct Btn {
  int col, row, w, h;
  const char* label;
  const char* action;
  uint8_t bg;
  bool big;  // 2x letters; one size for every button in a group
};

// The answer buttons for one agent, shared by drawing and hit-testing. An agent
// offering choices gets one button each; otherwise the state decides. They sit in one
// row of equal buttons with 2-column gaps (full width, 22, 14 or 10 wide for 1-4), all
// in 2x letters if every label fits (up to 22, 10, 6, 4 characters), else all bold normal
// letters, cut to width - 1 (up to 45, 21, 13, 9 characters) with no ellipsis.
int buttons(const Agent& a, Btn out[4]) {
  AgentAnswer ans[4];
  const int n = agentAnswers(a, ans);
  for (int i = 0; i < n; i++) out[i] = {0, 0, 0, 0, ans[i].label, ans[i].action, ans[i].role, true};
  const int w = (GRID_COLS - 2 - 2 * (n - 1)) / n;
  bool big = true;
  for (int i = 0; i < n; i++) big &= 2 * (int)strlen(out[i].label) <= w - 2;
  for (int i = 0; i < n; i++) {
    out[i].col = 1 + i * (w + 2), out[i].row = BTN_ROW, out[i].w = w, out[i].h = BTN_ROWS, out[i].big = big;
  }
  return n;
}

// The grid's strip buttons, shared by drawing and hit-testing: + NEW and the filter
// always, the other two only when some agent is in the state they act on.
int bulkButtons(const AgentsView& v, Btn out[4]) {
  bool working = false, done = false;
  for (int i = 0; i < v.n; i++) working |= v.a[i].state == 'W', done |= v.a[i].state == 'D';
  const int w = 10, step = 12;  // columns 1-10, 13-22, 25-34, 37-46
  static char filter[12];       // the filter button's label ("NEED 3"); the grid is drawn on one thread
  agentsFilterLabel(v, filter, sizeof filter);
  int n = 0;
  out[n++] = {1, BULK_ROW, w, BULK_ROWS, "+ NEW", "new", theme::VALUE, false};
  out[n++] = {1 + step, BULK_ROW, w, BULK_ROWS, filter, "filter", theme::LABEL, false};
  if (working) out[n++] = {1 + 2 * step, BULK_ROW, w, BULK_ROWS, "STOP ALL", "stopall", theme::STATE_WAIT, false};
  if (done) out[n++] = {1 + 3 * step, BULK_ROW, w, BULK_ROWS, "CLR DONE", "clear", theme::DIM, false};
  return n;
}

const char* pressed(const Btn* b, int n, int col, int row) {
  for (int i = 0; i < n; i++)
    if (col >= b[i].col && col < b[i].col + b[i].w && row >= b[i].row && row < b[i].row + b[i].h) return b[i].action;
  return nullptr;
}

// A choice that declines: "No" as a whole first word ("No", "No, Exit"; not
// "Now", "Notify me"). The bridge applies the same rule (no\b).
bool declines(const char* l) {
  return strncasecmp(l, "no", 2) == 0 && !isalnum((unsigned char)l[2]) && l[2] != '_';
}
// The label of an answer that could let a risky command run (OK, or any choice
// that does not decline), or nullptr.
const char* approving(const Agent& a, const char* action) { return agentApproving(a, action); }

// An M agent's approving answers wait until every page was on screen (No never waits).
bool mayApprove(const AgentsView& v, const Agent& a) { return agentMayApprove(v, a); }
bool pagerShown(const AgentsView& v, const Agent& a) { return agentPagerShown(v, a); }

int fitLen(const Btn& b) { return b.big ? (b.w - 2) / 2 : b.w - 1; }  // letters a button's label may show

void button(Grid& g, const Btn& b) {
  char s[48];  // a label too long for its button is cut, never wrapped
  snprintf(s, sizeof s, "%.*s", fitLen(b), b.label);
  const int len = (int)strlen(s);
  if (b.big) {
    g.big(b.col + (b.w - 2 * len) / 2, b.row + (b.h - 2) / 2, s, theme::inkOn(b.bg));
  } else {
    g.text(b.col + (b.w - len) / 2, b.row + b.h / 2, s, theme::inkOn(b.bg), ATTR_BOLD, b.col + b.w);
  }
  for (int r = 0; r < b.h; r++) g.shade(b.col, b.row + r, b.w, b.bg);
}

// Word-wrapped text; "..." when it does not fit. Returns the rows used.
int wrapped(Grid& g, int row, int rows, const char* s, uint8_t fg) {
  int used = 0;
  while (*s && used < rows) {
    int n = (int)strlen(s);
    if (n > TEXT_W) {
      n = TEXT_W;
      while (n > TEXT_W / 2 && s[n] != ' ') n--;  // break at a space unless the word is huge
      if (s[n] != ' ') n = TEXT_W;
    }
    char line[TEXT_W + 1];
    snprintf(line, sizeof line, "%.*s", n, s);
    s += n;
    while (*s == ' ') s++;
    if (*s && used == rows - 1) memcpy(line + (n > TEXT_W - 3 ? TEXT_W - 3 : n), "...", 4);
    g.text(1, row + used++, line, fg);
  }
  return used;
}

// The text area (rows 2-12) and, with several pages, the pager (rows 13-14).
void detailText(Grid& g, const AgentsView& v, const Agent& a) {
  if (!a.more) {  // fits: the task (label colour), then what it is doing or needs, no gap without a task
    if (!a.task[0] && !a.text[0]) {
      g.text(1, TEXT_ROW, "no data", theme::DIM);
      return;
    }
    const int used = wrapped(g, TEXT_ROW, 2, a.task, theme::LABEL);
    wrapped(g, TEXT_ROW + used, TEXT_ROWS - used, a.text, theme::VALUE);
    return;
  }
  const AgentText& t = v.text;
  const bool mine = strcmp(t.key, a.key) == 0;  // a page fetched for another key is never drawn
  if (!mine || t.state == AgentText::NONE || t.state == AgentText::LOADING) {
    g.text(1, TEXT_ROW, "loading...", theme::DIM);
  } else if (t.state == AgentText::FAILED) {
    g.text(1, TEXT_ROW, t.err, theme::STATE_BAD, ATTR_BOLD);
  } else {
    for (int i = 0; i < t.n; i++) g.text(1, TEXT_ROW + i, t.line[i], theme::VALUE);  // as the bridge laid it out
  }
  if (!pagerShown(v, a)) return;
  char label[32];
  snprintf(label, sizeof label, "page %d/%d", t.page + 1, t.pages);
  g.big(THIRD / 2 - 1, TPAGER_ROW, "<", t.page > 0 ? theme::TITLE : theme::DIM);
  g.text(GRID_COLS / 2 - (int)strlen(label) / 2, TPAGER_ROW, label, theme::TITLE, ATTR_BOLD);
  g.big(GRID_COLS - THIRD / 2 - 1, TPAGER_ROW, ">", t.page + 1 < t.pages ? theme::TITLE : theme::DIM);
}

void detail(Grid& g, const AgentsView& v, const Agent& a) {
  // Header: draw state pill and age first so long names/types clip cleanly before them.
  char pill[14], age[8];
  snprintf(pill, sizeof pill, " %s ", stateLabel(a.state));
  const int at = g.textRight(GRID_COLS - 1, 0, pill, theme::inkOn(stateRole(a.state)), ATTR_BOLD);
  g.shade(at, 0, (int)strlen(pill), stateRole(a.state));
  agentAge(a.age_s, age, sizeof age);
  const int age_at = g.textRight(at - 1, 0, age, theme::DIM);
  const int col = g.text(1, 0, a.name, theme::TITLE, ATTR_BOLD, age_at - 1);
  if (col + 1 < age_at - 1) g.text(col + 1, 0, a.type, theme::DIM, ATTR_NONE, age_at - 1);
  g.fill(1, 1, GRID_COLS - 2, 0x2500, theme::BORDER);
  if (a.use[0]) {  // inside the rule, a space either side
    char u[sizeof a.use + 2];
    snprintf(u, sizeof u, " %s ", a.use);
    g.textRight(GRID_COLS - 2, 1, u, theme::LABEL);
  }
  detailText(g, v, a);
  Btn b[4];
  const bool locked = !mayApprove(v, a);
  for (int i = 0, n = buttons(a, b); i < n; i++) {
    if (locked && approving(a, b[i].action)) b[i].bg = theme::DIM;
    button(g, b[i]);
  }
  // The warning waits for a quiet status line: a tap result or the confirmation prompt matters more.
  if (a.risky && v.quiet) g.text(1, STATUS_ROW, "RISKY COMMAND: tap twice to approve", theme::STATE_BAD, ATTR_BOLD);
  else if (a.reply && v.quiet) g.text(1, STATUS_ROW, "tap a reply twice to send it", theme::DIM);
  else g.text(1, STATUS_ROW, v.status, v.prompt ? theme::VALUE : theme::DIM, v.prompt ? ATTR_BOLD : ATTR_NONE, GRID_COLS - 1);
  button(g, {1, BACK_ROW, GRID_COLS - 2, GRID_ROWS - BACK_ROW, "< BACK", nullptr, theme::DIM, true});
}

// The preset buttons (two columns, row-major), shared by drawing and hit-testing; the action is the preset's index.
int presetButtons(const AgentsView& v, Btn out[AGENT_PRESETS]) {
  static const char* const DIGIT[] = {"1", "2", "3", "4", "5", "6", "7", "8"};
  const int half = GRID_COLS / 2 - 2;
  for (int i = 0; i < v.presets.n; i++)
    out[i] = {i % 2 ? GRID_COLS / 2 + 1 : 1, PRESET_ROW + i / 2 * PRESET_STEP, half, 2, v.presets.p[i].label,
              DIGIT[v.presets.p[i].idx - 1], theme::VALUE, true};
  return v.presets.n;
}

void presetPage(Grid& g, const AgentsView& v) {
  g.text(1, 0, "START A NEW AGENT", theme::TITLE, ATTR_BOLD);
  g.fill(1, 1, GRID_COLS - 2, 0x2500, theme::BORDER);
  Btn b[AGENT_PRESETS];
  for (int i = 0, n = presetButtons(v, b); i < n; i++) button(g, b[i]);
  button(g, {1, BACK_ROW, GRID_COLS - 2, GRID_ROWS - BACK_ROW, "< BACK", nullptr, theme::DIM, true});
}

const char* emptyMessage(uint8_t f) {
  return f == AGENTS_NEED ? "nothing needs you" : f == AGENTS_WORK ? "nothing working" : f == AGENTS_DONE ? "nothing finished" : "no agents running";
}

// "name=123" -> 123; false if the name differs or the rest is not 1-6 digits.
bool number(const char* s, const char* name, int& out) {
  const size_t l = strlen(name), d = strspn(s + l, "0123456789");
  if (strncmp(s, name, l) || d == 0 || d > 6 || s[l + d]) return false;
  out = atoi(s + l);
  return true;
}

// "#3|total=N|need=N|health=text" (3 = the line format version); anything else is not a meta line and changes nothing.
bool meta(const char* p, const char* end, AgentsView& v) {
  char tag[4], t[16], n[16], h[7 + sizeof v.health];  // room for "health=" + all 40
  int total, need;
  if (!(field(p, end, tag, sizeof tag) && field(p, end, t, sizeof t) && field(p, end, n, sizeof n) &&
        field(p, end, h, sizeof h, true)) || strcmp(tag, "#3") || strncmp(h, "health=", 7) || !number(t, "total=", total) ||
      !number(n, "need=", need))
    return false;
  v.total = total, v.need = need;
  snprintf(v.health, sizeof v.health, "%s", h + 7);
  for (char* c = v.health; *c; c++) if (*c < ' ' || *c > '~') *c = '?';
  return true;
}

}  // namespace

int agentAnswers(const Agent& a, AgentAnswer out[4]) {
  static const char* const DIGIT[] = {"1", "2", "3", "4"};
  int n = 0;
  if (a.state == 'W') {
    out[n++] = {"STOP", "stop", theme::STATE_WAIT};
  } else if (a.nchoice == 0) {
    if (a.state != 'B') {
      out[n++] = {"CONTINUE", "go", theme::VALUE};
    } else {
      out[n++] = {"OK", "ok", theme::STATE_OK};
      out[n++] = {"NO", "no", theme::STATE_BAD};
    }
  } else {
    for (int i = 0; i < a.nchoice && i < 4; i++) {
      const char* l = a.choices[i];
      const uint8_t bg = strncasecmp(l, "no", 2) == 0 ? theme::STATE_BAD
                         : strncasecmp(l, "yes", 3) == 0 ? theme::STATE_OK : theme::VALUE;
      out[n++] = {l, DIGIT[i], bg};
    }
  }
  return n;
}

const char* agentApproving(const Agent& a, const char* action) {
  const int i = action[0] - '1';
  if (strcmp(action, "ok") == 0) return "OK";
  return i >= 0 && i < a.nchoice && !declines(a.choices[i]) ? a.choices[i] : nullptr;
}

bool agentMayApprove(const AgentsView& v, const Agent& a) {
  return !a.more || agentsMayApprove(v.read, a.key, strcmp(v.text.key, a.key) == 0 ? v.text.pages : 0);
}

bool agentPagerShown(const AgentsView& v, const Agent& a) {
  return a.more && strcmp(v.text.key, a.key) == 0 && v.text.pages > 1;
}

const uint16_t* agentSprite(const char* type) { return spriteFor(type); }

uint8_t agentSpriteColour(const char* key) {
  uint8_t colour = 0;
  for (const char* k = key; *k; k++) colour += (uint8_t)*k;
  return colour % theme::SPRITE_COLOURS;
}

int parseAgents(const char* body, AgentsView& v) {
  v.n = 0;
  v.total = v.need = -1;  // until a meta line says
  v.health[0] = '\0';
  // Agent lines are trusted only from a body that opens with a version-2 meta line: an older bridge's lines
  // (one field short) could otherwise parse with shifted fields when their text holds a bar.
  const char* first_end = strchr(body, '\n');
  if (!meta(body, first_end ? first_end : body + strlen(body), v)) {
    snprintf(v.health, sizeof v.health, "bridge needs update");
    v.total = v.need = 0;
    return 0;
  }
  for (const char* p = body; *p && v.n < AGENT_TILES;) {
    const char* end = strchr(p, '\n');
    if (!end) end = p + strlen(p);
    if (*p == '#') {  // a meta line, or a malformed one: never an agent
      meta(p, end, v);
      p = *end ? end + 1 : end;
      continue;
    }
    Agent a{};
    char st[4] = "", flags[8] = "", age[12] = "", picks[164] = "", use[40] = "";
    // The age must be a number, which is also what turns away an old-format
    // line whose text happens to hold enough bars to pass the field count.
    if (field(p, end, a.key, sizeof a.key) && field(p, end, st, sizeof st) &&
        field(p, end, a.type, sizeof a.type) && field(p, end, a.name, sizeof a.name) &&
        field(p, end, flags, sizeof flags) && field(p, end, age, sizeof age) &&
        field(p, end, picks, sizeof picks) && field(p, end, use, sizeof use) &&
        field(p, end, a.task, sizeof a.task) &&
        field(p, end, a.text, sizeof a.text, true) && a.key[0] && strchr("BQWD", st[0]) && st[0] &&
        age[0] && strlen(age) <= 10 && age[strspn(age, "0123456789")] == '\0') {  // 11 = cut short: too long
      a.state = st[0];
      a.risky = strchr(flags, 'X') != nullptr;
      a.remote = strchr(flags, 'P') != nullptr;
      a.more = strchr(flags, 'M') != nullptr;
      a.reply = strchr(flags, 'T') != nullptr;
      const unsigned long long s = strtoull(age, nullptr, 10);  // ten digits can pass 2^32: saturate
      a.age_s = s > UINT32_MAX ? UINT32_MAX : (uint32_t)s;
      for (const char* c = picks; *c && a.nchoice < 4;) {
        const char* stop = strchr(c, ';');
        if (!stop) stop = c + strlen(c);
        snprintf(a.choices[a.nchoice++], sizeof a.choices[0], "%.*s", (int)(stop - c), c);
        c = *stop ? stop + 1 : stop;
      }
      bool ok = strlen(use) < sizeof a.use;  // too long (the buffer is wider, so a cut still shows): drop it
      for (const char* c = use; *c; c++) ok &= *c >= 0x20 && *c < 0x7F;
      if (ok) memcpy(a.use, use, strlen(use) + 1);
      v.a[v.n++] = a;
    }
    p = *end ? end + 1 : end;
  }
  if (v.total < 0) v.total = v.n;  // an old bridge: what we got
  if (v.need < 0) {
    v.need = 0;
    for (int i = 0; i < v.n; i++) v.need += v.a[i].state == 'B' || v.a[i].state == 'Q';
  }
  return v.n;
}

bool parseText(const char* body, int page, AgentText& t) {
  if (*body != '#') return false;
  const char* end = strchr(body, '\n');
  if (!end) end = body + strlen(body);
  char tag[2], pg[16], pp[16], ww[16], hh[16];
  const char* p = body;
  int pages, got, w, h;
  if (!(field(p, end, tag, sizeof tag) && field(p, end, pg, sizeof pg) && field(p, end, pp, sizeof pp) &&
        field(p, end, ww, sizeof ww) && field(p, end, hh, sizeof hh, true)) ||
      !number(pg, "pages=", pages) || !number(pp, "p=", got) || !number(ww, "w=", w) || !number(hh, "h=", h) ||
      pages < 1 || pages > AGENT_TEXT_PAGES || got != page || page >= pages || w != AGENT_TEXT_W || h != AGENT_TEXT_H)
    return false;
  static AgentText lines;  // not t until the whole reply is known good (host-tested and one task: static is fine)
  lines.n = 0;
  for (p = *end ? end + 1 : end; *p;) {
    const char* e = strchr(p, '\n');
    if (!e) e = p + strlen(p);
    size_t len = (size_t)(e - p);
    if (len && p[len - 1] == '\r') len--;
    if (len > AGENT_TEXT_W || lines.n >= AGENT_TEXT_H) return false;
    for (size_t i = 0; i < len; i++) lines.line[lines.n][i] = p[i] >= ' ' && p[i] <= '~' ? p[i] : '?';
    lines.line[lines.n++][len] = '\0';
    p = *e ? e + 1 : e;
  }
  t.state = AgentText::READY;
  t.pages = pages, t.page = page, t.n = lines.n;
  memcpy(t.line, lines.line, sizeof t.line);
  t.err[0] = '\0';
  return true;
}

void agentsTextError(const char* body, char* out, size_t len) {
  size_t n = strlen(body);
  while (n && (body[n - 1] == '\n' || body[n - 1] == '\r' || body[n - 1] == ' ')) n--;
  bool ok = n > 0 && n < len;
  for (size_t i = 0; ok && i < n; i++) ok = body[i] >= ' ' && body[i] <= '~';
  if (ok) snprintf(out, len, "%.*s", (int)n, body);
  else snprintf(out, len, "text unavailable");
}

int agentsTextPage(int page, int pages, int dir) {
  const int p = page + dir;
  return p < 0 || p >= pages ? page : p;
}

void agentsMarkRead(AgentsRead& r, const char* key, int page) {
  if (strcmp(r.key, key) != 0) {
    snprintf(r.key, sizeof r.key, "%s", key);
    r.seen = 0;
  }
  if (page >= 0 && page < AGENT_TEXT_PAGES) r.seen |= 1u << page;
}

bool agentsMayApprove(const AgentsRead& r, const char* key, int pages) {
  if (pages < 1 || pages > AGENT_TEXT_PAGES || strcmp(r.key, key) != 0) return false;
  const uint32_t all = pages == 32 ? 0xFFFFFFFFu : (1u << pages) - 1;
  return (r.seen & all) == all;
}

AgentsReq agentsNextReq(bool answer_pending, bool text_pending) {
  return answer_pending ? AgentsReq::ANSWER : text_pending ? AgentsReq::TEXT : AgentsReq::NONE;
}

int parsePresets(const char* body, AgentPresets& out) {
  out.n = 0;
  for (const char* p = body; *p && out.n < AGENT_PRESETS;) {
    const char* end = strchr(p, '\n');
    if (!end) end = p + strlen(p);
    size_t len = (size_t)(end - p);
    if (len && p[len - 1] == '\r') len--;
    bool ok = len >= 3 && len <= 2 + sizeof out.p[0].label - 1 && p[0] >= '1' && p[0] <= '8' && p[1] == '|';
    for (size_t i = 2; ok && i < len; i++) ok = p[i] >= ' ' && p[i] <= '~';
    if (ok) {
      out.p[out.n].idx = (uint8_t)(p[0] - '0');
      snprintf(out.p[out.n++].label, sizeof out.p[0].label, "%.*s", (int)len - 2, p + 2);
    }
    p = *end ? end + 1 : end;
  }
  return out.n;
}

// Short state word + age, with a column of air each side inside the bar (bold glyphs touch the edge cell);
// the age is dropped when it does not fit ("WORK 12h" is the worst that does).
void agentTileLabel(char state, uint32_t age_s, char* out, size_t len) {
  const char* w = state == 'B' ? "APPROVE?" : state == 'Q' ? "WAIT" : state == 'W' ? "WORK" : "DONE";
  char age[8];
  agentAge(age_s, age, sizeof age);
  snprintf(out, len, "%s %s", w, age);
  if ((int)strlen(out) > TILE_W - 4) snprintf(out, len, "%s", w);
}

void agentAge(uint32_t s, char* out, size_t len) {
  if (s < 60) snprintf(out, len, "%us", (unsigned)s);
  else if (s < 3600) snprintf(out, len, "%um", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, len, "%uh", (unsigned)(s / 3600));
  else snprintf(out, len, "%ud", (unsigned)(s / 86400));
}

int agentsNeed(const AgentsView& v) { return v.need; }

const char* agentsFilterName(uint8_t f) {
  static const char* const NAMES[] = {"all", "need", "work", "done"};
  return NAMES[f % 4];
}
uint8_t agentsFilterNext(uint8_t f) { return (f + 1) % 4; }
void agentsFilterLabel(const AgentsView& v, char* out, size_t len) {
  snprintf(out, len, "%s %d", agentsFilterName(v.filter), v.total);
  for (char* c = out; *c && *c != ' '; c++) *c = (char)toupper((unsigned char)*c);
}

int agentsPageOffset(int offset, int total, int dir) {
  const int last = total > 0 ? (total - 1) / AGENT_TILES * AGENT_TILES : 0, o = offset + dir * AGENT_TILES;
  return o < 0 ? 0 : o > last ? last : o;
}

int agentsNext(const AgentsView& v, const char* answered) {
  for (const char want : {'B', 'Q'})
    for (int i = 0; i < v.n; i++)
      if (v.a[i].state == want && strcmp(v.a[i].key, answered) != 0) return i;
  return -1;
}

bool agentsTapTooEarly(uint32_t press_ms, uint32_t now_ms, uint32_t answered_ms, bool advanced) {
  // Advanced to the next agent: its buttons sit under the finger that just answered, so judge by when the
  // touch went down; a finger that landed within the guard is a double tap or a "did it work?" tap.
  // Unsigned on purpose: a signed gap goes negative after 24.8 idle days and would swallow every tap.
  // A touch that went down up to 5 s BEFORE the answer (still held) wraps to a huge gap and is ignored too.
  const uint32_t gap = press_ms - answered_ms;
  if (advanced) return gap < AGENTS_ADVANCE_GUARD_MS || gap > UINT32_MAX - 5000u;
  return now_ms - answered_ms < AGENTS_ANSWER_GUARD_MS;
}

AgentsQueue agentsQueue(const AgentsView& v, const char* answered) {
  AgentsQueue q{agentsNext(v, answered), false};
  if (q.next >= 0) return q;
  const int i = agentIndex(v, answered);
  const int others = v.need - (i >= 0 && (v.a[i].state == 'B' || v.a[i].state == 'Q') ? 1 : 0);
  q.need_filter = others > 0;  // more need the user, but on another page or outside this filter
  return q;
}

AgentsSlot agentsSlot(bool pending, bool pending_show, bool show) {
  if (!pending || pending_show) return AgentsSlot::STORE;  // a show is never worth keeping over a newer tap
  return show ? AgentsSlot::DROP : AgentsSlot::REJECT;
}

void agentsTapStatus(int status, bool complete, const char* body, char* out, size_t len, bool verified) {
  if (status == 403 && !verified) {  // never show an unauthenticated 403 body from the LAN
    snprintf(out, len, "bridge: wrong token");
    return;
  }
  char reason[40];
  size_t n = strlen(body);
  while (n && (body[n - 1] == '\n' || body[n - 1] == '\r' || body[n - 1] == ' ')) n--;
  bool ok = n > 0 && n < len && n < sizeof reason;
  for (size_t i = 0; ok && i < n; i++) ok = body[i] >= ' ' && body[i] <= '~';
  snprintf(reason, sizeof reason, "%.*s", ok ? (int)n : 0, body);
  if (status == 200) snprintf(out, len, "%s", !complete ? "tap failed" : reason[0] ? reason : "sent");
  else if (status == 403 && strcmp(reason, "replayed") == 0) snprintf(out, len, "sent twice");
  else if (status == 409 && (!reason[0] || strcmp(reason, "stale") == 0))  // a bare "stale" says nothing
    snprintf(out, len, "too late: agent moved on");
  else snprintf(out, len, "%s", reason[0] ? reason : "tap failed");
}

bool agentsClockOff(const char* body, bool verified, uint32_t my_ts, char* out, size_t len, int32_t* offset) {
  if (strncmp(body, "clock off", 9) != 0) return false;
  const char* p = body + 9;  // nothing, or " " and ten digits (unix seconds)
  size_t n = strlen(p);
  while (n && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ')) n--;
  if (n && p[0] != ' ') return false;  // "clock offset": another word
  bool timed = verified && n == 11;
  int64_t bridge = 0;  // 64 bits: ten digits can pass 2^32, and must not wrap into a small offset
  for (size_t i = 1; timed && i < n; i++) {
    timed = p[i] >= '0' && p[i] <= '9';
    bridge = bridge * 10 + (p[i] - '0');
  }
  const int64_t d = (int64_t)my_ts - bridge;
  timed = timed && d >= INT32_MIN && d <= INT32_MAX;
  *offset = timed ? (int32_t)d : 0;  // any distance: a board whose clock is days off must be set too
  if (timed && d >= -99999 && d <= 99999) snprintf(out, len, "clock off %+ds", (int)d);  // else it would not fit the line
  else snprintf(out, len, "clock off");
  return true;
}

bool clockFallback(bool verified, int32_t offset) {
  return verified && (offset > AGENTS_CLOCK_WINDOW_S || offset < -AGENTS_CLOCK_WINDOW_S);
}

void agentsExpireResult(AgentsView& v, uint32_t now_ms) {
  if (v.health[0] && v.status_ms && now_ms - v.status_ms > AGENTS_RESULT_MS) v.status[0] = '\0';
}

bool agentsQuiet(const AgentsView& v, uint32_t now_ms) {
  return !v.status[0] || (v.status_ms && now_ms - v.status_ms > AGENTS_RESULT_MS);
}

bool agentsAlert(int prev_need, int need) { return prev_need >= 0 && need > prev_need; }

bool agentsJump(pages::Page page, uint32_t since_touch_ms) {
  return (page == pages::Page::OVERVIEW || page == pages::Page::GRAPHS || page == pages::Page::KEYS || page == pages::Page::MODELS ||
          page == pages::Page::ASK) &&
         since_touch_ms >= AGENTS_ALERT_QUIET_MS;
}

bool agentsTapFresh(uint32_t queued_ms, uint32_t now_ms) { return now_ms - queued_ms <= AGENTS_TAP_MAX_MS; }

int agentIndex(const AgentsView& v, const char* key) {
  for (int i = 0; i < v.n; i++)
    if (strcmp(v.a[i].key, key) == 0) return i;
  return -1;
}

AgentsHit agentsHit(int x, int y, const AgentsView& v, int sel) {
  const int row = y / 24, col = x / 10;
  if (sel >= 0 && sel < v.n) {
    if (row >= BACK_ROW) return {AgentsHit::BACK, -1, nullptr};
    const Agent& a = v.a[sel];
    if (a.more && v.text.state == AgentText::FAILED && strcmp(v.text.key, a.key) == 0 && row >= TEXT_ROW &&
        row < TEXT_ROW + TEXT_ROWS)
      return {AgentsHit::RETRY, sel, nullptr};  // a tap on the error asks for that page again
    if (pagerShown(v, a) && row >= TPAGER_ROW && row < TPAGER_ROW + 2) {
      const int third = col / THIRD;  // the middle third does nothing
      return {third == 1 ? AgentsHit::NONE : AgentsHit::TEXT, third - 1, nullptr};
    }
    // Only the buttons act, so brushing the text cannot answer anything.
    Btn b[4];
    if (const char* action = pressed(b, buttons(a, b), col, row))
      return {approving(a, action) && !mayApprove(v, a) ? AgentsHit::LOCKED : AgentsHit::ACT, sel, action};
    return {AgentsHit::NONE, -1, nullptr};
  }
  if (row >= FOOT_ROW) {
    if (v.total > AGENT_TILES && col >= PAGER_COL && col < PAGER_COL + PAGER_W) {
      const int third = (col - PAGER_COL) / ARROW_W;  // the middle third does nothing
      return {third == 1 ? AgentsHit::NONE : AgentsHit::PAGE, third - 1, nullptr};
    }
    return {AgentsHit::NAV, -1, nullptr};
  }
  Btn bulk[4];
  if (const char* action = pressed(bulk, bulkButtons(v, bulk), col, row)) {
    if (strcmp(action, "new") == 0 && v.presets.n) return {AgentsHit::PRESETS, -1, nullptr};  // pick one first
    return strcmp(action, "filter") == 0 ? AgentsHit{AgentsHit::FILTER, -1, nullptr} : AgentsHit{AgentsHit::ACT, -1, action};
  }
  const int i = (row / TILE_H) * PER_ROW + col / TILE_W;
  if (row >= TILE_H * PER_ROW || i >= v.n) return {AgentsHit::NONE, -1, nullptr};
  return {AgentsHit::OPEN, i, nullptr};
}

AgentsHit agentsPresetHit(int x, int y, const AgentsView& v) {
  const int row = y / 24, col = x / 10;
  if (row >= BACK_ROW) return {AgentsHit::BACK, -1, nullptr};
  Btn b[AGENT_PRESETS];
  const char* action = pressed(b, presetButtons(v, b), col, row);
  return action ? AgentsHit{AgentsHit::PRESET, atoi(action), nullptr} : AgentsHit{AgentsHit::NONE, -1, nullptr};
}

static const char* labelOf(const Agent& a, const char* action) {
  Btn b[4];
  for (int i = 0, n = buttons(a, b); i < n; i++)
    if (strcmp(b[i].action, action) == 0) return b[i].label;
  return nullptr;
}

const char* agentsCutLabel(const Agent& a, const char* action) {
  Btn b[4];
  for (int i = 0, n = buttons(a, b); i < n; i++)
    if (strcmp(b[i].action, action) == 0) return (int)strlen(b[i].label) > fitLen(b[i]) ? b[i].label : nullptr;
  return nullptr;
}

void agentsArmStatus(const AgentsArm& arm, char* out, size_t len) {
  // At most AGENTS_ARM_COLS shown. A long label drops the "tap again" words first, then is cut with ".."
  // so that a cut one is never taken for the whole.
  const int cols = AGENTS_ARM_COLS < (int)len - 1 ? AGENTS_ARM_COLS : (int)len - 1;
  const char* pre = arm.reply ? "send \"" : "tap again: ";
  const char* post = arm.reply ? "\"? tap again" : "";
  if (!arm.reply && !(arm.cut && arm.key[0])) { snprintf(out, len, "tap again to confirm"); return; }
  if ((int)(strlen(pre) + strlen(arm.label) + strlen(post)) > cols) {
    pre = arm.reply ? "send \"" : "";
    post = arm.reply ? "\"?" : "";
  }
  const int room = cols - (int)(strlen(pre) + strlen(post));
  if ((int)strlen(arm.label) <= room) snprintf(out, len, "%s%s%s", pre, arm.label, post);
  else snprintf(out, len, "%s%.*s..%s", pre, room - 2, arm.label, post);
}

bool agentsArmed(const AgentsArm& arm, uint32_t now_ms) {
  return arm.action && now_ms - arm.at_ms <= AGENTS_CONFIRM_MS;
}

AgentsTap agentsConfirm(const AgentsView& v, const AgentsHit& h, uint32_t now_ms, AgentsArm& arm) {
  const AgentsArm was = arm;
  arm = {};  // any tap disarms; only a first tap that needs confirming arms again
  if (h.kind != AgentsHit::ACT) return AgentsTap::HOLD;
  const bool bulk = h.index < 0;
  const char* key = bulk ? "" : v.a[h.index].key;
  const char* text = bulk ? "" : v.a[h.index].text;
  // A risky approval needs two taps; so does any button whose label the screen cuts (one arm serves both).
  const char* cut = bulk ? nullptr : agentsCutLabel(v.a[h.index], h.action);
  const char* risky = bulk || !v.a[h.index].risky ? nullptr : approving(v.a[h.index], h.action);
  // + NEW sends at once (an empty agent is harmless); the other bulk buttons arm.
  const bool reply = !bulk && v.a[h.index].reply;
  const char* full = reply ? labelOf(v.a[h.index], h.action) : nullptr;  // a reply always arms, whatever its label
  const char* label = full ? full : bulk ? (strcmp(h.action, "new") == 0 ? nullptr : "") : risky ? risky : cut;
  if (!label) return AgentsTap::SEND;
  // Same button on the same prompt: a poll may have swapped the command or the
  // choices under the finger, and that was never armed.
  if (agentsArmed(was, now_ms) && strcmp(was.action, h.action) == 0 && strcmp(was.key, key) == 0 &&
      strcmp(was.label, label) == 0 && strcmp(was.text, text) == 0) {
    if (now_ms - was.at_ms >= AGENTS_CONFIRM_MIN_MS) return risky || full ? AgentsTap::CONFIRMED : AgentsTap::SEND;
    arm = was;  // touch bounce: still waiting for the real second tap
    return AgentsTap::HOLD;
  }
  snprintf(arm.key, sizeof arm.key, "%s", key);
  snprintf(arm.label, sizeof arm.label, "%s", label);
  snprintf(arm.text, sizeof arm.text, "%s", text);
  arm.cut = cut != nullptr;
  arm.reply = full != nullptr;
  arm.action = h.action;
  arm.at_ms = now_ms;
  return AgentsTap::HOLD;
}

void pages::agents(Grid& g, const AgentsView& v, const char* clock, int sel, int frame, bool presets) {
  g.clear();
  if (sel >= 0 && sel < v.n) return detail(g, v, v.a[sel]);
  if (presets) return presetPage(g, v);
  const int need = agentsNeed(v);
  for (int i = 0; i < v.n; i++) tile(g, (i % PER_ROW) * TILE_W, (i / PER_ROW) * TILE_H, v.a[i], frame);
  if (v.n == 0) {
    const char* msg = emptyMessage(v.filter);
    g.text((GRID_COLS - (int)strlen(msg)) / 2, 7, msg, theme::DIM);
  }
  Btn bulk[4];
  for (int i = 0, n = bulkButtons(v, bulk); i < n; i++) {
    button(g, bulk[i]);
    // Lift the strip off the last tile row: its top row is a lower-half block (▄), so 12 px of
    // background separate the tiles' state bars from the buttons. The hit rows stay 16-17.
    for (int c = 0; c < bulk[i].w; c++) g.put(bulk[i].col + c, bulk[i].row, 0x2584, bulk[i].bg);
  }
  char line[GRID_COLS + 1];
  snprintf(line, sizeof line, "AGENTS %d", v.total);
  int col = g.text(1, FOOT_ROW, line, theme::BRAND, ATTR_BOLD);
  if (need) {
    snprintf(line, sizeof line, "  %d need you", need);
    g.text(col, FOOT_ROW, line, theme::STATE_BAD, ATTR_BOLD);
  }
  const bool pager = v.total > AGENT_TILES;
  if (pager) {  // instead of the clock, which would run under it
    snprintf(line, sizeof line, "%d/%d", v.offset / AGENT_TILES + 1, (v.total + AGENT_TILES - 1) / AGENT_TILES);
    g.text(PAGER_COL + ARROW_W / 2, FOOT_ROW, "<", theme::TITLE, ATTR_BOLD);
    g.text(PAGER_COL + PAGER_W / 2 - (int)strlen(line) / 2, FOOT_ROW, line, theme::TITLE, ATTR_BOLD);
    g.text(PAGER_COL + 2 * ARROW_W + ARROW_W / 2, FOOT_ROW, ">", theme::TITLE, ATTR_BOLD);
  } else {
    g.textRight(GRID_COLS - 1, FOOT_ROW, clock, theme::DIM);
  }
  g.text(1, FOOT_ROW + 1, "\xE2\x89\xA1", theme::TITLE, ATTR_BOLD);  // settings corner
  // A tap result or link state in status wins; with none, the bridge's health shows in red.
  const bool unwell = !v.status[0] && v.health[0];
  const uint8_t s_role = unwell ? theme::STATE_BAD : v.prompt ? theme::STATE_WAIT : theme::DIM;
  const uint8_t s_attr = (unwell || v.prompt) ? ATTR_BOLD : ATTR_NONE;
  drawHomeButton(g);
  g.text(HOME_COL + HOME_W, FOOT_ROW + 1, unwell ? v.health : v.status, s_role, s_attr,
         v.prompt ? GRID_COLS - 1 : pager ? PAGER_COL : STATUS_END);  // a prompt gets the room
  if (!pager && !v.prompt) g.textRight(GRID_COLS - 1, FOOT_ROW + 1, "tap: next", theme::DIM);
}
