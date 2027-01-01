// SPDX-License-Identifier: MIT
#include "pages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "metrics/derive.h"
#include "term.h"
#include "ui/alerts.h"
#include "ui/fmt.h"
#include "ui/swap.h"

namespace tui {

namespace {

using namespace theme;

constexpr const char* SEP = " \xC2\xB7 ";  // " · "
constexpr const char* DEG = "\xC2\xB0" "C";

// Writes left to right in one row, never past `end`.
struct Line {
  Canvas& c;
  int x, y, end;
  Line(Canvas& canvas, int x0, int y0, int xend) : c(canvas), x(x0), y(y0), end(xend) {}
  Line& put(std::string_view s, uint8_t role, uint8_t attr = 0) {
    if (x < end) x = c.text(x, y, s, role, attr, end - x);
    return *this;
  }
  Line& sep() { return put(SEP, DIM); }
  Line& gap(int n = 1) {
    x += n;
    return *this;
  }
  // A filled pill: text in dark ink on the state colour (reverse video without colour).
  Line& pill(std::string_view s, uint8_t state_role) {
    const int start = x;
    put(" ", VALUE).put(s, VALUE, A_BOLD).put(" ", VALUE);
    c.shade(start, y, x - start, badgeBg(state_role), badgeFg(state_role), A_BOLD);
    return *this;
  }
  int left() const { return end - x; }
};

std::string f1(const char* format, double v) {
  char buf[48];
  snprintf(buf, sizeof buf, format, v);
  return buf;
}

uint8_t orDim(float v, uint8_t role) { return std::isnan(v) ? (uint8_t)DIM : role; }

int level(float v, float warn, float crit) {
  if (std::isnan(v)) return 0;
  if (crit > 0 && v >= crit) return 2;
  if (warn > 0 && v >= warn) return 1;
  return 0;
}

uint8_t levelRole(float v, float warn, float crit) {
  if (std::isnan(v)) return DIM;
  const int l = level(v, warn, crit);
  return l == 2 ? BAD : l == 1 ? WARN : GOOD;
}

// KV / context fill, with the screen's thresholds (widgets::fillRole): 70 % warns, 90 % is bad.
uint8_t fillRole(float pct) {
  if (std::isnan(pct)) return DIM;
  return pct < 70 ? GOOD : pct < 90 ? WARN : BAD;
}

std::string ago(uint32_t now_ms, uint32_t then_ms) {
  const uint32_t s = (now_ms - then_ms) / 1000;
  char buf[16];
  agentAge(s, buf, sizeof buf);
  return buf;
}

// --- states and alerts ------------------------------------------------------------------------------

struct Band {
  uint8_t level = alerts::NONE;
  std::string text;
};

// The alert shown across the header: the firmware's own rules (ui/alerts.cpp: server down, request
// stuck, GPU or zone hot), then one of ours: data that has gone stale is said in full, not left to a badge.
Band bandFor(const View& v) {
  Band b;
  const alerts::Alert a = alerts::top(v);
  if (a.level != alerts::NONE) {
    b.level = a.level;
    b.text = a.text;
    if (v.state == ServerState::STUCK && v.health.enabled && v.health.ok && !std::isnan(v.health.gpu_power_w))
      b.text += f1("  GPU %.0f W", v.health.gpu_power_w);
  } else if (v.state == ServerState::STALE) {
    b.level = alerts::WARN;
    b.text = "DATA STALE";
  }
  return b;
}

// --- agents -----------------------------------------------------------------------------------------

int agentRank(char state) { return state == 'B' ? 0 : state == 'Q' ? 1 : state == 'W' ? 2 : 3; }
uint8_t agentRole(char s) { return s == 'B' ? STATE_BAD : s == 'Q' ? STATE_WAIT : s == 'W' ? STATE_OK : DIM; }
const char* agentWord(char s) { return s == 'B' ? "APPROVE?" : s == 'Q' ? "WAITING" : s == 'W' ? "working" : "done"; }

int countState(const std::vector<Agent>& as, char state) {
  return (int)std::count_if(as.begin(), as.end(), [&](const Agent& a) { return a.state == state; });
}

std::string agentsSummary(const BridgeSnap& b) {
  const int need = std::max(b.need, countState(b.agents, 'B') + countState(b.agents, 'Q'));
  char buf[64];
  snprintf(buf, sizeof buf, "%d working%s%d need you", countState(b.agents, 'W'), SEP, need);
  return buf;
}

// "APPROVE? name  claude  4m  what it is doing": the state word is a pill when it needs the user.
int agentStatusX(int x, int end, const Agent& a, int name_width) {
  int lx = x + 12 + name_width;
  if (end - x >= 70) lx += 7;
  lx += 5;
  if (a.remote && lx < end) lx = std::min(end, lx + columns("laptop "));
  if (a.risky && a.state == 'B' && lx < end) lx = std::min(end, lx + columns("RISKY "));
  return lx;
}

int agentRowHeight(int x, int end, const Agent& a, int name_width, bool wrap_status, int max_rows) {
  const char* status = a.text[0] ? a.text : wrap_status ? "" : a.task;
  const int status_w = end - agentStatusX(x, end, a, name_width);
  if (wrap_status && max_rows > 1 && a.text[0] && status_w >= 4 && columns(status) > status_w) {
    const std::vector<std::string> lines = wrap(status, status_w, 2);
    if (lines.size() > 1) return 2;
  }
  return 1;
}

struct AgentListLayout {
  int top = 0, visible = 0, used = 0;
  bool overflow = false;
};

AgentListLayout layoutAgents(const std::vector<Agent>& list, int top, int rows, int x, int end, int name_width) {
  AgentListLayout out;
  out.top = std::clamp(top, 0, (int)list.size());
  rows = std::max(0, rows);
  for (int i = out.top; i < (int)list.size(); i++) {
    const int h = agentRowHeight(x, end, list[(size_t)i], name_width, true, 2);
    if (out.used + h > rows) break;
    out.used += h;
    out.visible++;
  }
  out.overflow = out.top + out.visible < (int)list.size();
  if (out.overflow)
    while (out.visible > 0 && out.used > rows - 1) {
      out.visible--;
      out.used -= agentRowHeight(x, end, list[(size_t)(out.top + out.visible)], name_width, true, 2);
    }
  return out;
}

int agentsRowsNeeded(const BridgeSnap& b, int x, int end, int name_width) {
  const bool show = b.configured && (b.agents_ok || b.agents_ever);
  int rows = !b.configured || !b.agents_ok ? 1 : 0;
  if (!show) return rows;
  const std::vector<Agent> list = agentsFor(b, AGENTS_ALL);
  if (list.empty()) return rows + 1;
  for (const Agent& a : list) rows += agentRowHeight(x, end, a, name_width, true, 2);
  return rows;
}

int agentRow(Canvas& c, int x, int y, int end, const Agent& a, bool selected, int name_width = 19,
             bool wrap_status = false, int max_rows = 1) {
  const int rows_used = agentRowHeight(x, end, a, name_width, wrap_status, max_rows);
  if (selected) {
    c.shade(x, y, end - x, SEL_BG);
    if (rows_used > 1) c.shade(x, y + 1, end - x, SEL_BG);
  }
  Line l(c, x, y, end);
  l.put(selected ? "\xE2\x96\xB6" : " ", ACCENT, A_BOLD);  // ▶
  const int word_end = l.x + 10;
  if (a.state == 'B' || a.state == 'Q') l.pill(agentWord(a.state), agentRole(a.state));
  else l.gap().put(agentWord(a.state), agentRole(a.state), a.state == 'W' ? A_BOLD : 0);
  l.x = word_end + 1;
  const int name_end = l.x + name_width;
  if (wrap_status) {
    const int name_room = std::max(0, std::min(name_width, end - l.x));
    if (name_room) c.text(l.x, y, a.name, a.state == 'D' ? LABEL : TITLE, a.state == 'D' ? 0 : A_BOLD, name_room);
  } else {
    l.put(a.name, a.state == 'D' ? LABEL : TITLE, a.state == 'D' ? 0 : A_BOLD);
  }
  l.x = name_end;
  if (end - x >= 70) {
    const int type_end = l.x + 7;
    l.put(a.type, LABEL);
    l.x = type_end;
  }
  char age[8];
  agentAge(a.age_s, age, sizeof age);
  c.textRight(l.x + 4, y, age, DIM);
  l.x += 5;
  if (a.remote) l.put("laptop ", PREFILL);
  if (a.risky && a.state == 'B') l.put("RISKY ", STATE_BAD, A_BOLD);
  l.x = agentStatusX(x, end, a, name_width);
  const char* status = a.text[0] ? a.text : wrap_status ? "" : a.task;
  const uint8_t status_role = a.state == 'D' ? DIM : VALUE;
  const int status_w = end - l.x;
  if (rows_used == 2) {
    const std::vector<std::string> lines = wrap(status, status_w, 2);
    if (lines.size() > 1) {
      c.text(l.x, y, lines[0], status_role, 0, status_w);
      c.text(l.x, y + 1, lines[1], status_role, 0, status_w);
      return 2;
    }
  }
  l.put(status, status_role);
  return 1;
}

void bridgeNote(Canvas& c, int x, int y, int end, const BridgeSnap& b, bool ok, bool ever, const std::string& status,
                uint32_t ok_ms, uint32_t now_ms) {
  Line l(c, x, y, end);
  if (!b.configured) {
    l.put("agent grid not configured", DIM).sep().put("set [agents] token in the config file", DIM);
  } else if (!ok && ever) {
    l.pill("~ STALE", STATE_WAIT).gap().put(status, STATE_WAIT, A_BOLD).sep().put("last answer " + ago(now_ms, ok_ms) + " ago", DIM);
  } else if (!ok) {
    const bool waiting = status == "connecting";
    l.put(status, waiting ? STATE_WAIT : STATE_BAD, A_BOLD);
  }
}

// --- header, tabs, footer ---------------------------------------------------------------------------

void header(Canvas& c, const Frame& f) {
  const View& v = f.server.view;
  const int W = c.w();
  const Band band = bandFor(v);
  const int clock_w = columns(f.clock);
  const StateWord st = stateWord(v.state);
  if (band.level != alerts::NONE) {
    const bool crit = band.level >= alerts::CRIT;
    const uint8_t fg = crit ? ALERT_CRIT_FG : ALERT_WARN_FG, bg = crit ? ALERT_CRIT_BG : ALERT_WARN_BG;
    // An alert about something else (a hot GPU) must not hide whether the model is busy: the state keeps
    // its pill. When the alert is the state (down, stuck, stale) the band already says it.
    const bool about_state = v.state == ServerState::DOWN || v.state == ServerState::STUCK || v.state == ServerState::STALE;
    const int pill_w = about_state ? 0 : columns(st.text) + 3;
    Line l(c, 0, 0, W - clock_w - 2 - pill_w);
    l.put(crit ? " !! " : " ! ", fg, A_BOLD).put(band.text, fg, A_BOLD).put(crit ? " !! " : " ! ", fg, A_BOLD);
    // Which server and which model stay in the row: the alert is about them.
    // In a narrow window the model outranks the server's name (unless there are several servers).
    const std::string server = v.server[0] ? v.server : f.server.host.c_str();
    const bool both = !v.model[0] || f.nservers > 1 || l.left() >= 1 + columns(server) + 3 + columns(v.model);
    l.gap();
    if (both) l.put(server, fg, A_BOLD);
    if (v.model[0]) l.put(both ? SEP : "", fg).put(v.model, fg, both ? 0 : A_BOLD);
    if (v.engine[0] && l.left() >= columns(v.engine) + 3) l.put(SEP, fg).put(v.engine, fg);
    if (v.status[0] && l.left() >= columns(v.status) + 3) l.put(SEP, fg).put(v.status, fg);
    c.textRight(W - 1, 0, f.clock, fg);
    c.shade(0, 0, W, bg, fg);
    if (pill_w) Line(c, W - clock_w - 2 - pill_w, 0, W).pill(st.text, st.role);
    return;
  }
  std::string word = st.text;
  if (v.state == ServerState::STUCK && !std::isnan(v.stuck_s)) word += std::string(" ") + fmt::durWhole(v.stuck_s).s;
  const int badge_w = columns(word) + 2;
  const int badge_x = W - 1 - clock_w - 1 - badge_w;
  Line l(c, 0, 0, badge_x - 1);
  l.put(" SYSTEM-D ", BRAND, A_BOLD).gap();
  l.put(v.server[0] ? v.server : "no data", v.server[0] ? TITLE : DIM, A_BOLD);
  if (f.nservers > 1) l.put(" " + std::to_string(v.server_index + 1) + "/" + std::to_string(f.nservers), DIM);
  // Engine and model come first; the address is only shown when all of it fits as well.
  const std::string engine = v.engine[0] ? v.engine : "???", addr = f.server.host + ":" + std::to_string(f.server.port);
  const int need = 2 + columns(engine) + (v.model[0] ? 3 + columns(v.model) : 0);
  if (f.server.host != v.server && l.left() >= need + 3 + columns(addr)) l.sep().put(addr, LABEL);
  l.gap(2);
  if (l.left() >= need - 2 || !v.model[0]) l.put(engine, TITLE, A_BOLD).put(v.model[0] ? SEP : "", DIM);  // too narrow: the model alone
  if (v.model[0]) l.put(v.model, VALUE, A_BOLD);
  Line(c, badge_x, 0, W).pill(word, st.role);
  c.textRight(W - 1, 0, f.clock, DIM);
}

// Nerd Font (Font Awesome range) icons for the tabs, in page order.
const char32_t TAB_ICON[P_COUNT] = {0xF0E4, 0xF03A, 0xF1FE, 0xF21E, 0xF0C0, 0xF1B3};

void tabs(Canvas& c, const Frame& f, const Ui& ui) {
  const int W = c.w(), y = 1;
  int total = 0;
  for (int i = 0; i < P_COUNT; i++) total += (int)strlen(pageName(i)) + 4;
  const bool icons = ui.nerd && total + 2 * P_COUNT + 12 <= W;
  int x = 0;
  for (int i = 0; i < P_COUNT; i++) {
    const int start = x;
    const bool on = i == ui.page;
    x = c.text(x, y, " " + std::to_string(i + 1) + " ", on ? (uint8_t)TITLE : (uint8_t)ACCENT, A_BOLD);
    if (icons) {
      c.put(x, y, TAB_ICON[i], on ? TITLE : LABEL);
      x += 2;
    }
    x = c.text(x, y, pageName(i), on ? TITLE : LABEL, on ? A_BOLD : 0);
    x = c.text(x, y, " ", LABEL);
    if (on) c.shade(start, y, x - start, SEL_BG, -1, A_BOLD | A_UL);
  }
  // At the right: who is waiting on the user, wherever they are looking.
  const int need = std::max(f.bridge.need, countState(f.bridge.agents, 'B') + countState(f.bridge.agents, 'Q'));
  int right = W - 1;
  if (right - 7 > x) {
    c.textRight(right, y, "? help", DIM);
    c.put(right - 6, y, U'?', ACCENT, A_BOLD);
    right -= 8;
  }
  if (need > 0) {
    const std::string s = std::to_string(need) + " need you";
    if (right - (int)s.size() - 2 > x) Line(c, right - (int)s.size() - 2, y, right).pill(s, countState(f.bridge.agents, 'B') ? STATE_BAD : STATE_WAIT);
  }
}

void footer(Canvas& c, const Frame& f, const Ui& ui) {
  const View& v = f.server.view;
  const int W = c.w(), y = c.h() - 1;
  const std::string right = ui.theme_label.empty() ? std::string("q quit") : ui.theme_label + "  q quit";
  const int right_x = W - 1 - columns(right);
  Line l(c, 1, y, right_x - 2);
  l.put(v.status[0] ? v.status : "no data", DIM);
  if (v.health.enabled && !v.health.ok)
    l.sep().put(v.health.stale ? "GPU stale" : v.health.error[0] ? "GPU offline" : "GPU no data", v.health.error[0] ? STATE_WAIT : DIM);
  if (f.bridge.configured) {
    l.sep();
    if (f.bridge.agents_ok) l.put("agents ok", DIM);
    else l.put(f.bridge.agents_status, f.bridge.agents_status == "connecting" ? DIM : STATE_WAIT);
    if (!f.bridge.health.empty()) l.sep().put(f.bridge.health, DIM);
  }
  if (right_x > 20) {
    c.text(right_x, y, right, DIM);
    c.put(W - 7, y, U'q', ACCENT, A_BOLD);
  }
}

// --- shared panels ----------------------------------------------------------------------------------

struct Rect {
  int x, y, w, h;
  int ix() const { return x + 2; }       // inner left
  int iend() const { return x + w - 2; }  // one past inner right
  int iy() const { return y + 1; }
  int ih() const { return h - 2; }
};

using Formatter = fmt::Str (*)(float);

// The value represented by one braille column. When the ring is compressed, a column covers a
// range of samples and keeps the maximum; otherwise samples are stretched over the columns.
float graphColumnValue(const float* d, int n, int i, int cols) {
  if (cols < n) {
    const int first = (int)((long)i * n / cols), last = (int)((long)(i + 1) * n / cols);
    float v = NAN;
    for (int k = first; k < last; k++)
      if (!std::isnan(d[k]) && (std::isnan(v) || d[k] > v)) v = d[k];
    return v;
  }
  return d[(int)((long)i * n / cols)];
}

struct GraphPeak {
  bool valid = false;
  int column = 0;
  float value = NAN;
};

GraphPeak graphPeak(const float* d, int n, int cols) {
  GraphPeak peak;
  for (int i = 0; i < cols; i++) {
    const float v = graphColumnValue(d, n, i, cols);
    if (std::isnan(v)) continue;
    // >= deliberately chooses the newest column when values are equal.
    if (!peak.valid || v >= peak.value) peak = {true, i, v};
  }
  return peak;
}

bool hasHistory(const float* d, bool events_only = false) {
  for (int i = 0; i < RING_LEN; i++)
    if (!std::isnan(d[i]) && (!events_only || d[i] > 0)) return true;
  return false;
}

// Draw a braille plot and, in the large layout, its scale and peak annotation. Annotated plots
// reserve the first and last rows for labels, leaving the plot itself at full width.
void graphPlot(Canvas& c, Rect p, const float* d, float floor, bool pct, Formatter fm, uint8_t role, bool annotate,
               float vmax_override = NAN) {
  if (p.w <= 0 || p.h <= 0) return;
  const GraphPeak peak = graphPeak(d, RING_LEN, p.w * 2);
  if (!peak.valid) {
    c.text(p.x + (p.w - 7) / 2, p.y + (p.h - 1) / 2, "no data", DIM);
    return;
  }
  const bool labels = annotate && p.h >= 4;
  float vmax;
  if (labels) {
    vmax = pct ? 100.0f : peak.value > 0 ? peak.value * 1.1f : 1.0f;
  } else if (!std::isnan(vmax_override)) {
    vmax = vmax_override;
  } else {
    vmax = pct ? 100.0f : std::max(0.0f, std::max(peak.value, floor));
  }
  const int gy = labels ? p.y + 1 : p.y, gh = labels ? p.h - 2 : p.h;
  c.braille(p.x, gy, p.w, gh, d, RING_LEN, vmax, role);
  if (!labels) {
    if (p.h >= 4) c.text(p.x, p.y, std::string(fm(vmax).s) + " ", DIM);
    return;
  }
  c.text(p.x, p.y, std::string(fm(vmax).s) + " ", DIM, 0, p.w);
  c.text(p.x, p.y + p.h - 1, "0", DIM, 0, p.w);

  const int peak_x = p.x + peak.column / 2;
  bool marked = false;
  if (peak_x >= 0 && peak_x < c.w()) {
    for (int y = gy; y < gy + gh; y++) {
      const char32_t ch = c.at(peak_x, y).ch;
      if (ch >= 0x2800 && ch <= 0x28ff) {
        c.put(peak_x, y, ch, ACCENT, A_BOLD);
        marked = true;
      }
    }
    if (!marked) c.put(peak_x, gy + gh / 2, U'│', ACCENT, A_BOLD);
  }

  const std::string label = "peak " + std::string(fm(peak.value).s);
  const int label_w = std::min(columns(label), p.w);
  int lo = p.x + std::min(columns(fm(vmax).s) + 1, p.w), hi = p.x + p.w - label_w;
  int label_y = p.y;
  if (lo > hi) {
    // A very narrow plot cannot fit both labels on the top row. Use the bottom row instead.
    label_y = p.y + p.h - 1;
    lo = p.x + 2;
    hi = p.x + p.w - label_w;
  }
  const int label_x = lo <= hi ? std::max(lo, std::min(p.x + peak.column / 2 - label_w / 2, hi)) : p.x;
  c.text(label_x, label_y, label, ACCENT, A_BOLD, label_w);
}

// The server's activity in one line: the answer to "is it busy or stuck".
void activityLine(Canvas& c, int x, int y, int end, const Frame& f) {
  const View& v = f.server.view;
  Line l(c, x, y, end);
  static const char32_t PULSE[6] = {0x2581, 0x2583, 0x2585, 0x2587, 0x2585, 0x2583};
  const char32_t pulse = PULSE[(f.now_ms / 250) % 6];
  switch (v.activity) {
    case Activity::GENERATING:
      c.put(l.x, y, pulse, DECODE);
      l.gap(2).put("GENERATING", DECODE, A_BOLD);
      break;
    case Activity::PREFILLING:
      c.put(l.x, y, pulse, PREFILL);
      l.gap(2).put("PREFILLING", PREFILL, A_BOLD);
      if (!std::isnan(v.prefilling_s)) l.gap().put(fmt::durWhole(v.prefilling_s).s, PREFILL);
      break;
    case Activity::QUEUED: l.put("QUEUED", WARN, A_BOLD); break;
    case Activity::IDLE: l.put("IDLE", GOOD, A_BOLD); break;
    case Activity::STUCK: {
      std::string s = "! STUCK";
      if (!std::isnan(v.stuck_s)) s += std::string(" ") + fmt::durWhole(v.stuck_s).s;
      l.pill(s, STATE_WAIT).gap().put("no token progress", STATE_WAIT, A_BOLD);
      break;
    }
    default: {
      // No activity to report: say why, in the state's own word.
      const StateWord st = stateWord(v.state);
      if (st.role == STATE_OK) l.put("no data", DIM);
      else l.pill(st.text, st.role);
    }
  }
  // Queue, right-aligned: "run 2/4 · wait 1".
  if (!std::isnan(v.running)) {
    std::string run = std::isnan(v.max_batch) ? f1("%.0f", v.running) : f1("%.0f", v.running) + f1("/%.0f", v.max_batch);
    const std::string wait = std::isnan(v.waiting) ? "-" : f1("%.0f", v.waiting);
    const int w = 4 + (int)run.size() + 3 + 5 + (int)wait.size();
    if (l.left() > w + 1) {
      Line r(c, end - w, y, end);
      r.put("run ", LABEL).put(run, VALUE, A_BOLD).sep().put("wait ", LABEL);
      r.put(wait, !std::isnan(v.waiting) && v.waiting > 0 ? WARN : VALUE, A_BOLD);
    }
  }
}

void throughputBody(Canvas& c, Rect r, const Frame& f, bool large = false) {
  const View& v = f.server.view;
  c.box(r.x, r.y, r.w, r.h, BOX2, "Activity");
  const int x = r.ix(), end = r.iend();
  int y = r.iy();
  activityLine(c, x, y++, end, f);
  {
    Line l(c, x, y, end);
    l.put("TG ", DECODE, A_BOLD);
    if (std::isnan(v.tg_live)) l.put("no data", DIM);
    else l.put(fmt::speed(v.tg_live).s, DECODE, A_BOLD).put(" tok/s", DIM);
    if (!large) {
      const int sx = std::max(l.x + 2, x + 18);
      if (end - sx >= 8) c.spark(sx, y, end - sx, 1, v.tg_hist, RING_LEN, [&] {
        float m = 10;
        for (float s : v.tg_hist)
          if (!std::isnan(s) && s > m) m = s;
        return m;
      }(), DECODE);
    }
    y++;
  }
  {
    Line l(c, x, y++, end);
    l.put("PP ", PREFILL, A_BOLD);
    if (v.pp_per_request) {
      l.put("last ", LABEL).put(fmt::rate(v.pp_last).s, orDim(v.pp_last, PREFILL));
      if (!std::isnan(v.prefilling_s)) l.sep().put(f1("prefilling %.0fs", v.prefilling_s), WARN);
    } else if (std::isnan(v.pp_live) && std::isnan(v.pp_avg)) {
      l.put("no data", DIM);
    } else {
      l.put(fmt::rate(v.pp_live).s, orDim(v.pp_live, PREFILL)).put("  avg ", LABEL).put(fmt::speed(v.pp_avg).s, orDim(v.pp_avg, PREFILL));
    }
    if (!std::isnan(v.tg_avg)) {
      const std::string avg = fmt::speed(v.tg_avg).s, mx = fmt::speed(v.tg_max).s;
      const int w = 7 + (int)avg.size() + 3 + 4 + (int)mx.size();
      if (l.left() > w + 1) Line(c, end - w, y - 1, end).put("TG avg ", LABEL).put(avg, DECODE).sep().put("max ", LABEL).put(mx, DECODE);
    }
  }
  {
    float peak = NAN;
    for (float s : v.kv_hist)
      if (!std::isnan(s) && (std::isnan(peak) || s > peak)) peak = s;
    Line l(c, x, y++, end);
    l.put("KV ", LABEL, A_BOLD).put(fmt::pct(v.kv_pct).s, fillRole(v.kv_pct), A_BOLD).gap();
    std::string tail;
    if (!std::isnan(v.kv_tokens) && !std::isnan(v.kv_capacity)) tail = std::string(fmt::tokens(v.kv_tokens).s) + "/" + fmt::tokens(v.kv_capacity).s;
    const std::string pk = std::isnan(peak) ? "" : fmt::pct(peak).s;
    // The meter always gets at least six cells; the peak, then the token counts, give way to it.
    const int tail_w = tail.empty() ? 0 : columns(tail) + 3, pk_w = pk.empty() ? 0 : (int)pk.size() + 8;
    const bool show_tail = l.left() - tail_w >= 6, show_pk = (large ? !pk.empty() : true) && l.left() - (show_tail ? tail_w : 0) - pk_w >= 6;
    const int bar_w = std::min(20, l.left() - (show_tail ? tail_w : 0) - (show_pk ? pk_w : 0));
    if (bar_w >= 3) {
      c.bar(l.x, y - 1, bar_w, v.kv_pct, fillRole(v.kv_pct));
      l.gap(bar_w);
    }
    if (show_pk) l.sep().put("peak ", LABEL).put(pk, fillRole(peak));
    if (show_tail) l.sep().put(tail, VALUE);
  }
  if (y < r.y + r.h - 1) {
    Line l(c, x, y, end);
    const auto val = [](float x, const char* text) { return std::isnan(x) ? std::string("-") : std::string(text); };
    l.put("TTFT ", LABEL).put(val(v.ttft_cum, fmt::dur(v.ttft_cum).s), orDim(v.ttft_cum, VALUE)).sep();
    l.put("MTP ", LABEL).put(val(v.mtp_pct, fmt::pct(v.mtp_pct).s), std::isnan(v.mtp_pct) ? DIM : v.mtp_pct >= 70 ? GOOD : v.mtp_pct >= 50 ? WARN : BAD).sep();
    l.put("cache ", LABEL).put(val(v.cache_hit_pct, fmt::pct(v.cache_hit_pct).s), orDim(v.cache_hit_pct, VALUE));
  }
  if (large) {
    if (y < r.y + r.h - 1) y++;
    const int graph_y = y, graph_h = r.y + r.h - 1 - graph_y;
    if (graph_h >= 6)
      graphPlot(c, {r.ix(), graph_y, r.iend() - r.ix(), graph_h}, v.tg_hist, 10, false, fmt::speed, DECODE, true);
  }
}

// What the health source has to say in one line, most serious first (the Health page's status row on the screen).
void healthStatus(Canvas& c, int x, int y, int end, const HealthView& h) {
  Line l(c, x, y, end);
  if (!h.enabled) {
    l.put("no health endpoint configured", DIM).sep().put("health_host in the config file", DIM);
    return;
  }
  if (!h.ok && !h.stale) {
    if (h.error[0]) {
      l.pill("!! NO DATA", STATE_BAD).gap().put("health: ", STATE_BAD, A_BOLD).put(h.error, VALUE);
      if (!strcmp(h.error, "http 401")) l.sep().put("check health_token", DIM);
    } else {
      l.put("waiting for nv-monitor\xE2\x80\xA6", STATE_WAIT);
    }
    return;
  }
  if (h.stale) {
    l.pill("~ STALE", STATE_WAIT).gap().put(f1("health stale %.0fs", std::isnan(h.age_s) ? 0.0 : h.age_s), STATE_WAIT, A_BOLD);
    if (h.error[0]) l.sep().put(h.error, DIM);
    l.sep().put("values below are the last ones read", DIM);
    return;
  }
  if (h.stuck_hint) {
    l.pill("! STUCK?", STATE_BAD).gap().put(f1("util %.0f%%", h.gpu_util_pct), VALUE).sep().put(f1("%.1f GPU W", h.gpu_power_w), VALUE).sep().put("0 tok/s", VALUE);
    return;
  }
  if (h.has_throttle) {
    if (const char* why = healthThrottleLabel(h.throttle_mask)) {
      l.pill("! THROTTLE", STATE_BAD).gap().put(why, VALUE, A_BOLD);
      return;
    }
  }
  struct Issue {
    const char* name;
    std::string val;
    bool crit;
  };
  std::vector<Issue> issues;
  const auto add = [&](const char* name, float v, float warn, float crit, const std::string& text) {
    const int lv = level(v, warn, crit);
    if (lv) issues.push_back({name, text, lv == 2});
  };
  const HealthThresholds& t = h.thresh;
  add("Zone", h.zone_temp_c, t.temp_warn_c, t.temp_crit_c, fmt::temp(h.zone_temp_c).s);
  add("GPU", h.gpu_temp_c, t.temp_warn_c, t.temp_crit_c, fmt::temp(h.gpu_temp_c).s);
  add("PWR", h.gpu_power_w, t.power_warn_w, t.power_crit_w, f1("%.0fW", h.gpu_power_w));
  add("VRAM", h.gpu_mem_pct, t.mem_warn_pct, t.mem_crit_pct, fmt::pct(h.gpu_mem_pct).s);
  add("RAM", h.mem_pct, t.mem_warn_pct, t.mem_crit_pct, fmt::pct(h.mem_pct).s);
  add("CPU", h.cpu_util_pct, t.cpu_warn_pct, t.cpu_crit_pct, fmt::pct(h.cpu_util_pct).s);
  add("Disk", h.disk_pct, t.disk_warn_pct, t.disk_crit_pct, fmt::pct(h.disk_pct).s);
  if (!issues.empty()) {
    std::stable_sort(issues.begin(), issues.end(), [](const Issue& a, const Issue& b) { return a.crit && !b.crit; });
    const bool crit = issues[0].crit;
    l.pill(crit ? "!! CRIT" : "! WARN", crit ? STATE_BAD : STATE_WAIT);
    for (const Issue& i : issues) l.gap().put(i.name, LABEL).gap().put(i.val, i.crit ? BAD : WARN, A_BOLD);
    return;
  }
  l.put("OK", STATE_OK, A_BOLD).sep().put(f1("warn %.0f", t.temp_warn_c) + DEG, DIM);
  if (t.power_warn_w > 0) l.put(f1("/%.0fW", t.power_warn_w), DIM);
  l.sep().put(f1("crit %.0f", t.temp_crit_c) + DEG, DIM);
  if (t.power_crit_w > 0) l.put(f1("/%.0fW", t.power_crit_w), DIM);
}

uint8_t powerRole(const HealthView& h) {
  if (std::isnan(h.gpu_power_w)) return DIM;
  if (h.stuck_hint) return STATE_BAD;
  return levelRole(h.gpu_power_w, h.thresh.power_warn_w, h.thresh.power_crit_w);
}

// "Label  value  [meter]": the meter fills towards `full`.
void meterRow(Canvas& c, int x, int y, int end, const char* label, const std::string& value, uint8_t role, float v, float full, int value_w = 8,
              int label_w = 7) {
  c.text(x, y, label, LABEL);
  c.text(x + label_w, y, value, role, A_BOLD, value_w);
  const int bx = x + label_w + value_w + 1;
  if (end - bx >= 3) c.bar(bx, y, end - bx, std::isnan(v) || full <= 0 ? NAN : v / full * 100, role);
}

void meterRowTall(Canvas& c, int x, int y, int end, const char* label, const std::string& value, uint8_t role, float v, float full,
                  int value_w = 8, int label_w = 7) {
  c.text(x, y, label, LABEL);
  c.text(x + label_w, y, value, role, A_BOLD, value_w);
  if (end - x >= 3) c.bar(x, y + 1, end - x, std::isnan(v) || full <= 0 ? NAN : v / full * 100, role);
}

std::string gpuTitle(const HealthView& h) {
  return h.gpu_name[0] ? std::string("GPU") + SEP + h.gpu_name : std::string("GPU");
}

// The dashboard's compact GPU panel: temperature and power first.
void gpuBody(Canvas& c, Rect r, const Frame& f, bool large = false) {
  const HealthView& h = f.server.view.health;
  const HealthThresholds& t = h.thresh;
  c.box(r.x, r.y, r.w, r.h, BOX3, gpuTitle(h), TITLE, h.enabled && h.unified_mem ? "unified" : "");
  const int x = r.ix(), end = r.iend();
  int y = r.iy();
  if (!h.enabled) {
    c.text(x, y, "no health endpoint configured", DIM, 0, end - x);
    c.text(x, y + 1, "set health_host in the config file", DIM, 0, end - x);
    return;
  }
  if (!h.ok && !h.stale) {
    healthStatus(c, x, y, end, h);
    return;
  }
  if (large) {
    const int bottom = r.y + r.h - 1;
    int row = r.iy();
    const auto tall = [&](const char* label, const std::string& text, uint8_t role, float number, float full, int value_w, int label_w) {
      if (row + 1 >= bottom) return;
      meterRowTall(c, x, row, end, label, text, role, number, full, value_w, label_w);
      row += 2;
    };
    tall("Temp", fmt::temp(h.gpu_temp_c).s, levelRole(h.gpu_temp_c, t.temp_warn_c, t.temp_crit_c), h.gpu_temp_c,
         t.temp_crit_c > 0 ? t.temp_crit_c : 100, 5, 6);
    tall("Power", std::isnan(h.gpu_power_w) ? "no data" : f1(h.gpu_power_w < 99.95 ? "%.1fW" : "%.0fW", h.gpu_power_w), powerRole(h),
         h.gpu_power_w, t.power_crit_w > 0 ? t.power_crit_w : 150, 5, 6);
    tall("Util", fmt::pct(h.gpu_util_pct).s, orDim(h.gpu_util_pct, h.stuck_hint ? STATE_WAIT : DECODE), h.gpu_util_pct, 100, 6, 6);
    tall("Zone", fmt::temp(h.zone_temp_c).s, levelRole(h.zone_temp_c, t.temp_warn_c, t.temp_crit_c), h.zone_temp_c,
         t.temp_crit_c > 0 ? t.temp_crit_c : 100, 5, 6);
    if (row < bottom && !std::isnan(h.gpu_clock_mhz))
      Line(c, x, row++, end).put("GPU clock ", LABEL).put(f1("%.0f MHz", h.gpu_clock_mhz), VALUE);
    if (row < bottom && !std::isnan(h.gpu_temp_peak_30m))
      Line(c, x, row++, end).put("30m GPU temp ", LABEL).put(fmt::temp(h.gpu_temp_peak_30m).s,
                                                               levelRole(h.gpu_temp_peak_30m, t.temp_warn_c, t.temp_crit_c));
    if (row < bottom && !std::isnan(h.gpu_power_peak_30m))
      Line(c, x, row++, end).put("30m GPU power ", LABEL).put(f1("%.1f W", h.gpu_power_peak_30m), powerRole(h));
    if (row < bottom && !std::isnan(h.zone_temp_peak_30m))
      Line(c, x, row++, end).put("30m zone temp ", LABEL).put(fmt::temp(h.zone_temp_peak_30m).s,
                                                                levelRole(h.zone_temp_peak_30m, t.temp_warn_c, t.temp_crit_c));
    return;
  }
  const int mid = x + (end - x) / 2;
  const uint8_t trole = levelRole(h.gpu_temp_c, t.temp_warn_c, t.temp_crit_c);
  meterRow(c, x, y, mid - 1, "Temp", fmt::temp(h.gpu_temp_c).s, trole, h.gpu_temp_c, t.temp_crit_c > 0 ? t.temp_crit_c : 100, 5, 6);
  meterRow(c, mid + 1, y, end, "Power", std::isnan(h.gpu_power_w) ? "no data" : f1(h.gpu_power_w < 99.95 ? "%.1fW" : "%.0fW", h.gpu_power_w), powerRole(h),
           h.gpu_power_w, t.power_crit_w > 0 ? t.power_crit_w : 150, 5, 6);
  y++;
  meterRow(c, x, y, mid - 1, "Util", fmt::pct(h.gpu_util_pct).s, orDim(h.gpu_util_pct, h.stuck_hint ? STATE_WAIT : DECODE), h.gpu_util_pct, 100, 6, 6);
  {
    Line l(c, mid + 1, y, end);
    l.put("Zone  ", LABEL).put(fmt::temp(h.zone_temp_c).s, levelRole(h.zone_temp_c, t.temp_warn_c, t.temp_crit_c), A_BOLD);
    if (!std::isnan(h.nic_temp_c) && l.left() >= 11) l.sep().put("NIC ", LABEL).put(fmt::temp(h.nic_temp_c).s, levelRole(h.nic_temp_c, t.temp_warn_c, t.temp_crit_c));
  }
  y++;
  {
    const bool vram = !std::isnan(h.gpu_mem_total_b) && h.gpu_mem_total_b > 0;
    const float used = vram ? h.gpu_mem_used_b : h.mem_used_b, total = vram ? h.gpu_mem_total_b : h.mem_total_b;
    const float pct = vram ? h.gpu_mem_pct : h.mem_pct;
    const std::string val = std::isnan(used) || std::isnan(total) ? "no data" : std::string(fmt::bytes(used).s) + "/" + fmt::bytes(total).s + " " + fmt::pct(pct).s;
    meterRow(c, x, y, end, vram ? "VRAM" : "RAM", val, levelRole(pct, t.mem_warn_pct, t.mem_crit_pct), pct, 100, 18, 6);
  }
  y++;
  if (large) {
    const int status_y = r.y + r.h - 2;
    if (y < status_y) {
      Line l(c, x, y++, end);
      l.put("CPU   ", LABEL).put(fmt::pct(h.cpu_util_pct).s, levelRole(h.cpu_util_pct, t.cpu_warn_pct, t.cpu_crit_pct), A_BOLD);
      if (!std::isnan(h.load_1m)) l.sep().put("load ", LABEL).put(f1("%.2f", h.load_1m), VALUE);
      if (!std::isnan(h.cpu_freq_mhz)) l.sep().put("clock ", LABEL).put(f1("%.0f MHz", h.cpu_freq_mhz), VALUE);
    }
    if (y < status_y) {
      const bool ok = !std::isnan(h.mem_used_b) && !std::isnan(h.mem_total_b) && h.mem_total_b > 0;
      meterRow(c, x, y++, end, "RAM", ok ? std::string(fmt::bytes(h.mem_used_b).s) + "/" + fmt::bytes(h.mem_total_b).s + " " + fmt::pct(h.mem_pct).s : "no data",
               ok ? levelRole(h.mem_pct, t.mem_warn_pct, t.mem_crit_pct) : (uint8_t)DIM, ok ? h.mem_pct : NAN, 100, 18);
    }
    if (y < status_y) {
      const bool ok = !std::isnan(h.disk_used_b) && !std::isnan(h.disk_total_b) && h.disk_total_b > 0;
      meterRow(c, x, y++, end, "Disk", ok ? std::string(fmt::bytes(h.disk_used_b).s) + "/" + fmt::bytes(h.disk_total_b).s + " " + fmt::pct(h.disk_pct).s : "no data",
               ok ? levelRole(h.disk_pct, t.disk_warn_pct, t.disk_crit_pct) : (uint8_t)DIM, ok ? h.disk_pct : NAN, 100, 18);
    }
    if (y < status_y && !std::isnan(h.gpu_temp_peak_30m)) {
      Line(c, x, y++, end).put("30m GPU temp ", LABEL).put(fmt::temp(h.gpu_temp_peak_30m).s, levelRole(h.gpu_temp_peak_30m, t.temp_warn_c, t.temp_crit_c));
    }
    if (y < status_y && !std::isnan(h.gpu_power_peak_30m)) {
      Line(c, x, y++, end).put("30m GPU power ", LABEL).put(f1("%.1f W", h.gpu_power_peak_30m), powerRole(h));
    }
    if (y < status_y && !std::isnan(h.zone_temp_peak_30m)) {
      Line(c, x, y++, end).put("30m zone temp ", LABEL).put(fmt::temp(h.zone_temp_peak_30m).s, levelRole(h.zone_temp_peak_30m, t.temp_warn_c, t.temp_crit_c));
    }
    if (y < status_y && !std::isnan(h.gpu_clock_mhz)) Line(c, x, y++, end).put("GPU clock ", LABEL).put(f1("%.0f MHz", h.gpu_clock_mhz), VALUE);
    if (y < status_y && !std::isnan(h.gpu_fan_pct)) Line(c, x, y++, end).put("GPU fan ", LABEL).put(f1("%.0f%%", h.gpu_fan_pct), VALUE);
    if (y < status_y && !std::isnan(h.nic_temp_c)) Line(c, x, y++, end).put("NIC temp ", LABEL).put(fmt::temp(h.nic_temp_c).s, VALUE);
    if (y < status_y && !std::isnan(h.uptime_s)) Line(c, x, y++, end).put("uptime ", LABEL).put(fmt::uptime(h.uptime_s).s, VALUE);
  } else if (y < r.y + r.h - 2) {
    Line l(c, x, y, end);
    l.put("CPU   ", LABEL).put(fmt::pct(h.cpu_util_pct).s, levelRole(h.cpu_util_pct, t.cpu_warn_pct, t.cpu_crit_pct), A_BOLD);
    if (!std::isnan(h.load_1m)) l.sep().put("load ", LABEL).put(f1("%.2f", h.load_1m), VALUE);
    if (!std::isnan(h.disk_pct)) l.sep().put("disk ", LABEL).put(fmt::pct(h.disk_pct).s, levelRole(h.disk_pct, t.disk_warn_pct, t.disk_crit_pct));
    if (l.left() >= 12 && !std::isnan(h.uptime_s)) l.sep().put("up ", LABEL).put(fmt::uptime(h.uptime_s).s, VALUE);
    y++;
  }
  healthStatus(c, x, r.y + r.h - 2, end, h);
}

struct StreamCols {
  int state, ctx, tokens, ttft, tg, bar;  // state: first column; the rest: one past the right-aligned value
};
StreamCols streamCols(int x) { return {x + 4, x + 21, x + 30, x + 38, x + 49, x + 51}; }

// Column labels in the box's top edge, over their columns; none past `limit`.
void streamHeader(Canvas& c, Rect r, int limit) {
  const StreamCols k = streamCols(r.ix());
  const auto label = [&](int xend, const char* s) {
    if (xend + 1 < limit) c.textRight(xend, r.y, s, DIM);
  };
  label(k.ctx, " ctx ");
  label(k.tokens, " tokens ");
  label(k.ttft, " TTFT ");
  label(k.tg, " TG ");
}

void streamRow(Canvas& c, int x, int y, int end, const StreamView& s) {
  const StreamCols k = streamCols(x);
  c.text(x, y, "#" + std::to_string(s.id), LABEL);
  const char* word = "no data";
  uint8_t role = DIM, attr = 0;
  switch (s.state) {
    case StreamState::DECODING: word = "decoding", role = GOOD, attr = A_BOLD; break;
    case StreamState::PREFILL: word = "prefill", role = WARN, attr = A_BOLD; break;
    case StreamState::IDLE: word = "idle"; break;
    case StreamState::DONE: word = "done", role = DIM; break;
    case StreamState::NO_DATA: break;
  }
  c.text(k.state, y, word, role, attr);
  const bool done = s.state == StreamState::DONE;
  const auto cell = [&](int xend, const char* text, float v, uint8_t r) {
    if (xend <= end) c.textRight(xend, y, std::isnan(v) ? "-" : text, orDim(v, done ? (uint8_t)DIM : r));
  };
  cell(k.ctx, fmt::pct(s.ctx_pct).s, s.ctx_pct, fillRole(s.ctx_pct));
  cell(k.tokens, fmt::tokens(s.tokens).s, s.tokens, VALUE);
  cell(k.ttft, fmt::durShort(s.ttft_s).s, s.ttft_s, VALUE);
  if (s.state != StreamState::IDLE) cell(k.tg, fmt::rate(s.tg).s, s.tg, DECODE);
  if (end - k.bar >= 6 && !std::isnan(s.ctx_pct))
    c.bar(k.bar, y, std::min(end - k.bar, 24), s.ctx_pct, done ? (uint8_t)DIM : fillRole(s.ctx_pct));
}

// Streams in the order shown: slot order, unless rows are short, when the active ones come first.
std::vector<StreamView> streamsFor(const View& v, int rows) {
  std::vector<StreamView> s(v.streams, v.streams + std::min<int>(v.n_streams, MAX_STREAMS));
  if ((int)s.size() > rows) {
    const auto rank = [](const StreamView& a) {
      return a.state == StreamState::DECODING || a.state == StreamState::PREFILL ? 0 : a.state == StreamState::DONE ? 1 : 2;
    };
    std::stable_sort(s.begin(), s.end(), [&](const StreamView& a, const StreamView& b) { return rank(a) < rank(b); });
  }
  return s;
}

void streamsBody(Canvas& c, Rect r, const View& v) {
  std::string title = v.n_streams ? "Streams (" + std::to_string(v.n_streams) + ")" : "Streams";
  const int rows = r.ih();
  const std::string note = v.n_streams > rows ? std::to_string(rows) + " of " + std::to_string(v.n_streams) + SEP + "2 for all" : "";
  const bool fits = r.w >= 56 + columns(note) + 4;  // the note only where it clears the column labels
  c.box(r.x, r.y, r.w, r.h, BOX3, title, TITLE, fits ? note : "");
  streamHeader(c, r, fits && !note.empty() ? r.x + r.w - columns(note) - 4 : r.x + r.w - 1);
  if (v.n_streams == 0) c.text(r.ix(), r.iy(), "no data", DIM);
  const std::vector<StreamView> s = streamsFor(v, rows);
  for (int i = 0; i < (int)s.size() && i < rows; i++) streamRow(c, r.ix(), r.iy() + i, r.iend(), s[(size_t)i]);
}

// --- pages ------------------------------------------------------------------------------------------

// Numbers from a server that has stopped answering are the last ones read, not the present. They stay
// on screen (they are what there is to go on) but dimmed and labelled, so they cannot pass for live.
bool lastSeen(const View& v) { return v.state == ServerState::DOWN || v.state == ServerState::STALE; }

void fadeOld(Canvas& c, Rect r, bool has_values) {
  c.fade(r.x, r.y, r.w, r.h, STATE_BAD, STATE_WAIT);
  if (has_values && r.w >= 34) c.textRight(r.x + r.w - 2, r.y, " last values ", STATE_WAIT, A_BOLD);
}

void throughputPanel(Canvas& c, Rect r, const Frame& f, bool large = false) {
  throughputBody(c, r, f, large);
  const View& v = f.server.view;
  if (lastSeen(v)) fadeOld(c, r, !std::isnan(v.running) || !std::isnan(v.tg_live));
}

void gpuPanel(Canvas& c, Rect r, const Frame& f, bool large = false) {
  gpuBody(c, r, f, large);
  if (f.server.view.health.stale) fadeOld(c, r, true);
}

void streamsPanel(Canvas& c, Rect r, const View& v) {
  streamsBody(c, r, v);
  if (lastSeen(v)) fadeOld(c, r, v.n_streams > 0);
}

void dashboard(Canvas& c, Rect a, const Frame& f) {
  const View& v = f.server.view;
  const bool two = a.w >= 76;
  const int top_h = std::min(a.h, a.h >= 23 ? 8 : 7);
  if (two) {
    const int lw = a.w / 2;
    throughputPanel(c, {a.x, a.y, lw, top_h}, f);
    gpuPanel(c, {a.x + lw, a.y, a.w - lw, top_h}, f);
  } else {
    throughputPanel(c, {a.x, a.y, a.w, top_h}, f);
  }
  int y = a.y + top_h, left = a.h - top_h;
  if (!two && left >= 7 + 6) {  // narrow: the GPU panel goes underneath
    gpuPanel(c, {a.x, y, a.w, 7}, f);
    y += 7, left -= 7;
  }
  if (left < 3) return;
  // Streams take what they need (at most 8 rows), but always leave the agents at least four lines.
  const int want = std::max<int>(1, std::min<int>(v.n_streams, left >= 22 ? 8 : 4));
  const int streams_h = std::min(want + 2, std::max(3, left - 6));
  const bool agents = left - streams_h >= 3;
  streamsPanel(c, {a.x, y, a.w, agents ? streams_h : left}, v);
  if (!agents) return;
  y += streams_h, left -= streams_h;
  const BridgeSnap& b = f.bridge;
  const std::vector<Agent> list = agentsFor(b, AGENTS_ALL);
  const bool show = b.configured && (b.agents_ok || b.agents_ever);
  c.box(a.x, y, a.w, left, BOX4, show ? "Agents" + std::string(SEP) + agentsSummary(b) : "Agents", TITLE,
        show && (int)list.size() > left - 2 ? std::to_string(list.size()) + " in all" + SEP + "5 for the list" : "");
  int row = y + 1;
  if (!b.configured || !b.agents_ok) bridgeNote(c, a.x + 2, row++, a.x + a.w - 2, b, b.agents_ok, b.agents_ever, b.agents_status, b.agents_ok_ms, f.now_ms);
  if (show && list.empty() && row < y + left - 1) c.text(a.x + 2, row, "no agents running", DIM);
  for (size_t i = 0; show && i < list.size() && row < y + left - 1; i++) agentRow(c, a.x + 1, row++, a.x + a.w - 2, list[i], false);
}

void throughputPagePanel(Canvas& c, Rect r, const Frame& f) {
  const View& v = f.server.view;
  const int x = r.ix(), end = r.iend();
  c.box(r.x, r.y, r.w, r.h, BOX2, "Throughput");
  activityLine(c, x, r.y + 1, end, f);
  {
    Line l(c, x, r.y + 2, end);
    l.put("TG  ", DECODE, A_BOLD).put("live ", LABEL).put(fmt::rate(v.tg_live).s, orDim(v.tg_live, DECODE), A_BOLD);
    l.sep().put("avg ", LABEL).put(fmt::speed(v.tg_avg).s, orDim(v.tg_avg, DECODE)).sep().put("max ", LABEL).put(fmt::speed(v.tg_max).s, orDim(v.tg_max, DECODE));
    l.sep().put("engine ", LABEL).put(fmt::speed(v.tg_eng).s, orDim(v.tg_eng, DECODE));
  }
  {
    Line l(c, x, r.y + 3, end);
    l.put("PP  ", PREFILL, A_BOLD);
    if (v.pp_per_request) {
      l.put("last ", LABEL).put(fmt::rate(v.pp_last).s, orDim(v.pp_last, PREFILL), A_BOLD);
      if (!std::isnan(v.prefilling_s)) l.sep().put(f1("prefilling %.0fs", v.prefilling_s), WARN, A_BOLD);
    } else {
      l.put("live ", LABEL).put(fmt::rate(v.pp_live).s, orDim(v.pp_live, PREFILL), A_BOLD).sep().put("avg ", LABEL).put(fmt::speed(v.pp_avg).s, orDim(v.pp_avg, PREFILL));
    }
    l.sep().put("engine ", LABEL).put(fmt::speed(v.pp_eng).s, orDim(v.pp_eng, PREFILL));
  }
  {
    Line l(c, x, r.y + 4, end);
    l.put("KV  ", LABEL, A_BOLD).put(fmt::pct(v.kv_pct).s, fillRole(v.kv_pct), A_BOLD).gap();
    const int bw = std::min(24, l.left() - 30);
    if (bw >= 4) {
      c.bar(l.x, r.y + 4, bw, v.kv_pct, fillRole(v.kv_pct));
      l.gap(bw);
    }
    if (!std::isnan(v.kv_tokens) && !std::isnan(v.kv_capacity))
      l.sep().put(std::string(fmt::tokens(v.kv_tokens).s) + "/" + fmt::tokens(v.kv_capacity).s + " tok", VALUE);
    if (!std::isnan(v.ctx_window)) l.sep().put("window ", LABEL).put(fmt::tokens(v.ctx_window).s, VALUE);
  }
}

void averagesBody(Canvas& c, Rect r, const View& v, bool large = false) {
  const int x = r.ix(), end = r.iend();
  c.box(r.x, r.y, r.w, r.h, BOX4, "Averages");
  Line(c, x, r.y + 1, end)
      .put("TTFT   ", LABEL).put(fmt::dur(v.ttft_cum).s, orDim(v.ttft_cum, VALUE), A_BOLD)
      .sep().put("recent ", LABEL).put(fmt::dur(v.ttft_live).s, orDim(v.ttft_live, VALUE))
      .sep().put("latency ", LABEL).put(fmt::dur(v.lat_cum).s, orDim(v.lat_cum, VALUE))
      .sep().put("requests ", LABEL).put(fmt::count(v.n_requests).s, orDim(v.n_requests, VALUE));
  {
    Line l(c, x, r.y + 2, end);
    l.put("MTP    ", LABEL).put(fmt::pct(v.mtp_pct).s, std::isnan(v.mtp_pct) ? DIM : v.mtp_pct >= 70 ? GOOD : v.mtp_pct >= 50 ? WARN : BAD, A_BOLD);
    if (!std::isnan(v.mtp_accepted) && !std::isnan(v.mtp_drafted))
      l.put("  accepted ", LABEL).put(fmt::tokens(v.mtp_accepted).s, VALUE).put(" of ", LABEL).put(fmt::tokens(v.mtp_drafted).s, VALUE).put(" drafted", LABEL);
  }
  Line(c, x, r.y + 3, end).put("Cache  ", LABEL).put(fmt::pct(v.cache_hit_pct).s, orDim(v.cache_hit_pct, VALUE), A_BOLD).put("  of prompt tokens served from cache", LABEL);
  if (large && r.y + 4 < r.y + r.h - 1)
    Line(c, x, r.y + 4, end).put("TG avg ", LABEL).put(fmt::speed(v.tg_avg).s, orDim(v.tg_avg, DECODE)).sep().put("PP avg ", LABEL).put(fmt::speed(v.pp_avg).s, orDim(v.pp_avg, PREFILL));
  if (large && r.y + 5 < r.y + r.h - 1)
    Line(c, x, r.y + 5, end).put("TG max ", LABEL).put(fmt::speed(v.tg_max).s, orDim(v.tg_max, DECODE)).sep().put("PP engine ", LABEL).put(fmt::speed(v.pp_eng).s, orDim(v.pp_eng, PREFILL));
  if (large && r.y + 6 < r.y + r.h - 1)
    Line(c, x, r.y + 6, end).put("KV ", LABEL).put(fmt::pct(v.kv_pct).s, fillRole(v.kv_pct)).sep().put("context ", LABEL).put(fmt::tokens(v.ctx_window).s, VALUE);
  if (large && r.y + 7 < r.y + r.h - 1)
    Line(c, x, r.y + 7, end).put("run ", LABEL).put(fmt::count(v.running).s, orDim(v.running, VALUE)).sep().put("wait ", LABEL).put(fmt::count(v.waiting).s, orDim(v.waiting, VALUE));
}

void streamsPageLarge(Canvas& c, Rect a, const Frame& f);

void streamsPage(Canvas& c, Rect a, const Frame& f) {
  if (a.w >= 120 && a.h >= 47) {
    streamsPageLarge(c, a, f);
    return;
  }
  const View& v = f.server.view;
  const int rows = std::max<int>(1, std::min<int>(v.n_streams, MAX_STREAMS));
  const int sh = std::min(rows + 2, std::max(3, a.h - 11));
  streamsPanel(c, {a.x, a.y, a.w, sh}, v);
  int y = a.y + sh;
  if (a.h - sh < 6) return;
  throughputPagePanel(c, {a.x, y, a.w, 6}, f);
  y += 6;
  if (a.y + a.h - y < 5) return;
  averagesBody(c, {a.x, y, a.w, 5}, v);
}

struct Stats {
  float now = NAN, avg = NAN, max = NAN, min = NAN;
};

// The Graphs page's own statistics (src/ui/page_graphs.cpp). events_only: a per-request series, where 0
// means "no request finished in that poll".
Stats statsOf(const float* d, bool events_only) {
  Stats s;
  s.now = d[RING_LEN - 1];
  if (events_only) {
    s.now = NAN;
    for (int i = RING_LEN - 1; i >= 0; i--)
      if (!std::isnan(d[i]) && d[i] > 0) {
        s.now = d[i];
        break;
      }
  }
  float sum = 0;
  int n = 0;
  for (int i = 0; i < RING_LEN; i++) {
    if (std::isnan(d[i]) || (events_only && d[i] <= 0)) continue;
    sum += d[i];
    n++;
    if (std::isnan(s.max) || d[i] > s.max) s.max = d[i];
    if (std::isnan(s.min) || d[i] < s.min) s.min = d[i];
  }
  if (n) s.avg = sum / (float)n;
  return s;
}

void graphBox(Canvas& c, Rect r, const char* title, uint8_t box, const float* d, float floor, bool pct, Formatter fm, uint8_t role,
              bool events_only, unsigned span_s, std::initializer_list<std::pair<const char*, float>> extra = {}, bool annotate = false) {
  char span[16];
  if (span_s <= 120 || span_s % 60) snprintf(span, sizeof span, "%us", span_s);
  else snprintf(span, sizeof span, "%um", span_s / 60);
  c.box(r.x, r.y, r.w, r.h, box, title, TITLE, span);
  const Stats st = statsOf(d, events_only);
  bool empty = true;
  for (int i = 0; i < RING_LEN; i++)
    if (!std::isnan(d[i]) && (!annotate || !events_only || d[i] > 0)) {
      empty = false;
      break;
    }
  if (empty) {
    c.text(r.x + (r.w - 7) / 2, r.iy() + (r.ih() - 1) / 2, "no data", DIM);
    return;
  }
  const float vmax = pct ? 100.0f : std::max(std::isnan(st.max) ? 0.0f : st.max, floor);
  const int stats_w = 16, gx = r.ix(), gw = r.iend() - gx - stats_w - 1;
  if (gw >= 8) graphPlot(c, {gx, r.iy(), gw, r.ih()}, d, floor, pct, fm, role, annotate, vmax);
  std::vector<std::pair<const char*, float>> lines = {{events_only ? "last" : "now", st.now}, {"avg", st.avg}, {"max", st.max}, {"min", st.min}};
  for (const auto& e : extra) lines.push_back(e);
  const int sx = r.iend() - stats_w;
  for (int i = 0; i < (int)lines.size() && i < r.ih(); i++) {
    c.text(sx, r.iy() + i, lines[(size_t)i].first, LABEL);
    c.textRight(r.iend(), r.iy() + i, fm(lines[(size_t)i].second).s, orDim(lines[(size_t)i].second, role), i == 0 ? A_BOLD : 0);
  }
}

void graphsPage(Canvas& c, Rect a, const Frame& f) {
  const View& v = f.server.view;
  const bool large = a.w >= 120 && a.h >= 47;
  const int small = a.h >= 30 ? 7 : a.h >= 21 ? 5 : 4;
  const int tg_h = std::max(4, a.h - 2 * small);
  graphBox(c, {a.x, a.y, a.w, tg_h}, "TG live tok/s", BOX2, v.tg_hist, 10, false, fmt::speed, DECODE, false, v.ring_span_s,
           {{"start avg", v.tg_avg}, {"peak", v.tg_max}}, large);
  if (a.h - tg_h < small) return;
  graphBox(c, {a.x, a.y + tg_h, a.w, small}, v.pp_per_request ? "PP per request tok/s" : "PP live tok/s", BOX3, v.pp_hist, 100, false,
           fmt::speed, PREFILL, v.pp_per_request, v.ring_span_s, {}, large);
  if (a.h - tg_h - small < small) return;
  graphBox(c, {a.x, a.y + tg_h + small, a.w, a.h - tg_h - small}, "KV %", BOX4, v.kv_hist, 0, true, fmt::pct, GOOD, false, v.ring_span_s, {}, large);
}

struct HistoryGraph {
  const char* title;
  uint8_t box;
  const float* d;
  float floor;
  bool pct;
  Formatter fm;
  uint8_t role;
  bool events_only;
};

// The histories that actually exist in a View. Missing series are omitted rather than drawn as zero.
void historyGraphs(Canvas& c, Rect a, const Frame& f, bool stacked = false) {
  if (a.h < 4) return;
  const View& v = f.server.view;
  HistoryGraph graphs[3];
  int n = 0;
  if (hasHistory(v.tg_hist)) graphs[n++] = {"TG live tok/s", BOX2, v.tg_hist, 10, false, fmt::speed, DECODE, false};
  if (hasHistory(v.pp_hist, v.pp_per_request)) graphs[n++] = {v.pp_per_request ? "PP per request tok/s" : "PP live tok/s", BOX3, v.pp_hist, 100, false, fmt::speed, PREFILL, v.pp_per_request};
  if (hasHistory(v.kv_hist)) graphs[n++] = {"KV %", BOX4, v.kv_hist, 0, true, fmt::pct, GOOD, false};
  if (!n) return;
  if (stacked) {
    const int min_h = 6;
    if (a.h < min_h * n) return;
    int heights[3] = {};
    int remaining = a.h;
    heights[0] = std::min(30, remaining - min_h * (n - 1));
    remaining -= heights[0];
    for (int i = 1; i < n; i++) {
      const int slots = n - i;
      heights[i] = std::max(min_h, std::min(heights[0], remaining / slots));
      remaining -= heights[i];
    }
    int y = a.y;
    for (int i = 0; i < n; i++) {
      graphBox(c, {a.x, y, a.w, heights[i]}, graphs[i].title, graphs[i].box, graphs[i].d, graphs[i].floor, graphs[i].pct,
               graphs[i].fm, graphs[i].role, graphs[i].events_only, v.ring_span_s, {}, true);
      y += heights[i];
    }
    return;
  }
  int x = a.x;
  for (int i = 0; i < n; i++) {
    const int w = i == n - 1 ? a.x + a.w - x : a.w / n;
    graphBox(c, {x, a.y, w, a.h}, graphs[i].title, graphs[i].box, graphs[i].d, graphs[i].floor, graphs[i].pct,
             graphs[i].fm, graphs[i].role, graphs[i].events_only, v.ring_span_s, {}, true);
    x += w;
  }
}

void streamsPageLarge(Canvas& c, Rect a, const Frame& f) {
  const View& v = f.server.view;
  const int rows = std::max<int>(1, std::min<int>(v.n_streams, MAX_STREAMS));
  const int sh = std::min(rows + 2, std::max(3, a.h - 11));
  streamsPanel(c, {a.x, a.y, a.w, sh}, v);
  int y = a.y + sh;
  if (a.y + a.h - y < 6) return;
  throughputPagePanel(c, {a.x, y, a.w, 6}, f);
  y += 6;
  if (a.y + a.h - y < 5) return;
  averagesBody(c, {a.x, y, a.w, 5}, v);
  y += 5;
  historyGraphs(c, {a.x, y, a.w, a.y + a.h - y}, f, true);
}

void machineBody(Canvas& c, Rect box, const Frame& f, bool large = false) {
  const HealthView& h = f.server.view.health;
  const HealthThresholds& t = h.thresh;
  const int x = box.ix(), end = box.iend();
  const int peak_w = 20, bar_end = end - peak_w - 1;
  c.box(box.x, box.y, box.w, box.h, BOX3, "Machine", TITLE, std::isnan(h.uptime_s) ? "" : std::string("up ") + fmt::uptime(h.uptime_s).s);
  if (large && box.h >= 9) {
    int row = box.iy();
    meterRowTall(c, x, row, end, "CPU", fmt::pct(h.cpu_util_pct).s, levelRole(h.cpu_util_pct, t.cpu_warn_pct, t.cpu_crit_pct), h.cpu_util_pct, 100);
    {
      Line l(c, bar_end + 1, row, end);
      if (!std::isnan(h.load_1m)) l.put("load ", LABEL).put(f1("%.2f", h.load_1m), VALUE);
      if (!std::isnan(h.cpu_freq_mhz)) l.put(f1("  %.0f MHz", h.cpu_freq_mhz), DIM);
    }
    row += 2;
    const auto usageTall = [&](const char* label, float used, float total, float pct, float warn, float crit) {
      if (row + 1 >= box.y + box.h - 1) return;
      const bool ok = !std::isnan(used) && !std::isnan(total) && total > 0;
      meterRowTall(c, x, row, end, label, ok ? std::string(fmt::bytes(used).s) + "/" + fmt::bytes(total).s + " " + fmt::pct(pct).s : "no data",
                   ok ? levelRole(pct, warn, crit) : (uint8_t)DIM, ok ? pct : NAN, 100, 20);
      row += 2;
    };
    usageTall("RAM", h.mem_used_b, h.mem_total_b, h.mem_pct, t.mem_warn_pct, t.mem_crit_pct);
    if (row < box.y + box.h - 1) {
      Line l(c, x + 7, row, end);
      bool any = false;
      if (!std::isnan(h.mem_bufcache_b)) l.put("cache ", LABEL).put(fmt::bytes(h.mem_bufcache_b).s, VALUE), any = true;
      if (!std::isnan(h.swap_total_b) && h.swap_total_b > 0 && !std::isnan(h.swap_used_b)) {
        if (any) l.sep();
        l.put("swap ", LABEL).put(std::string(fmt::bytes(h.swap_used_b).s) + "/" + fmt::bytes(h.swap_total_b).s, VALUE);
        any = true;
      }
      if (any) row++;
    }
    usageTall("Disk", h.disk_used_b, h.disk_total_b, h.disk_pct, t.disk_warn_pct, t.disk_crit_pct);
    return;
  }
  int row = box.iy();
  meterRow(c, x, row, bar_end, "CPU", fmt::pct(h.cpu_util_pct).s, levelRole(h.cpu_util_pct, t.cpu_warn_pct, t.cpu_crit_pct), h.cpu_util_pct, 100);
  {
    Line l(c, bar_end + 1, row, end);
    if (!std::isnan(h.load_1m)) l.put("load ", LABEL).put(f1("%.2f", h.load_1m), VALUE);
    if (!std::isnan(h.cpu_freq_mhz)) l.put(f1("  %.0f MHz", h.cpu_freq_mhz), DIM);
  }
  row++;
  const auto usage = [&](const char* label, float used, float total, float pct, float warn, float crit) {
    if (row >= box.y + box.h - 1) return;
    const bool ok = !std::isnan(used) && !std::isnan(total) && total > 0;
    meterRow(c, x, row++, end, label, ok ? std::string(fmt::bytes(used).s) + "/" + fmt::bytes(total).s + " " + fmt::pct(pct).s : "no data",
             ok ? levelRole(pct, warn, crit) : (uint8_t)DIM, ok ? pct : NAN, 100, 20);
  };
  usage("RAM", h.mem_used_b, h.mem_total_b, h.mem_pct, t.mem_warn_pct, t.mem_crit_pct);
  if (row < box.y + box.h - 1) {
    Line l(c, x + 7, row, end);
    bool any = false;
    if (!std::isnan(h.mem_bufcache_b)) l.put("cache ", LABEL).put(fmt::bytes(h.mem_bufcache_b).s, VALUE), any = true;
    if (!std::isnan(h.swap_total_b) && h.swap_total_b > 0 && !std::isnan(h.swap_used_b)) {
      if (any) l.sep();
      l.put("swap ", LABEL).put(std::string(fmt::bytes(h.swap_used_b).s) + "/" + fmt::bytes(h.swap_total_b).s, VALUE);
      any = true;
    }
    if (any) row++;
  }
  usage("Disk", h.disk_used_b, h.disk_total_b, h.disk_pct, t.disk_warn_pct, t.disk_crit_pct);
}

void healthPage(Canvas& c, Rect a, const Frame& f) {
  const HealthView& h = f.server.view.health;
  const HealthThresholds& t = h.thresh;
  const bool large = a.w >= 120 && a.h >= 47;
  // Status first: it is the one line that says whether anything here needs attention.
  c.box(a.x, a.y, a.w, 3, BORDER, "Health");
  healthStatus(c, a.x + 2, a.y + 1, a.x + a.w - 2, h);
  if (a.h < 10) return;
  if (!h.enabled || (!h.ok && !h.stale)) {
    if (large) historyGraphs(c, {a.x, a.y + 3, a.w, a.h - 3}, f);
    return;
  }
  int y = a.y + 3;
  const int x = a.x + 2, end = a.x + a.w - 2;
  const int gh = std::min(8, a.h - 3);
  const char* right = h.stuck_hint ? "STUCK?" : h.has_throttle && healthThrottleLabel(h.throttle_mask) ? "THROTTLE" : h.unified_mem ? "unified memory" : "";
  c.box(a.x, y, a.w, gh, BOX2, gpuTitle(h), TITLE, right, h.stuck_hint || (h.has_throttle && healthThrottleLabel(h.throttle_mask)) ? STATE_BAD : DIM, A_BOLD);
  const int peak_w = 20, bar_end = end - peak_w - 1;
  int r = y + 1;
  meterRow(c, x, r, bar_end, "Temp", fmt::temp(h.gpu_temp_c).s, levelRole(h.gpu_temp_c, t.temp_warn_c, t.temp_crit_c), h.gpu_temp_c, t.temp_crit_c > 0 ? t.temp_crit_c : 100);
  if (!std::isnan(h.gpu_temp_peak_30m))
    Line(c, bar_end + 1, r, end).put("30m peak ", LABEL).put(fmt::temp(h.gpu_temp_peak_30m).s, levelRole(h.gpu_temp_peak_30m, t.temp_warn_c, t.temp_crit_c));
  r++;
  meterRow(c, x, r, bar_end, "Power", std::isnan(h.gpu_power_w) ? "no data" : f1("%.1f W", h.gpu_power_w), powerRole(h), h.gpu_power_w, t.power_crit_w > 0 ? t.power_crit_w : 150);
  if (h.stuck_hint) Line(c, bar_end + 1, r, end).put("LOW W!", STATE_BAD, A_BOLD);
  else if (!std::isnan(h.gpu_power_peak_30m))
    Line(c, bar_end + 1, r, end).put("30m peak ", LABEL).put(f1("%.1f W", h.gpu_power_peak_30m), levelRole(h.gpu_power_peak_30m, t.power_warn_w, t.power_crit_w));
  r++;
  meterRow(c, x, r, bar_end, "Util", fmt::pct(h.gpu_util_pct).s, orDim(h.gpu_util_pct, h.stuck_hint ? STATE_WAIT : DECODE), h.gpu_util_pct, 100);
  if (!std::isnan(h.gpu_clock_mhz)) Line(c, bar_end + 1, r, end).put("clock ", LABEL).put(f1("%.0f MHz", h.gpu_clock_mhz), VALUE);
  r++;
  if (r < y + gh - 1) {
    Line l(c, x, r++, end);
    l.put("Zone   ", LABEL).put(fmt::temp(h.zone_temp_c).s, levelRole(h.zone_temp_c, t.temp_warn_c, t.temp_crit_c), A_BOLD);
    if (!std::isnan(h.zone_temp_peak_30m)) l.put("  30m peak ", LABEL).put(fmt::temp(h.zone_temp_peak_30m).s, levelRole(h.zone_temp_peak_30m, t.temp_warn_c, t.temp_crit_c));
    if (!std::isnan(h.nic_temp_c)) l.sep().put("NIC ", LABEL).put(fmt::temp(h.nic_temp_c).s, levelRole(h.nic_temp_c, t.temp_warn_c, t.temp_crit_c));
    if (!std::isnan(h.gpu_fan_pct)) l.sep().put("Fan ", LABEL).put(f1("%.0f%%", h.gpu_fan_pct), VALUE);
    if (h.has_throttle) {
      const char* why = healthThrottleLabel(h.throttle_mask);
      l.sep().put(why ? why : "throttle ok", why ? STATE_BAD : GOOD, why ? A_BOLD : 0);
    }
  }
  if (r < y + gh - 1) {
    if (!std::isnan(h.gpu_mem_total_b) && h.gpu_mem_total_b > 0) {
      meterRow(c, x, r, end, "VRAM", std::string(fmt::bytes(h.gpu_mem_used_b).s) + "/" + fmt::bytes(h.gpu_mem_total_b).s + " " + fmt::pct(h.gpu_mem_pct).s,
               levelRole(h.gpu_mem_pct, t.mem_warn_pct, t.mem_crit_pct), h.gpu_mem_pct, 100, 20);
    } else {
      Line(c, x, r, end).put("VRAM   ", LABEL).put(h.unified_mem ? "unified (shared system RAM, below)" : "no data", DIM);
    }
    r++;
  }
  y += gh;
  if (a.y + a.h - y < 4) return;
  const int mh = std::min(6, a.y + a.h - y);
  machineBody(c, {a.x, y, a.w, mh}, f, large);
  y += mh;
  if (large) historyGraphs(c, {a.x, y, a.w, a.y + a.h - y}, f);
}

void agentsPage(Canvas& c, Rect a, const Frame& f, Ui& ui) {
  const BridgeSnap& b = f.bridge;
  const std::vector<Agent> list = agentsFor(b, ui.filter);
  ui.agent_sel = list.empty() ? 0 : std::clamp(ui.agent_sel, 0, (int)list.size() - 1);
  const bool show = b.configured && (b.agents_ok || b.agents_ever);
  const bool large = a.w >= 120 && a.h >= 47;
  const int detail_h = a.h >= 16 ? 8 : 0;
  const Rect lr{a.x, a.y, a.w, a.h - detail_h};
  char filter[40];
  snprintf(filter, sizeof filter, "f filter: %s (%d)", agentsFilterName(ui.filter), (int)list.size());
  c.box(lr.x, lr.y, lr.w, lr.h, BOX4, show ? "Agents" + std::string(SEP) + agentsSummary(b) : "Agents", TITLE, filter, LABEL);
  int row = lr.iy();
  int rows = lr.ih();
  if (!b.configured || !b.agents_ok) {
    bridgeNote(c, lr.ix(), row++, lr.iend(), b, b.agents_ok, b.agents_ever, b.agents_status, b.agents_ok_ms, f.now_ms);
    rows--;
  }
  if (!show) return;
  if (list.empty()) c.text(lr.ix(), row, ui.filter == AGENTS_ALL ? "no agents running" : "none match this filter", DIM);
  int visible = rows, top = rows > 0 ? std::clamp(ui.agent_sel - rows / 2, 0, std::max(0, (int)list.size() - rows)) : 0;
  AgentListLayout large_layout;
  if (large) {
    top = rows > 0 ? std::clamp(ui.agent_sel - rows / 2, 0, std::max(0, (int)list.size() - 1)) : 0;
    large_layout = layoutAgents(list, top, rows, lr.x + 1, lr.iend(), c.w() > 140 ? 36 : 19);
    while (ui.agent_sel >= large_layout.top + large_layout.visible && large_layout.top < (int)list.size() - 1) {
      top = large_layout.top + 1;
      large_layout = layoutAgents(list, top, rows, lr.x + 1, lr.iend(), c.w() > 140 ? 36 : 19);
    }
    visible = large_layout.visible;
    top = large_layout.top;
    int draw_row = row;
    for (int i = 0; i < visible; i++) {
      const int h = agentRow(c, lr.x + 1, draw_row, lr.iend(), list[(size_t)(top + i)], top + i == ui.agent_sel,
                             c.w() > 140 ? 36 : 19, true, 2);
      draw_row += h;
    }
    if (large_layout.overflow && draw_row < row + rows)
      c.text(lr.x + 1, draw_row, "+" + std::to_string((int)list.size() - visible) + " more, press 5", DIM);
  } else {
    for (int i = 0; i < rows && top + i < (int)list.size(); i++)
      agentRow(c, lr.x + 1, row + i, lr.iend(), list[(size_t)(top + i)], top + i == ui.agent_sel);
    if ((int)list.size() > rows) {
      char pos[48];
      snprintf(pos, sizeof pos, " %d-%d of %d ", top + 1, std::min(top + rows, (int)list.size()), (int)list.size());
      c.textRight(lr.x + lr.w - 2, lr.y + lr.h - 1, pos, DIM);
    }
  }
  if (!detail_h) return;
  const Rect d{a.x, a.y + lr.h, a.w, detail_h};
  if (list.empty()) {
    c.box(d.x, d.y, d.w, d.h, BORDER, "Selected agent");
    return;
  }
  const Agent& g = list[(size_t)ui.agent_sel];
  c.box(d.x, d.y, d.w, d.h, BORDER, g.name, TITLE, "read-only", DIM);
  char age[8];
  agentAge(g.age_s, age, sizeof age);
  Line l(c, d.ix(), d.iy(), d.iend());
  if (g.state == 'B' || g.state == 'Q') l.pill(agentWord(g.state), agentRole(g.state));
  else l.put(agentWord(g.state), agentRole(g.state), A_BOLD);
  l.put(std::string(" for ") + age, LABEL).sep().put(g.type, VALUE).sep().put(g.remote ? "on the laptop" : "on the server", LABEL);
  if (g.use[0]) l.sep().put(g.use, DIM);
  if (g.risky && g.state == 'B') l.sep().put("RISKY", STATE_BAD, A_BOLD);
  int y = d.iy() + 1;
  const int width = d.iend() - d.ix() - 6;
  const auto block = [&](const char* label, const std::string& text, uint8_t role, int max_lines) {
    const std::vector<std::string> lines = wrap(text, width, max_lines);
    for (size_t i = 0; i < lines.size() && y < d.y + d.h - 1; i++, y++) {
      if (i == 0) c.text(d.ix(), y, label, LABEL);
      c.text(d.ix() + 6, y, lines[i], role);
    }
  };
  if (g.task[0]) block("task", g.task, LABEL, 2);
  if (g.text[0]) block(g.state == 'B' ? "asks" : "now", g.text, VALUE, g.nchoice ? 2 : 3);
  if (g.nchoice && y < d.y + d.h - 1) {
    Line o(c, d.ix(), y++, d.iend());
    o.put("offers", LABEL);
    for (int i = 0; i < g.nchoice; i++) o.put(f1("  %.0f ", i + 1.0), ACCENT, A_BOLD).put(g.choices[i], VALUE);
  }
  if ((g.state == 'B' || g.state == 'Q' || g.more) && y < d.y + d.h - 1)
    c.text(d.ix(), y, g.more ? "more text, and the answer buttons, are on the touchscreen" : "answer it on the touchscreen: this view is read-only", DIM);
}

bool modelBad(const char* s) {
  return strstr(s, "down") || strstr(s, "error") || strstr(s, "fail") || strstr(s, "unavailable") || strstr(s, "clock off") ||
         strstr(s, "wrong token") || strstr(s, "expired");
}

void modelRow(Canvas& c, Rect lr, const ModelsView& m, int k, int y, bool selected) {
  const bool serving = !strcmp(m.st[k], "serving"), is_loaded = !strcmp(m.st[k], "loaded");
  const bool moving = !strncmp(m.st[k], "loading", 7) || !strncmp(m.st[k], "switching", 9);
  if (selected) c.shade(lr.x + 1, y, lr.w - 2, SEL_BG);
  Line l(c, lr.x + 1, y, lr.iend());
  l.put(selected ? "\xE2\x96\xB6" : " ", ACCENT, A_BOLD);
  // Filled dot: serving; half: loaded or on its way; hollow: not in memory.
  l.put(serving ? "\xE2\x97\x8F " : is_loaded || moving ? "\xE2\x97\x90 " : "\xE2\x97\x8B ", serving ? STATE_OK : is_loaded || moving ? STATE_WAIT : DIM);
  const int label_end = l.x + 32;
  l.put(m.label[k], serving || is_loaded ? TITLE : VALUE, serving ? A_BOLD : 0);
  l.x = label_end;
  const int st_end = l.x + 11;
  if (serving) l.pill("SERVING", STATE_OK);
  else l.put(m.st[k], is_loaded || moving ? STATE_WAIT : LABEL, is_loaded || moving ? A_BOLD : 0);
  l.x = std::max(l.x + 1, st_end);
  l.put(m.note[k], DIM);
}

void modelsPage(Canvas& c, Rect a, const Frame& f, Ui& ui) {
  const View& v = f.server.view;
  const BridgeSnap& b = f.bridge;
  const ModelsView& m = b.models;
  const bool show = b.configured && (b.models_ok || b.models_ever);
  const int top_h = std::min(a.h, 6);
  c.box(a.x, a.y, a.w, top_h, BOX2, "Serving");
  const int x = a.x + 2, end = a.x + a.w - 2;
  {
    // What the engine itself says it is serving (its /v1/models), and its state.
    Line l(c, x, a.y + 1, end);
    const StateWord st = stateWord(v.state);
    l.put("engine ", LABEL).put(v.engine[0] ? v.engine : "???", TITLE, A_BOLD).sep().put(v.model[0] ? v.model : "no data", v.model[0] ? VALUE : DIM, A_BOLD);
    if (!std::isnan(v.ctx_window)) l.sep().put("context ", LABEL).put(fmt::tokens(v.ctx_window).s, VALUE);
    l.gap(2).pill(st.text, st.role);
  }
  if (top_h >= 4) {
    Line l(c, x, a.y + 2, end);
    l.put("hub    ", LABEL);
    if (!show) {
      bridgeNote(c, l.x, a.y + 2, end, b, b.models_ok, b.models_ever, b.models_status, b.models_ok_ms, f.now_ms);
    } else if (swapRunning(m.swap) || m.swap.phase == SwapPhase::READY || m.swap.phase == SwapPhase::FAILED) {
      static const char* const STEPS[4] = {"stopping old", "loading weights", "warming up", "ready"};
      uint8_t step[4];
      char detail[48];
      swapDetail(m.swap, detail, sizeof detail);
      if (m.swap.phase == SwapPhase::FAILED) {
        l.pill("!! SWAP FAILED", STATE_BAD).gap().put(detail, STATE_BAD, A_BOLD);
      } else if (swapLadder(m.swap, step)) {
        for (int i = 0; i < 4; i++) {
          if (i) l.put(" > ", DIM);
          // done: a tick; current: bold in brackets; to come: dim.
          if (step[i] == 0) l.put("\xE2\x9C\x93 ", STATE_OK).put(STEPS[i], STATE_OK);
          else if (step[i] == 1) l.put("[", STATE_WAIT, A_BOLD).put(STEPS[i], STATE_WAIT, A_BOLD).put("]", STATE_WAIT, A_BOLD);
          else l.put(STEPS[i], DIM);
        }
        l.gap(2).put(detail, VALUE);
      }
    } else if (modelBad(m.state)) {
      l.pill("!! DOWN", STATE_BAD).gap().put(m.state, STATE_BAD, A_BOLD);
    } else {
      l.put(m.state[0] ? m.state : "no state reported", m.state[0] ? VALUE : DIM, A_BOLD);
    }
    if (show && !b.models_ok) l.sep().put(b.models_status, STATE_WAIT).put(" (list is " + ago(f.now_ms, b.models_ok_ms) + " old)", DIM);
  }
  if (top_h >= 5) {
    Line l(c, x, a.y + 3, end);
    l.put("agents ", LABEL);
    if (!b.configured || !b.agents_ever) {
      l.put("no data", DIM);
    } else {
      l.put(agentsSummary(b), VALUE, A_BOLD);
      bool first = true;
      for (const Agent& g : agentsFor(b, AGENTS_ALL)) {
        if (g.state == 'D') break;
        l.put(first ? ":  " : ", ", DIM).put(g.name, agentRole(g.state), g.state == 'W' ? 0 : A_BOLD);
        first = false;
      }
    }
  }
  if (top_h >= 6) c.text(x, a.y + 4, "read-only here: load or swap a model from the touchscreen's Models page", DIM);
  if (a.h - top_h < 3) return;
  const Rect lr{a.x, a.y + top_h, a.w, a.h - top_h};
  int loaded = 0;
  for (int i = 0; i < m.n; i++) loaded += !strcmp(m.st[i], "serving") || !strcmp(m.st[i], "loaded");
  c.box(lr.x, lr.y, lr.w, lr.h, BOX4, show ? "Models (" + std::to_string(m.n) + ")" + SEP + std::to_string(loaded) + " loaded" : "Models");
  if (!show) return;
  if (m.n == 0) {
    c.text(lr.ix(), lr.iy(), m.msg[0] ? m.msg : "no models", modelBad(m.msg) ? STATE_BAD : DIM);
    return;
  }
  ui.model_sel = std::clamp(ui.model_sel, 0, m.n - 1);
  const int rows = lr.ih();
  const int top = std::clamp(ui.model_sel - rows / 2, 0, std::max(0, m.n - rows));
  for (int i = 0; i < rows && top + i < m.n; i++)
    modelRow(c, lr, m, top + i, lr.iy() + i, top + i == ui.model_sel);
  if (m.n > rows) {
    char pos[48];
    snprintf(pos, sizeof pos, " %d-%d of %d ", top + 1, std::min(top + rows, (int)m.n), (int)m.n);
    c.textRight(lr.x + lr.w - 2, lr.y + lr.h - 1, pos, DIM);
  }
}

int modelsCompactHeight(const Frame& f) {
  const BridgeSnap& b = f.bridge;
  const bool show = b.configured && (b.models_ok || b.models_ever);
  if (!show) return 3;
  if (b.models.n == 0) return 4;
  const int rows = std::min(8, (int)b.models.n);
  return 2 + 1 + rows + (b.models.n > rows ? 1 : 0);
}

void modelsCompactPanel(Canvas& c, Rect r, const Frame& f) {
  const View& v = f.server.view;
  const BridgeSnap& b = f.bridge;
  const ModelsView& m = b.models;
  const bool show = b.configured && (b.models_ok || b.models_ever);
  int loaded = 0;
  for (int i = 0; i < m.n; i++) loaded += !strcmp(m.st[i], "serving") || !strcmp(m.st[i], "loaded");
  c.box(r.x, r.y, r.w, r.h, BOX4, show ? "Models (" + std::to_string(m.n) + ")" + SEP + std::to_string(loaded) + " loaded" : "Models");
  if (!show) {
    bridgeNote(c, r.ix(), r.iy(), r.iend(), b, b.models_ok, b.models_ever, b.models_status, b.models_ok_ms, f.now_ms);
    return;
  }
  const int bottom = r.y + r.h - 1;
  int row = r.iy();
  if (row < bottom) {
    std::string model = v.model[0] ? v.model : "";
    if (model.empty())
      for (int i = 0; i < m.n; i++)
        if (!strcmp(m.st[i], "serving")) {
          model = m.label[i];
          break;
        }
    Line l(c, r.ix(), row++, r.iend());
    l.put("engine ", LABEL).put(v.engine[0] ? v.engine : "???", TITLE, A_BOLD).sep().put(model.empty() ? "no data" : model, model.empty() ? DIM : VALUE, A_BOLD);
  }
  if (m.n == 0) {
    if (row < bottom) c.text(r.ix(), row, m.msg[0] ? m.msg : "no models", modelBad(m.msg) ? STATE_BAD : DIM);
    return;
  }
  std::vector<int> order;
  for (int i = 0; i < m.n; i++) order.push_back(i);
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
    const auto rank = [&](int k) {
      if (!strcmp(m.st[k], "serving")) return 0;
      if (!strcmp(m.st[k], "loaded")) return 1;
      if (!strcmp(m.st[k], "ready")) return 2;
      if (!strcmp(m.st[k], "idle")) return 3;
      return 4;
    };
    return rank(a) < rank(b);
  });
  const int available = std::max(0, bottom - row);
  int rows = std::min(8, available);
  const bool more = (int)order.size() > rows;
  if (more && rows >= available) rows = std::max(0, rows - 1);
  for (int i = 0; i < rows; i++) modelRow(c, r, m, order[(size_t)i], row + i, false);
  row += rows;
  if (more && row < bottom)
    c.text(r.ix(), row, "+" + std::to_string((int)order.size() - rows) + " more, press 6", DIM);
}

