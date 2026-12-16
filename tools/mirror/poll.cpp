// SPDX-License-Identifier: MIT

#include "poll.h"

#include "metrics/prom.h"

namespace {
constexpr uint32_t INFO_EVERY_MS = 30000;
}  // namespace

void MirrorPoller::poll(uint32_t now_ms) {
  // Engine facts: TensorFold has /health, vLLM has /version (its /health is an
  // empty 200). Until the engine is known, try both.
  if (need_info_ || now_ms - last_info_ms_ >= INFO_EVERY_MS) {
    bool ok = false;
    if (engine_ != Engine::VLLM) {
      Reply r = get_("/health");
      ok = r.ok() && parseHealth(r.body.c_str(), r.body.size(), info_);
    }
    if (!ok && engine_ != Engine::TENSORFOLD) {
      Reply r = get_("/version");
      ok = r.ok() && parseVersion(r.body.c_str(), r.body.size(), info_);
    }
    need_info_ = !ok;
    last_info_ms_ = now_ms;
  }
  if (need_models_) {
    Reply r = get_("/v1/models");
    need_models_ = !(r.ok() && parseModels(r.body.c_str(), r.body.size(), info_));
  }

  Sample s;
  PromParser parser(s);
  Reply r = get_("/metrics");
  parser.feed(r.body.c_str(), r.body.size());
  parser.finish();
  s.t_ms = now_ms;

  if (r.ok()) {
    Identity id = identify(s, r.server.c_str(), info_);
    if (id.engine != engine_ && id.engine != Engine::UNKNOWN) {
      engine_ = id.engine;  // re-read the engine's own info endpoint
      need_info_ = true;
    }
    if (deriver_.onSample(s, id, info_)) need_models_ = need_info_ = true;
  } else {
    std::string why = describeReply(r);
    deriver_.onFailure(now_ms, why.c_str());
    if (deriver_.consecutiveFailures() >= 3) need_models_ = need_info_ = true;
  }
}

void MirrorPoller::snapshot(View& v, uint32_t now_ms, uint32_t poll_ms) const {
  deriver_.fill(v, now_ms, poll_ms, WifiLink::UP, 0);
}