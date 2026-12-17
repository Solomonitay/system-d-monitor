// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "alerts.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fmt.h"

namespace alerts {

namespace {

// One temperature reading against the Health page's thresholds: 0 = fine,
// 1 = at or past warn, 2 = at or past crit (NaN reads as fine; a threshold
// of 0 or less is off, like the Health page's levelRole).
int tempLevel(float t, float warn, float crit) {
  if (isnan(t)) return 0;
  if (crit > 0.0f && t >= crit) return 2;
  if (warn > 0.0f && t >= warn) return 1;
  return 0;
}

// "<label> HOT <temp>C" in the band's text buffer (no degree sign).
void tempText(char* dst, size_t n, const char* label, float t) {
  snprintf(dst, n, "%s HOT %.0fC", label, t);
}

}  // namespace

Alert top(const View& v) {
  Alert a = {NONE, ""};

  // Rule 1: the server on screen is DOWN (SPEC.md §8): 3 consecutive failed
  // polls, no data getting through.
  if (v.state == ServerState::DOWN) {
    a.level = CRIT;
    strcpy(a.text, "SERVER DOWN");
    return a;
  }

  // Rule 2: a request is stuck — the deriver's STUCK state (requests running
  // with no token progress for STUCK_AFTER_S, SPEC.md §5); the same state
  // the header state and the overview activity show.
  if (v.state == ServerState::STUCK) {
    a.level = WARN;
    if (isnan(v.stuck_s)) strcpy(a.text, "REQUEST STUCK");
    else snprintf(a.text, sizeof a.text, "REQUEST STUCK %s", fmt::durWhole(v.stuck_s).s);
    return a;
  }

  // Rule 3: the GPU die or the hottest thermal zone is hot, on the Health
  // page's temperature thresholds (HEALTH_TEMP_* via HealthView::thresh,
  // shown only while the health poll is fresh). Past warn: WARN; past crit:
  // CRIT. The hotter reading wins (a CPU hotspot with a cooler GPU alerts
  // on the zone, like the overview badge's ZONE case); the GPU breaks ties.
  const HealthView& h = v.health;
  if (h.enabled && h.ok) {
    const int gpu = tempLevel(h.gpu_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c);
    const int zone = tempLevel(h.zone_temp_c, h.thresh.temp_warn_c, h.thresh.temp_crit_c);
    if (gpu > 0 || zone > 0) {
      const bool use_gpu = gpu >= zone;  // the hotter reading wins; the GPU breaks ties
      a.level = use_gpu ? (gpu >= 2 ? CRIT : WARN) : (zone >= 2 ? CRIT : WARN);
      if (use_gpu) tempText(a.text, sizeof a.text, "GPU", h.gpu_temp_c);
      else tempText(a.text, sizeof a.text, "ZONE", h.zone_temp_c);
      return a;
    }
  }

  return a;
}

Alert alertForTest(int n, const View& v) {
  // A synthetic rule the test picks, so the band's colour mapping can be
  // checked for levels no current rule produces.
  (void)v;
  if (n <= 0) return {NONE, ""};
  return {static_cast<uint8_t>(n), "TEST ALERT"};
}

}  // namespace alerts