void agentsPanel(Canvas& c, Rect r, const Frame& f) {
  const BridgeSnap& b = f.bridge;
  const std::vector<Agent> list = agentsFor(b, AGENTS_ALL);
  const bool show = b.configured && (b.agents_ok || b.agents_ever);
  const bool note = !b.configured || !b.agents_ok;
  const int name_width = c.w() > 140 ? 36 : 19;
  int row = r.iy(), rows = r.ih();
  if (note) rows--;
  AgentListLayout layout;
  if (show) layout = layoutAgents(list, 0, rows, r.x + 1, r.iend(), name_width);
  c.box(r.x, r.y, r.w, r.h, BOX4, show ? "Agents" + std::string(SEP) + agentsSummary(b) : "Agents", TITLE,
        layout.overflow ? std::to_string(list.size()) + " in all" : "");
  if (note) bridgeNote(c, r.ix(), row++, r.iend(), b, b.agents_ok, b.agents_ever, b.agents_status, b.agents_ok_ms, f.now_ms);
  if (!show) return;
  if (list.empty()) {
    if (row < r.y + r.h - 1) c.text(r.ix(), row, "no agents running", DIM);
    return;
  }
  int draw_row = row;
  for (int i = 0; i < layout.visible; i++) {
    const int h = agentRow(c, r.x + 1, draw_row, r.iend(), list[(size_t)i], false, name_width, true, 2);
    draw_row += h;
  }
  if (layout.overflow && draw_row < row + rows)
    c.text(r.x + 1, draw_row, "+" + std::to_string((int)list.size() - layout.visible) + " more, press 5", DIM);
}

