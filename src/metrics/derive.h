// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

#include "health_prom.h"
#include "sample.h"
#include "server_info.h"
#include "ui/view.h"

// Turns successive Samples into the View the pages draw (SPEC.md §5):
// rates from deltas between polls, first-vs-last window averages, 120 s
// rings, restart detection and the server state. Arduino-free.
class Deriver {
 public:
  static constexpr int WINDOW = 15;               // samples (~30 s at 2 s)
  static constexpr uint32_t RESTART_SHOW_MS = 30000;
  static constexpr uint32_t DEFAULT_STUCK_AFTER_S = 60;
  // A finished stream keeps its last active row, marked done, this long
  // (user request: rows vanished too quickly to read).
  static constexpr uint32_t STREAM_LINGER_MS = 10000;

  explicit Deriver(uint32_t stuck_after_s = DEFAULT_STUCK_AFTER_S) : stuck_after_s_(stuck_after_s) {}
  void setStuckAfterS(uint32_t s) { stuck_after_s_ = s; }

  // A successful /metrics poll. Returns true if it detected an engine
  // restart (a counter went down), so the caller can re-fetch info.
  bool onSample(const Sample& s, const Identity& id, const ServerInfo& info);

  // A failed poll: pushes a gap into the rings and counts towards DOWN.
  // paused: the server's word that it is down on purpose ("hold", "lease
  // flash"), or null / "". Where the latest failure has one, PAUSED shows
  // instead of DOWN.
  void onFailure(uint32_t t_ms, const char* reason, const char* paused = nullptr);

  // Polling resumes after a pause (only the server on screen is polled).
  // Keeps the rings and the TG peak/average, pushes a gap into the rings,
  // and empties the window so no rate spans the pause. The last sample is
  // kept to catch a restart that happened meanwhile. Until the next poll
  // the state reads CONNECTING ("connecting…").
  void onResume();

  // Fills everything except the header (clock, IP, Wi-Fi bars), which the
  // caller owns. retry_ms: time until the next attempt while failing.
  void fill(View& v, uint32_t now_ms, uint32_t poll_ms, WifiLink link, uint32_t retry_ms) const;

  int consecutiveFailures() const { return failures_; }

  // Optional per-server GPU & machine health (from nv-monitor /metrics).
  void setHealthConfig(bool enabled, const HealthThresholds& thresh);
  void onHealthSample(const HealthSample& hs);
  void onHealthFailure(uint32_t t_ms, const char* reason);
  int healthConsecutiveFailures() const { return health_failures_; }

 private:
  void updateStuck(uint32_t now_ms);
  const Sample& at(int i) const;  // 0 = oldest in window
  void pushRings(float tg, float pp, float kv);
  // Stream rows from the latest poll (and the one before, for TG), in slot
  // order; returns how many.
  int liveStreams(StreamView rows[MAX_STREAMS], float ctx_window) const;

  Sample win_[WINDOW];
  int n_ = 0, head_ = 0;  // head_ = next write slot
  float tg_ring_[RING_LEN], pp_ring_[RING_LEN], kv_ring_[RING_LEN];
  int ring_head_ = 0;
  bool rings_init_ = false;

  Identity id_;
  ServerInfo info_;
  bool ever_ok_ = false;
  uint32_t last_ok_ms_ = 0;
  int failures_ = 0;
  char reason_[24] = "";
  char paused_[24] = "";  // from the latest failed poll
  bool restarted_ = false;
  uint32_t restart_ms_ = 0;
  bool resuming_ = false;  // paused, no poll since
  bool has_resume_ref_ = false;
  Sample resume_ref_;  // last sample before the pause, for restart detection

  // Live TG since boot / the last restart: peak, and the sum + count of the
  // polls where it was generating (TG > 0), for the "since start" average.
  float tg_peak_ = NAN;
  double tg_sum_ = 0;
  uint32_t tg_busy_polls_ = 0;

  // Per slot: the last row while a request was active, and when it ended.
  StreamView last_active_[SAMPLE_STREAMS];
  bool was_active_[SAMPLE_STREAMS] = {};
  bool lingering_[SAMPLE_STREAMS] = {};
  uint32_t ended_ms_[SAMPLE_STREAMS] = {};
  float last_start_[SAMPLE_STREAMS] = {};  // which request last_active_ belongs to

  // The last first-token time any poll showed, and the engine and model it came
  // from: it stays between requests, until either changes or the server is down.
  float ttft_last_ = NAN;
  Engine ttft_engine_ = Engine::UNKNOWN;
  char ttft_model_[48] = "";

  // Per-request prefill (see View::pp_per_request)
  float last_pp_eng_ = NAN;
  bool prefilling_ = false;
  uint32_t prefill_since_ms_ = 0;

  // Stuck detection (token progress while running > 0; never GPU utilization).
  uint32_t stuck_after_s_ = DEFAULT_STUCK_AFTER_S;
  bool tracking_progress_ = false;
  double last_gen_progress_ = NAN;
  uint32_t last_progress_ms_ = 0;

  // Optional GPU & machine health (nv-monitor) + stuck-inference tracking
  bool health_enabled_ = false;
  HealthThresholds health_thresh_;
  bool health_ever_ok_ = false;
  uint32_t health_last_ok_ms_ = 0;
  int health_failures_ = 0;
  char health_error_[32] = "";
  HealthSample health_sample_;
  float last_tg_live_ = NAN;
  float last_running_ = NAN;
  bool stuck_tracking_ = false;
  uint32_t stuck_since_ms_ = 0;
};
