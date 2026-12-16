// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <math.h>
#include <stdint.h>

// Everything the pages draw, already derived (SPEC.md §5). The poller fills
// one of these per poll; pages only read it. NaN = no data. Arduino-free.

constexpr int RING_LEN = 60;  // 120 s at 2 s per sample
constexpr int MAX_STREAMS = 8;

enum class ServerState : uint8_t { IDLE, BUSY, WARMING, STUCK, RESTART, STALE, DOWN, NO_WIFI, UNKNOWN, CONNECTING };

// Prominent live activity state for the server on screen (SPEC.md §5, §7.1).
// NO_DATA when the server isn't reachable / identified or request gauges are absent.
enum class Activity : uint8_t { NO_DATA, IDLE, GENERATING, PREFILLING, QUEUED, STUCK };

// The board's own Wi-Fi link (net::link()). JOINING: first connection after
// boot, still within the grace period; CANT_JOIN: never connected after it
// (or no SSID configured); LOST: was connected, dropped.
enum class WifiLink : uint8_t { UP, JOINING, CANT_JOIN, LOST };

// DONE: the request just finished; the row keeps its last values for a few
// seconds (Deriver::STREAM_LINGER_MS) so it can still be read.
enum class StreamState : uint8_t { NO_DATA, IDLE, PREFILL, DECODING, DONE };

struct StreamView {
  uint8_t id = 0;
  StreamState state = StreamState::NO_DATA;
  float ctx_pct = NAN;
  float tokens = NAN;
  float ttft_s = NAN;
  float tg = NAN;  // tok/s
};

// Thresholds for GPU & machine health warning/critical colours and stuck hint.
// Defaults are tuned for DGX Spark (GB10) and overridable in include/config.h.
struct HealthThresholds {
  float temp_warn_c = 85.0f;
  float temp_crit_c = 95.0f;
  float power_warn_w = 90.0f;     // GPU die power draw (0 = off)
  float power_crit_w = 115.0f;    // GPU die power draw (0 = off)
  float mem_warn_pct = 80.0f;
  float mem_crit_pct = 92.0f;
  float cpu_warn_pct = 85.0f;
  float cpu_crit_pct = 95.0f;
  float disk_warn_pct = 80.0f;
  float disk_crit_pct = 90.0f;
  float stuck_util_pct = 80.0f;   // stuck hint: GPU util >= this
  float stuck_power_w = 30.0f;    // stuck hint: GPU power <= this (GPU W)
  uint16_t stuck_s = 15;          // sustained seconds with 0 tok/s (0 = off)
};

// Optional per-server GPU & machine health (from nv-monitor /metrics).
// enabled == false means no health_host configured: show nothing.
struct HealthView {
  bool enabled = false;
  bool ok = false;           // latest health poll succeeded and is fresh
  bool stale = false;        // had data before, now failing or overdue
  bool unified_mem = false;  // GPU present, NVML VRAM absent, system RAM present (GB10)
  bool has_throttle = false;
  uint32_t throttle_mask = 0;
  bool stuck_hint = false;   // high GPU util + low GPU W + running & 0 tok/s
  float stuck_s = NAN;

  char gpu_name[32] = "";
  char error[32] = "";

  float gpu_temp_c = NAN;
  float gpu_power_w = NAN;   // GPU die power draw, not wall power
  float gpu_util_pct = NAN;
  float gpu_clock_mhz = NAN;
  float gpu_mem_used_b = NAN;
  float gpu_mem_total_b = NAN;
  float gpu_mem_pct = NAN;
  float gpu_fan_pct = NAN;
  float gpu_temp_peak_30m = NAN;
  float gpu_power_peak_30m = NAN;

  float zone_temp_c = NAN;   // hottest thermal zone (CPU / SoC hotspot)
  float zone_temp_peak_30m = NAN;
  float nic_temp_c = NAN;

  float cpu_util_pct = NAN;
  float cpu_freq_mhz = NAN;
  float load_1m = NAN;

  float mem_used_b = NAN;
  float mem_total_b = NAN;
  float mem_pct = NAN;
  float mem_bufcache_b = NAN;
  float swap_used_b = NAN;
  float swap_total_b = NAN;

  float disk_used_b = NAN;
  float disk_total_b = NAN;
  float disk_pct = NAN;

  float uptime_s = NAN;
  float age_s = NAN;

  HealthThresholds thresh;
};