void dashboardLarge(Canvas& c, Rect a, const Frame& f) {
  const View& v = f.server.view;
  const BridgeSnap& b = f.bridge;
  const int top_h = std::min(a.h, 15);
  int streams_h = std::max(3, std::min<int>(v.n_streams, 8) + 2);
  streams_h = std::min(streams_h, a.h - top_h);
  const int name_width = c.w() > 140 ? 36 : 19;
  const int agents_desired = std::max(3, agentsRowsNeeded(b, a.x + 1, a.x + a.w - 2, name_width) + 2);
  const int models_h = modelsCompactHeight(f);
  const HealthView& h = v.health;
  const bool machine = h.enabled && (h.ok || h.stale);
  const int averages_h = machine ? 9 : 5, machine_h = machine ? 9 : 0;
  const bool pp_history = hasHistory(v.pp_hist, v.pp_per_request), kv_history = hasHistory(v.kv_hist);
  bool show_models = true, show_averages = true, show_graphs = pp_history || kv_history;
  int agents_h = agents_desired, graphs_h = 0;

  if (a.h >= 77) {
    // At 80 rows or more, reserve every panel and cap only the agent list.
    const int fixed = top_h + streams_h + (show_graphs ? 10 : 0) + averages_h + models_h;
    const int max_agents = std::max(3, a.h - fixed);
    agents_h = std::min(agents_desired, max_agents);
    if (show_graphs)
      graphs_h = a.h - (top_h + streams_h + agents_h + averages_h + models_h);
  } else {
    agents_h = std::min(agents_desired, std::max(3, a.h - top_h - streams_h));
    const auto used = [&] {
      return top_h + streams_h + agents_h + (show_averages ? averages_h : 0) + (show_models ? models_h : 0) + (show_graphs ? 10 : 0);
    };
    if (used() > a.h) show_models = false;
    if (used() > a.h) show_averages = false;
    if (used() > a.h) show_graphs = false;
    if (show_graphs)
      graphs_h = a.h - (top_h + streams_h + agents_h + (show_averages ? averages_h : 0) + (show_models ? models_h : 0));
    if (show_graphs && graphs_h < 10) show_graphs = false;
  }

  const int lw = a.w / 2;
  throughputPanel(c, {a.x, a.y, lw, top_h}, f, true);
  gpuPanel(c, {a.x + lw, a.y, a.w - lw, top_h}, f, true);
  int y = a.y + top_h;
  streamsPanel(c, {a.x, y, a.w, streams_h}, v);
  y += streams_h;
  if (show_graphs) {
    if (pp_history && kv_history) {
      graphBox(c, {a.x, y, lw, graphs_h}, v.pp_per_request ? "PP per request tok/s" : "PP live tok/s", BOX3, v.pp_hist, 100, false,
               fmt::speed, PREFILL, v.pp_per_request, v.ring_span_s, {}, true);
      graphBox(c, {a.x + lw, y, a.w - lw, graphs_h}, "KV %", BOX4, v.kv_hist, 0, true, fmt::pct, GOOD, false, v.ring_span_s, {}, true);
    } else if (pp_history) {
      graphBox(c, {a.x, y, a.w, graphs_h}, v.pp_per_request ? "PP per request tok/s" : "PP live tok/s", BOX3, v.pp_hist, 100, false,
               fmt::speed, PREFILL, v.pp_per_request, v.ring_span_s, {}, true);
    } else {
      graphBox(c, {a.x, y, a.w, graphs_h}, "KV %", BOX4, v.kv_hist, 0, true, fmt::pct, GOOD, false, v.ring_span_s, {}, true);
    }
    y += graphs_h;
  }
  if (show_averages) {
    if (machine) {
      averagesBody(c, {a.x, y, lw, averages_h}, v, true);
      machineBody(c, {a.x + lw, y, a.w - lw, machine_h}, f, true);
    } else {
      averagesBody(c, {a.x, y, a.w, averages_h}, v, true);
    }
    y += averages_h;
  }
  agentsPanel(c, {a.x, y, a.w, agents_h}, f);
  y += agents_h;
  if (show_models) modelsCompactPanel(c, {a.x, y, a.w, models_h}, f);
}

