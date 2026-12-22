// SPDX-License-Identifier: MIT
#pragma once
#include <functional>
#include <string>

#include "fetch.h"
#include "metrics/derive.h"
#include "metrics/server_info.h"
#include "ui/view.h"

// What src/net/poller.cpp's task does for one server, without the RTOS: the same endpoints, the same
// Deriver, the same engine identification. I/O is injected so the host test can serve fixtures.
class MirrorPoller {
 public:
  using Getter = std::function<Reply(const std::string& path)>;  // path like "/metrics"
  // Seconds with running requests and no token progress before STUCK (the firmware's STUCK_AFTER_S; 0 = off).
  void setStuckAfterS(uint32_t s) { deriver_.setStuckAfterS(s); }

  // Optional nv-monitor health getter: the same /metrics endpoint on the health host, its own bearer
  // token. Null = no health endpoint (the badge stays off, as with health_host unset).
  MirrorPoller(Getter get, Getter health = nullptr, HealthThresholds thresh = {})
      : get_(std::move(get)), health_(std::move(health)), thresh_(thresh) {}

  // One poll at time now_ms (monotonic ms). Re-reads /health or /version every 30 s (and when the engine
  // changes, after a restart, and after 3 failures), /v1/models until it parses; then /metrics.
  // The health endpoint is polled on its own cadence (as src/net/poller.cpp's task does): every poll
  // while it answers, backed off 10 s after 3 consecutive failures; a reply that parses to nothing
  // counts as a failure ("not nv-monitor").
  void poll(uint32_t now_ms);

  // Everything the pages draw except the header (clock, server name, wifi), which the caller owns.
  // retry_ms 0. link is always WifiLink::UP.
  void snapshot(View& v, uint32_t now_ms, uint32_t poll_ms) const;

 private:
  Getter get_;
  Getter health_;  // null when no health_host is configured
  Deriver deriver_;
  ServerInfo info_;
  Engine engine_ = Engine::UNKNOWN;
  bool need_info_ = true, need_models_ = true;
  uint32_t last_info_ms_ = 0;
  uint32_t health_next_ms_ = 0;  // 0 = poll now; else the earliest next attempt (backoff)
  HealthThresholds thresh_;
};