// Human-readable slowdown reason from an NVML clocksThrottleReasons bitmask,
// ignoring harmless GpuIdle (0x01) and ApplicationsClocksSetting (0x02).
// Returns nullptr when no active slowdown bit is set.
inline const char* healthThrottleLabel(uint32_t mask) {
  constexpr uint32_t HARMLESS = 0x01u | 0x02u;
  const uint32_t active = mask & ~HARMLESS;
  if (!active) return nullptr;
  if (active & 0x40u) return "HW thermal";
  if (active & 0x20u) return "SW thermal";
  if (active & 0x80u) return "HW power brake";
  if (active & 0x08u) return "HW slowdown";
  if (active & 0x04u) return "SW power cap";
  if (active & 0x10u) return "sync boost";
  return "throttled";
}

struct View {
  // Header (row 1)
  char clock[24] = "";    // "11-02-26 2:47:33 PM" (MM-DD-YY), empty until NTP
  char server[24] = "";     // server name, e.g. "gpu-box"
  char server_ip[16] = "";  // the address the poller resolved and connects to
  char ip[16] = "";         // the monitor's own IP (serial log only)
  int8_t wifi_bars = -1;  // 0–4, -1 = no link

  // Server rule (row 2)
  char engine[12] = "";   // "TensorFold", "vLLM", "???"
  char model[48] = "";
  ServerState state = ServerState::UNKNOWN;

  // Live activity & throughput
  Activity activity = Activity::NO_DATA;
  float stuck_s = NAN;       // seconds without token progress while STUCK, NaN otherwise
  // Optional hook for external GPU power telemetry (e.g. nv-monitor): when set
  // (not NaN) while STUCK, the overview annotates the stuck state with wattage.
  float gpu_power_w = NAN;

  // tg_avg / tg_max: live TG since the monitor started or the server last
  // restarted; the average covers only polls where it was generating.
  float tg_live = NAN, tg_avg = NAN, tg_eng = NAN;
  float tg_max = NAN;
  float pp_live = NAN, pp_avg = NAN, pp_eng = NAN;
  // Neither engine counts prompt tokens while prefilling (TensorFold: at
  // request end; vLLM: when the prefill completes), so a live prefill rate
  // isn't measurable (SPEC.md §5). In this mode the PP row shows the last
  // finished request's prefill speed and "prefilling Ns" while one runs, and
  // pp_hist holds per-request prefill speeds at completion.
  bool pp_per_request = false;
  float pp_last = NAN;        // last finished request: prompt ÷ prefill time
  float prefilling_s = NAN;   // seconds the current prefill has run, NaN = none
  float running = NAN, max_batch = NAN, waiting = NAN;

  // Cumulative work observed by this monitor: today (reset at local midnight
  // using NTP; NaN and has_today=false when the clock isn't set) and since boot.
  bool has_today = false;
  float tokens_today = NAN, reqs_today = NAN;
  float tokens_boot = NAN, reqs_boot = NAN;

  // Cache. kv_capacity: tokens behind 100 % (vLLM: KV pool size; TensorFold:
  // the context window, as its KV ratio is per stream). ctx_window sizes the
  // per-stream token counts.
  float kv_pct = NAN, kv_tokens = NAN, kv_capacity = NAN, ctx_window = NAN;

  // Streams
  StreamView streams[MAX_STREAMS];
  uint8_t n_streams = 0;

  // Averages
  float ttft_cum = NAN, ttft_live = NAN, lat_cum = NAN, n_requests = NAN;
  float mtp_pct = NAN, mtp_accepted = NAN, mtp_drafted = NAN;
  float cache_hit_pct = NAN;

  // 120 s rings, oldest first; NaN = gap (missed poll / restart).
  float tg_hist[RING_LEN];
  float pp_hist[RING_LEN];
  float kv_hist[RING_LEN];
  uint16_t ring_span_s = 120;  // RING_LEN × poll interval (shown as "120s" / "5m")

  // Footer rule (row 24): poll status or error reason, and which server of
  // how many is shown ("‹ 1/2 ›" when there's more than one).
  char status[40] = "";
  uint8_t server_index = 0;
  uint8_t server_count = 1;

  // Optional GPU & machine health (enabled == false → shows nothing).
  HealthView health;

  View() {
    for (int i = 0; i < RING_LEN; i++) tg_hist[i] = pp_hist[i] = kv_hist[i] = NAN;
  }
};