// --- overlays ---------------------------------------------------------------------------------------

Rect overlay(Canvas& c, int w, int h, const char* title) {
  w = std::min(w, c.w() - 2);
  h = std::min(h, c.h() - 2);
  const Rect r{(c.w() - w) / 2, (c.h() - h) / 2, w, h};
  for (int y = r.y; y < r.y + r.h; y++) {
    c.fill(r.x, y, r.w, U' ', VALUE);
    c.shade(r.x, y, r.w, BG, VALUE, 0);
  }
  c.box(r.x, r.y, r.w, r.h, ACCENT, title, TITLE, "Esc closes", DIM);
  return r;
}

void helpOverlay(Canvas& c) {
  static const char* const KEYS[][2] = {
      {"1 - 6", "dashboard, streams, graphs, health, agents, models"},
      {"h l  \xE2\x86\x90 \xE2\x86\x92  Tab", "previous / next page"},
      {"j k  \xE2\x86\x93 \xE2\x86\x91", "move the selection (agents, models)"},
      {"g G", "first / last row"},
      {"Ctrl-d Ctrl-u", "half a page down / up"},
      {"f", "agents: filter all, need, work, done"},
      {"s", "next server (when several are configured)"},
      {"t", "choose a theme     T  next theme"},
      {"r", "poll again now"},
      {"?", "this help"},
      {"q  Ctrl-c", "quit"},
  };
  const int n = (int)(sizeof KEYS / sizeof KEYS[0]);
  const Rect r = overlay(c, 70, n + 6, "Keys");
  for (int i = 0; i < n && i < r.ih(); i++) {
    c.text(r.ix(), r.iy() + i, KEYS[i][0], ACCENT, A_BOLD, 16);
    c.text(r.ix() + 17, r.iy() + i, KEYS[i][1], VALUE, 0, r.iend() - r.ix() - 17);
  }
  if (r.ih() >= n + 3) {
    c.text(r.ix(), r.iy() + n + 1, "Read-only: nothing here approves an agent, swaps a model or sends a key.", DIM, 0, r.iend() - r.ix());
    c.text(r.ix(), r.iy() + n + 2, "Pills marked ! or !! (STUCK, DOWN) and ~ (STALE) need a look.", DIM, 0, r.iend() - r.ix());
  }
}

