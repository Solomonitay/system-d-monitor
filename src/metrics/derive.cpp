// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "derive.h"

#include <stdio.h>
#include <string.h>

namespace {

// Generated tokens including in-flight ones. TensorFold's
// generation_tokens_total only counts finished requests, so use the
// running-included completion counter where the build has one, else add the
// live streams' gauge (SPEC.md §5, open question 1).
double genLive(const Sample& s, Engine e) {
  if (e == Engine::TENSORFOLD) {
    if (s.has(F_GEN_LIVE)) return s.get(F_GEN_LIVE);
    double running = s.has(F_GEN_RUNNING) ? s.get(F_GEN_RUNNING) : 0.0;
    return s.get(F_GEN_TOKENS) + running;
  }
  return s.get(F_GEN_TOKENS);
}

// Δa/Δb, or NaN when b didn't advance (or either is missing).
float ratio(float da, float db) { return (db > 0 && da >= 0) ? da / db : NAN; }

float kvPct(const Sample& s) {
  if (s.has(F_KV_POOL)) return s.get(F_KV_POOL) * 100.0f;
  float m = NAN;
  for (const StreamSample& st : s.streams)
    if (st.present && !isnan(st.kv) && (isnan(m) || st.kv > m)) m = st.kv;
  return isnan(m) ? NAN : m * 100.0f;
}

// Tokens of finished requests, to pair with the prefill/decode time sums
// (which also only move when a request finishes). vLLM's prompt/generation
// totals move as the engine works, so use its per-request histogram sums.
float reqPrompt(const Sample& s) {
  return s.has(F_REQ_PROMPT) ? s.get(F_REQ_PROMPT) : s.get(F_PROMPT_TOKENS);
}
// Prompt tokens the engine actually prefilled, for PP. Cache hits take no
// prefill time, so counting them inflates the rate (a 51K prompt with 50K
// cached, 0.69 s of prefill: 1,217 tok/s, not 73,749). vLLM reports the
// computed tokens per finished request. TensorFold's cached counter is
// finish-timed like its prompt total, so subtract it; vLLM's is counted at
// admission, so it can't be paired with the finish-timed sums.
float prefillTokens(const Sample& s, Engine e) {
  if (s.has(F_REQ_COMPUTED)) return s.get(F_REQ_COMPUTED);
  if (e == Engine::TENSORFOLD && s.has(F_CACHED_TOKENS)) return s.get(F_PROMPT_TOKENS) - s.get(F_CACHED_TOKENS);
  return reqPrompt(s);
}
float reqGen(const Sample& s) { return s.has(F_REQ_GEN) ? s.get(F_REQ_GEN) : s.get(F_GEN_TOKENS); }

// Finished request count: e2e histogram count is exported by both vLLM and
// TensorFold; fall back to request_success_total / tensorfold_health:requests_total.
float finishedReqs(const Sample& s) {
  if (s.has(F_E2E_COUNT)) return s.get(F_E2E_COUNT);
  if (s.has(F_REQ_FINISHED)) return s.get(F_REQ_FINISHED);
  return NAN;
}

bool wentDown(const Sample& cur, const Sample& prev, Field f) {
  return cur.has(f) && prev.has(f) && cur.get(f) < prev.get(f);
}

StreamState toState(StreamPhase p) {
  switch (p) {
    case StreamPhase::IDLE: return StreamState::IDLE;
    case StreamPhase::PREFILLING: return StreamState::PREFILL;
    case StreamPhase::DECODING: return StreamState::DECODING;
    default: return StreamState::NO_DATA;
  }
}

// A request holds the slot: prefill or decode, or, when the server doesn't
// export the phase, cache in use.
bool streamActive(const StreamView& r) {
  return r.state == StreamState::PREFILL || r.state == StreamState::DECODING ||
         (r.state == StreamState::NO_DATA && r.ctx_pct > 0);
}

}  // namespace

const Sample& Deriver::at(int i) const {
  return win_[(head_ - n_ + i + WINDOW) % WINDOW];
}

