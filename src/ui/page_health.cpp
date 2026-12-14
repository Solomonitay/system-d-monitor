// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// GPU & machine health page (SPEC.md §7.5). Four btop boxes in 20 rows,
// matching Overview's row rhythm:
//   0–3   header box (chrome)
//   4–10  GPU: 2× hero temp (°C) + power (GPU W), util bar + clk, thermal
//         zone / NIC / throttle, VRAM (discrete) or 30m peaks (unified)
//   11–16 Machine: CPU bar + load, RAM bar, cache / swap / freq, Disk bar
//   17–19 Status: alerts (stuck / throttle / crit / warn / error) or thresholds;
//         its bottom edge is the footer.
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
constexpr const char* DEG_C = "\xC2\xB0" "C";

uint8_t levelRole(float v, float warn, float crit) {
  if (isnan(v)) return theme::DIM;
  if (crit > 0.0f && v >= crit) return theme::BAD;
  if (warn > 0.0f && v >= warn) return theme::WARN;
  return theme::GOOD;
}

uint8_t powerRole(const HealthView& h) {
  if (isnan(h.gpu_power_w)) return theme::DIM;
  if (h.stuck_hint) return theme::STATE_BAD;
  return levelRole(h.gpu_power_w, h.thresh.power_warn_w, h.thresh.power_crit_w);
}

// Copies at most `cols` ASCII/UTF-8 columns into dst, ending with "…" if cut.
void clipTitle(char* dst, size_t n, const char* src, int cols) {
  if (utf8Columns(src) <= cols) {
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
    return;
  }
  const char* p = src;
  for (int i = 0; i < cols - 1 && utf8Next(p);) i++;
  size_t len = (size_t)(p - src);
  if (len > n - 4) len = n - 4;
  memcpy(dst, src, len);
  strcpy(dst + len, "\xE2\x80\xA6");
}

// "RAM   94.2G/128G  73.6% ████████████░░░░░" — dynamic bar width so worst-case
// values (e.g. 128.0G/128.0G 100.0%) always fit inside CONTENT_END.
void usageBarRow(Grid& g, int row, uint8_t box, const char* label, float used_b, float total_b,
                 float pct, float warn, float crit) {
  boxRow(g, row, box);
  Writer w(g, row, CONTENT_COL);
  w.put(label, theme::LABEL);
  if (isnan(total_b) || total_b <= 0.0f || isnan(used_b)) {
    w.put(fmt::NO_DATA, theme::DIM);
    return;
  }
  char ratio[2 * sizeof(fmt::Str)];
  snprintf(ratio, sizeof ratio, "%s/%s", fmt::bytes(used_b).s, fmt::bytes(total_b).s);
  const fmt::Str pstr = fmt::pct(pct);
  const uint8_t role = levelRole(pct, warn, crit);
  w.put(ratio, theme::VALUE).put("  ", theme::BG).put(pstr, role).put(" ", theme::BG);
  const int bar_w = CONTENT_END - w.col();
  if (bar_w >= 3) bar(g, w.col(), row, bar_w, pct, role);
}

// Rows 5–6: 2× hero GPU temperature (°C) on the left, GPU power (GPU W) on the right.
void gpuHero(Grid& g, int row, const HealthView& h) {
  boxRow(g, row, theme::BOX2);
  boxRow(g, row + 1, theme::BOX2);

  g.text(CONTENT_COL, row, "TEMP", theme::LABEL, ATTR_BOLD);
  g.text(CONTENT_COL, row + 1, "GPU", theme::DIM);
  if (isnan(h.gpu_temp_c)) {
    g.text(7, row, fmt::NO_DATA, theme::DIM);
  } else {
    char tbuf[8];
    snprintf(tbuf, sizeof tbuf, "%3.0f", h.gpu_temp_c);
    const uint8_t trole = levelRole(h.gpu_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c);
    g.big(7, row, tbuf, trole);
    g.text(14, row, DEG_C, theme::DIM);
  }

  g.text(21, row, "PWR", theme::LABEL, ATTR_BOLD);
  g.text(21, row + 1, "draw", theme::DIM);
  if (isnan(h.gpu_power_w)) {
    g.text(26, row, fmt::NO_DATA, theme::DIM);
  } else {
    char pbuf[8];
    if (h.gpu_power_w < 99.95f) snprintf(pbuf, sizeof pbuf, "%4.1f", h.gpu_power_w);
    else snprintf(pbuf, sizeof pbuf, "%4.0f", h.gpu_power_w);
    g.big(26, row, pbuf, powerRole(h));
    g.text(35, row, "GPU W", theme::DIM);
    if (h.stuck_hint) g.text(35, row + 1, "LOW W!", theme::STATE_BAD, ATTR_BOLD);
  }
}