void pickerOverlay(Canvas& c, Ui& ui) {
  const int n = (int)ui.theme_names.size();
  if (n == 0) return;
  ui.picker_sel = std::clamp(ui.picker_sel, 0, n - 1);
  const Rect r = overlay(c, 44, std::min(n + 2, c.h() - 4), "Theme");
  const int rows = r.ih();
  const int top = std::clamp(ui.picker_sel - rows / 2, 0, std::max(0, n - rows));
  for (int i = 0; i < rows && top + i < n; i++) {
    const int k = top + i, y = r.iy() + i;
    if (k == ui.picker_sel) c.shade(r.x + 1, y, r.w - 2, SEL_BG);
    c.text(r.x + 1, y, k == ui.picker_sel ? "\xE2\x96\xB6" : " ", ACCENT, A_BOLD);
    c.text(r.ix() + 1, y, ui.theme_names[(size_t)k], k == ui.picker_sel ? TITLE : VALUE, k == ui.picker_sel ? A_BOLD : 0, r.iend() - r.ix() - 1);
  }
  c.textRight(r.x + r.w - 2, r.y + r.h - 1, " j k move, Enter keeps ", DIM);
}

int listLength(const Ui& ui, const Frame& f) {
  if (ui.page == P_AGENTS) return (int)agentsFor(f.bridge, ui.filter).size();
  if (ui.page == P_MODELS) return f.bridge.models.n;
  return 0;
}