int Deriver::liveStreams(StreamView rows[MAX_STREAMS], float ctx_window) const {
  if (n_ == 0) return 0;
  const Sample& cur = at(n_ - 1);
  const Sample* prev = n_ >= 2 ? &at(n_ - 2) : nullptr;
  const float dt = prev ? (cur.t_ms - prev->t_ms) / 1000.0f : 0;
  int n = 0;
  for (int i = 0; i < SAMPLE_STREAMS && n < MAX_STREAMS; i++) {
    const StreamSample& st = cur.streams[i];
    if (!st.present) continue;
    StreamView r;
    r.id = (uint8_t)i;
    r.state = toState(st.phase);
    r.ctx_pct = isnan(st.kv) ? NAN : st.kv * 100.0f;
    r.tokens = st.kv * ctx_window;
    r.ttft_s = st.ttft_s;
    // Per-stream TG while the same request keeps the slot.
    if (prev && dt > 0) {
      const StreamSample& b = prev->streams[i];
      if (st.phase == StreamPhase::DECODING && b.present && st.start_s == b.start_s)
        r.tg = ratio(st.gen_tokens - b.gen_tokens, dt);
    }
    rows[n++] = r;
  }
  return n;
}

void Deriver::pushRings(float tg, float pp, float kv) {
  if (!rings_init_) {
    for (int i = 0; i < RING_LEN; i++) tg_ring_[i] = pp_ring_[i] = kv_ring_[i] = NAN;
    rings_init_ = true;
  }
  tg_ring_[ring_head_] = tg;
  pp_ring_[ring_head_] = pp;
  kv_ring_[ring_head_] = kv;
  ring_head_ = (ring_head_ + 1) % RING_LEN;
}

