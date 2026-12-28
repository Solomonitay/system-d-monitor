// SPDX-License-Identifier: MIT
//
// The tiled interface (ui.h). Layout, 480 x 480:
//
//   ┌[▦][1][2] gpu-box ─────────── 3:04:12 PM ─ (● BUSY) ▂▄▆█┐   status bar, 32 px
//   ╭──────────────────────────────────────────────────────╮
//   │ ∿ ACTIVITY                          vLLM · 2/4 streams │   master pane: is it busy or stuck?
//   │  91.2 tok/s                              ● DECODING    │   hero number or state word
//   │  ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬     │   token flow: moves while decoding
//   │  ▁▂▃▅▆▇▆▅▆▇█▇▆▅▆▇▆▅▄▅▆▇ (TG, 120 s)                    │
//   │  PP 3,354/s · TTFT 1.42s · KV 31% · queue 1            │
//   ╰──────────────────────────────────────────────────────╯
//   ╭──────────────────────────╮ ╭──────────────────────────╮
//   │ ⬡ MODEL           vLLM   │ │ ▣ GPU               GB10 │   stack: which model / agent,
//   │ deepseek-v4.1-flash      │ │   ╭───╮   ⚡ 48 W        │   GPU health and throughput
//   │ ● s0 decode   62.7 t/s   │ │  ( 72° )  util 95%      │
//   │ ☺ AGENTS  2 need · 1 work│ │   ╰───╯   clk 2.4 GHz    │
//   ╰──────────────────────────╯ ╰──────────────────────────╯
//
// Motion: the token flow moves at a speed that follows tok/s and stops dead
// when a request is stuck or the data is stale; a pane's outline glides out
// to full size when it is tapped (and back), the launcher's outline grows
// from its button, the server indicator glides on a switch, and a state that
// gets louder pulses its frame twice. Everything else is still.
#include "tile/ui.h"

#include "tile/kit.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "tile/assets.h"
#include "ui/alerts.h"
#include "ui/fmt.h"
#include "ui/nav.h"

