// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// Throughput page (local addition, 2026-12-16 owner decision): everything
// the Overview used to carry about rates and totals, off the Overview and
// onto its own page. Four btop boxes in 20 rows, the Health page's rhythm:
//   0–3   header box (chrome)
//   4–10 Live speed: 2× hero tok/s + 2-row 60-sample sparkline, TG avg/max,
//         PP, run/wait (the pre-#3 Overview's Throughput rows, minus KV)
//   11–15 Cumulative totals: 2× tokens & requests (Today when the NTP clock
//         is set, else Since boot)
//   16–18 KV cache: % with the wide dynamic bar and used/capacity tokens
//         (peak lives on Graphs)
//   19     footer (the Averages box's bottom edge)
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fmt.h"
#include "pages.h"
#include "widgets.h"

namespace pages {

using namespace widgets;

namespace {

constexpr const char* SEP = " \xC2\xB7 ";  // " · "

uint8_t valueRole(float v, uint8_t role) { return isnan(v) ? (uint8_t)theme::DIM : role; }

// SPEC.md §5: when every value in a row is missing, one "no data" replaces
// them all (after an optional leading label). Returns true if it did.
bool noDataRow(Grid& g, int row, const float* vs, int n, const char* label = nullptr,
               uint8_t label_role = theme::LABEL, uint8_t label_attr = ATTR_NONE) {
  for (int i = 0; i < n; i++)
    if (!isnan(vs[i])) return false;
  Writer w(g, row, CONTENT_COL);
  if (label) w.put(label, label_role, label_attr);
  w.put(fmt::NO_DATA, theme::DIM);
  return true;
}

// Rows 4–5: "TG <hero> tok/s" beside a 2-row 60-sample pixel-bar trend.
void speedHero(Grid& g, int row, const View& v) {
  boxRow(g, row, theme::BOX2);
  boxRow(g, row + 1, theme::BOX2);
  g.text(CONTENT_COL, row, "TG", theme::DECODE, ATTR_BOLD);
  if (isnan(v.tg_live)) {
    g.text(5, row, fmt::NO_DATA, theme::DIM);
  } else {
    char hero[sizeof(fmt::Str)];
    snprintf(hero, sizeof hero, "%5s", fmt::speed(v.tg_live).s);
    g.big(5, row, hero, theme::DECODE);
  }
  g.text(16, row, "tok/s", theme::DIM);
  g.text(17, row + 1, "live", theme::DIM);
  static_assert(20 * PIXBARS_PER_CELL == RING_LEN, "one bar per sample");
  sparkline(g, 22, row, 2, 20, v.tg_hist, theme::DECODE);
}

}  // namespace

void throughput(Grid& g, const View& v) {
  g.clear();
  chrome(g, v);

  // Live speed (box 2): top 4, hero 5–6, TG avg/max 7, PP 8, run/wait 9,
  // bottom 10.
  char span[12];
  if (v.ring_span_s <= 120 || v.ring_span_s % 60) snprintf(span, sizeof span, "%us", v.ring_span_s);
  else snprintf(span, sizeof span, "%um", v.ring_span_s / 60);
  boxTop(g, 4, theme::BOX2, "Throughput", span);
  speedHero(g, 5, v);

  boxRow(g, 7, theme::BOX2);
  {
    Writer w(g, 7, CONTENT_COL);
    w.put("TG ", theme::DECODE, ATTR_BOLD);
    if (isnan(v.tg_avg)) {
      w.put(fmt::NO_DATA, theme::DIM);
    } else {
      w.put("avg ", theme::LABEL).put(fmt::speed(v.tg_avg), theme::DECODE).put(SEP, theme::DIM);
      w.put("max ", theme::LABEL).put(fmt::speed(v.tg_max), valueRole(v.tg_max, theme::DECODE));
    }
  }

  boxRow(g, 8, theme::BOX2);
  if (v.pp_per_request) {
    // "PP last 3,354/s · prefilling 12s"
    Writer w(g, 8, CONTENT_COL);
    w.put("PP ", theme::PREFILL, ATTR_BOLD).put("last ", theme::LABEL);
    w.put(fmt::rate(v.pp_last), valueRole(v.pp_last, theme::PREFILL));
    if (!isnan(v.prefilling_s)) {
      char s[24];
      snprintf(s, sizeof s, "prefilling %.0fs", v.prefilling_s);
      w.put(SEP, theme::DIM).put(s, theme::WARN);
    }
  } else {
    const float vs[] = {v.pp_live, v.pp_avg};
    if (!noDataRow(g, 8, vs, 2, "PP ", theme::PREFILL, ATTR_BOLD)) {
      Writer(g, 8, CONTENT_COL)
          .put("PP ", theme::PREFILL, ATTR_BOLD)
          .put(fmt::rate(v.pp_live), valueRole(v.pp_live, theme::PREFILL))
          .put("  avg ", theme::LABEL)
          .put(fmt::speed(v.pp_avg), valueRole(v.pp_avg, theme::PREFILL));
    }
  }

  boxRow(g, 9, theme::BOX2);
  {
    Writer w(g, 9, CONTENT_COL);
    if (isnan(v.running)) {
      w.put("run ", theme::LABEL).put(fmt::NO_DATA, theme::DIM);
    } else {
      char run[24];
      if (isnan(v.max_batch)) snprintf(run, sizeof run, "%.0f", v.running);
      else snprintf(run, sizeof run, "%.0f/%.0f", v.running, v.max_batch);
      w.put("run ", theme::LABEL).put(run, theme::VALUE).put(SEP, theme::DIM);
      w.put("wait ", theme::LABEL).put(fmt::count(v.waiting), valueRole(v.waiting, theme::VALUE));
    }
  }
  boxBottom(g, 10, theme::BOX2);

  // Cumulative totals (box 3): top 11 carries the clock note (PR #11's
  // handling, moved here): once the clock is set the 2× totals read Today;
  // while the clock is unset they read Since boot and the edge explains it.
  // Rows 12–13 are the 2× glyphs; the bottom edge keeps the compact since-boot
  // line the Overview's Throughput edge used to carry (PR #11's data), so
  // Today and since-boot never vanish.
  boxTop(g, 11, theme::BOX3, "Cumulative", v.has_today ? "today" : "clock not set");
  boxRow(g, 12, theme::BOX3);
  boxRow(g, 13, theme::BOX3);
  {
    const float tok_hi = v.has_today ? v.tokens_today : v.tokens_boot;
    const float req_hi = v.has_today ? v.reqs_today : v.reqs_boot;

    if (v.has_today) {
      g.text(CONTENT_COL, 12, "Today", theme::LABEL);
    } else {
      g.text(CONTENT_COL, 12, "Since", theme::LABEL);
      g.text(CONTENT_COL, 13, "boot", theme::LABEL);
    }

    if (isnan(tok_hi) && isnan(req_hi)) {
      g.text(10, 12, fmt::NO_DATA, theme::DIM);
    } else {
      g.text(20, 12, "tok", theme::DIM);
      if (isnan(tok_hi)) {
        g.textRight(19, 12, fmt::NO_DATA, theme::DIM);
      } else {
        const fmt::Str ts = fmt::total(tok_hi);
        g.big(19 - (int)strlen(ts.s) * 2, 12, ts.s, tok_hi > 0 ? theme::DECODE : theme::DIM);
      }

      g.text(42, 12, "req", theme::DIM);
      if (isnan(req_hi)) {
        g.textRight(41, 12, fmt::NO_DATA, theme::DIM);
      } else {
        const fmt::Str rs = fmt::total(req_hi);
        g.big(41 - (int)strlen(rs.s) * 2, 12, rs.s, req_hi > 0 ? theme::VALUE : theme::DIM);
      }
    }
  }
  // The bottom edge keeps the compact since-boot line (PR #11's data): once
  // the clock is set the 2× totals read Today, so the edge carries the boot
  // totals; while the clock is unset it stays plain and the top note above
  // explains the Since-boot totals. Missing values show "-" (the cell() dash
  // pattern), never the 7-char "no data" spilling into the edge.
  if (v.has_today) {
    char boot_line[40];
    const fmt::Str ts = fmt::total(v.tokens_boot);
    const fmt::Str rs = fmt::total(v.reqs_boot);
    snprintf(boot_line, sizeof boot_line, "boot %s tok \xC2\xB7 %s req", isnan(v.tokens_boot) ? "-" : ts.s,
             isnan(v.reqs_boot) ? "-" : rs.s);
    boxBottom(g, 14, theme::BOX3, boot_line);
  } else {
    boxBottom(g, 14, theme::BOX3);
  }

  // KV cache (box 4): top 15, the bar on row 16, bottom 18; the footer is row
  // 19. (Row 17 is a blank box row, as btop boxes often carry.) KV is freed
  // when a request ends, so the live value is usually 0; the peak is the
  // highest reading in the history window (the KV graph's, RING_LEN polls), so
  // a request that just finished still shows how full it got.
  const uint8_t eng_box = theme::BOX4;
  boxTop(g, 15, eng_box, "KV cache");

  boxRow(g, 16, eng_box);
  {
    float peak = NAN;
    for (int i = 0; i < RING_LEN; i++)
      if (!isnan(v.kv_hist[i]) && (isnan(peak) || v.kv_hist[i] > peak)) peak = v.kv_hist[i];
    const fmt::Str now = fmt::pct(v.kv_pct), pk = fmt::pct(peak);
    char tok[2 * sizeof(fmt::Str)] = "";
    if (!isnan(v.kv_tokens) && !isnan(v.kv_capacity))
      snprintf(tok, sizeof tok, "%s/%s", fmt::tokens(v.kv_tokens).s, fmt::tokens(v.kv_capacity).s);
    // The bar takes whatever is left, so worst-case values (100.0%, 1.0M/1.0M) fit.
    const int text = 3 + utf8Columns(now.s) + 1 + (isnan(peak) ? 0 : 3 + 5 + utf8Columns(pk.s)) + 3 +
                     (tok[0] ? utf8Columns(tok) + 4 : utf8Columns(fmt::NO_DATA));
    int bar_w = CONTENT_END - CONTENT_COL - text;
    bar_w = bar_w < 3 ? 3 : bar_w > 22 ? 22 : bar_w;

    Writer w(g, 16, CONTENT_COL);
    w.put("KV ", theme::LABEL).put(now, fillRole(v.kv_pct)).put(" ", theme::BG);
    bar(g, w.col(), 16, bar_w, v.kv_pct, fillRole(v.kv_pct));
    w.to(w.col() + bar_w);
    if (!isnan(peak)) w.put(SEP, theme::DIM).put("peak ", theme::LABEL).put(pk, fillRole(peak));
    w.put(SEP, theme::DIM);
    if (tok[0]) w.put(tok, theme::VALUE).put(" tok", theme::DIM);
    else w.put(fmt::NO_DATA, theme::DIM);
  }
  boxRow(g, 17, eng_box);
  boxBottom(g, 18, eng_box);
  footer(g, v, "tap: overview", eng_box);
}

}  // namespace pages