void dashboardLarge(Canvas& c, Rect a, const Frame& f);

}  // namespace

const char* pageName(int page) {
  static const char* const NAMES[P_COUNT] = {"dash", "streams", "graphs", "health", "agents", "models"};
  return NAMES[page < 0 || page >= P_COUNT ? 0 : page];
}

StateWord stateWord(ServerState s) {
  switch (s) {
    case ServerState::IDLE: return {"OK IDLE", STATE_OK, BORDER};
    case ServerState::BUSY: return {"OK BUSY", STATE_OK, FRAME_BUSY};
    case ServerState::WARMING: return {"OK WARM", STATE_OK, BORDER};
    case ServerState::STUCK: return {"! STUCK", STATE_WAIT, FRAME_WAIT};
    case ServerState::RESTART: return {"OK RESTART", STATE_WAIT, FRAME_WAIT};
    case ServerState::STALE: return {"~ STALE", STATE_WAIT, FRAME_WAIT};
    case ServerState::DOWN: return {"!! DOWN", STATE_BAD, FRAME_BAD};
    case ServerState::NO_WIFI: return {"!! NO NETWORK", STATE_BAD, FRAME_BAD};
    case ServerState::CONNECTING: return {"CONNECTING", STATE_WAIT, FRAME_WAIT};
    case ServerState::PAUSED: return {"PAUSED", STATE_PAUSED, STATE_PAUSED};
    default: return {"? UNKNOWN", STATE_BAD, FRAME_BAD};
  }
}