bool Deriver::onSample(const Sample& s, const Identity& id, const ServerInfo& info, int32_t local_day) {
  const bool was_resuming = resuming_;
  id_ = id;
  info_ = info;
  ever_ok_ = true;
  last_ok_ms_ = s.t_ms;
  failures_ = 0;
  reason_[0] = '\0';
  resuming_ = false;

  bool restart = false;
  const Sample* prev = n_ > 0 ? &at(n_ - 1) : has_resume_ref_ ? &resume_ref_ : nullptr;
  has_resume_ref_ = false;
  if (prev) {
    restart = wentDown(s, *prev, F_PROMPT_TOKENS) || wentDown(s, *prev, F_GEN_TOKENS) ||
              wentDown(s, *prev, F_GEN_LIVE) || wentDown(s, *prev, F_TTFT_COUNT) ||
              wentDown(s, *prev, F_E2E_COUNT) || wentDown(s, *prev, F_REQ_FINISHED);
  }
  if (restart) {  // new baseline: rates restart from scratch, gap in the rings
    n_ = 0;
    tg_peak_ = NAN;  // the server's counters reset, so do its peak and average
    tg_sum_ = 0;
    tg_busy_polls_ = 0;
    restarted_ = true;
    restart_ms_ = s.t_ms;
    tracking_progress_ = false;
    last_gen_progress_ = NAN;
    last_tg_live_ = NAN;
    last_running_ = NAN;
    stuck_tracking_ = false;
    for (int i = 0; i < SAMPLE_STREAMS; i++) was_active_[i] = lingering_[i] = false;
  }

  // Local calendar day rollover for "today" throughput totals (NTP clock).
  bool crossed_day = false;
  if (local_day >= 0) {
    if (last_day_ < 0) {
      last_day_ = local_day;
    } else if (local_day != last_day_) {
      tokens_today_ = 0;
      reqs_today_ = 0;
      last_day_ = local_day;
      crossed_day = true;
    }
  }

  // Accumulate generated tokens and finished requests via monotonic high-water
  // marks so server restarts don't wipe or spike totals and gauge jitter can't
  // double-count.
  if (id.engine != Engine::UNKNOWN) {
    const double cur_gen = genLive(s, id.engine);
    if (!isnan(cur_gen)) {
      if (!has_tok_total_) {
        has_tok_total_ = true;
        last_gen_mark_ = cur_gen;
      } else if (restart) {
        last_gen_mark_ = cur_gen;
      } else if (cur_gen > last_gen_mark_) {
        const double d = cur_gen - last_gen_mark_;
        tokens_boot_ += d;
        if (!(crossed_day && was_resuming)) tokens_today_ += d;
        last_gen_mark_ = cur_gen;
      }
    }
    const double cur_req = finishedReqs(s);
    if (!isnan(cur_req)) {
      if (!has_req_total_) {
        has_req_total_ = true;
        last_req_mark_ = cur_req;
      } else if (restart) {
        last_req_mark_ = cur_req;
      } else if (cur_req > last_req_mark_) {
        const double d = cur_req - last_req_mark_;
        reqs_boot_ += d;
        if (!(crossed_day && was_resuming)) reqs_today_ += d;
        last_req_mark_ = cur_req;
      }
    }
  }

  win_[head_] = s;
  head_ = (head_ + 1) % WINDOW;
  if (n_ < WINDOW) n_++;

  // Track token progress while requests are running for stuck detection.
  // Never uses GPU utilization; requires an exported generated-token counter.
  const double cur_gen_live = genLive(s, id.engine);
  const float running_now = s.get(F_RUNNING);
  if (id.engine != Engine::UNKNOWN && !isnan(running_now) && running_now > 0 && !isnan(cur_gen_live)) {
    if (!tracking_progress_) {
      tracking_progress_ = true;
      last_gen_progress_ = cur_gen_live;
      last_progress_ms_ = s.t_ms;
    } else if (cur_gen_live > last_gen_progress_) {
      last_gen_progress_ = cur_gen_live;
      last_progress_ms_ = s.t_ms;
    }
  } else {
    tracking_progress_ = false;
    last_gen_progress_ = NAN;
  }

  float tg = NAN, pp = NAN;
  const bool per_request = id.engine != Engine::UNKNOWN;
  if (n_ >= 2) {
    const Sample& prev = at(n_ - 2);
    const float dt = (s.t_ms - prev.t_ms) / 1000.0f;
    if (dt > 0) {
      tg = ratio(genLive(s, id.engine) - genLive(prev, id.engine), dt);
      pp = ratio(s.get(F_PROMPT_TOKENS) - prev.get(F_PROMPT_TOKENS), dt);
    }
    const float pp_eng = ratio(prefillTokens(s, id.engine) - prefillTokens(prev, id.engine),
                               s.get(F_PREFILL_S) - prev.get(F_PREFILL_S));
    if (!isnan(pp_eng)) last_pp_eng_ = pp_eng;
    if (per_request) pp = isnan(pp_eng) ? (isnan(pp) ? NAN : 0.0f) : pp_eng;
  }
  // Prefilling: a request is running, nothing has been generated since the
  // last poll, and its KV cache is in use (SPEC.md §5).
  if (tg > 0) {  // avg and max cover generating polls only, so they appear together
    if (isnan(tg_peak_) || tg > tg_peak_) tg_peak_ = tg;  // idle polls don't count, or the average would mostly measure idle time
    tg_sum_ += tg;
    tg_busy_polls_++;
  }
  const bool prefilling = per_request && s.get(F_RUNNING) > 0 && tg == 0 && kvPct(s) > 0;
  if (prefilling && !prefilling_) prefill_since_ms_ = s.t_ms;
  prefilling_ = prefilling;
  last_tg_live_ = tg;
  last_running_ = s.get(F_RUNNING);
  updateStuck(s.t_ms);
  pushRings(tg, pp, kvPct(s));

  // Streams: remember each slot's last active row; when its request ends,
  // start the linger timer (fill() shows the remembered row until it runs out).
  StreamView rows[MAX_STREAMS];
  const int nrows = liveStreams(rows, info.context_length);
  bool seen[SAMPLE_STREAMS] = {};
  for (int k = 0; k < nrows; k++) {
    const int i = rows[k].id;
    seen[i] = true;
    if (streamActive(rows[k])) {
      last_active_[i] = rows[k];
      was_active_[i] = true;
      lingering_[i] = false;
    } else if (was_active_[i]) {
      was_active_[i] = false;
      lingering_[i] = true;
      ended_ms_[i] = s.t_ms;
    }
  }
  for (int i = 0; i < SAMPLE_STREAMS; i++)
    if (!seen[i]) was_active_[i] = lingering_[i] = false;  // slot no longer reported
  return restart;
}

void Deriver::onResume() {
  if (n_ > 0) {
    resume_ref_ = at(n_ - 1);
    has_resume_ref_ = true;
  }
  n_ = 0;
  if (rings_init_) pushRings(NAN, NAN, NAN);
  prefilling_ = false;
  tracking_progress_ = false;
  last_gen_progress_ = NAN;
  last_tg_live_ = NAN;
  last_running_ = NAN;
  stuck_tracking_ = false;
  for (int i = 0; i < SAMPLE_STREAMS; i++) was_active_[i] = lingering_[i] = false;
  resuming_ = true;
}