void drawStatusRow(Grid& g, int row, const HealthView& h) {
  boxRow(g, row, theme::BOX4);
  Writer w(g, row, CONTENT_COL);
  if (!h.enabled) {
    w.put("health source disabled", theme::DIM);
    return;
  }
  if (!h.ok && !h.stale) {
    if (h.error[0]) {
      w.put("health: ", theme::STATE_BAD, ATTR_BOLD).put(h.error, theme::VALUE);
      if (strcmp(h.error, "http 401") == 0) w.put(SEP, theme::DIM).put("check token", theme::DIM);
    } else {
      w.put("waiting for nv-monitor\xE2\x80\xA6", theme::STATE_WAIT);
    }
    return;
  }
  if (h.stale) {
    char stale[32];
    snprintf(stale, sizeof stale, "health stale %.0fs", isnan(h.age_s) ? 0.0f : h.age_s);
    w.put(stale, theme::STATE_WAIT, ATTR_BOLD);
    if (h.error[0]) w.put(SEP, theme::DIM).put(h.error, theme::DIM);
    return;
  }
  if (h.stuck_hint) {
    char buf[48];
    snprintf(buf, sizeof buf, "util %.0f%%%s%.1f GPU W%s0 tok/s", h.gpu_util_pct, SEP, h.gpu_power_w, SEP);
    w.put("STUCK? ", theme::STATE_BAD, ATTR_BOLD).put(buf, theme::VALUE);
    return;
  }
  if (h.has_throttle) {
    if (const char* why = healthThrottleLabel(h.throttle_mask)) {
      w.put("THROTTLE: ", theme::STATE_BAD, ATTR_BOLD).put(why, theme::VALUE);
      if (!isnan(h.gpu_temp_c)) w.put(SEP, theme::DIM).put(fmt::temp(h.gpu_temp_c), levelRole(h.gpu_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c));
      return;
    }
  }

  // Collect threshold offenders (critical first, then warnings).
  struct Issue { const char* name; char val[16]; bool crit; };
  Issue issues[6];
  int n = 0;
  bool any_crit = false;
  auto add = [&](const char* name, float v, float warn, float crit, const char* formatted) {
    if (isnan(v) || n >= 6) return;
    if (crit > 0.0f && v >= crit) {
      issues[n++] = {name, "", true};
      snprintf(issues[n - 1].val, sizeof issues[0].val, "%s", formatted);
      any_crit = true;
    } else if (warn > 0.0f && v >= warn) {
      issues[n++] = {name, "", false};
      snprintf(issues[n - 1].val, sizeof issues[0].val, "%s", formatted);
    }
  };
  add("Zone", h.zone_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c, fmt::temp(h.zone_temp_c).s);
  add("GPU", h.gpu_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c, fmt::temp(h.gpu_temp_c).s);
  if (!isnan(h.gpu_power_w)) {
    char pw[16];
    snprintf(pw, sizeof pw, "%.0fW", h.gpu_power_w);
    add("PWR", h.gpu_power_w, h.thresh.power_warn_w, h.thresh.power_crit_w, pw);
  }
  add("VRAM", h.gpu_mem_pct, h.thresh.mem_warn_pct, h.thresh.mem_crit_pct, fmt::pct(h.gpu_mem_pct).s);
  add("RAM", h.mem_pct, h.thresh.mem_warn_pct, h.thresh.mem_crit_pct, fmt::pct(h.mem_pct).s);
  add("CPU", h.cpu_util_pct, h.thresh.cpu_warn_pct, h.thresh.cpu_crit_pct, fmt::pct(h.cpu_util_pct).s);
  add("Disk", h.disk_pct, h.thresh.disk_warn_pct, h.thresh.disk_crit_pct, fmt::pct(h.disk_pct).s);

  if (n > 0) {
    w.put(any_crit ? "CRIT: " : "WARN: ", any_crit ? theme::STATE_BAD : theme::STATE_WAIT, ATTR_BOLD);
    int shown = 0;
    for (int pass = 0; pass < 2; pass++) {
      const bool want_crit = (pass == 0);
      for (int i = 0; i < n && shown < 3; i++) {
        if (issues[i].crit != want_crit) continue;
        if (shown > 0) w.put(SEP, theme::DIM);
        w.put(issues[i].name, theme::LABEL).put(" ", theme::BG)
            .put(issues[i].val, issues[i].crit ? theme::BAD : theme::WARN);
        shown++;
      }
    }
    return;
  }

  // Nominal: show active temperature/power threshold reminder.
  char thr[40];
  if (h.thresh.power_warn_w > 0.0f) {
    snprintf(thr, sizeof thr, "warn %.0f%s/%.0fW%scrit %.0f%s", h.thresh.temp_warn_c, DEG_C,
             h.thresh.power_warn_w, SEP, h.thresh.temp_crit_c, DEG_C);
  } else {
    snprintf(thr, sizeof thr, "warn %.0f%s%scrit %.0f%s", h.thresh.temp_warn_c, DEG_C, SEP,
             h.thresh.temp_crit_c, DEG_C);
  }
  w.put("OK", theme::STATE_OK, ATTR_BOLD).put(SEP, theme::DIM).put(thr, theme::DIM);
}

}  // namespace