namespace tile {

using namespace assets;

float easeOut(float t) {
  if (t <= 0.0f) return 0.0f;
  if (t >= 1.0f) return 1.0f;
  const float u = 1.0f - t;
  return 1.0f - u * u * u;
}

Palette palette(const theme::Theme& t) {
  const uint16_t* c = t.rgb565;
  Palette p;
  p.bg = c[theme::BG];
  p.pane0 = mix(c[theme::BG], c[theme::VALUE], 8);
  p.pane1 = mix(c[theme::BG], c[theme::VALUE], 3);
  p.raised = mix(c[theme::BG], c[theme::VALUE], 14);
  p.border = c[theme::BORDER];
  p.accent = c[theme::DECODE];
  p.text = c[theme::VALUE];
  p.label = c[theme::LABEL];
  p.dim = c[theme::DIM];
  p.title = c[theme::TITLE];
  p.good = c[theme::GOOD];
  p.warn = c[theme::WARN];
  p.bad = c[theme::BAD];
  p.decode = c[theme::DECODE];
  p.prefill = c[theme::PREFILL];
  p.ok = c[theme::STATE_OK];
  p.wait = c[theme::STATE_WAIT];
  p.fail = c[theme::STATE_BAD];
  p.paused = c[theme::STATE_PAUSED];
  p.ok_ink = c[theme::FILL_INK];
  p.wait_ink = c[theme::FILL_INK];
  p.fail_ink = c[theme::FILL_INK];
  p.paused_ink = c[theme::FILL_INK];
  p.ink = c[theme::BG];
  return p;
}

namespace {

using namespace kit;

Rect paneRect(Pane p) {
  return p == Pane::ACTIVITY ? PANE_ACTIVITY : p == Pane::MODEL ? PANE_MODEL : p == Pane::GPU ? PANE_GPU : PANE_FULL;
}

Rect lerp(const Rect& a, const Rect& b, float t) {
  auto l = [t](int x, int y) { return (int16_t)lroundf(x + (y - x) * t); };
  return Rect{l(a.x, b.x), l(a.y, b.y), l(a.w, b.w), l(a.h, b.h)};
}

// Decode speed → token flow speed in px/s: visible at a trickle, quick but readable when fast.
float flowSpeed(float tg) {
  if (isnan(tg) || tg <= 0.0f) return 0.0f;
  const float s = 24.0f + 14.0f * sqrtf(tg);
  return s > 420.0f ? 420.0f : s;
}

// ---- the builder ----------------------------------------------------------------------------

// ---- status bar -------------------------------------------------------------------------------

int loudIcon(Loud l) { return l == Loud::FAIL ? ICON_CROSS : l == Loud::PAUSED ? ICON_PAUSE : ICON_WARN; }

void statusBar(Ctx& c, const Ui& ui, int pressed, int glide_from, int glide_to, float glide_t) {
  const View& v = c.v;
  // The loud states take the whole bar: the state colour edge to edge, dark ink on it.
  const bool band = c.st.loud != Loud::CALM || c.alert.level != alerts::NONE;
  uint16_t bar_ink = c.p.text;
  if (band) {
    const Loud l = c.barLoud();
    const uint16_t fillc = c.stateFill(l);
    bar_ink = c.stateInk(l);
    c.s.roundRect(Rect{4, 2, 472, 28}, 10, fillc);
  }
  // Launcher button.
  const uint16_t lb = band ? mix(c.stateFill(c.barLoud()), bar_ink, 18)
                           : pressed == 30 ? c.p.accent : c.p.raised;
  c.s.roundRect(BAR_LAUNCH, 9, lb);
  c.s.icon(BAR_LAUNCH.x + 9, BAR_LAUNCH.y + 4, ICON_GRID, 16, band ? bar_ink : pressed == 30 ? c.p.ink : c.p.title);
  int x = BAR_LAUNCH.right() + 8;
  if (band) {
    char msg[48];
    if (c.alert.level != alerts::NONE) snprintf(msg, sizeof msg, "%s", c.alert.text);
    else if (v.status[0]) snprintf(msg, sizeof msg, "%s \xC2\xB7 %s", c.st.word, v.status);
    else snprintf(msg, sizeof msg, "%s", c.st.word);
    c.s.icon(x, 8, loudIcon(c.barLoud()), 16, bar_ink);
    char shown[48];
    fit(shown, sizeof shown, msg, 25);
    c.s.text(x + 22, 7, F_MB, shown, bar_ink);
    c.s.textRight(468, 7, F_MB, clockTime(v), bar_ink);
    (void)ui;
    return;
  }
  // Server chips, one per configured server (Hyprland workspaces); the lit one glides on a switch.
  const int n = v.server_count < 1 ? 1 : v.server_count > 4 ? 4 : v.server_count;
  for (int i = 0; i < n; i++) {
    const Rect r{(int16_t)(x + i * 30), 4, 26, 24};
    c.s.roundRect(r, 9, c.p.raised);
  }
  float at = (float)v.server_index;
  if (glide_from >= 0 && glide_t < 1.0f) at = glide_from + (glide_to - glide_from) * easeOut(glide_t);
  c.s.roundRect(Rect{(int16_t)lroundf(x + at * 30), 4, 26, 24}, 9, c.p.accent);
  for (int i = 0; i < n; i++) {
    char d[12];
    snprintf(d, sizeof d, "%d", i + 1);
    const bool lit = i == v.server_index && (glide_from < 0 || glide_t >= 1.0f);
    c.s.textCentre(x + i * 30 + 13, 7, F_MB, d, lit ? c.p.ink : c.p.label);
  }
  x += n * 30 + 6;
  char name[24];
  fit(name, sizeof name, v.server, 11);
  c.s.text(x, 8, F_M, name, c.p.title);
  // Right: Wi-Fi bars, the state pill, the clock.
  for (int i = 0; i < 4; i++) {
    const int h = 6 + i * 4;
    const bool on = v.wifi_bars > i;
    c.s.roundRect(Rect{(int16_t)(452 + i * 6), (int16_t)(24 - h), 4, (int16_t)h}, 1,
                  on ? c.p.text : mix(c.p.bg, c.p.dim, 45));
  }
  char word[16];
  snprintf(word, sizeof word, "\xE2\x97\x8F %s", c.st.word);
  const int px = pill(c, 444, 5, F_SB, word, mix(c.p.bg, c.p.ok, 22), c.p.ok);
  c.s.textRight(px - 10, 8, F_M, clockTime(v), c.p.text);
}

// ---- activity pane ------------------------------------------------------------------------

void flowLane(Ctx& c, const Rect& lane, float phase, uint16_t col, bool queued, int waiting) {
  // Track: a hairline through the middle.
  c.s.fill(Rect{lane.x, (int16_t)(lane.y + lane.h / 2), lane.w, 1}, mix(c.p.pane1, c.p.dim, 40));
  constexpr int PITCH = 24, PW = 14, PH = 8;
  if (queued) {  // tokens held at the gate
    const int k = waiting < 1 ? 1 : waiting > 6 ? 6 : waiting;
    for (int i = 0; i < k; i++)
      c.s.roundRect(Rect{(int16_t)(lane.x + i * (PW + 4)), (int16_t)(lane.y + (lane.h - PH) / 2), PW, PH}, 4, col);
    return;
  }
  const int off = ((int)phase % PITCH + PITCH) % PITCH;
  for (int x = lane.x - PITCH + off; x < lane.right(); x += PITCH) {
    Rect r{(int16_t)x, (int16_t)(lane.y + (lane.h - PH) / 2), PW, PH};
    r = intersect(r, lane);
    if (r.w < 2) continue;
    // Pills fade in at the left edge and out at the right one.
    const int from_edge = x - lane.x < lane.right() - (x + PW) ? x - lane.x : lane.right() - (x + PW);
    const unsigned a = from_edge >= 48 ? 32u : from_edge <= 0 ? 6u : (unsigned)(6 + from_edge * 26 / 48);
    c.s.roundRect(r, 4, col, a);
  }
}

void activity(Ctx& c, const Rect& r, bool expanded, float phase, int frame_t, uint16_t frame) {
  const View& v = c.v;
  char meta[48];
  const char* eng = v.engine[0] ? v.engine : "";
  if (!isnan(v.running) && !isnan(v.max_batch))
    snprintf(meta, sizeof meta, "%s \xC2\xB7 %.0f/%.0f streams", eng, v.running, v.max_batch);
  else if (!isnan(v.running))
    snprintf(meta, sizeof meta, "%s \xC2\xB7 %.0f running", eng, v.running);
  else snprintf(meta, sizeof meta, "%s", eng);
  const uint16_t tint = c.stateFill(c.st.loud == Loud::CALM ? Loud::WAIT : c.st.loud);
  const int tint_pct = c.st.loud == Loud::CALM ? 0 : 16;
  const int top = card(c, r, ICON_PULSE, "ACTIVITY", meta, frame, frame_t, tint, tint_pct);

  // Hero: the decode speed while there is one, else the state word, big.
  const int hx = r.x + 16, hy = top;
  const bool generating = v.activity == Activity::GENERATING || (v.state == ServerState::BUSY && v.tg_live > 0);
  const bool prefilling = v.activity == Activity::PREFILLING;
  const bool queued = v.activity == Activity::QUEUED;
  char big[32], line1[80] = "", line2[80] = "";
  uint16_t big_c = c.p.decode, l1_c = c.p.text;
  const char* unit = nullptr;
  if (c.st.hero && v.state != ServerState::IDLE) {
    snprintf(big, sizeof big, "%s", c.st.hero);
    big_c = c.stateFill(c.st.loud);
    l1_c = big_c;
    if (v.state == ServerState::STUCK)
      snprintf(line1, sizeof line1, "no tokens %s", isnan(v.stuck_s) ? "" : fmt::durWhole(v.stuck_s).s);
    else snprintf(line1, sizeof line1, "%s", v.status[0] ? v.status : "");
    if (v.state == ServerState::STUCK)
      snprintf(line2, sizeof line2, "running %s \xC2\xB7 waiting %s", fmt::count(v.running).s, fmt::count(v.waiting).s);
    if (v.state == ServerState::PAUSED) snprintf(line2, sizeof line2, "planned GPU job");
  } else if (v.state == ServerState::IDLE || v.activity == Activity::IDLE) {
    snprintf(big, sizeof big, "IDLE");
    big_c = c.p.label;
    snprintf(line1, sizeof line1, "avg %s tok/s", fmt::speed(v.tg_avg).s);
    snprintf(line2, sizeof line2, "%s requests", fmt::count(v.n_requests).s);
    l1_c = c.p.label;
  } else if (prefilling && !generating) {
    snprintf(big, sizeof big, "PREFILL");
    big_c = c.data(c.p.prefill);
    snprintf(line1, sizeof line1, "reading prompt %s", isnan(v.prefilling_s) ? "" : fmt::durWhole(v.prefilling_s).s);
    snprintf(line2, sizeof line2, "last %s tok/s", fmt::speed(v.pp_last).s);
  } else if (queued) {
    snprintf(big, sizeof big, "QUEUED");
    big_c = c.data(c.p.warn);
    snprintf(line1, sizeof line1, "%s waiting", fmt::count(v.waiting).s);
  } else {
    snprintf(big, sizeof big, "%s", fmt::speed(v.tg_live).s);
    if (!strcmp(big, fmt::NO_DATA)) snprintf(big, sizeof big, "--");
    big_c = c.data(c.p.decode);
    unit = "tok/s";
    snprintf(line1, sizeof line1, "avg %s \xC2\xB7 max %s", fmt::speed(v.tg_avg).s, fmt::speed(v.tg_max).s);
    if (!isnan(v.waiting) && v.waiting > 0) snprintf(line2, sizeof line2, "%s queued", fmt::count(v.waiting).s);
  }
  const int bx = c.s.text(hx, hy - 4, F_XL, big, big_c);
  if (unit) c.s.text(bx + 6, hy + 26, F_M, unit, c.data(c.p.label));
  // Right column: state chip, then one or two short lines.
  const int rx = r.right() - 16;
  if (v.state == ServerState::STALE) {
    pill(c, rx, hy + 2, F_MB, "STALE", c.p.wait, c.p.wait_ink, 24);
  } else if (c.st.loud == Loud::CALM && strcmp(big, "IDLE") != 0) {
    const char* w = generating ? "DECODING" : prefilling ? "PREFILL" : queued ? "QUEUED" : "IDLE";
    const uint16_t col = generating ? c.p.decode : prefilling ? c.p.prefill : queued ? c.p.warn : c.p.label;
    char t[24];
    snprintf(t, sizeof t, "\xE2\x97\x8F %s", w);
    pill(c, rx, hy + 2, F_SB, t, mix(c.p.pane0, col, 20), col, 22);
  }
  const int cols = (r.w / 2 - 20) / 9;
  char buf[48];
  fit(buf, sizeof buf, line1, cols);
  if (buf[0]) c.s.textRight(rx, hy + 30, F_M, buf, l1_c == c.p.text ? c.data(c.p.label) : l1_c);
  fit(buf, sizeof buf, line2, cols);
  if (buf[0]) c.s.textRight(rx, hy + 48, F_S, buf, v.state == ServerState::PAUSED ? c.p.label : c.data(c.p.dim));

  // Token flow lane.
  const Rect lane{(int16_t)(r.x + 16), (int16_t)(top + 62), (int16_t)(r.w - 32), 14};
  const bool stuck = v.state == ServerState::STUCK;
  uint16_t fc = stuck ? c.p.wait : prefilling && !generating ? c.p.prefill : queued ? c.p.warn : c.p.decode;
  if (c.frozen) fc = mix(c.p.pane1, c.p.dim, 70);
  const bool moving = (generating || prefilling) && !c.frozen;
  if (moving || stuck || c.frozen || queued) flowLane(c, lane, phase, fc, queued && !generating, (int)v.waiting);
  else flowLane(c, lane, 0, mix(c.p.pane1, c.p.dim, 50), true, 1);  // idle: one token resting

  // TG history.
  const int chart_y = lane.bottom() + 8;
  const int chart_h = expanded ? 112 : r.bottom() - 30 - chart_y;  // expanded: room for 8 streams below
  const Rect chart{(int16_t)(r.x + 16), (int16_t)chart_y, (int16_t)(r.w - 32), (int16_t)chart_h};
  float vmax = isnan(v.tg_max) ? 0.0f : v.tg_max;
  for (int i = 0; i < RING_LEN; i++)
    if (!isnan(v.tg_hist[i]) && v.tg_hist[i] > vmax) vmax = v.tg_hist[i];
  c.s.fill(Rect{chart.x, (int16_t)(chart.bottom() - 1), chart.w, 1}, mix(c.p.pane1, c.p.dim, 45));
  if (vmax > 0.0f) {
    // The scale sits above the line: the chart's top 16 px are left for it.
    const Rect plot{chart.x, (int16_t)(chart.y + 16), chart.w, (int16_t)(chart.h - 16)};
    const uint16_t lc = stuck ? c.p.wait : c.data(c.p.decode);
    c.s.area(plot, v.tg_hist, RING_LEN, vmax, lc, lc, 12);
    char top_label[40];
    snprintf(top_label, sizeof top_label, "TG max %s", fmt::speedShort(vmax).s);
    c.s.text(chart.x, chart.y, F_S, top_label, c.p.dim);
  }
  char span[12];
  snprintf(span, sizeof span, "last %us", (unsigned)v.ring_span_s);
  c.s.textRight(chart.right(), chart.y, F_S, span, c.p.dim);

  // Footer: the secondary numbers in one line.
  char foot[96];
  snprintf(foot, sizeof foot, "PP %s/s \xC2\xB7 TTFT %s \xC2\xB7 KV %s",
           fmt::speed(v.pp_per_request ? v.pp_last : v.pp_live).s, fmt::dur(v.ttft_live).s, fmt::pct(v.kv_pct).s);
  fit(buf, sizeof buf, foot, (r.w - 32) / 7);
  if (v.state != ServerState::PAUSED) c.s.text(r.x + 16, r.bottom() - 24, F_S, buf, c.data(c.p.label));

  if (!expanded) return;
  // Expanded: the stream table under the chart. Columns are right-aligned.
  const int ctx_x = r.x + 190, tok_x = r.x + 270, ttft_x = r.x + 352, tg_x = r.right() - 16;
  int y = chart.bottom() + 10;
  c.s.text(r.x + 16, y, F_SB, "STREAMS", c.p.label);
  c.s.textRight(ctx_x, y, F_S, "ctx", c.p.dim);
  c.s.textRight(tok_x, y, F_S, "tokens", c.p.dim);
  c.s.textRight(ttft_x, y, F_S, "TTFT", c.p.dim);
  c.s.textRight(tg_x, y, F_S, "TG", c.p.dim);
  y += 18;
  for (int i = 0; i < v.n_streams && i < MAX_STREAMS && y < r.bottom() - 44; i++, y += 18) {
    const StreamView& sv = v.streams[i];
    const bool dec = sv.state == StreamState::DECODING, pre = sv.state == StreamState::PREFILL;
    const bool done = sv.state == StreamState::DONE, idle = sv.state == StreamState::IDLE;
    // NO_DATA: a server that gives no phase, so cache in use is the only sign of a request.
    const char* word = dec ? "decode" : pre ? "prefill" : done ? "done" : idle ? "idle" : sv.ctx_pct > 0 ? "active" : "-";
    // A finished request reads dimmed, an empty slot dimmer still and without figures.
    const uint16_t ink = c.data(idle ? c.p.dim : done ? mix(c.p.pane1, c.p.text, 55) : c.p.text);
    c.s.roundRect(Rect{(int16_t)(r.x + 18), (int16_t)(y + 4), 8, 8}, 4, c.data(dec ? c.p.decode : pre ? c.p.prefill : c.p.dim));
    char row[24];
    snprintf(row, sizeof row, "s%u %s", sv.id, word);
    c.s.text(r.x + 34, y, F_S, row, ink);
    if (idle) continue;
    auto cell = [&](int x, float value, const fmt::Str& s, uint16_t col) {
      c.s.textRight(x, y, F_S, isnan(value) ? "-" : s.s, col);
    };
    cell(ctx_x, sv.ctx_pct, fmt::pct(sv.ctx_pct), ink);
    cell(tok_x, sv.tokens, fmt::tokens(sv.tokens), ink);
    cell(ttft_x, sv.ttft_s, fmt::durShort(sv.ttft_s), ink);
    cell(tg_x, sv.tg, fmt::rate(sv.tg), dec ? c.data(c.p.decode) : ink);
  }
}

// ---- model & agents pane ------------------------------------------------------------------

uint16_t agentColour(const Ctx& c, char st) {
  return st == 'B' || st == 'Q' ? c.p.wait : st == 'W' ? c.p.decode : c.p.dim;
}

void modelPane(Ctx& c, const Rect& r, bool expanded, int frame_t, uint16_t frame) {
  const View& v = c.v;
  const int top = card(c, r, ICON_CUBE, "MODEL", v.engine, frame, frame_t);
  const int x = r.x + 14, cols = (r.w - 28) / 9;
  // Model name, wrapped over up to two lines (three expanded).
  const char* name = v.model[0] ? v.model : "no model";
  int y = top;
  const int lines = expanded ? 3 : 2;
  const char* p = name;
  int used = 0;
  for (int l = 0; l < lines && *p; l++, y += 18) {
    used++;
    char buf[64];
    const int len = (int)strlen(p);
    if (len <= cols || l == lines - 1) {
      fit(buf, sizeof buf, p, cols);
      c.s.text(x, y, F_MB, buf, c.data(c.p.title));
      p += len;
      break;
    }
    int cut = cols;  // break after a - . _ / or space when there is one in the second half
    for (int k = cols; k > cols / 2; k--)
      if (strchr("-._/ ", p[k - 1])) {
        cut = k;
        break;
      }
    snprintf(buf, sizeof buf, "%.*s", cut, p);
    c.s.text(x, y, F_MB, buf, c.data(c.p.title));
    p += cut;
  }
  y = top + (expanded ? used : lines) * 18 + 6;

  // Streams in use: one row each, decoding first, just finished ones last and dimmed.
  const int max_rows = expanded ? 4 : (c.m.agents ? 2 : 6);
  int shown = 0;
  const StreamState order[] = {StreamState::DECODING, StreamState::PREFILL, StreamState::DONE};
  for (const StreamState want : order)
    for (int i = 0; i < v.n_streams && shown < max_rows; i++) {
      const StreamView& sv = v.streams[i];
      if (sv.state != want) continue;
      const bool dec = want == StreamState::DECODING, done = want == StreamState::DONE;
      const uint16_t faint = mix(c.p.pane1, c.p.text, 55);
      const uint16_t dc = dec ? c.p.decode : done ? c.p.dim : c.p.prefill;
      c.s.roundRect(Rect{(int16_t)x, (int16_t)(y + 4), 8, 8}, 4, c.data(dc));
      char row[32], val[40];
      snprintf(row, sizeof row, "s%u %s", sv.id, dec ? "decode" : done ? "done" : "prefill");
      c.s.text(x + 14, y, F_S, row, c.data(done ? faint : c.p.text));
      if (done && !isnan(sv.ttft_s)) snprintf(val, sizeof val, "TTFT %s", fmt::durShort(sv.ttft_s).s);
      else snprintf(val, sizeof val, "%s", dec ? fmt::rate(sv.tg).s : fmt::tokens(sv.tokens).s);
      c.s.textRight(r.right() - 14, y, F_S, val, c.data(done ? faint : dc));
      y += 17;
      shown++;
    }
  if (!shown) {
    c.s.text(x, y, F_S, c.frozen ? "no live data" : "no request running", c.p.dim);
    y += 17;
  }
  if (!c.m.agents) return;

  // Agents: who needs the user, who is working.
  y += 4;
  c.s.fill(Rect{(int16_t)x, (int16_t)y, (int16_t)(r.w - 28), 1}, mix(c.p.pane1, c.p.dim, 35));
  y += 8;
  const AgentsView& a = *c.m.agents;
  int work = 0, done = 0;
  for (int i = 0; i < a.n; i++) {
    if (a.a[i].state == 'W') work++;
    if (a.a[i].state == 'D') done++;
  }
  c.s.icon(x, y, ICON_BOT, 16, a.need ? c.p.wait : c.p.title);
  c.s.text(x + 22, y + 1, F_SB, "AGENTS", c.p.label);
  if (a.need) {
    char t[16];
    snprintf(t, sizeof t, "%d NEED YOU", a.need);
    pill(c, r.right() - 12, y - 2, F_SB, t, c.p.wait, c.p.wait_ink, 20);
  } else {
    char t[24];
    snprintf(t, sizeof t, "%d working", work);
    c.s.textRight(r.right() - 14, y + 1, F_S, t, c.p.dim);
  }
  y += 22;
  const int rows = expanded ? 10 : 3;
  int k = 0;
  // Needs-you first, then working, then done.
  for (int pass = 0; pass < 3; pass++)
    for (int i = 0; i < a.n && k < rows && y < r.bottom() - 16; i++) {
      const Agent& ag = a.a[i];
      const int rank = ag.state == 'B' || ag.state == 'Q' ? 0 : ag.state == 'W' ? 1 : 2;
      if (rank != pass) continue;
      c.s.roundRect(Rect{(int16_t)x, (int16_t)(y + 4), 8, 8}, 4, agentColour(c, ag.state));
      char row[64], nm[24];
      fit(nm, sizeof nm, ag.name, expanded ? 14 : 12);
      snprintf(row, sizeof row, "%s", nm);
      c.s.text(x + 14, y, F_S, row, ag.state == 'D' ? c.p.dim : c.p.text);
      c.s.text(x + 14 + (expanded ? 16 : 13) * 7, y, F_S, ag.type, c.p.dim, 8 * 7);
      if (expanded) {
        char task[64];
        fit(task, sizeof task, ag.task, 28);
        c.s.text(x + 14 + 25 * 7, y, F_S, task, c.p.label);
      }
      c.s.textRight(r.right() - 14, y, F_S, fmt::durWhole((float)ag.age_s).s, c.p.dim);
      y += 17;
      k++;
    }
  (void)done;
}

// ---- GPU pane ------------------------------------------------------------------------------

void gauge(Ctx& c, int cx, int cy, int ro, int t, float frac, uint16_t col, const char* big, const char* small) {
  c.s.arc(cx, cy, ro, t, -125.0f, 125.0f, mix(c.p.pane1, c.p.dim, 38));
  if (!isnan(frac) && frac > 0.0f) {
    if (frac > 1.0f) frac = 1.0f;
    c.s.arc(cx, cy, ro, t, -125.0f, -125.0f + 250.0f * frac + 0.01f, col);
  }
  c.s.textCentre(cx, cy - 16, F_L, big, col);
  c.s.textCentre(cx, cy + 12, F_S, small, c.p.dim);
}

void gpuPane(Ctx& c, const Rect& r, bool expanded, int frame_t, uint16_t frame) {
  const View& v = c.v;
  const HealthView& h = v.health;
  const bool live = h.enabled && h.ok;
  const HealthThresholds& th = h.thresh;
  const int tl = live ? levelOf(h.gpu_temp_c, th.temp_warn_c, th.temp_crit_c) : 0;
  const int pl = live ? levelOf(h.gpu_power_w, th.power_warn_w, th.power_crit_w) : 0;
  const int lvl = tl > pl ? tl : pl;
  uint16_t fr = frame;
  int ft = frame_t;
  if (lvl && frame_t < 3) {  // hot: the pane's own frame lights up
    fr = lvl == 2 ? c.p.fail : c.p.wait;
    ft = 3;
  }
  char gname[32] = "";
  if (h.enabled) fit(gname, sizeof gname, h.gpu_name[0] ? h.gpu_name : (h.stale ? "stale" : "no data"), 12);
  const int top = card(c, r, h.enabled ? ICON_CHIP : ICON_GRAPH, h.enabled ? "GPU" : "THROUGHPUT", gname, fr, ft,
                       lvl == 2 ? c.p.fail : c.p.wait, lvl ? 14 : 0);
  const uint16_t lvc[3] = {c.p.good, c.p.wait, c.p.fail};
  const int gx = r.x + 62, gy = top + 66;
  if (h.enabled) {
    const float lo = 30.0f, hi = th.temp_crit_c > lo ? th.temp_crit_c + 5.0f : 100.0f;
    char t[12];
    if (isnan(h.gpu_temp_c)) snprintf(t, sizeof t, "--");
    else snprintf(t, sizeof t, "%.0f\xC2\xB0", h.gpu_temp_c);
    const uint16_t tc = live ? lvc[tl] : mix(c.p.pane1, c.p.dim, 70);
    gauge(c, gx, gy, 48, 9, live ? (h.gpu_temp_c - lo) / (hi - lo) : NAN, tc, t, "TEMP");
    // Right column: power, util, clock / memory.
    const int x = r.x + 124, w = r.right() - 12 - x;
    int y = top + 14;
    const uint16_t pc = live ? lvc[pl] : c.p.dim;
    c.s.icon(x, y + 2, ICON_BOLT, 16, pc);
    char b[40];
    if (isnan(h.gpu_power_w)) snprintf(b, sizeof b, "-- W");
    else snprintf(b, sizeof b, "%.0f W", h.gpu_power_w);
    c.s.text(x + 18, y, F_L, b, live ? pc : c.p.dim);
    y += 32;
    const float pmax = th.power_crit_w > 0 ? th.power_crit_w : 150.0f;
    meter(c, Rect{(int16_t)x, (int16_t)y, (int16_t)w, 5}, live ? h.gpu_power_w / pmax : NAN, pc);
    y += 14;
    snprintf(b, sizeof b, "util %s", fmt::pct(h.gpu_util_pct).s);
    c.s.text(x, y, F_S, b, live ? c.p.text : c.p.dim);
    y += 16;
    meter(c, Rect{(int16_t)x, (int16_t)y, (int16_t)w, 5}, live ? h.gpu_util_pct / 100.0f : NAN, c.data(c.p.accent));
    y += 12;
    if (!isnan(h.gpu_clock_mhz)) snprintf(b, sizeof b, "clk %.1f GHz", h.gpu_clock_mhz / 1000.0f);
    else snprintf(b, sizeof b, "mem %s", fmt::pct(h.unified_mem ? h.mem_pct : h.gpu_mem_pct).s);
    c.s.text(x, y, F_S, b, live ? c.p.label : c.p.dim);
    if (const char* th_label = live && h.has_throttle ? healthThrottleLabel(h.throttle_mask) : nullptr) {
      y += 16;
      c.s.text(x, y, F_SB, th_label, c.p.wait, w);
    }
  } else {
    // No health exporter: the pane shows throughput instead (KV cache gauge + rates).
    char t[32];
    snprintf(t, sizeof t, "%s", isnan(v.kv_pct) ? "--" : fmt::pct(v.kv_pct).s);
    gauge(c, gx, gy, 48, 9, v.kv_pct / 100.0f, c.data(c.p.good), t, "KV");
    const int x = r.x + 124;
    int y = top + 12;
    c.s.text(x, y, F_S, "TG avg", c.p.label);
    c.s.text(x, y + 14, F_MB, fmt::speed(v.tg_avg).s, c.data(c.p.decode));
    y += 38;
    c.s.text(x, y, F_S, "PP", c.p.label);
    c.s.text(x, y + 14, F_MB, fmt::speed(v.pp_per_request ? v.pp_last : v.pp_avg).s, c.data(c.p.prefill));
    y += 38;
    c.s.text(x, y, F_S, "requests", c.p.label);
    c.s.text(x, y + 14, F_MB, fmt::count(v.n_requests).s, c.data(c.p.text));
  }
  // Throughput line along the bottom.
  char foot[64];
  snprintf(foot, sizeof foot, "TG %s \xC2\xB7 PP %s", fmt::speed(v.tg_avg).s, fmt::speedShort(v.pp_per_request ? v.pp_last : v.pp_avg).s);
  char buf[40];
  fit(buf, sizeof buf, foot, (r.w - 28) / 7);
  if (h.enabled && v.state != ServerState::PAUSED) c.s.text(r.x + 14, r.bottom() - 24, F_S, buf, c.data(c.p.label));

  if (!expanded || !h.enabled) return;
  // Expanded: the machine around the GPU.
  int y = top + 150;
  const int x = r.x + 16, w = r.w - 32;
  struct Row {
    const char* label;
    float frac;
    fmt::Str val;
    int lv;
  } rows[] = {
      {"CPU", h.cpu_util_pct / 100.0f, fmt::pct(h.cpu_util_pct), levelOf(h.cpu_util_pct, th.cpu_warn_pct, th.cpu_crit_pct)},
      {"RAM", h.mem_pct / 100.0f, fmt::pct(h.mem_pct), levelOf(h.mem_pct, th.mem_warn_pct, th.mem_crit_pct)},
      {"DISK", h.disk_pct / 100.0f, fmt::pct(h.disk_pct), levelOf(h.disk_pct, th.disk_warn_pct, th.disk_crit_pct)},
      {"ZONE", (h.zone_temp_c - 30.0f) / 70.0f, fmt::temp(h.zone_temp_c), levelOf(h.zone_temp_c, th.temp_warn_c, th.temp_crit_c)},
  };
  for (const Row& rw : rows) {
    c.s.text(x, y, F_SB, rw.label, c.p.label);
    meter(c, Rect{(int16_t)(x + 48), (int16_t)(y + 5), (int16_t)(w - 48 - 70), 6}, live ? rw.frac : NAN,
          live ? lvc[rw.lv] : c.p.dim);
    c.s.textRight(x + w, y, F_S, rw.val.s, live ? (rw.lv ? lvc[rw.lv] : c.p.text) : c.p.dim);
    y += 24;
  }
  char peaks[64];
  snprintf(peaks, sizeof peaks, "30 min peak  %s  \xC2\xB7  %.0f W", fmt::temp(h.gpu_temp_peak_30m).s, h.gpu_power_peak_30m);
  c.s.text(x, y + 4, F_S, peaks, c.p.dim);
}

// ---- page status bar ------------------------------------------------------------------------
// Pages other than the dashboard: [▦][⌂] icon Title, then the server chips (Graphs, Health with several
// servers) and an agents chip when agents need the user (not on Agents); right: the state pill and the
// clock. A loud state takes the whole bar as on the dashboard, with the page title kept at its left.

struct PageBar {
  int title_x = 0;
  Rect chips[4];
  int n_chips = 0;
  Rect need;          // empty: no chip
  bool need_short = false;  // only the count fits
  int pill_x = 0;     // where the state pill starts
};

// The right-hand cluster (state pill, clock): its left edge.
int rightCluster(const View& v) {
  char word[16];
  snprintf(word, sizeof word, "\xE2\x97\x8F %s", look(v).word);
  return 468 - textWidth(fontById(F_SB), clockTime(v)) - 8 - (textWidth(fontById(F_SB), word) + 20);
}

bool barBand(const View& v) { return look(v).loud != Loud::CALM || alerts::top(v).level != alerts::NONE; }

PageBar pageBar(const Model& m) {
  PageBar b;
  const View& v = *m.v;
  b.title_x = BAR_HOME.right() + 10;
  if (barBand(v)) return b;
  int x = b.title_x + 22 + textWidth(fontById(F_MB), pageTitle(m.page)) + 12;
  if ((m.page == pages::Page::GRAPHS || m.page == pages::Page::HEALTH) && v.server_count > 1) {
    b.n_chips = v.server_count > 4 ? 4 : v.server_count;
    for (int i = 0; i < b.n_chips; i++) b.chips[i] = Rect{(int16_t)(x + i * 30), 4, 26, 24};
    x += b.n_chips * 30 + 4;
  }
  b.pill_x = rightCluster(v);
  if (m.page != pages::Page::AGENTS && m.agents && m.agents->need > 0) {
    char t[24];
    snprintf(t, sizeof t, "%d need you", m.agents->need);
    int w = textWidth(fontById(F_SB), t) + 32;
    if (x + w > b.pill_x - 6) {  // tight: the count alone
      snprintf(t, sizeof t, "%d", m.agents->need);
      w = textWidth(fontById(F_SB), t) + 32;
      b.need_short = true;
    }
    if (x + w <= b.pill_x - 6) b.need = Rect{(int16_t)x, 5, (int16_t)w, 22};
  }
  return b;
}

void pageStatusBar(Ctx& c, int pressed, int pulse) {
  const View& v = c.v;
  const Model& m = c.m;
  const PageBar b = pageBar(m);
  const bool band = barBand(v);
  const Loud l = c.barLoud();
  uint16_t ink = c.p.text;
  if (band) {
    const uint16_t fillc = c.stateFill(l);
    ink = c.stateInk(l);
    c.s.roundRect(Rect{4, 2, 472, 28}, 10, fillc);
    if (pulse) c.s.frame(Rect{4, 2, 472, 28}, 10, pulse, mix(fillc, ink, 45));
  }
  const uint16_t btn = band ? mix(c.stateFill(l), ink, 18) : c.p.raised;
  for (int k = 0; k < 2; k++) {
    const Rect r = k ? BAR_HOME : BAR_LAUNCH;
    const bool down = pressed == 30 + k;
    c.s.roundRect(r, 9, down ? c.p.accent : btn);
    c.s.icon(r.x + 9, r.y + 4, k ? ICON_HOME : ICON_GRID, 16, down ? c.p.ink : band ? ink : c.p.title);
  }
  int x = b.title_x;
  c.s.icon(x, 8, pageIcon(m.page), 16, band ? ink : c.p.accent);
  x = c.s.text(x + 22, 7, F_MB, pageTitle(m.page), band ? ink : c.p.title);
  if (band) {
    char msg[64], shown[48];
    if (c.alert.level != alerts::NONE) snprintf(msg, sizeof msg, "%s", c.alert.text);
    else if (v.status[0]) snprintf(msg, sizeof msg, "%s \xC2\xB7 %s", c.st.word, v.status);
    else snprintf(msg, sizeof msg, "%s", c.st.word);
    const int clock_x = 468 - textWidth(fontById(F_SB), clockTime(v));
    c.s.icon(x + 8, 8, loudIcon(l), 16, ink);
    fit(shown, sizeof shown, msg, (clock_x - 12 - (x + 30)) / 9);
    c.s.text(x + 30, 7, F_MB, shown, ink);
    c.s.textRight(468, 8, F_SB, clockTime(v), ink);
    return;
  }
  for (int i = 0; i < b.n_chips; i++) {
    const bool lit = i == v.server_index;
    c.s.roundRect(b.chips[i], 9, lit ? c.p.accent : c.p.raised);
    char d[12];
    snprintf(d, sizeof d, "%d", i + 1);
    c.s.textCentre(b.chips[i].x + 13, 7, F_MB, d, lit ? c.p.ink : c.p.label);
  }
  if (!b.need.empty()) {
    char t[24];
    snprintf(t, sizeof t, b.need_short ? "%d" : "%d need you", m.agents->need);
    const bool down = pressed == 32;
    c.s.roundRect(b.need, 11, down ? c.p.accent : c.p.wait);
    c.s.icon(b.need.x + 8, b.need.y + 3, ICON_BOT, 16, down ? c.p.ink : c.p.wait_ink);
    c.s.text(b.need.x + 26, b.need.y + 3, F_SB, t, down ? c.p.ink : c.p.wait_ink);
  }
  const int cx = c.s.textRight(468, 8, F_SB, clockTime(v), c.p.text);
  char word[16];
  snprintf(word, sizeof word, "\xE2\x97\x8F %s", c.st.word);
  pill(c, cx - 8, 5, F_SB, word, mix(c.p.bg, c.p.ok, 22), c.p.ok);
}

// ---- update screen -----------------------------------------------------------------------------

void otaScreen(Ctx& c) {
  c.s.fill(Rect{0, 0, SCREEN, SCREEN}, c.p.bg);
  const Rect r{40, 176, 400, 128};
  const bool err = c.m.ota_error;
  panel(c, r, err ? c.p.fail : c.p.accent, err ? 3 : 2, err ? c.p.fail : 0, err ? 14 : 0);
  c.s.icon(r.x + 20, r.y + 20, err ? ICON_CROSS : ICON_FLOW, 22, err ? c.p.fail : c.p.accent);
  c.s.text(r.x + 52, r.y + 22, F_MB, err ? "Update failed" : "Updating firmware", c.p.label);
  char t[32];
  fit(t, sizeof t, c.m.ota, 24);
  c.s.text(r.x + 20, r.y + 60, F_L, t, err ? c.p.fail : c.p.title);
  // The percentage as a bar, when the text carries one ("UPDATING  42%").
  const char* pct = strchr(c.m.ota, '%');
  if (pct && !err) {
    const char* d = pct;
    while (d > c.m.ota && d[-1] >= '0' && d[-1] <= '9') d--;
    meter(c, Rect{(int16_t)(r.x + 20), (int16_t)(r.bottom() - 26), (int16_t)(r.w - 40), 8}, atoi(d) / 100.0f, c.p.accent);
  }
}

// ---- launcher -----------------------------------------------------------------------------

struct ItemLook {
  int icon;
  const char* label;
};
const ItemLook ITEMS[(int)Item::COUNT] = {
    {ICON_HOME, "Home"},     {ICON_GRAPH, "Graphs"},  {ICON_HEART, "Health"},  {ICON_BOT, "Agents"}, {ICON_LIST, "Models"},
    {ICON_KEY, "Keys"},      {ICON_CHAT, "Ask"},      {ICON_GEAR, "Settings"}, {ICON_LAYOUT, "Classic"}, {ICON_MOON, "Sleep"},
};

Rect itemRect(int i) {
  const int col = i % 5, row = i / 5;
  return Rect{(int16_t)(LAUNCHER.x + 12 + col * 82), (int16_t)(LAUNCHER.y + 50 + row * 80), 76, 72};
}
constexpr Rect THEME_ROW{LAUNCHER.x + 12, LAUNCHER.y + 216, LAUNCHER.w - 24, 50};
constexpr Rect BRIGHT_ROW{LAUNCHER.x + 12, LAUNCHER.y + 274, LAUNCHER.w - 24, 50};

bool itemEnabled(Item it, const Model& m) {
  using pages::Page;
  switch (it) {
    case Item::GRAPHS: return m.page_mask & pages::pageBit(Page::GRAPHS);
    case Item::HEALTH: return m.page_mask & pages::pageBit(Page::HEALTH);
    case Item::AGENTS: return m.page_mask & pages::pageBit(Page::AGENTS);
    case Item::MODELS: return m.page_mask & pages::pageBit(Page::MODELS);
    case Item::KEYS: return m.page_mask & pages::pageBit(Page::KEYS);
    case Item::ASK: return m.page_mask & pages::pageBit(Page::ASK);
    default: return true;
  }
}

// The launcher item of the page on screen (marked "you are here").
Item itemOf(pages::Page p) {
  switch (p) {
    case pages::Page::GRAPHS: return Item::GRAPHS;
    case pages::Page::HEALTH: return Item::HEALTH;
    case pages::Page::AGENTS: return Item::AGENTS;
    case pages::Page::MODELS: return Item::MODELS;
    case pages::Page::KEYS: return Item::KEYS;
    case pages::Page::ASK: return Item::ASK;
    case pages::Page::SETTINGS: return Item::SETTINGS;
    default: return Item::HOME;
  }
}

void stepRow(Ctx& c, const Rect& r, int icon_id, const char* label, const char* value, bool pl, bool pr) {
  c.s.roundRect(r, 10, c.p.raised);
  c.s.text(r.x + 16, r.y + 10, F_L, "\xE2\x80\xB9", pl ? c.p.accent : c.p.title);
  c.s.text(r.right() - 30, r.y + 10, F_L, "\xE2\x80\xBA", pr ? c.p.accent : c.p.title);
  const int cx = r.x + r.w / 2;
  c.s.icon(cx - 90, r.y + 14, icon_id, 22, c.p.label);
  c.s.text(cx - 62, r.y + 7, F_S, label, c.p.label);
  char v[28];
  fit(v, sizeof v, value, 17);
  c.s.text(cx - 62, r.y + 23, F_MB, v, c.p.title);
}

void launcher(Ctx& c, int pressed, bool content) {
  c.s.shade(Rect{0, 0, SCREEN, SCREEN}, c.p.bg, 22);  // the page recedes (stands in for blur)
  if (!content) return;
  const Rect& L = LAUNCHER;
  c.s.gradient(L, 16, c.p.raised, c.p.pane0);
  c.s.frame(L, 16, 2, c.p.accent);
  c.s.icon(L.x + 16, L.y + 14, ICON_GRID, 22, c.p.accent);
  c.s.text(L.x + 46, L.y + 15, F_MB, "Launch", c.p.title);
  char sub[40];
  fit(sub, sizeof sub, c.v.server, 14);
  c.s.text(L.x + 46 + 7 * 9, L.y + 17, F_S, sub, c.p.dim);
  c.s.icon(L.right() - 36, L.y + 14, ICON_CROSS, 22, pressed == 29 ? c.p.accent : c.p.label);
  const Item here = itemOf(c.m.page);
  for (int i = 0; i < (int)Item::COUNT; i++) {
    const Rect r = itemRect(i);
    const bool on = itemEnabled((Item)i, c.m);
    const bool down = pressed == 10 + i && on;
    const bool cur = (Item)i == here;
    c.s.roundRect(r, 12, down ? c.p.accent : c.p.pane1);
    if (!down) c.s.frame(r, 12, cur ? 2 : 1, cur ? c.p.accent : mix(c.p.pane1, c.p.border, 70));
    const uint16_t ic = down ? c.p.ink : cur ? c.p.accent : on ? c.p.title : mix(c.p.pane1, c.p.dim, 55);
    c.s.icon(r.x + (r.w - 22) / 2, r.y + 13, ITEMS[i].icon, 22, ic);
    c.s.textCentre(r.x + r.w / 2, r.y + 44, F_S, ITEMS[i].label, down ? c.p.ink : cur ? c.p.accent : on ? c.p.label : ic);
  }
  stepRow(c, THEME_ROW, ICON_DROP, "Theme", c.m.theme ? c.m.theme->name : "", pressed == 20, pressed == 21);
  char b[8];
  snprintf(b, sizeof b, "%u%%", c.m.brightness_pct);
  stepRow(c, BRIGHT_ROW, ICON_SUN, "Brightness", b, pressed == 22, pressed == 23);
}

}  // namespace

// ---- Ui -------------------------------------------------------------------------------------

void Ui::reset() {
  focus_ = morph_pane_ = Pane::NONE;
  launcher_ = false;
  pressed_ = -1;
  press_x_ = press_y_ = -1;
  server_from_ = server_to_ = -1;
  pulsing_ = false;
}

void Ui::openLauncher(uint32_t now) {
  if (launcher_) return;
  launcher_ = true;
  launcher_t0_ = now;
  pressed_ = -1;
  press_x_ = press_y_ = -1;
}

void Ui::toggleLauncher(const Model& m) {
  if (launcher_) launcher_ = false;
  else openLauncher(m.now);
}

bool Ui::swipeDown(const Model& m) {
  if (launcher_) {
    launcher_ = false;
    return true;
  }
  if (m.page == pages::Page::OVERVIEW && focus_ != Pane::NONE) {
    collapse(m.now);
    return true;
  }
  return false;
}

void Ui::focusPane(Pane p, uint32_t now) {
  focus_ = p;
  morph_pane_ = p;
  morph_open_ = true;
  morph_t0_ = now;
}

void Ui::collapse(uint32_t now) {
  morph_pane_ = focus_;
  morph_open_ = false;
  morph_t0_ = now;
  focus_ = Pane::NONE;
}

void Ui::serverChanged(int from, int to, uint32_t now) {
  server_from_ = from;
  server_to_ = to;
  server_t0_ = now;
}

bool Ui::animating(uint32_t now) const {
  return (morph_pane_ != Pane::NONE && now - morph_t0_ < MORPH_MS) || (launcher_ && now - launcher_t0_ < LAUNCH_MS) ||
         (server_from_ >= 0 && now - server_t0_ < GLIDE_MS) || (pulsing_ && now - pulse_t0_ < PULSE_MS);
}

uint32_t Ui::frameDue(const Model& m) const {
  if (m.ota) return 0;
  if (animating(m.now)) return FRAME_MS;
  if (launcher_) return 0;
  if (m.page == pages::Page::ASK && m.ask && m.ask->mode == AskView::WAIT) return ASK_FRAME_MS;
  if (m.page != pages::Page::OVERVIEW) return 0;
  const View& v = *m.v;
  const bool moving = (v.activity == Activity::GENERATING || v.activity == Activity::PREFILLING) && !frozen(v) &&
                      v.state != ServerState::STUCK;
  return moving ? FRAME_MS : 0;
}

void Ui::press(int x, int y, const Model& m) {
  pressed_ = -1;
  press_x_ = press_y_ = -1;
  if (launcher_) {
    for (int i = 0; i < (int)Item::COUNT; i++)
      if (inside(itemRect(i), x, y)) pressed_ = 10 + i;
    if (inside(THEME_ROW, x, y)) pressed_ = x < THEME_ROW.x + THEME_ROW.w / 2 ? 20 : 21;
    if (inside(BRIGHT_ROW, x, y)) pressed_ = x < BRIGHT_ROW.x + BRIGHT_ROW.w / 2 ? 22 : 23;
    if (y < LAUNCHER.y + 46 && x > LAUNCHER.right() - 60) pressed_ = 29;
    return;
  }
  if (m.page != pages::Page::OVERVIEW) {
    if (y < BAR_H) {
      if (x < BAR_LAUNCH.right() + 4) pressed_ = 30;
      else if (x < BAR_HOME.right() + 4) pressed_ = 31;
      else if (inside(pageBar(m).need, x, y)) pressed_ = 32;
      return;
    }
    press_x_ = x;  // the page's button under the finger lights up
    press_y_ = y;
    return;
  }
  if (y < BAR_H && x < BAR_LAUNCH.right() + 4) pressed_ = 30;
  else if (focus_ == Pane::NONE) {
    if (inside(PANE_ACTIVITY, x, y)) pressed_ = 0;
    else if (inside(PANE_MODEL, x, y)) pressed_ = 1;
    else if (inside(PANE_GPU, x, y)) pressed_ = 2;
  } else if (inside(PANE_FULL, x, y)) {
    pressed_ = (int)focus_ - 1;
  }
}

Action Ui::tap(int x, int y, const Model& m) {
  pressed_ = -1;
  press_x_ = press_y_ = -1;
  if (launcher_) {
    if (!inside(LAUNCHER, x, y) || (y < LAUNCHER.y + 46 && x > LAUNCHER.right() - 60)) {
      launcher_ = false;
      return {Action::REDRAW, 0};
    }
    for (int i = 0; i < (int)Item::COUNT; i++)
      if (inside(itemRect(i), x, y)) {
        if (!itemEnabled((Item)i, m)) return {Action::NONE, 0};
        launcher_ = false;
        return {Action::LAUNCH, i};
      }
    if (inside(THEME_ROW, x, y)) return {Action::THEME, x < THEME_ROW.x + THEME_ROW.w / 2 ? -1 : +1};
    if (inside(BRIGHT_ROW, x, y)) return {Action::BRIGHTNESS, x < BRIGHT_ROW.x + BRIGHT_ROW.w / 2 ? -1 : +1};
    return {Action::NONE, 0};
  }
  if (m.page != pages::Page::OVERVIEW) {
    if (y >= BAR_H) return {Action::PAGE, 0};
    if (x < BAR_LAUNCH.right() + 4) {
      openLauncher(m.now);
      return {Action::REDRAW, 0};
    }
    if (x < BAR_HOME.right() + 4) return {Action::LAUNCH, (int)Item::HOME};
    const PageBar b = pageBar(m);
    for (int i = 0; i < b.n_chips; i++)
      if (inside(b.chips[i], x, y)) return {Action::SERVER, i};
    if (inside(b.need, x, y)) return {Action::LAUNCH, (int)Item::AGENTS};
    return {Action::NONE, 0};
  }
  if (y < BAR_H) {
    if (x < BAR_LAUNCH.right() + 4) {
      openLauncher(m.now);
      return {Action::REDRAW, 0};
    }
    // A server chip: that server.
    const int n = m.v->server_count;
    const int x0 = BAR_LAUNCH.right() + 8;
    if (n > 1 && x >= x0 && x < x0 + n * 30) return {Action::SERVER, (x - x0) / 30};
    return {Action::NONE, 0};
  }
  if (focus_ != Pane::NONE) {
    collapse(m.now);
    return {Action::REDRAW, 0};
  }
  if (inside(PANE_ACTIVITY, x, y)) focusPane(Pane::ACTIVITY, m.now);
  else if (inside(PANE_MODEL, x, y)) focusPane(Pane::MODEL, m.now);
  else if (inside(PANE_GPU, x, y)) focusPane(Pane::GPU, m.now);
  else return {Action::NONE, 0};
  return {Action::REDRAW, 0};
}

void Ui::build(Scene& s, const Model& m) {
  s.clear();
  const View& v = *m.v;
  Ctx c{s, m, v, palette(*m.theme), look(v), frozen(v), alerts::top(v)};
  const uint32_t now = m.now;
  if (m.ota) return otaScreen(c);

  // Advance the token flow at the current decode (or prefill) speed; it holds still otherwise.
  const bool generating = v.activity == Activity::GENERATING && !c.frozen && v.state != ServerState::STUCK;
  const bool prefilling = v.activity == Activity::PREFILLING && !c.frozen && v.state != ServerState::STUCK;
  if (flow_started_) {
    const float dt = (now - flow_ms_) / 1000.0f;
    const float sp = generating ? flowSpeed(v.tg_live) : prefilling ? 90.0f : 0.0f;
    if (dt > 0 && dt < 1.0f) flow_phase_ += sp * dt;
    if (flow_phase_ > 1e6f) flow_phase_ -= 1e6f;
  }
  flow_started_ = true;
  flow_ms_ = now;

  // A state that got louder (or a new alert level) pulses its frame.
  const Loud l = c.st.loud;
  // A planned pause is no alarm: it arrives without the pulse.
  if (((uint8_t)l > (uint8_t)loud_ && l != Loud::PAUSED) || c.alert.level > alert_level_) {
    pulsing_ = true;
    pulse_t0_ = now;
  }
  loud_ = l;
  alert_level_ = c.alert.level;
  int pulse_extra = 0;
  if (pulsing_) {
    const uint32_t dt = now - pulse_t0_;
    if (dt >= PULSE_MS) pulsing_ = false;
    else pulse_extra = (int)lroundf(3.0f * fabsf(sinf(dt * 3.14159265f * 2.0f / PULSE_MS)));
  }

  s.fill(Rect{0, 0, SCREEN, SCREEN}, c.p.bg);
  if (m.page != pages::Page::OVERVIEW) {  // every other page: the page bar, the page, the launcher over it
    c.px = press_x_;
    c.py = press_y_;
    pageStatusBar(c, pressed_, pulse_extra);
    switch (m.page) {
      case pages::Page::GRAPHS: graphsPage(c); break;
      case pages::Page::HEALTH: healthPage(c); break;
      case pages::Page::AGENTS: agentsPage(c); break;
      case pages::Page::KEYS:
        if (m.keys) keysPage(c, *m.keys, nullptr, ICON_KEY);
        break;
      case pages::Page::ASK: askPage(c); break;
      case pages::Page::MODELS: modelsPage(c); break;
      case pages::Page::SETTINGS: settingsPage(c); break;
      default: break;
    }
    if (launcher_) {
      const bool opening = now - launcher_t0_ < LAUNCH_MS;
      launcher(c, pressed_, !opening);
      if (opening) s.frame(lerp(BAR_LAUNCH, LAUNCHER, easeOut((now - launcher_t0_) / (float)LAUNCH_MS)), 16, 2, c.p.accent);
    }
    return;
  }
  const float glide_t = server_from_ >= 0 ? (now - server_t0_) / (float)GLIDE_MS : 1.0f;
  if (server_from_ >= 0 && glide_t >= 1.0f) server_from_ = -1;
  statusBar(c, *this, pressed_, server_from_, server_to_, glide_t);

  // Frames: hairline normally, the accent while pressed / focused, the state colour (thick,
  // pulsing on arrival) on the activity pane while the server is stuck, stale or failing.
  const uint16_t loud_c = c.stateFill(l <= Loud::PAUSED && c.alert.level == alerts::CRIT ? Loud::FAIL : l);
  const bool act_loud = l != Loud::CALM;
  auto frameOf = [&](int idx, bool loud) -> int { return loud ? 3 + pulse_extra : pressed_ == idx ? 2 : 1; };
  auto colOf = [&](int idx, bool loud) -> uint16_t { return loud ? loud_c : pressed_ == idx ? c.p.accent : c.p.border; };

  const bool morph = morph_pane_ != Pane::NONE && now - morph_t0_ < MORPH_MS;
  if (focus_ != Pane::NONE && !(morph && morph_open_)) {
    // A focused pane fills the work area.
    const int idx = (int)focus_ - 1;
    const bool loud = focus_ == Pane::ACTIVITY && act_loud;
    const int ft = loud ? frameOf(idx, true) : 2;
    const uint16_t fc = loud ? loud_c : c.p.accent;
    if (focus_ == Pane::ACTIVITY) activity(c, PANE_FULL, true, flow_phase_, ft, fc);
    else if (focus_ == Pane::MODEL) modelPane(c, PANE_FULL, true, ft, fc);
    else gpuPane(c, PANE_FULL, true, ft, fc);
  } else {
    activity(c, PANE_ACTIVITY, false, flow_phase_, frameOf(0, act_loud), colOf(0, act_loud));
    modelPane(c, PANE_MODEL, false, frameOf(1, false), colOf(1, false));
    gpuPane(c, PANE_GPU, false, frameOf(2, false), colOf(2, false));
  }
  if (morph) {  // the outline glides between the pane and the full work area
    const float t = easeOut((now - morph_t0_) / (float)MORPH_MS);
    const Rect from = morph_open_ ? paneRect(morph_pane_) : PANE_FULL;
    const Rect to = morph_open_ ? PANE_FULL : paneRect(morph_pane_);
    s.frame(lerp(from, to, t), RADIUS, 2, c.p.accent);
  } else {
    morph_pane_ = Pane::NONE;
  }

  if (launcher_) {
    const bool opening = now - launcher_t0_ < LAUNCH_MS;
    launcher(c, pressed_, !opening);
    if (opening) {
      const float t = easeOut((now - launcher_t0_) / (float)LAUNCH_MS);
      s.frame(lerp(BAR_LAUNCH, LAUNCHER, t), 16, 2, c.p.accent);
    }
  }
}

}  // namespace tile
