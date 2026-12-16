// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "health_prom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prom.h"

namespace {

void addTo(float& dst, float v) { dst = isnan(dst) ? v : dst + v; }
void keepMax(float& dst, float v) { dst = (isnan(dst) || v > dst) ? v : dst; }

// Plausibility limits for untrusted values, so a bogus reply cannot overrun
// the page's fixed-width fields (3-digit 2x temperature, 4-digit 2x power).
bool tempOk(float v) { return v > 0.0f && v < 999.5f; }  // "%3.0f"
bool pctOk(float v) { return v >= 0.0f && v <= 100.0f; }
bool mhzOk(float v) { return v > 0.0f && v < 100000.0f; }
constexpr float MAX_POWER_W = 10000.0f;
void dropAbove(float& v, float max) { if (!(v < max)) v = NAN; }  // also drops a sum that overflowed to inf

}  // namespace

void HealthPromParser::feed(const char* data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    const char c = data[i];
    if (c == '\n') {
      if (overflow_) overlong_++;
      else parseLine(line_, len_);
      len_ = 0;
      overflow_ = false;
    } else if (!overflow_) {
      if (len_ + 1 < sizeof line_) line_[len_++] = c;
      else overflow_ = true;
    }
  }
}

void HealthPromParser::finish() {
  if (len_ && !overflow_) parseLine(line_, len_);
  len_ = 0;
  overflow_ = false;
  if (disk_root_total_ != disk_root_used_) s_.disk_total_b = s_.disk_used_b = NAN;
  dropAbove(s_.gpu_power_w, MAX_POWER_W);
  dropAbove(s_.gpu_power_peak_30m, MAX_POWER_W);
  dropAbove(s_.gpu_mem_total_b, INFINITY);
  dropAbove(s_.gpu_mem_used_b, INFINITY);
}

