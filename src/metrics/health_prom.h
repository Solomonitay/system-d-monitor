// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>

// Streaming Prometheus parser for nv-monitor (/metrics, default port 9101;
// github.com/wentbackward/nv-monitor). Keeps one 512 B line at a time so the
// ~4 KB response never needs to be buffered. NaN = absent / not exported.
// Arduino-free.

struct HealthSample {
  uint32_t t_ms = 0;

  // GPU (multi-GPU: max temp/util/clock/fan, sum power/mem, OR throttle)
  char gpu_name[32] = "";
  uint8_t gpu_count = 0;
  float gpu_temp_c = NAN;          // nv_gpu_temperature_celsius
  float gpu_power_w = NAN;         // nv_gpu_power_watts (GPU die power, not wall)
  float gpu_util_pct = NAN;        // nv_gpu_utilization_percent
  float gpu_clock_mhz = NAN;       // nv_gpu_clock_mhz{type="graphics"}
  float gpu_mem_used_b = NAN;      // nv_gpu_memory_used_bytes (absent on GB10 unified mem)
  float gpu_mem_total_b = NAN;     // nv_gpu_memory_total_bytes (absent on GB10 unified mem)
  float gpu_fan_pct = NAN;         // nv_gpu_fan_speed_percent
  float gpu_temp_peak_30m = NAN;   // nv_gpu_temperature_peak_30m_celsius
  float gpu_power_peak_30m = NAN;  // nv_gpu_power_peak_30m_watts

  // Optional NVML clocksThrottleReasons bitmask (if exported)
  bool has_throttle = false;
  uint32_t gpu_throttle_mask = 0;

  // Thermal hotspots (DGX Spark CPU thermal zones can exceed GPU die temp)
  float cpu_temp_c = NAN;          // nv_cpu_temperature_celsius (hottest thermal_zone)
  float cpu_temp_peak_30m = NAN;   // nv_cpu_temperature_peak_30m_celsius
  float nic_temp_c = NAN;          // nv_nic_asic_temperature_celsius (ConnectX ASIC)

  // Host CPU, unified/system memory, disk, load, uptime
  float cpu_util_pct = NAN;        // nv_cpu_usage_percent{cpu="overall"}
  float cpu_freq_mhz = NAN;        // nv_cpu_frequency_mhz
  float load_1m = NAN;             // nv_load_average{interval="1m"}
  float mem_total_b = NAN;         // nv_memory_total_bytes
  float mem_used_b = NAN;          // nv_memory_used_bytes (HugePages-aware)
  float mem_bufcache_b = NAN;      // nv_memory_bufcache_bytes
  float swap_total_b = NAN;        // nv_swap_total_bytes
  float swap_used_b = NAN;         // nv_swap_used_bytes
  float disk_total_b = NAN;        // nv_disk_total_bytes (mountpoint="/" preferred)
  float disk_used_b = NAN;         // nv_disk_used_bytes  (mountpoint="/" preferred)
  float uptime_s = NAN;            // nv_uptime_seconds

  uint32_t matched = 0;            // recognised nv_* metric lines parsed
};

class HealthPromParser {
 public:
  explicit HealthPromParser(HealthSample& out) : s_(out) {}

  void feed(const char* data, size_t len);
  void finish();

  uint32_t lines() const { return lines_; }
  uint32_t recognised() const { return s_.matched; }
  uint32_t overlong() const { return overlong_; }

 private:
  void parseLine(char* line, size_t n);

  HealthSample& s_;
  char line_[512];
  size_t len_ = 0;
  bool overflow_ = false;
  uint32_t lines_ = 0, overlong_ = 0;
  bool disk_root_total_ = false;
  bool disk_root_used_ = false;
  char disk_fallback_mount_[32] = "";
};
