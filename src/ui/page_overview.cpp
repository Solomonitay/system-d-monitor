// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Overview page, SPEC.md §7.1.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "fmt.h"
#include "pages.h"
#include "widgets.h"

namespace pages {

using namespace widgets;

namespace {

constexpr const char* SEP = " \xC2\xB7 ";  // " · "

uint8_t valueRole(float v, uint8_t role) { return isnan(v) ? (uint8_t)theme::DIM : role; }

// Compact GPU health badge for Overview's Engine top border (only when
// health_host is configured). Returns the theme role to colour the notch text.
uint8_t overviewHealthBadge(const HealthView& h, char* out, size_t n) {
  out[0] = '\0';
  if (!h.enabled) return theme::DIM;
  if (!h.ok) {
    snprintf(out, n, "%s", h.error[0] ? "GPU offline" : "GPU no data");
    return h.error[0] ? theme::STATE_WAIT : theme::DIM;
  }
  if (h.stuck_hint) {
    snprintf(out, n, "STUCK? %.0fW%s%.0f%%", h.gpu_power_w, SEP, h.gpu_util_pct);
    return theme::STATE_BAD;
  }
  if (h.has_throttle && healthThrottleLabel(h.throttle_mask)) {
    if (!isnan(h.gpu_temp_c)) snprintf(out, n, "THROTTLE %.0f\xC2\xB0" "C", h.gpu_temp_c);
    else snprintf(out, n, "THROTTLE");
    return theme::STATE_BAD;
  }
  const auto sev = [](float v, float w, float c) -> int {
    if (isnan(v)) return 0;
    if (c > 0.0f && v >= c) return 2;
    if (w > 0.0f && v >= w) return 1;
    return 0;
  };
  int worst = sev(h.gpu_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c);
  const int zsev = sev(h.zone_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c);
  if (zsev > worst) worst = zsev;
  const int psev = sev(h.gpu_power_w, h.thresh.power_warn_w, h.thresh.power_crit_w);
  if (psev > worst) worst = psev;
  const int msev = sev(h.mem_pct, h.thresh.mem_warn_pct, h.thresh.mem_crit_pct);
  if (msev > worst) worst = msev;
  const int vsev = sev(h.gpu_mem_pct, h.thresh.mem_warn_pct, h.thresh.mem_crit_pct);
  if (vsev > worst) worst = vsev;
  const uint8_t role = worst >= 2 ? theme::BAD : worst == 1 ? theme::WARN : theme::GOOD;

  // Surface a thermal-zone hotspot (e.g. DGX Spark CPU 95°C while GPU is 82°C).
  if (zsev >= 1 && (isnan(h.gpu_temp_c) || h.zone_temp_c > h.gpu_temp_c)) {
    if (!isnan(h.gpu_power_w))
      snprintf(out, n, "ZONE %.0f\xC2\xB0" "C%s%.0fW", h.zone_temp_c, SEP, h.gpu_power_w);
    else snprintf(out, n, "ZONE %.0f\xC2\xB0" "C", h.zone_temp_c);
    return role;
  }
  char parts[32] = "";
  auto append = [&](const char* item) {
    if (parts[0]) strncat(parts, SEP, sizeof parts - strlen(parts) - 1);
    strncat(parts, item, sizeof parts - strlen(parts) - 1);
  };
  if (!isnan(h.gpu_temp_c)) append(fmt::temp(h.gpu_temp_c).s);
  if (!isnan(h.gpu_power_w)) {
    char p[12];
    snprintf(p, sizeof p, "%.0fW", h.gpu_power_w);
    append(p);
  }
  if (!isnan(h.gpu_util_pct)) {
    char u[12];
    snprintf(u, sizeof u, "%.0f%%", h.gpu_util_pct);
    append(u);
  }
  if (!parts[0]) {
    snprintf(out, n, "GPU no data");
    return theme::DIM;
  }
  snprintf(out, n, "GPU %s", parts);
  return role;
}

bool allMissing(std::initializer_list<float> vs) {
  for (float v : vs)
    if (!isnan(v)) return false;
  return true;
}

// SPEC.md §5: when every value in a row is missing, one "no data" replaces
// them all (after an optional leading label). Returns true if it did.
bool noDataRow(Grid& g, int row, std::initializer_list<float> vs, const char* label = nullptr,
               uint8_t label_role = theme::LABEL, uint8_t label_attr = ATTR_NONE) {
  if (!allMissing(vs)) return false;
  Writer w(g, row, CONTENT_COL);
  if (label) w.put(label, label_role, label_attr);
  w.put(fmt::NO_DATA, theme::DIM);
  return true;
}

void spanLabel(char* out, size_t n, unsigned s) {
  if (s <= 120 || s % 60) snprintf(out, n, "%us", s);
  else snprintf(out, n, "%um", s / 60);
}

struct ActivityLabel {
  const char* text;  // nullptr for NO_DATA
  uint8_t role;
};


ActivityLabel activityLabel(Activity a) {
  switch (a) {
    case Activity::GENERATING: return {"GENERATING", theme::GOOD};
    case Activity::PREFILLING: return {"PREFILLING", theme::PREFILL};
    case Activity::QUEUED: return {"QUEUED", theme::TITLE};
    case Activity::STUCK: return {"STUCK", theme::WARN};
    case Activity::IDLE: return {"IDLE", theme::DIM};
    default: return {nullptr, theme::DIM};
  }
}

// Rows 5–6: 2× activity state on the left, 2× live decode tok/s on the right.
void activityHero(Grid& g, int row, const View& v) {
  boxRow(g, row, theme::BOX2);
  boxRow(g, row + 1, theme::BOX2);
  const ActivityLabel act = activityLabel(v.activity);
  if (!act.text && isnan(v.tg_live)) {
    g.text(CONTENT_COL, row, fmt::NO_DATA, theme::DIM);
    return;
  }
  if (act.text) g.big(CONTENT_COL, row, act.text, act.role);
  else g.text(CONTENT_COL, row, fmt::NO_DATA, theme::DIM);

  g.text(41, row, "tok/s", theme::DIM);
  g.text(42, row + 1, "live", theme::DIM);
  if (isnan(v.tg_live)) {
    g.textRight(40, row, fmt::NO_DATA, theme::DIM);
  } else {
    const fmt::Str sp = fmt::speed(v.tg_live);
    const int len = (int)strlen(sp.s);
    const uint8_t role = v.activity == Activity::STUCK ? (uint8_t)theme::WARN
                         : v.tg_live > 0               ? (uint8_t)theme::DECODE
                                                       : (uint8_t)theme::DIM;
    g.big(40 - len * 2, row, sp.s, role);
  }
}

// Row 7: run/wait + contextual sub-status packed into cols 2..24, and the
// 1-row 60-sample pixel-bar speed trend on cols 26..45. The 2× hero state
// word above already names the activity, so the stuck timer ("no tok 1m14s")
// is the only sub-status that needs its own room here; it is WARN-coloured so
// the stuck hook stays visible. Shrunk from 2 rows to 1 to free a row for the
// Streams box (owner decision, option B).
void activityDetail(Grid& g, int row, const View& v) {
  boxRow(g, row, theme::BOX2);
  constexpr int LEFT_END = 25;  // run/wait + sub-status live in cols 2..24

  Writer w(g, row, CONTENT_COL, LEFT_END);
  if (v.activity == Activity::STUCK) {
    w.put("no tok ", theme::WARN, ATTR_BOLD).put(fmt::durWhole(v.stuck_s), theme::WARN, ATTR_BOLD);
    if (!isnan(v.gpu_power_w)) {
      char pw[16];
      snprintf(pw, sizeof pw, "%ldW", lroundf(fmaxf(v.gpu_power_w, 0.0f)));
      w.put(SEP, theme::WARN, ATTR_BOLD).put(pw, theme::WARN, ATTR_BOLD);
    }
  } else {
    if (isnan(v.running) && isnan(v.waiting)) {
      w.put("run ", theme::LABEL).put(fmt::NO_DATA, theme::DIM);
    } else {
      w.put("run ", theme::LABEL);
      if (isnan(v.running)) {
        w.put(fmt::NO_DATA, theme::DIM);
      } else {
        char run[20];
        if (isnan(v.max_batch)) snprintf(run, sizeof run, "%.0f", v.running);
        else snprintf(run, sizeof run, "%.0f/%.0f", v.running, v.max_batch);
        w.put(run, v.running > 0 ? theme::VALUE : theme::DIM, v.running > 0 ? ATTR_BOLD : ATTR_NONE);
      }
      w.put(SEP, theme::DIM).put("wait ", theme::LABEL);
      if (isnan(v.waiting)) {
        w.put(fmt::NO_DATA, theme::DIM);
      } else {
        w.put(fmt::count(v.waiting), v.waiting > 0 ? theme::WARN : theme::DIM,
              v.waiting > 0 ? ATTR_BOLD : ATTR_NONE);
      }
    }
    if (!isnan(v.prefilling_s)) {
      w.put(SEP, theme::DIM).put("prefill ", theme::PREFILL).put(fmt::durWhole(v.prefilling_s), theme::PREFILL);
    } else if (v.activity == Activity::QUEUED) {
      w.put(SEP, theme::DIM).put("queued", theme::LABEL);
    }
  }

  static_assert(20 * PIXBARS_PER_CELL == RING_LEN, "one bar per sample");
  sparkline(g, 26, row, 1, 20, v.tg_hist, theme::DECODE);
}

// Compact since-boot secondary line for the Throughput box top edge, shown
// once the clock is set (so the 2× totals read Today and since-boot would
// otherwise vanish). Uses fmt::total and "-" for a missing value (the cell()
// dash pattern) so the 7-char "no data" never spills into the notch.
void throughputBootLine(const View& v, char* out, size_t n) {
  const fmt::Str ts = fmt::total(v.tokens_boot);
  const fmt::Str rs = fmt::total(v.reqs_boot);
  const char* tok = isnan(v.tokens_boot) ? "-" : ts.s;
  const char* req = isnan(v.reqs_boot) ? "-" : rs.s;
  snprintf(out, n, "boot %s tok%s%s req", tok, SEP, req);
}

// Rows 10–11: 2× primary totals (Today when NTP clock is set, else Since boot).
// The 2× glyphs span both rows. Shrunk from 3 content rows to 2 to free a row
// for the Streams box (owner decision, option B); the since-boot secondary
// line yields to the box top edge, which also carries the "clock not set"
// note while the clock is unset.
void throughputTotals(Grid& g, int row, const View& v) {
  boxRow(g, row, theme::BOX3);
  boxRow(g, row + 1, theme::BOX3);

  const float tok_hi = v.has_today ? v.tokens_today : v.tokens_boot;
  const float req_hi = v.has_today ? v.reqs_today : v.reqs_boot;

  if (v.has_today) {
    g.text(CONTENT_COL, row, "Today", theme::LABEL);
  } else {
    g.text(CONTENT_COL, row, "Since", theme::LABEL);
    g.text(CONTENT_COL, row + 1, "boot", theme::LABEL);
  }

  if (isnan(tok_hi) && isnan(req_hi)) {
    g.text(10, row, fmt::NO_DATA, theme::DIM);
  } else {
    g.text(20, row, "tok", theme::DIM);
    if (isnan(tok_hi)) {
      g.textRight(19, row, fmt::NO_DATA, theme::DIM);
    } else {
      const fmt::Str ts = fmt::total(tok_hi);
      g.big(19 - (int)strlen(ts.s) * 2, row, ts.s, tok_hi > 0 ? theme::DECODE : theme::DIM);
    }

    g.text(42, row, "req", theme::DIM);
    if (isnan(req_hi)) {
      g.textRight(41, row, fmt::NO_DATA, theme::DIM);
    } else {
      const fmt::Str rs = fmt::total(req_hi);
      g.big(41 - (int)strlen(rs.s) * 2, row, rs.s, req_hi > 0 ? theme::VALUE : theme::DIM);
    }
  }

}

// Right-aligned stream cells must never show a bare "no data": two adjacent
// cells would touch and read "no datano data" (7-wide each). "-" fits every
// column gap. fmt:: itself is left alone (SPEC.md §5).
const char* cell(const char* s, float v) { return isnan(v) ? "-" : s; }

void streamRow(Grid& g, int row, const StreamView& s) {
  // Columns (absolute): id 3 · state 6 · ctx ends 22 · tokens ends 29 ·
  // TTFT ends 36 · TG ends 44.
  boxRow(g, row, theme::BOX3);
  char id[4];
  snprintf(id, sizeof id, "%u", s.id);
  g.text(3, row, id, theme::VALUE);

  const char* state = nullptr;
  uint8_t role = theme::DIM;
  switch (s.state) {
    case StreamState::DECODING: state = "decoding"; role = theme::GOOD; break;
    case StreamState::PREFILL: state = "prefill"; role = theme::WARN; break;
    case StreamState::IDLE: state = "idle"; role = theme::DIM; break;
    case StreamState::DONE: state = "done"; role = theme::LABEL; break;
    case StreamState::NO_DATA: break;
  }
  if (state) g.text(6, row, state, role);

  g.textRight(22, row, cell(fmt::pct(s.ctx_pct), s.ctx_pct), valueRole(s.ctx_pct, fillRole(s.ctx_pct)));
  g.textRight(29, row, cell(fmt::tokens(s.tokens), s.tokens), valueRole(s.tokens, theme::VALUE));

  if (s.state == StreamState::IDLE) return;  // nothing to measure
  const bool ttft = !isnan(s.ttft_s), tg = !isnan(s.tg);
  if (!ttft && !tg) {
    g.text(31, row, fmt::NO_DATA, theme::DIM);  // one "no data" spans both
    return;
  }
  g.textRight(36, row, cell(fmt::durShort(s.ttft_s), s.ttft_s), valueRole(s.ttft_s, theme::VALUE));
  g.textRight(44, row, cell(fmt::rate(s.tg), s.tg), valueRole(s.tg, theme::DECODE));
}

}  // namespace

// Layout (SPEC.md §7.1), four btop boxes in 20 rows (owner decision, option B:
// a small Streams table is kept on the overview beside the PR#3 features):
//   0–3   Header box (chrome)
//   4–8   Activity: 2× state + 2× live tok/s, run/wait + sub-status + 1-row sparkline
//   9–12  Throughput: 2× today (or since boot) tokens & requests; the top edge
//         carries the compact since-boot line once the clock is set, else
//         "clock not set"
//   13–16 Streams: column labels in the top edge, 2 stream rows
//   17–19 Engine: KV bar; the compact GPU health badge rides its top edge; bottom edge is the footer
void overview(Grid& g, const View& v) {
  g.clear();
  chrome(g, v);

  // Activity (box 2): top 4, hero 5-6 (2x), detail 7, bottom 8.
  char span[12];
  spanLabel(span, sizeof span, v.ring_span_s);
  boxTop(g, 4, theme::BOX2, "Activity", span);
  activityHero(g, 5, v);
  activityDetail(g, 7, v);
  boxBottom(g, 8, theme::BOX2);

  // Throughput (box 3): top 9, 2x totals 10-11, bottom 12. Its top edge keeps
  // PR#3's "clock not set" label while the clock is unset; once the clock is
  // set the 2x totals read Today, so the edge carries the compact since-boot
  // line instead (the two never collide).
  char boot_line[40];
  const char* tp_right = "clock not set";
  if (v.has_today) {
    throughputBootLine(v, boot_line, sizeof boot_line);
    tp_right = boot_line;
  }
  boxTop(g, 9, theme::BOX3, "Throughput", tp_right, theme::DIM);
  throughputTotals(g, 10, v);
  boxBottom(g, 12, theme::BOX3);

  // Streams (box 3): top 13 (column labels in the edge), rows 14-15, bottom 16.
  const uint8_t str_box = theme::BOX3;
  boxTop(g, 13, str_box, "Streams");
  g.textRight(22, 13, "ctx", theme::DIM);
  g.textRight(29, 13, "tokens", theme::DIM);
  g.textRight(36, 13, "TTFT", theme::DIM);
  g.textRight(44, 13, "TG", theme::DIM);
  for (int r = 14; r <= 15; r++) boxRow(g, r, str_box);
  if (v.n_streams == 0) g.text(3, 14, fmt::NO_DATA, theme::DIM);
  for (int i = 0; i < v.n_streams && i < 2; i++) streamRow(g, 14 + i, v.streams[i]);
  boxBottom(g, 16, str_box);

  // Engine (box 4): top 17 carries the compact GPU health badge (right-aligned,
  // clear of the "Engine" title); KV 18; bottom = footer 19.
  const uint8_t eng_box = theme::BOX4;
  char health_badge[36];
  const uint8_t badge_role = overviewHealthBadge(v.health, health_badge, sizeof health_badge);
  boxTop(g, 17, eng_box, "Engine", health_badge[0] ? health_badge : nullptr, badge_role);

  // Row 18: KV cache (peak lives on Graphs, giving the bar room to breathe).
  boxRow(g, 18, eng_box);
  if (!noDataRow(g, 18, {v.kv_pct, v.kv_tokens}, "KV  ")) {
    const fmt::Str now = fmt::pct(v.kv_pct);
    char tok[2 * sizeof(fmt::Str)] = "";
    if (!isnan(v.kv_tokens) && !isnan(v.kv_capacity))
      snprintf(tok, sizeof tok, "%s/%s", fmt::tokens(v.kv_tokens).s, fmt::tokens(v.kv_capacity).s);
    const int text = 4 + utf8Columns(now.s) + 1 + 2 +
                     (tok[0] ? utf8Columns(tok) + 4 : utf8Columns(fmt::NO_DATA));
    int bar_w = CONTENT_END - CONTENT_COL - text;
    bar_w = bar_w < 3 ? 3 : bar_w > 22 ? 22 : bar_w;

    Writer w(g, 18, CONTENT_COL);
    w.put("KV  ", theme::LABEL).put(now, fillRole(v.kv_pct)).put(" ", theme::BG);
    bar(g, w.col(), 18, bar_w, v.kv_pct, fillRole(v.kv_pct));
    w.to(w.col() + bar_w).put("  ", theme::BG);
    if (tok[0]) w.put(tok, theme::VALUE).put(" tok", theme::DIM);
    else w.put(fmt::NO_DATA, theme::DIM);
  }

  footer(g, v, "tap: graphs", eng_box);
}

}  // namespace pages