void HealthPromParser::parseLine(char* line, size_t n) {
  line[n] = '\0';
  if (n && line[n - 1] == '\r') line[--n] = '\0';
  char* p = line;
  while (*p == ' ' || *p == '\t') p++;
  if (*p == '\0' || *p == '#') return;
  lines_++;

  // name[{labels}] value [timestamp]
  char* name = p;
  while (*p && *p != '{' && *p != ' ' && *p != '\t') p++;
  char* labels = nullptr;
  if (*p == '{') {
    *p++ = '\0';
    labels = p;
    bool quoted = false;
    for (; *p; p++) {
      if (*p == '\\' && quoted && p[1]) { p++; continue; }
      if (*p == '"') quoted = !quoted;
      else if (*p == '}' && !quoted) break;
    }
    if (*p != '}') return;
    *p++ = '\0';
  } else if (*p) {
    *p++ = '\0';
  }
  while (*p == ' ' || *p == '\t') p++;
  char* end;
  const double value = strtod(p, &end);
  if (end == p) return;

  if (strncmp(name, "nv_", 3) != 0) return;
  const float v = (float)value;
  if (isnan(v) || isinf(v)) return;
  const char* suffix = name + 3;

  if (strcmp(suffix, "build_info") == 0) {
    s_.matched++;
  } else if (strcmp(suffix, "gpu_info") == 0) {
    s_.matched++;
    if (s_.gpu_count < 255) s_.gpu_count++;
    if (labels && !s_.gpu_name[0]) promLabel(labels, "name", s_.gpu_name, sizeof s_.gpu_name);
  } else if (strcmp(suffix, "gpu_temperature_celsius") == 0) {
    s_.matched++;
    if (tempOk(v)) keepMax(s_.gpu_temp_c, v);
  } else if (strcmp(suffix, "gpu_power_watts") == 0) {
    s_.matched++;
    if (v >= 0.0f) addTo(s_.gpu_power_w, v);
  } else if (strcmp(suffix, "gpu_utilization_percent") == 0) {
    s_.matched++;
    if (pctOk(v)) keepMax(s_.gpu_util_pct, v);
  } else if (strcmp(suffix, "gpu_clock_mhz") == 0) {
    char type[16];
    if (labels && promLabel(labels, "type", type, sizeof type) && strcmp(type, "graphics") == 0) {
      s_.matched++;
      if (mhzOk(v)) keepMax(s_.gpu_clock_mhz, v);
    }
  } else if (strcmp(suffix, "gpu_memory_total_bytes") == 0) {
    s_.matched++;
    if (v > 0.0f) addTo(s_.gpu_mem_total_b, v);
  } else if (strcmp(suffix, "gpu_memory_used_bytes") == 0) {
    s_.matched++;
    if (v >= 0.0f) addTo(s_.gpu_mem_used_b, v);
  } else if (strcmp(suffix, "gpu_fan_speed_percent") == 0) {
    s_.matched++;
    if (pctOk(v)) keepMax(s_.gpu_fan_pct, v);
  } else if (strcmp(suffix, "gpu_temperature_peak_30m_celsius") == 0) {
    s_.matched++;
    if (tempOk(v)) keepMax(s_.gpu_temp_peak_30m, v);
  } else if (strcmp(suffix, "gpu_power_peak_30m_watts") == 0) {
    s_.matched++;
    if (v >= 0.0f) addTo(s_.gpu_power_peak_30m, v);
  } else if (strcmp(suffix, "gpu_throttle_reasons") == 0) {
    s_.matched++;
    if (value >= 0.0 && value <= 4294967295.0) {  // out of range: the uint32_t cast would be UB
      s_.has_throttle = true;
      s_.gpu_throttle_mask |= (uint32_t)value;
    }
  } else if (strcmp(suffix, "cpu_temperature_celsius") == 0) {
    s_.matched++;
    if (tempOk(v)) s_.cpu_temp_c = v;  // 0 means no readable thermal_zone in nv-monitor
  } else if (strcmp(suffix, "cpu_temperature_peak_30m_celsius") == 0) {
    s_.matched++;
    if (tempOk(v)) s_.cpu_temp_peak_30m = v;
  } else if (strcmp(suffix, "nic_asic_temperature_celsius") == 0) {
    s_.matched++;
    if (tempOk(v)) s_.nic_temp_c = v;
  } else if (strcmp(suffix, "cpu_usage_percent") == 0) {
    char cpu[16];
    if (labels && promLabel(labels, "cpu", cpu, sizeof cpu) && strcmp(cpu, "overall") == 0) {
      s_.matched++;
      if (pctOk(v)) s_.cpu_util_pct = v;
    }
  } else if (strcmp(suffix, "cpu_frequency_mhz") == 0) {
    s_.matched++;
    if (mhzOk(v)) s_.cpu_freq_mhz = v;
  } else if (strcmp(suffix, "load_average") == 0) {
    char iv[8];
    if (labels && promLabel(labels, "interval", iv, sizeof iv) && strcmp(iv, "1m") == 0) {
      s_.matched++;
      if (v >= 0.0f && v < 10000.0f) s_.load_1m = v;
    }
  } else if (strcmp(suffix, "memory_total_bytes") == 0) {
    s_.matched++;
    if (v > 0.0f) s_.mem_total_b = v;
  } else if (strcmp(suffix, "memory_used_bytes") == 0) {
    s_.matched++;
    if (v >= 0.0f) s_.mem_used_b = v;
  } else if (strcmp(suffix, "memory_bufcache_bytes") == 0) {
    s_.matched++;
    if (v >= 0.0f) s_.mem_bufcache_b = v;
  } else if (strcmp(suffix, "swap_total_bytes") == 0) {
    s_.matched++;
    if (v >= 0.0f) s_.swap_total_b = v;
  } else if (strcmp(suffix, "swap_used_bytes") == 0) {
    s_.matched++;
    if (v >= 0.0f) s_.swap_used_b = v;
  } else if (strcmp(suffix, "disk_total_bytes") == 0 || strcmp(suffix, "disk_used_bytes") == 0) {
    char mp[32];
    if (!labels || !promLabel(labels, "mountpoint", mp, sizeof mp)) return;
    s_.matched++;
    const bool is_total = (suffix[5] == 't');
    const bool is_root = (strcmp(mp, "/") == 0);
    if (is_root) {
      if (is_total) {
        if (v > 0.0f) { s_.disk_total_b = v; disk_root_total_ = true; }
      } else {
        if (v >= 0.0f) { s_.disk_used_b = v; disk_root_used_ = true; }
      }
    } else {
      if (!disk_fallback_mount_[0]) snprintf(disk_fallback_mount_, sizeof disk_fallback_mount_, "%s", mp);
      if (strcmp(mp, disk_fallback_mount_) == 0) {
        if (is_total && !disk_root_total_ && v > 0.0f) s_.disk_total_b = v;
        if (!is_total && !disk_root_used_ && v >= 0.0f) s_.disk_used_b = v;
      }
    }
  } else if (strcmp(suffix, "uptime_seconds") == 0) {
    s_.matched++;
    if (v >= 0.0f) s_.uptime_s = v;
  }
}
