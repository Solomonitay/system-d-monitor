// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "fmt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace fmt {

namespace {
Str noData() {
  Str r;
  strcpy(r.s, NO_DATA);
  return r;
}
}  // namespace

Str speed(float v) {
  if (missing(v)) return noData();
  Str r;
  float a = fabsf(v);
  if (a < 999.95f) {
    snprintf(r.s, sizeof r.s, "%.1f", v);
  } else if (a < 99999.5f) {
    long n = lroundf(v);
    snprintf(r.s, sizeof r.s, "%ld,%03ld", n / 1000, labs(n % 1000));
  } else if (a < 999500.0f) {
    snprintf(r.s, sizeof r.s, "%.0fK", v / 1e3f);
  } else {
    snprintf(r.s, sizeof r.s, "%.2fM", v / 1e6f);
  }
  return r;
}

Str rate(float v) {
  Str r = speed(v);
  if (!missing(v)) strncat(r.s, "/s", sizeof r.s - strlen(r.s) - 1);
  return r;
}

Str speedShort(float v) {
  if (missing(v)) return noData();
  Str r;
  float a = fabsf(v);
  if (a < 999.95f) snprintf(r.s, sizeof r.s, "%.1f", v);
  else if (a < 999950.0f) snprintf(r.s, sizeof r.s, "%.1fK", v / 1e3f);
  else snprintf(r.s, sizeof r.s, "%.1fM", v / 1e6f);
  return r;
}

Str pct(float v) {
  if (missing(v)) return noData();
  Str r;
  snprintf(r.s, sizeof r.s, "%.1f%%", v);
  return r;
}

Str tokens(float v) {
  if (missing(v)) return noData();
  Str r;
  float a = fabsf(v);
  if (a < 999.5f) snprintf(r.s, sizeof r.s, "%.0f", v);
  else if (a < 999500.0f) snprintf(r.s, sizeof r.s, "%.0fK", v / 1e3f);
  else snprintf(r.s, sizeof r.s, "%.1fM", v / 1e6f);
  return r;
}

Str total(float v) {
  if (missing(v) || isinf(v)) return noData();
  Str r;
  float a = fabsf(v);
  if (a < 999.5f) snprintf(r.s, sizeof r.s, "%.0f", v);
  else if (a < 9950.0f) snprintf(r.s, sizeof r.s, "%.1fK", v / 1e3f);
  else if (a < 999500.0f) snprintf(r.s, sizeof r.s, "%.0fK", v / 1e3f);
  else if (a < 99950000.0f) snprintf(r.s, sizeof r.s, "%.1fM", v / 1e6f);
  else if (a < 999500000.0f) snprintf(r.s, sizeof r.s, "%.0fM", v / 1e6f);
  else if (a < 99950000000.0f) snprintf(r.s, sizeof r.s, "%.1fB", v / 1e9f);
  else if (a < 999500000000.0f) snprintf(r.s, sizeof r.s, "%.0fB", v / 1e9f);
  else snprintf(r.s, sizeof r.s, ">999B");  // a bogus counter jump must not overflow the 2x hero
  return r;
}

Str dur(float s) {
  if (missing(s)) return noData();
  Str r;
  if (s < 0.9995f) snprintf(r.s, sizeof r.s, "%.0fms", s * 1e3f);
  else if (s < 9.995f) snprintf(r.s, sizeof r.s, "%.2fs", s);
  else snprintf(r.s, sizeof r.s, "%.1fs", s);
  return r;
}

Str durShort(float s) {
  if (missing(s)) return noData();
  Str r;
  if (s < 0.9995f) snprintf(r.s, sizeof r.s, "%.0fms", s * 1e3f);
  else snprintf(r.s, sizeof r.s, "%.1fs", s);
  return r;
}

Str durWhole(float s) {
  if (missing(s)) return noData();
  Str r;
  const long sec = lroundf(fmaxf(s, 0.0f));
  if (sec < 60) snprintf(r.s, sizeof r.s, "%lds", sec);
  else if (sec < 3600) snprintf(r.s, sizeof r.s, "%ldm%02lds", sec / 60, sec % 60);
  else snprintf(r.s, sizeof r.s, "%ldh%02ldm", sec / 3600, (sec % 3600) / 60);
  return r;
}

Str count(float v) {
  if (missing(v)) return noData();
  Str r;
  snprintf(r.s, sizeof r.s, "%.0f", v);
  return r;
}

Str bytes(float b) {
  if (missing(b)) return noData();
  Str r;
  constexpr float KiB = 1024.0f;
  constexpr float MiB = KiB * 1024.0f;
  constexpr float GiB = MiB * 1024.0f;
  constexpr float TiB = GiB * 1024.0f;
  if (b < 0.5f) strcpy(r.s, "0");
  else if (b < MiB) snprintf(r.s, sizeof r.s, "%.0fK", b / KiB);
  else if (b < GiB) snprintf(r.s, sizeof r.s, "%.0fM", b / MiB);
  else if (b < 99.95f * GiB) snprintf(r.s, sizeof r.s, "%.1fG", b / GiB);
  else if (b < 999.5f * GiB) snprintf(r.s, sizeof r.s, "%.0fG", b / GiB);
  else snprintf(r.s, sizeof r.s, "%.1fT", b / TiB);
  return r;
}

Str temp(float c) {
  if (missing(c)) return noData();
  Str r;
  snprintf(r.s, sizeof r.s, "%.0f\xC2\xB0" "C", c);
  return r;
}

Str uptime(float s) {
  if (missing(s) || s < 0.0f) return noData();
  Str r;
  unsigned long sec = (unsigned long)s;
  if (sec < 60) strcpy(r.s, "<1m");
  else if (sec < 3600) snprintf(r.s, sizeof r.s, "%lum", sec / 60);
  else if (sec < 86400) snprintf(r.s, sizeof r.s, "%luh%02lum", sec / 3600, (sec % 3600) / 60);
  else snprintf(r.s, sizeof r.s, "%lud%luh", sec / 86400, (sec % 86400) / 3600);
  return r;
}

}  // namespace fmt