void Deriver::onFailure(uint32_t t_ms, const char* reason) {
  (void)t_ms;
  resuming_ = false;
  failures_++;
  stuck_tracking_ = false;
  strncpy(reason_, reason ? reason : "error", sizeof reason_ - 1);
  reason_[sizeof reason_ - 1] = '\0';
  pushRings(NAN, NAN, NAN);
}

void Deriver::setHealthConfig(bool enabled, const HealthThresholds& thresh) {
  health_enabled_ = enabled;
  health_thresh_ = thresh;
  if (!enabled) stuck_tracking_ = false;
}

void Deriver::onHealthSample(const HealthSample& hs) {
  health_sample_ = hs;
  health_ever_ok_ = true;
  health_last_ok_ms_ = hs.t_ms;
  health_failures_ = 0;
  health_error_[0] = '\0';
  updateStuck(hs.t_ms);
}

void Deriver::onHealthFailure(uint32_t t_ms, const char* reason) {
  (void)t_ms;
  health_failures_++;
  strncpy(health_error_, reason ? reason : "error", sizeof health_error_ - 1);
  health_error_[sizeof health_error_ - 1] = '\0';
  if (health_failures_ >= 3) stuck_tracking_ = false;
}

void Deriver::updateStuck(uint32_t now_ms) {
  // Hung engine signal on DGX Spark: high GPU utilization (~95%) while GPU die
  // power drops to idle-like levels (16–27 W) and running requests produce 0 tok/s.
  const bool match =
      health_enabled_ && health_ever_ok_ && health_failures_ < 3 && health_thresh_.stuck_s > 0 &&
      failures_ == 0 && !resuming_ && n_ >= 2 &&
      !isnan(last_running_) && last_running_ > 0.0f &&
      !isnan(last_tg_live_) && last_tg_live_ == 0.0f &&
      !isnan(health_sample_.gpu_util_pct) && health_sample_.gpu_util_pct >= health_thresh_.stuck_util_pct &&
      !isnan(health_sample_.gpu_power_w) && health_sample_.gpu_power_w <= health_thresh_.stuck_power_w;
  if (match) {
    if (!stuck_tracking_) {
      stuck_tracking_ = true;
      stuck_since_ms_ = now_ms;
    }
  } else {
    stuck_tracking_ = false;
  }
}

