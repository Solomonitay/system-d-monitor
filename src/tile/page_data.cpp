// SPDX-License-Identifier: MIT
// The tiled Graphs and Health pages: the classic pages' numbers in cards, with area charts, gauges and
// meters. A frozen view (stale, down) fades its data colours; a health problem takes a filled verdict
// strip at the top, in the state colour, before any number.
#include <stdio.h>
#include <string.h>

#include "tile/kit.h"
#include "ui/fmt.h"

namespace tile {
namespace kit {

namespace {

struct Stats {
  float now = NAN, avg = NAN, max = NAN, min = NAN;
};

// As the classic Graphs page: events_only (per-request PP) skips the polls where no request finished.
Stats stats(const float* d, bool events_only) {
  Stats s;
  s.now = d[RING_LEN - 1];
  if (events_only) {
    s.now = NAN;
    for (int i = RING_LEN - 1; i >= 0; i--)
      if (!isnan(d[i]) && d[i] > 0) {
        s.now = d[i];
        break;
      }
  }
  float sum = 0;
  int n = 0;
  for (int i = 0; i < RING_LEN; i++) {
    if (isnan(d[i]) || (events_only && d[i] <= 0)) continue;
    sum += d[i];
    n++;
    if (isnan(s.max) || d[i] > s.max) s.max = d[i];
    if (isnan(s.min) || d[i] < s.min) s.min = d[i];
  }
  if (n) s.avg = sum / n;
  return s;
}

void spanLabel(char* out, size_t n, unsigned s) {
  if (s <= 120 || s % 60) snprintf(out, n, "last %us", s);
  else snprintf(out, n, "last %um", s / 60);
}

struct Line {
  const char* label;
  float v;
};

// One chart card: the area chart on the left, the numbers down the right.
void chartCard(Ctx& c, const Rect& r, int icon_id, const char* title, const float* data, float floor, bool fixed_100,
               fmt::Str (*f)(float), uint16_t col, const Line* lines, int n_lines) {
  char span[16];
  spanLabel(span, sizeof span, c.v.ring_span_s);
  const int top = card(c, r, icon_id, title, span, c.p.border, 1);
  const Rect plot{(int16_t)(r.x + 14), (int16_t)(top + 2), (int16_t)(r.w - 160), (int16_t)(r.bottom() - 12 - top - 2)};
  bool empty = true;
  float vmax = fixed_100 ? 100.0f : floor;
  for (int i = 0; i < RING_LEN; i++) {
    if (isnan(data[i])) continue;
    empty = false;
    if (!fixed_100 && data[i] > vmax) vmax = data[i];
  }
  c.s.fill(Rect{plot.x, (int16_t)(plot.bottom() - 1), plot.w, 1}, mix(c.p.pane1, c.p.dim, 45));
  if (empty) {
    c.s.textCentre(plot.x + plot.w / 2, plot.y + plot.h / 2 - 9, F_M, "no data", c.p.dim);
  } else {
    const uint16_t lc = c.data(col);
    c.s.area(Rect{plot.x, (int16_t)(plot.y + 14), plot.w, (int16_t)(plot.h - 14)}, data, RING_LEN, vmax, lc, lc, 12);
    char scale[24];
    snprintf(scale, sizeof scale, "%s", fixed_100 ? "100%" : f(vmax).s);
    c.s.text(plot.x, plot.y, F_S, scale, c.p.dim);
  }
  // The numbers: label left, value right, in a column of their own.
  const int x0 = r.right() - 136, x1 = r.right() - 14;
  const int step = n_lines > 4 ? 22 : (r.bottom() - 12 - top) / (n_lines < 1 ? 1 : n_lines);
  int y = top + 2;
  for (int i = 0; i < n_lines; i++, y += step) {
    c.s.text(x0, y + 1, F_S, lines[i].label, c.p.label);
    const fmt::Str v = f(lines[i].v);
    c.s.textRight(x1, y, i == 0 ? F_MB : F_M, empty ? "--" : v.s, isnan(lines[i].v) ? c.p.dim : c.data(i == 0 ? col : c.p.text));
  }
}

}  // namespace

void graphsPage(Ctx& c) {
  const View& v = c.v;
  const Stats tg = stats(v.tg_hist, false);
  const Line tl[] = {{"now", tg.now}, {"avg", tg.avg}, {"max", tg.max}, {"min", tg.min}, {"boot avg", v.tg_avg}, {"peak", v.tg_max}};
  chartCard(c, Rect{8, 40, 464, 196}, ICON_PULSE, "TG  live tok/s", v.tg_hist, 10, false, fmt::speed, c.p.decode, tl, 6);
  const Stats pp = stats(v.pp_hist, v.pp_per_request);
  const Line pl[] = {{v.pp_per_request ? "last" : "now", pp.now}, {"avg", pp.avg}, {"max", pp.max}, {"min", pp.min}};
  chartCard(c, Rect{8, 244, 464, 112}, ICON_FLOW, v.pp_per_request ? "PP  per request tok/s" : "PP  live tok/s", v.pp_hist, 100,
            false, fmt::speed, c.p.prefill, pl, 4);
  const Stats kv = stats(v.kv_hist, false);
  const Line kl[] = {{"now", kv.now}, {"max", kv.max}};
  chartCard(c, Rect{8, 364, 464, 108}, ICON_CUBE, "KV cache %", v.kv_hist, 0, true, fmt::pct, c.p.good, kl, 2);
}

// ---- Health --------------------------------------------------------------------------------------

namespace {

// The verdict strip: what is wrong first (or OK), as the classic status row decides it.
void verdict(Ctx& c, const Rect& r) {
  const HealthView& h = c.v.health;
  char msg[64] = "";
  Tone tone = Tone::INFO;
  if (!h.ok && !h.stale) {
    tone = h.error[0] ? Tone::FAIL : Tone::WAIT;
    if (h.error[0]) snprintf(msg, sizeof msg, "health: %s%s", h.error, strcmp(h.error, "http 401") == 0 ? " \xC2\xB7 check token" : "");
    else snprintf(msg, sizeof msg, "waiting for nv-monitor\xE2\x80\xA6");
  } else if (h.stale) {
    tone = Tone::WAIT;
    snprintf(msg, sizeof msg, "health stale %.0fs%s%s", isnan(h.age_s) ? 0.0f : h.age_s, h.error[0] ? " \xC2\xB7 " : "", h.error);
  } else if (h.stuck_hint) {
    tone = Tone::FAIL;
    snprintf(msg, sizeof msg, "STUCK? util %.0f%% \xC2\xB7 %.1f W \xC2\xB7 0 tok/s", h.gpu_util_pct, h.gpu_power_w);
  } else if (const char* why = h.has_throttle ? healthThrottleLabel(h.throttle_mask) : nullptr) {
    tone = Tone::FAIL;
    snprintf(msg, sizeof msg, "THROTTLE: %s", why);
  } else {
    // Threshold offenders, critical first.
    const HealthThresholds& t = h.thresh;
    struct Chk {
      const char* name;
      float v, warn, crit;
      fmt::Str s;
    } chk[] = {{"GPU", h.gpu_temp_c, t.temp_warn_c, t.temp_crit_c, fmt::temp(h.gpu_temp_c)},
               {"Zone", h.zone_temp_c, t.temp_warn_c, t.temp_crit_c, fmt::temp(h.zone_temp_c)},
               {"PWR", h.gpu_power_w, t.power_warn_w, t.power_crit_w, fmt::count(h.gpu_power_w)},
               {"VRAM", h.gpu_mem_pct, t.mem_warn_pct, t.mem_crit_pct, fmt::pct(h.gpu_mem_pct)},
               {"RAM", h.mem_pct, t.mem_warn_pct, t.mem_crit_pct, fmt::pct(h.mem_pct)},
               {"CPU", h.cpu_util_pct, t.cpu_warn_pct, t.cpu_crit_pct, fmt::pct(h.cpu_util_pct)},
               {"Disk", h.disk_pct, t.disk_warn_pct, t.disk_crit_pct, fmt::pct(h.disk_pct)}};
    int worst = 0, shown = 0;
    for (const Chk& k : chk) worst = levelOf(k.v, k.warn, k.crit) > worst ? levelOf(k.v, k.warn, k.crit) : worst;
    if (worst) {
      tone = worst == 2 ? Tone::FAIL : Tone::WAIT;
      int len = snprintf(msg, sizeof msg, "%s", worst == 2 ? "CRIT " : "WARN ");
      for (int want = 2; want >= 1; want--)
        for (const Chk& k : chk)
          if (levelOf(k.v, k.warn, k.crit) == want && shown < 3 && len < (int)sizeof msg) {
            len += snprintf(msg + len, sizeof msg - len, "%s%s %s%s", shown ? " \xC2\xB7 " : "", k.name, k.s.s,
                            !strcmp(k.name, "PWR") ? "W" : "");
            shown++;
          }
    }
  }
  if (tone == Tone::INFO) {  // all fine: a calm line with the thresholds
    c.s.roundRect(r, r.h / 2, mix(c.p.pane1, c.p.ok, 18));
    c.s.icon(r.x + 12, r.y + (r.h - 16) / 2, ICON_HEART, 16, c.p.ok);
    c.s.text(r.x + 34, r.y + (r.h - 18) / 2, F_MB, "OK", c.p.ok);
    char thr[64];
    if (h.thresh.power_warn_w > 0.0f)
      snprintf(thr, sizeof thr, "warn %.0f\xC2\xB0/%.0fW \xC2\xB7 crit %.0f\xC2\xB0", h.thresh.temp_warn_c, h.thresh.power_warn_w,
               h.thresh.temp_crit_c);
    else snprintf(thr, sizeof thr, "warn %.0f\xC2\xB0 \xC2\xB7 crit %.0f\xC2\xB0", h.thresh.temp_warn_c, h.thresh.temp_crit_c);
    c.s.textRight(r.right() - 14, r.y + (r.h - 15) / 2, F_S, thr, c.p.dim);
    return;
  }
  statusLine(c, r, msg, tone);
}

// "label  value" over a meter, the meter in the level colour.
void usageRow(Ctx& c, int x, int y, int w, const char* label, const char* value, float frac, int lv, bool live) {
  const uint16_t lvc[3] = {c.p.good, c.p.wait, c.p.fail};
  c.s.text(x, y, F_SB, label, c.p.label);
  c.s.textRight(x + w, y, F_S, value, live ? (lv ? lvc[lv] : c.p.text) : c.p.dim);
  meter(c, Rect{(int16_t)x, (int16_t)(y + 17), (int16_t)w, 6}, live ? frac : NAN, live ? lvc[lv] : c.p.dim);
}

}  // namespace

void healthPage(Ctx& c) {
  const HealthView& h = c.v.health;
  if (!h.enabled) {
    const Rect r{8, 40, 464, 120};
    const int top = card(c, r, ICON_HEART, "HEALTH", nullptr, c.p.border, 1);
    c.s.text(r.x + 16, top + 8, F_MB, "No health source for this server", c.p.title);
    c.s.text(r.x + 16, top + 34, F_S, "Set health_host (nv-monitor) in config.h to see", c.p.label);
    c.s.text(r.x + 16, top + 50, F_S, "GPU temperature, power and the machine here.", c.p.label);
    return;
  }
  const HealthThresholds& th = h.thresh;
  const bool live = h.ok || h.stale;  // stale: the last values, faded
  const bool fresh = h.ok && !h.stale;
  verdict(c, Rect{8, 40, 464, 34});

  // GPU card: temperature gauge, power, utilisation, clock and memory.
  const int tl = fresh ? levelOf(h.gpu_temp_c, th.temp_warn_c, th.temp_crit_c) : 0;
  const int pl = fresh ? levelOf(h.gpu_power_w, th.power_warn_w, th.power_crit_w) : 0;
  const int lvl = tl > pl ? tl : pl;
  const uint16_t lvc[3] = {c.p.good, c.p.wait, c.p.fail};
  char name[32];
  fit(name, sizeof name, h.gpu_name[0] ? h.gpu_name : "", 22);
  const Rect g{8, 82, 464, 206};
  const int top = card(c, g, ICON_CHIP, "GPU", name, lvl ? lvc[lvl] : c.p.border, lvl ? 3 : 1, lvl == 2 ? c.p.fail : c.p.wait,
                       lvl ? 14 : 0);
  const auto dc = [&](uint16_t col) { return h.stale ? mix(c.p.pane1, col, 45) : col; };
  {
    const int cx = g.x + 80, cy = top + 78, ro = 62;
    const float lo = 30.0f, hi = th.temp_crit_c > lo ? th.temp_crit_c + 5.0f : 100.0f;
    const uint16_t tc = live ? dc(lvc[tl]) : mix(c.p.pane1, c.p.dim, 70);
    c.s.arc(cx, cy, ro, 11, -125.0f, 125.0f, mix(c.p.pane1, c.p.dim, 38));
    const float frac = live ? (h.gpu_temp_c - lo) / (hi - lo) : NAN;
    if (!isnan(frac) && frac > 0) c.s.arc(cx, cy, ro, 11, -125.0f, -125.0f + 250.0f * (frac > 1 ? 1 : frac) + 0.01f, tc);
    char t[12];
    if (isnan(h.gpu_temp_c)) snprintf(t, sizeof t, "--");
    else snprintf(t, sizeof t, "%.0f\xC2\xB0", h.gpu_temp_c);
    c.s.textCentre(cx, cy - 22, F_L, t, tc);
    c.s.textCentre(cx, cy + 10, F_S, "TEMP", c.p.dim);
    if (!isnan(h.gpu_temp_peak_30m)) {
      char pk[24];
      snprintf(pk, sizeof pk, "30m pk %.0f\xC2\xB0", h.gpu_temp_peak_30m);
      c.s.textCentre(cx, cy + 50, F_S, pk, c.p.dim);
    }
  }
  {
    const int x = g.x + 172, w = g.right() - 16 - x;
    int y = top + 4;
    const uint16_t pc = live ? dc(lvc[pl]) : c.p.dim;
    c.s.icon(x, y + 4, ICON_BOLT, 16, pc);
    char b[80];
    if (isnan(h.gpu_power_w)) snprintf(b, sizeof b, "-- W");
    else snprintf(b, sizeof b, "%.1f W", h.gpu_power_w);
    const int ex = c.s.text(x + 20, y, F_L, b, pc);
    if (h.stuck_hint) pillLeft(c, ex + 10, y + 4, F_SB, "LOW W!", c.p.fail, c.p.fail_ink, 22);
    if (!isnan(h.gpu_power_peak_30m)) {
      snprintf(b, sizeof b, "pk %.0f W", h.gpu_power_peak_30m);
      c.s.textRight(x + w, y + 8, F_S, b, c.p.dim);
    }
    y += 32;
    const float pmax = th.power_crit_w > 0 ? th.power_crit_w : 150.0f;
    meter(c, Rect{(int16_t)x, (int16_t)y, (int16_t)w, 6}, live ? h.gpu_power_w / pmax : NAN, pc);
    y += 14;
    snprintf(b, sizeof b, "%s", fmt::pct(h.gpu_util_pct).s);
    usageRow(c, x, y, w, "Util", b, h.gpu_util_pct / 100.0f, h.stuck_hint ? 1 : 0, live);
    y += 34;
    if (h.unified_mem) {
      snprintf(b, sizeof b, "unified \xC2\xB7 RAM %s", fmt::pct(h.mem_pct).s);
      usageRow(c, x, y, w, "VRAM", b, h.mem_pct / 100.0f, levelOf(h.mem_pct, th.mem_warn_pct, th.mem_crit_pct), live);
    } else {
      snprintf(b, sizeof b, "%s/%s %s", fmt::bytes(h.gpu_mem_used_b).s, fmt::bytes(h.gpu_mem_total_b).s, fmt::pct(h.gpu_mem_pct).s);
      usageRow(c, x, y, w, "VRAM", b, h.gpu_mem_pct / 100.0f, levelOf(h.gpu_mem_pct, th.mem_warn_pct, th.mem_crit_pct), live);
    }
    y += 34;
    char line[64] = "";
    int len = 0;
    if (!isnan(h.gpu_clock_mhz)) len += snprintf(line + len, sizeof line - len, "clk %.0f MHz", h.gpu_clock_mhz);
    if (!isnan(h.gpu_fan_pct)) len += snprintf(line + len, sizeof line - len, "%sfan %.0f%%", len ? " \xC2\xB7 " : "", h.gpu_fan_pct);
    if (h.has_throttle && !healthThrottleLabel(h.throttle_mask))
      snprintf(line + len, sizeof line - len, "%sthrottle ok", len ? " \xC2\xB7 " : "");
    c.s.text(x, y, F_S, line, live ? c.p.label : c.p.dim, w);
  }

  // Machine card: CPU, RAM, swap, disk, temperatures, uptime.
  const Rect mc{8, 296, 464, 176};
  char up[32] = "";
  if (!isnan(h.uptime_s)) snprintf(up, sizeof up, "up %s", fmt::uptime(h.uptime_s).s);
  const int mt = card(c, mc, ICON_LAYOUT, "MACHINE", up, c.p.border, 1);
  const int colw = (mc.w - 16 * 2 - 24) / 2;
  const int x0 = mc.x + 16, x1 = x0 + colw + 24;
  char b[80];
  snprintf(b, sizeof b, "%s%s", fmt::pct(h.cpu_util_pct).s, "");
  if (!isnan(h.load_1m)) snprintf(b, sizeof b, "%s \xC2\xB7 load %.2f", fmt::pct(h.cpu_util_pct).s, h.load_1m);
  usageRow(c, x0, mt + 2, colw, "CPU", b, h.cpu_util_pct / 100.0f, levelOf(h.cpu_util_pct, th.cpu_warn_pct, th.cpu_crit_pct), live);
  snprintf(b, sizeof b, "%s/%s %s", fmt::bytes(h.mem_used_b).s, fmt::bytes(h.mem_total_b).s, fmt::pct(h.mem_pct).s);
  usageRow(c, x1, mt + 2, colw, "RAM", b, h.mem_pct / 100.0f, levelOf(h.mem_pct, th.mem_warn_pct, th.mem_crit_pct), live);
  snprintf(b, sizeof b, "%s/%s %s", fmt::bytes(h.disk_used_b).s, fmt::bytes(h.disk_total_b).s, fmt::pct(h.disk_pct).s);
  usageRow(c, x0, mt + 40, colw, "Disk", b, h.disk_pct / 100.0f, levelOf(h.disk_pct, th.disk_warn_pct, th.disk_crit_pct), live);
  const float swap_pct = h.swap_total_b > 0 ? 100.0f * h.swap_used_b / h.swap_total_b : NAN;
  snprintf(b, sizeof b, "%s/%s", fmt::bytes(h.swap_used_b).s, fmt::bytes(h.swap_total_b).s);
  usageRow(c, x1, mt + 40, colw, "Swap", b, swap_pct / 100.0f, 0, live);
  // Temperatures as chips.
  int y = mt + 84, x = x0;
  struct T {
    const char* name;
    float v;
    float pk;
  } temps[] = {{"Zone", h.zone_temp_c, h.zone_temp_peak_30m}, {"NIC", h.nic_temp_c, NAN}, {"CPU MHz", h.cpu_freq_mhz, NAN}};
  for (const T& t : temps) {
    if (isnan(t.v)) continue;
    const bool mhz = !strcmp(t.name, "CPU MHz");
    const int lv = mhz ? 0 : levelOf(t.v, th.temp_warn_c, th.temp_crit_c);
    char s[40];
    if (mhz) snprintf(s, sizeof s, "CPU %.0f MHz", t.v);
    else if (!isnan(t.pk)) snprintf(s, sizeof s, "%s %.0f\xC2\xB0 (pk %.0f\xC2\xB0)", t.name, t.v, t.pk);
    else snprintf(s, sizeof s, "%s %.0f\xC2\xB0", t.name, t.v);
    const uint16_t col = !live ? c.p.dim : lv == 2 ? c.p.fail : lv == 1 ? c.p.wait : c.p.label;
    const uint16_t fillc = lv && live ? col : c.p.raised;
    x = pillLeft(c, x, y, F_SB, s, fillc, lv && live ? c.p.fail_ink : col, 24) + 8;
    if (x > mc.right() - 80) break;
  }
  c.s.text(x0, mc.bottom() - 26, F_S, h.ok ? "nv-monitor \xC2\xB7 live" : h.stale ? "nv-monitor \xC2\xB7 last values" : "nv-monitor \xC2\xB7 no data",
           h.ok ? c.p.dim : c.p.wait);
}

}  // namespace kit
}  // namespace tile