std::vector<std::string> wrap(const std::string& text, int width, int max_lines) {
  std::vector<std::string> lines;
  if (width < 4 || max_lines < 1) return lines;
  // One glyph per column, as Canvas::text draws them.
  std::vector<std::string> glyphs;
  for (size_t i = 0; i < text.size();) {
    const char32_t cp = nextGlyph(text, i);
    if (!cp) continue;
    std::string g;
    appendUtf8(g, cp);
    glyphs.push_back(g);
  }
  size_t pos = 0;
  while (pos < glyphs.size() && (int)lines.size() < max_lines) {
    while (pos < glyphs.size() && glyphs[pos] == " ") pos++;
    size_t end = std::min(glyphs.size(), pos + (size_t)width);
    if (end < glyphs.size()) {
      size_t cut = end;
      while (cut > pos && glyphs[cut] != " ") cut--;
      if (cut > pos) end = cut;
    }
    std::string line;
    for (size_t i = pos; i < end; i++) line += glyphs[i];
    while (!line.empty() && line.back() == ' ') line.pop_back();
    pos = end;
    if (!line.empty()) lines.push_back(line);
  }
  while (pos < glyphs.size() && glyphs[pos] == " ") pos++;
  if (pos < glyphs.size() && !lines.empty()) {
    std::string& last = lines.back();
    if (columns(last) >= width) {
      size_t i = last.size() - 1;
      while (i > 0 && ((unsigned char)last[i] & 0xC0) == 0x80) i--;
      last.erase(i);
    }
    last += "\xE2\x80\xA6";
  }
  return lines;
}