void health(Grid& g, const View& v) {
  g.clear();
  chrome(g, v);
  const HealthView& h = v.health;

  // Box 2: GPU (rows 4–10)
  const uint8_t gpu_box = theme::BOX2;
  char gpu_title[36] = "GPU";
  if (h.gpu_name[0]) {
    char short_name[24];
    clipTitle(short_name, sizeof short_name, h.gpu_name, 20);
    snprintf(gpu_title, sizeof gpu_title, "GPU%s%s", SEP, short_name);
  }
  const char* gpu_right = nullptr;
  uint8_t gpu_right_role = theme::DIM;
  if (!h.ok && h.error[0]) {
    gpu_right = h.error;
    gpu_right_role = h.stale ? theme::STATE_WAIT : theme::STATE_BAD;
  } else if (h.stuck_hint) {
    gpu_right = "STUCK?";
    gpu_right_role = theme::STATE_BAD;
  } else if (h.has_throttle && healthThrottleLabel(h.throttle_mask)) {
    gpu_right = "THROTTLE";
    gpu_right_role = theme::STATE_BAD;
  } else if (h.unified_mem) {
    gpu_right = "unified";
    gpu_right_role = theme::DIM;
  }
  boxTop(g, 4, gpu_box, gpu_title, gpu_right, gpu_right_role);
  gpuHero(g, 5, h);

  // Row 7: GPU utilization bar + graphics clock
  boxRow(g, 7, gpu_box);
  if (isnan(h.gpu_util_pct)) {
    Writer(g, 7, CONTENT_COL).put("Util  ", theme::LABEL).put(fmt::NO_DATA, theme::DIM);
  } else {
    const uint8_t urole = h.stuck_hint ? theme::STATE_WAIT : theme::DECODE;
    g.text(CONTENT_COL, 7, "Util", theme::LABEL);
    g.textRight(13, 7, fmt::pct(h.gpu_util_pct), urole);
    if (!isnan(h.gpu_clock_mhz)) {
      char clk[16];
      snprintf(clk, sizeof clk, "%.0f MHz", h.gpu_clock_mhz);
      const int clk_col = g.textRight(CONTENT_END, 7, clk, theme::DIM);
      const int bar_w = clk_col - 2 - 14;
      if (bar_w >= 3) bar(g, 14, 7, bar_w, h.gpu_util_pct, urole);
    } else {
      bar(g, 14, 7, CONTENT_END - 14, h.gpu_util_pct, urole);
    }
  }

  // Row 8: Hottest thermal zone + NIC ASIC temp + fan/throttle
  boxRow(g, 8, gpu_box);
  {
    Writer w(g, 8, CONTENT_COL);
    w.put("Zone  ", theme::LABEL)
        .put(fmt::temp(h.zone_temp_c), levelRole(h.zone_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c));
    if (!isnan(h.nic_temp_c)) {
      w.put(SEP, theme::DIM).put("NIC ", theme::LABEL)
          .put(fmt::temp(h.nic_temp_c), levelRole(h.nic_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c));
    }
    if (!isnan(h.gpu_fan_pct)) {
      char fan[12];
      snprintf(fan, sizeof fan, "%.0f%%", h.gpu_fan_pct);
      w.put(SEP, theme::DIM).put("Fan ", theme::LABEL).put(fan, theme::VALUE);
    }
    if (h.has_throttle) {
      if (const char* why = healthThrottleLabel(h.throttle_mask)) {
        w.put(SEP, theme::DIM).put(why, theme::STATE_BAD, ATTR_BOLD);
      } else if (isnan(h.nic_temp_c) && isnan(h.gpu_fan_pct)) {
        w.put(SEP, theme::DIM).put("throttle ok", theme::GOOD);
      }
    }
  }

  // Row 9: Discrete VRAM bar, OR 30m peaks on unified memory (DGX Spark GB10)
  if (!isnan(h.gpu_mem_total_b) && h.gpu_mem_total_b > 0.0f) {
    usageBarRow(g, 9, gpu_box, "VRAM  ", h.gpu_mem_used_b, h.gpu_mem_total_b, h.gpu_mem_pct,
                h.thresh.mem_warn_pct, h.thresh.mem_crit_pct);
  } else if (!isnan(h.gpu_temp_peak_30m) || !isnan(h.gpu_power_peak_30m) || !isnan(h.zone_temp_peak_30m)) {
    boxRow(g, 9, gpu_box);
    Writer w(g, 9, CONTENT_COL);
    w.put("30m   ", theme::LABEL).put("pk ", theme::DIM);
    bool any = false;
    if (!isnan(h.gpu_temp_peak_30m)) {
      w.put(fmt::temp(h.gpu_temp_peak_30m),
            levelRole(h.gpu_temp_peak_30m, h.thresh.temp_warn_c, h.thresh.temp_crit_c));
      any = true;
    }
    if (!isnan(h.gpu_power_peak_30m)) {
      char pw[16];
      snprintf(pw, sizeof pw, "%.1f GPU W", h.gpu_power_peak_30m);
      if (any) w.put(SEP, theme::DIM);
      w.put(pw, levelRole(h.gpu_power_peak_30m, h.thresh.power_warn_w, h.thresh.power_crit_w));
      any = true;
    }
    if (!isnan(h.zone_temp_peak_30m)) {
      if (any) w.put(SEP, theme::DIM);
      w.put("zone ", theme::LABEL)
          .put(fmt::temp(h.zone_temp_peak_30m),
               levelRole(h.zone_temp_peak_30m, h.thresh.temp_warn_c, h.thresh.temp_crit_c));
    }
  } else if (h.unified_mem) {
    boxRow(g, 9, gpu_box);
    Writer(g, 9, CONTENT_COL).put("VRAM  ", theme::LABEL).put("unified (shared system RAM)", theme::DIM);
  } else {
    boxRow(g, 9, gpu_box);
    Writer(g, 9, CONTENT_COL).put("VRAM  ", theme::LABEL).put(fmt::NO_DATA, theme::DIM);
  }
  boxBottom(g, 10, gpu_box);

  // Box 3: Machine (rows 11–16)
  const uint8_t host_box = theme::BOX3;
  char up_right[sizeof(fmt::Str) + 4] = "";
  if (!isnan(h.uptime_s)) snprintf(up_right, sizeof up_right, "up %s", fmt::uptime(h.uptime_s).s);
  boxTop(g, 11, host_box, "Machine", up_right[0] ? up_right : nullptr, theme::DIM);

  // Row 12: CPU % + bar + 1m load average
  boxRow(g, 12, host_box);
  if (isnan(h.cpu_util_pct)) {
    Writer(g, 12, CONTENT_COL).put("CPU   ", theme::LABEL).put(fmt::NO_DATA, theme::DIM);
  } else {
    const uint8_t crole = levelRole(h.cpu_util_pct, h.thresh.cpu_warn_pct, h.thresh.cpu_crit_pct);
    g.text(CONTENT_COL, 12, "CPU", theme::LABEL);
    g.textRight(13, 12, fmt::pct(h.cpu_util_pct), crole);
    if (!isnan(h.load_1m)) {
      char ld[20];
      snprintf(ld, sizeof ld, "load %.2f", h.load_1m);
      const int ld_col = g.textRight(CONTENT_END, 12, ld, theme::VALUE);
      g.text(ld_col, 12, "load", theme::LABEL);
      const int bar_w = ld_col - 2 - 14;
      if (bar_w >= 3) bar(g, 14, 12, bar_w, h.cpu_util_pct, crole);
    } else {
      bar(g, 14, 12, CONTENT_END - 14, h.cpu_util_pct, crole);
    }
  }

  // Row 13: System / unified RAM
  usageBarRow(g, 13, host_box, "RAM   ", h.mem_used_b, h.mem_total_b, h.mem_pct,
              h.thresh.mem_warn_pct, h.thresh.mem_crit_pct);

  // Row 14: Cache / swap / CPU frequency detail
  boxRow(g, 14, host_box);
  {
    Writer w(g, 14, 8);
    bool any = false;
    if (!isnan(h.mem_bufcache_b)) {
      w.put("cache ", theme::LABEL).put(fmt::bytes(h.mem_bufcache_b), theme::VALUE);
      any = true;
    }
    if (!isnan(h.swap_total_b) && h.swap_total_b > 0.0f && !isnan(h.swap_used_b)) {
      char sw[2 * sizeof(fmt::Str)];
      snprintf(sw, sizeof sw, "%s/%s", fmt::bytes(h.swap_used_b).s, fmt::bytes(h.swap_total_b).s);
      if (any) w.put(SEP, theme::DIM);
      w.put("swap ", theme::LABEL).put(sw, theme::VALUE);
      any = true;
    }
    if (!isnan(h.cpu_freq_mhz)) {
      char fq[16];
      if (h.cpu_freq_mhz >= 1000.0f) snprintf(fq, sizeof fq, "%.1f GHz", h.cpu_freq_mhz / 1000.0f);
      else snprintf(fq, sizeof fq, "%.0f MHz", h.cpu_freq_mhz);
      if (any) w.put(SEP, theme::DIM);
      w.put(fq, theme::DIM);
      any = true;
    }
    if (!any) w.put(fmt::NO_DATA, theme::DIM);
  }

  // Row 15: Root disk usage
  usageBarRow(g, 15, host_box, "Disk  ", h.disk_used_b, h.disk_total_b, h.disk_pct,
              h.thresh.disk_warn_pct, h.thresh.disk_crit_pct);
  boxBottom(g, 16, host_box);

  // Box 4: Status (rows 17–19); bottom edge is the footer
  boxTop(g, 17, theme::BOX4, "Status");
  drawStatusRow(g, 18, h);
  footer(g, v, "tap: overview", theme::BOX4);
}

}  // namespace pages