void Deriver::fill(View& out, uint32_t now_ms, uint32_t poll_ms, WifiLink link,
                   uint32_t retry_ms, int32_t local_day) const {
  // Start from a fresh View so nothing from the previous poll lingers; the
  // header belongs to the caller.
  View v;
  memcpy(v.clock, out.clock, sizeof v.clock);
  memcpy(v.server, out.server, sizeof v.server);
  memcpy(v.server_ip, out.server_ip, sizeof v.server_ip);
  memcpy(v.ip, out.ip, sizeof v.ip);
  v.wifi_bars = out.wifi_bars;
  v.server_index = out.server_index;
  v.server_count = out.server_count;
  v.ring_span_s = (uint16_t)(RING_LEN * poll_ms / 1000);

  // Identity and model
  snprintf(v.engine, sizeof v.engine, "%s", engineName(id_.engine));
  const char* model = info_.model[0] ? info_.model : (n_ ? at(n_ - 1).model_name : "");
  snprintf(v.model, sizeof v.model, "%s", model);

  // Rings, oldest first
  if (rings_init_) {
    for (int i = 0; i < RING_LEN; i++) {
      int k = (ring_head_ + i) % RING_LEN;
      v.tg_hist[i] = tg_ring_[k];
      v.pp_hist[i] = pp_ring_[k];
      v.kv_hist[i] = kv_ring_[k];
    }
  }

  if (n_ > 0) {
    const Sample& cur = at(n_ - 1);
    const Engine e = id_.engine;

    if (n_ >= 2) {
      const Sample& prev = at(n_ - 2);
      const float dt = (cur.t_ms - prev.t_ms) / 1000.0f;
      if (dt > 0) {
        v.tg_live = ratio(genLive(cur, e) - genLive(prev, e), dt);
        v.pp_live = ratio(cur.get(F_PROMPT_TOKENS) - prev.get(F_PROMPT_TOKENS), dt);
      }
      v.tg_eng = ratio(reqGen(cur) - reqGen(prev), cur.get(F_DECODE_S) - prev.get(F_DECODE_S));
      v.pp_eng = ratio(prefillTokens(cur, e) - prefillTokens(prev, e),
                       cur.get(F_PREFILL_S) - prev.get(F_PREFILL_S));
      v.ttft_live = ratio(cur.get(F_TTFT_SUM) - prev.get(F_TTFT_SUM),
                          cur.get(F_TTFT_COUNT) - prev.get(F_TTFT_COUNT));

      const Sample& first = at(0);
      const float span = (cur.t_ms - first.t_ms) / 1000.0f;
      if (span > 0) v.pp_avg = ratio(cur.get(F_PROMPT_TOKENS) - first.get(F_PROMPT_TOKENS), span);
    }

    v.tg_max = tg_peak_;
    v.tg_avg = tg_busy_polls_ ? (float)(tg_sum_ / tg_busy_polls_) : NAN;
    v.pp_per_request = e != Engine::UNKNOWN;
    v.pp_last = last_pp_eng_;
    if (prefilling_) v.prefilling_s = (now_ms - prefill_since_ms_) / 1000.0f;

    v.running = cur.get(F_RUNNING);
    v.waiting = cur.get(F_WAITING);
    v.max_batch = info_.max_batch;

    v.ctx_window = info_.context_length;
    v.kv_pct = kvPct(cur);
    v.kv_capacity = cur.has(F_KV_POOL_TOKENS) ? cur.get(F_KV_POOL_TOKENS) : v.ctx_window;
    v.kv_tokens = v.kv_pct / 100.0f * v.kv_capacity;

    // Streams: one row per slot the server reports, in slot order. A slot
    // whose request just ended shows its last active row, marked done.
    StreamView rows[MAX_STREAMS];
    const int n = liveStreams(rows, v.ctx_window);
    for (int k = 0; k < n; k++) {
      const int i = rows[k].id;
      if (!streamActive(rows[k]) && lingering_[i] && now_ms - ended_ms_[i] < STREAM_LINGER_MS) {
        rows[k] = last_active_[i];
        rows[k].state = StreamState::DONE;
      }
    }
    for (int i = 0; i < MAX_STREAMS; i++) v.streams[i] = i < n ? rows[i] : StreamView{};
    v.n_streams = (uint8_t)n;

    const float ttft_n = cur.get(F_TTFT_COUNT), e2e_n = cur.get(F_E2E_COUNT);
    v.ttft_cum = ttft_n > 0 ? cur.get(F_TTFT_SUM) / ttft_n : NAN;
    v.lat_cum = e2e_n > 0 ? cur.get(F_E2E_SUM) / e2e_n : NAN;
    v.n_requests = ttft_n;
    v.mtp_accepted = cur.get(F_ACCEPTED_TOKENS);
    v.mtp_drafted = cur.get(F_DRAFT_TOKENS);
    v.mtp_pct = v.mtp_drafted > 0 ? v.mtp_accepted / v.mtp_drafted * 100.0f : NAN;
    const float prompt = cur.get(F_PROMPT_TOKENS);
    v.cache_hit_pct = (cur.has(F_CACHED_TOKENS) && prompt > 0)
                          ? cur.get(F_CACHED_TOKENS) / prompt * 100.0f : NAN;
  }

  // Throughput totals (today + since boot), preserved across server switches
  // and server restarts; "today" is populated only once NTP has set the clock.
  const bool clock_ok = (local_day >= 0) || (last_day_ >= 0);
  const bool day_changed = (local_day >= 0 && last_day_ >= 0 && local_day != last_day_);
  v.has_today = clock_ok;
  if (id_.engine != Engine::UNKNOWN) {
    if (has_tok_total_) {
      v.tokens_boot = (float)tokens_boot_;
      v.tokens_today = clock_ok ? (day_changed ? 0.0f : (float)tokens_today_) : NAN;
    }
    if (has_req_total_) {
      v.reqs_boot = (float)reqs_boot_;
      v.reqs_today = clock_ok ? (day_changed ? 0.0f : (float)reqs_today_) : NAN;
    }
  }

  // Stuck condition: requests running with zero token progress for STUCK_AFTER_S
  // across at least two samples (never from GPU utilization).
  const bool stuck = n_ >= 2 && tracking_progress_ && stuck_after_s_ > 0 && !info_.warming &&
                     !isnan(v.running) && v.running > 0 && !(v.tg_live > 0) &&
                     (uint32_t)(now_ms - last_progress_ms_) >= stuck_after_s_ * 1000u;

  // State and footer (SPEC.md §8)
  const float ago = (now_ms - last_ok_ms_) / 1000.0f;
  const unsigned retry_s = (retry_ms + 999) / 1000;
  const char* dot = " \xC2\xB7 ";
  if (link == WifiLink::JOINING) {  // just booted: not an error yet (user request)
    v.state = ServerState::CONNECTING;
    snprintf(v.status, sizeof v.status, "wifi connecting\xE2\x80\xA6");
  } else if (link == WifiLink::CANT_JOIN) {
    v.state = ServerState::NO_WIFI;
    snprintf(v.status, sizeof v.status, "check SSID / password");
  } else if (link == WifiLink::LOST) {
    v.state = ServerState::NO_WIFI;
    snprintf(v.status, sizeof v.status, "wifi lost%sretry", dot);
  } else if ((!ever_ok_ || resuming_) && failures_ < 3) {  // first poll pending (user request)
    v.state = ServerState::CONNECTING;
    snprintf(v.status, sizeof v.status, "connecting\xE2\x80\xA6");
  } else if (failures_ >= 3) {
    v.prefilling_s = NAN;
    v.state = ServerState::DOWN;
    snprintf(v.status, sizeof v.status, "%.20s%sretry %us", reason_, dot, retry_s);
  } else if (id_.engine == Engine::UNKNOWN) {
    v.state = ServerState::UNKNOWN;
    snprintf(v.status, sizeof v.status, "not TensorFold or vLLM");
  } else if (now_ms - last_ok_ms_ > 3 * poll_ms) {
    v.state = ServerState::STALE;
    char reason[sizeof reason_ + 4] = "";
    if (reason_[0]) snprintf(reason, sizeof reason, "%s%s", dot, reason_);
    snprintf(v.status, sizeof v.status, "stale %.0fs%.*s", ago, (int)(sizeof v.status - 12), reason);
  } else if (restarted_ && now_ms - restart_ms_ < RESTART_SHOW_MS) {
    v.state = ServerState::RESTART;
    snprintf(v.status, sizeof v.status, "restarted %us ago", (unsigned)((now_ms - restart_ms_) / 1000));
  } else {
    const bool busy = v.running > 0 || v.waiting > 0;
    v.state = info_.warming ? ServerState::WARMING
              : stuck       ? ServerState::STUCK
              : busy        ? ServerState::BUSY
                            : ServerState::IDLE;
    snprintf(v.status, sizeof v.status, "poll %us%sok %.1fs ago", (unsigned)(poll_ms / 1000), dot, ago);
  }

  // Prominent live activity state (SPEC.md §5, §7.1): only populated when the
  // server is reachable and identified as an engine.
  if (v.state == ServerState::IDLE || v.state == ServerState::BUSY ||
      v.state == ServerState::WARMING || v.state == ServerState::STUCK ||
      v.state == ServerState::RESTART) {
    if (isnan(v.running)) {
      v.activity = (!isnan(v.waiting) && v.waiting > 0) ? Activity::QUEUED : Activity::NO_DATA;
    } else if (v.running > 0) {
      if (stuck && v.state != ServerState::RESTART) {
        v.activity = Activity::STUCK;
        v.stuck_s = (uint32_t)(now_ms - last_progress_ms_) / 1000.0f;
        v.prefilling_s = NAN;
      } else if (!isnan(v.tg_live) && v.tg_live > 0) {
        v.activity = Activity::GENERATING;
      } else {
        bool any_dec = false;
        for (int i = 0; i < v.n_streams; i++)
          if (v.streams[i].state == StreamState::DECODING) any_dec = true;
        v.activity = (isnan(v.tg_live) && any_dec) ? Activity::GENERATING : Activity::PREFILLING;
      }
    } else if (!isnan(v.waiting) && v.waiting > 0) {
      v.activity = Activity::QUEUED;
    } else {
      v.activity = Activity::IDLE;
    }
  }

  // Optional GPU & machine health (from nv-monitor /metrics)
  v.health.enabled = health_enabled_;
  v.health.thresh = health_thresh_;
  if (health_enabled_) {
    const uint32_t stale_ms = poll_ms * 3 > 10000u ? poll_ms * 3 : 10000u;
    // now_ms is read before the lock, so the poller may have stored a slightly
    // later time: a negative age counts as 0, not as ~49 days.
    const int32_t age_ms = (int32_t)(now_ms - health_last_ok_ms_) > 0 ? (int32_t)(now_ms - health_last_ok_ms_) : 0;
    const bool fresh = health_ever_ok_ && health_failures_ < 3 && (uint32_t)age_ms <= stale_ms;
    v.health.ok = fresh;
    v.health.stale = health_ever_ok_ && !fresh;
    if (!fresh && health_error_[0]) {
      strncpy(v.health.error, health_error_, sizeof v.health.error - 1);
      v.health.error[sizeof v.health.error - 1] = '\0';
    }
    if (health_ever_ok_) {
      const HealthSample& hs = health_sample_;
      snprintf(v.health.gpu_name, sizeof v.health.gpu_name, "%s", hs.gpu_name);
      v.health.gpu_temp_c = hs.gpu_temp_c;
      v.health.gpu_power_w = hs.gpu_power_w;
      v.health.gpu_util_pct = hs.gpu_util_pct;
      v.health.gpu_clock_mhz = hs.gpu_clock_mhz;
      v.health.gpu_mem_used_b = hs.gpu_mem_used_b;
      v.health.gpu_mem_total_b = hs.gpu_mem_total_b;
      if (!isnan(hs.gpu_mem_used_b) && !isnan(hs.gpu_mem_total_b) && hs.gpu_mem_total_b > 0.0f)
        v.health.gpu_mem_pct = hs.gpu_mem_used_b / hs.gpu_mem_total_b * 100.0f;
      v.health.gpu_fan_pct = hs.gpu_fan_pct;
      v.health.gpu_temp_peak_30m = hs.gpu_temp_peak_30m;
      v.health.gpu_power_peak_30m = hs.gpu_power_peak_30m;
      v.health.has_throttle = hs.has_throttle;
      v.health.throttle_mask = hs.gpu_throttle_mask;

      v.health.zone_temp_c = hs.cpu_temp_c;
      v.health.zone_temp_peak_30m = hs.cpu_temp_peak_30m;
      v.health.nic_temp_c = hs.nic_temp_c;

      v.health.cpu_util_pct = hs.cpu_util_pct;
      v.health.cpu_freq_mhz = hs.cpu_freq_mhz;
      v.health.load_1m = hs.load_1m;

      v.health.mem_used_b = hs.mem_used_b;
      v.health.mem_total_b = hs.mem_total_b;
      if (!isnan(hs.mem_used_b) && !isnan(hs.mem_total_b) && hs.mem_total_b > 0.0f)
        v.health.mem_pct = hs.mem_used_b / hs.mem_total_b * 100.0f;
      v.health.mem_bufcache_b = hs.mem_bufcache_b;
      v.health.swap_used_b = hs.swap_used_b;
      v.health.swap_total_b = hs.swap_total_b;

      v.health.disk_used_b = hs.disk_used_b;
      v.health.disk_total_b = hs.disk_total_b;
      if (!isnan(hs.disk_used_b) && !isnan(hs.disk_total_b) && hs.disk_total_b > 0.0f)
        v.health.disk_pct = hs.disk_used_b / hs.disk_total_b * 100.0f;

      v.health.uptime_s = hs.uptime_s;
      v.health.age_s = age_ms / 1000.0f;

      const bool has_gpu = hs.gpu_count > 0 || !isnan(hs.gpu_temp_c) || !isnan(hs.gpu_util_pct);
      v.health.unified_mem = has_gpu && isnan(hs.gpu_mem_total_b) && !isnan(hs.mem_total_b);

      if (fresh && stuck_tracking_ && health_thresh_.stuck_s > 0 && (int32_t)(now_ms - stuck_since_ms_) >= 0) {
        const uint32_t held_ms = now_ms - stuck_since_ms_;
        if (held_ms >= (uint32_t)health_thresh_.stuck_s * 1000u) {
          v.health.stuck_hint = true;
          v.health.stuck_s = held_ms / 1000.0f;
        }
      }
    }
  }
  out = v;
}