std::vector<Agent> agentsFor(const BridgeSnap& b, uint8_t filter) {
  std::vector<Agent> out;
  for (const Agent& a : b.agents) {
    const bool need = a.state == 'B' || a.state == 'Q';
    if (filter == AGENTS_NEED && !need) continue;
    if (filter == AGENTS_WORK && a.state != 'W') continue;
    if (filter == AGENTS_DONE && a.state != 'D') continue;
    out.push_back(a);
  }
  std::stable_sort(out.begin(), out.end(), [](const Agent& x, const Agent& y) { return agentRank(x.state) < agentRank(y.state); });
  return out;
}

Action handleKey(int key, Ui& ui, const Frame& f) {
  if (key == K_NONE) return Action::NONE;
  if (key == 'q' || key == 'Q' || key == 3) return Action::QUIT;
  if (ui.help) {
    ui.help = false;  // any key closes it
    return Action::NONE;
  }
  if (ui.picker) {
    const int n = (int)ui.theme_names.size();
    const int before = ui.picker_sel;
    switch (key) {
      case 'j': case K_DOWN: ui.picker_sel = std::min(n - 1, ui.picker_sel + 1); break;
      case 'k': case K_UP: ui.picker_sel = std::max(0, ui.picker_sel - 1); break;
      case 'g': case K_HOME: ui.picker_sel = 0; break;
      case 'G': case K_END: ui.picker_sel = n - 1; break;
      case 4: case K_PGDN: ui.picker_sel = std::min(n - 1, ui.picker_sel + 8); break;
      case 21: case K_PGUP: ui.picker_sel = std::max(0, ui.picker_sel - 8); break;
      case K_ENTER: case ' ': case 't':
        ui.picker = false;
        return Action::NONE;
      case K_ESC:  // back to the theme it was opened with
        ui.picker = false;
        ui.picker_sel = ui.picker_from;
        return Action::THEME;
      default: return Action::NONE;
    }
    if (ui.picker_sel == before) return Action::NONE;
    return Action::THEME;  // preview while moving
  }
  const int n = listLength(ui, f);
  int* sel = ui.page == P_AGENTS ? &ui.agent_sel : ui.page == P_MODELS ? &ui.model_sel : nullptr;
  const auto move = [&](int to) {
    if (sel && n > 0) *sel = std::clamp(to, 0, n - 1);
  };
  switch (key) {
    case '1': case '2': case '3': case '4': case '5': case '6': ui.page = key - '1'; break;
    case 'l': case K_RIGHT: case K_TAB: ui.page = (ui.page + 1) % P_COUNT; break;
    case 'h': case K_LEFT: case K_BACKTAB: ui.page = (ui.page + P_COUNT - 1) % P_COUNT; break;
    case 'j': case K_DOWN: if (sel) move(*sel + 1); break;
    case 'k': case K_UP: if (sel) move(*sel - 1); break;
    case 'g': case K_HOME: move(0); break;
    case 'G': case K_END: move(n - 1); break;
    case 4: case K_PGDN: if (sel) move(*sel + 8); break;
    case 21: case K_PGUP: if (sel) move(*sel - 8); break;
    case 'f':
      if (ui.page == P_AGENTS) ui.filter = agentsFilterNext(ui.filter), ui.agent_sel = 0;
      break;
    case 's':
      if (f.nservers > 1) ui.server = (ui.server + 1) % f.nservers;
      break;
    case 't':
      ui.picker = true;
      ui.picker_sel = ui.picker_from = ui.theme_index;
      break;
    case 'T':
      if (!ui.theme_names.empty()) {
        ui.picker_sel = (ui.theme_index + 1) % (int)ui.theme_names.size();
        return Action::THEME;
      }
      break;
    case 'r': return Action::REFRESH;
    case '?': ui.help = true; break;
    default: break;
  }
  return Action::NONE;
}

void draw(Canvas& c, const Frame& f, Ui& ui) {
  if (c.w() < MIN_COLS || c.h() < MIN_ROWS) {
    // Too small for a page, never too small to say what matters.
    const View& v = f.server.view;
    const Band band = bandFor(v);
    c.text(0, 0, std::string(stateWord(v.state).text) + "  " + (v.server[0] ? v.server : ""), stateWord(v.state).role, A_BOLD);
    if (c.h() > 1) c.text(0, 1, band.level != alerts::NONE ? band.text : std::string(v.status), band.level != alerts::NONE ? STATE_BAD : DIM);
    char msg[64];
    snprintf(msg, sizeof msg, "window too small: %dx%d, need %dx%d", c.w(), c.h(), MIN_COLS, MIN_ROWS);
    if (c.h() > 2) c.text(0, 2, msg, DIM);
    return;
  }
  ui.page = std::clamp(ui.page, 0, P_COUNT - 1);
  header(c, f);
  tabs(c, f, ui);
  footer(c, f, ui);
  const Rect area{0, 2, c.w(), c.h() - 3};
  switch (ui.page) {
    case P_DASH:
      if (c.w() >= 120 && c.h() >= 50) dashboardLarge(c, area, f);
      else dashboard(c, area, f);
      break;
    case P_STREAMS: streamsPage(c, area, f); break;
    case P_GRAPHS: graphsPage(c, area, f); break;
    case P_HEALTH: healthPage(c, area, f); break;
    case P_AGENTS: agentsPage(c, area, f, ui); break;
    case P_MODELS: modelsPage(c, area, f, ui); break;
  }
  const View& v = f.server.view;
  if (lastSeen(v) && (ui.page == P_STREAMS || ui.page == P_GRAPHS)) {
    fadeOld(c, area, !std::isnan(v.running) || !std::isnan(v.tg_live) || v.n_streams > 0);
  } else if (ui.page == P_HEALTH && v.health.stale && area.h > 3) {
    fadeOld(c, {area.x, area.y + 3, area.w, area.h - 3}, true);  // under the status line, which says so in words
  }
  if (ui.picker) pickerOverlay(c, ui);
  if (ui.help) helpOverlay(c);
}

}  // namespace tui
