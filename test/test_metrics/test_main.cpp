// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// /metrics parsing, /health + /v1/models, engine identification (SPEC.md
// §4) and the derivation into a View (§5), against the dgx042 capture.
#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "gfx/grid.h"
#include "metrics/derive.h"
#include "metrics/health_prom.h"
#include "metrics/prom.h"
#include "metrics/server_info.h"
#include "net/http_get.h"
#include "ui/alerts.h"
#include "ui/pages.h"

static std::string readFixtureIn(const char* dir, const char* name) {
  std::string rel = std::string("test/fixtures/") + dir + "/" + name;
  FILE* f = fopen(rel.c_str(), "rb");
  if (!f) {  // fall back to a path relative to this source file
    std::string here = __FILE__;
    rel = here.substr(0, here.rfind('/')) + "/../fixtures/" + dir + "/" + name;
    f = fopen(rel.c_str(), "rb");
  }
  TEST_ASSERT_NOT_NULL_MESSAGE(f, name);
  std::string s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}
static std::string readFixture(const char* name) { return readFixtureIn("tensorfold-1.1.8-idle", name); }
static std::string readVllm(const char* name) { return readFixtureIn("vllm-0.33.0rc1-idle", name); }

static Sample parse(const std::string& body, size_t chunk = 4096) {
  Sample s;
  PromParser p(s);
  for (size_t i = 0; i < body.size(); i += chunk) p.feed(body.data() + i, std::min(chunk, body.size() - i));
  p.finish();
  return s;
}

static ServerInfo dgxInfo() {
  ServerInfo info;
  std::string h = readFixture("health.json"), m = readFixture("v1_models.json");
  TEST_ASSERT_TRUE(parseHealth(h.data(), h.size(), info));
  TEST_ASSERT_TRUE(parseModels(m.data(), m.size(), info));
  return info;
}

void setUp() {}
void tearDown() {}

// --- parser ---------------------------------------------------------------

static void test_fixture_values() {
  Sample s = parse(readFixture("metrics.txt"));
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_RUNNING));  // not doubled by the requests_running mirror
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_WAITING));
  TEST_ASSERT_EQUAL_FLOAT(763467, s.get(F_PROMPT_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(15361, s.get(F_GEN_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_GEN_RUNNING));
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 89.046108, s.get(F_PREFILL_S));
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 249.521992, s.get(F_DECODE_S));
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 93.039729, s.get(F_TTFT_SUM));
  TEST_ASSERT_EQUAL_FLOAT(42, s.get(F_TTFT_COUNT));
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 342.561721, s.get(F_E2E_SUM));
  TEST_ASSERT_EQUAL_FLOAT(42, s.get(F_E2E_COUNT));
  TEST_ASSERT_EQUAL_FLOAT(15175, s.get(F_DRAFT_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(9175, s.get(F_ACCEPTED_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_PREEMPTIONS));
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_KV_POOL));
  TEST_ASSERT_TRUE(std::isnan(s.get(F_CACHED_TOKENS)));  // not exported by 1.1.8
  TEST_ASSERT_TRUE(std::isnan(s.get(F_DRAFTS)));         // vLLM only
  TEST_ASSERT_TRUE(s.streams[0].present);
  TEST_ASSERT_EQUAL_FLOAT(0, s.streams[0].kv);
  TEST_ASSERT_FALSE(s.streams[1].present);
  TEST_ASSERT_TRUE(s.n_tensorfold > 10);
  TEST_ASSERT_EQUAL(0, s.n_vllm);
}

static void test_byte_by_byte_feed_matches() {
  std::string body = readFixture("metrics.txt");
  Sample a = parse(body), b = parse(body, 1);
  for (int f = 0; f < F_COUNT; f++) {
    if (std::isnan(a.v[f])) TEST_ASSERT_TRUE(std::isnan(b.v[f]));
    else TEST_ASSERT_EQUAL_FLOAT(a.v[f], b.v[f]);
  }
  TEST_ASSERT_EQUAL(a.n_tensorfold, b.n_tensorfold);
}

static void test_overlong_line_skipped() {
  std::string body = "tensorfold:prompt_tokens_total{x=\"" + std::string(3000, 'a') + "\"} 5\n"
                     "tensorfold:generation_tokens_total 7\n";
  Sample s;
  PromParser p(s);
  p.feed(body.data(), body.size());
  p.finish();
  TEST_ASSERT_EQUAL(1, p.overlong());
  TEST_ASSERT_TRUE(std::isnan(s.get(F_PROMPT_TOKENS)));
  TEST_ASSERT_EQUAL_FLOAT(7, s.get(F_GEN_TOKENS));
}

static void test_appendix_a_streams() {
  const char* body =
      "tensorfold:stream_state{stream=\"0\",state=\"decoding\"} 1\n"
      "tensorfold:stream_state{stream=\"1\",state=\"prefilling\"} 1\n"
      "tensorfold:stream_generation_tokens{stream=\"0\"} 1874\n"
      "tensorfold:stream_ttft_seconds{stream=\"0\"} 1.214\n"
      "tensorfold:stream_ttft_seconds{stream=\"1\"} NaN\n"
      "tensorfold:stream_request_start_seconds{stream=\"0\"} 1793630811.42\n"
      "tensorfold:prompt_tokens_cached_total 4321\n";
  Sample s = parse(body);
  TEST_ASSERT_EQUAL(StreamPhase::DECODING, s.streams[0].phase);
  TEST_ASSERT_EQUAL(StreamPhase::PREFILLING, s.streams[1].phase);
  TEST_ASSERT_EQUAL_FLOAT(1874, s.streams[0].gen_tokens);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 1.214, s.streams[0].ttft_s);
  TEST_ASSERT_TRUE(std::isnan(s.streams[1].ttft_s));
  TEST_ASSERT_EQUAL_FLOAT(4321, s.get(F_CACHED_TOKENS));
}

static void test_labels() {
  char out[16];
  TEST_ASSERT_TRUE(promLabel("stream=\"3\",state=\"idle\"", "state", out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("idle", out);
  TEST_ASSERT_TRUE(promLabel("a=\"x\\\"y\",b=\"2\"", "b", out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("2", out);
  TEST_ASSERT_FALSE(promLabel("a=\"1\"", "stream", out, sizeof out));
}

// --- /health, /v1/models, identification ----------------------------------

static void test_health_and_models() {
  ServerInfo info = dgxInfo();
  TEST_ASSERT_TRUE(info.health_ok);
  TEST_ASSERT_FALSE(info.warming);
  TEST_ASSERT_EQUAL_FLOAT(4, info.max_batch);
  TEST_ASSERT_EQUAL_STRING("1.1.8", info.version);
  TEST_ASSERT_EQUAL_STRING("deepseek-v4.1-flash-1017", info.model);
  TEST_ASSERT_EQUAL_FLOAT(1048576, info.context_length);
  ServerInfo bad;
  TEST_ASSERT_FALSE(parseHealth("<html>", 6, bad));
  TEST_ASSERT_FALSE(parseModels("{}", 2, bad));
}

static void test_identify_tensorfold() {
  Identity id = identify(parse(readFixture("metrics.txt")), "TensorFold", dgxInfo());
  TEST_ASSERT_EQUAL(Engine::TENSORFOLD, id.engine);
  TEST_ASSERT_TRUE(id.confirmed);
  id = identify(parse(readFixture("metrics.txt")), "uvicorn", ServerInfo{});
  TEST_ASSERT_EQUAL(Engine::TENSORFOLD, id.engine);
  TEST_ASSERT_FALSE(id.confirmed);
}

static void test_identify_vllm() {
  const char* body =
      "# HELP vllm:num_requests_running Number of requests in model execution batches.\n"
      "vllm:num_requests_running{engine=\"0\",model_name=\"glm-5.3\"} 3.0\n"
      "vllm:num_requests_waiting{engine=\"0\",model_name=\"glm-5.3\"} 1.0\n"
      "vllm:kv_cache_usage_perc{engine=\"0\",model_name=\"glm-5.3\"} 0.116\n"
      "vllm:prompt_tokens_total{engine=\"0\",model_name=\"glm-5.3\"} 1000.0\n"
      "vllm:time_to_first_token_seconds_bucket{le=\"0.1\",model_name=\"glm-5.3\"} 2.0\n"
      "process_resident_memory_bytes 1.2e9\n";
  Sample s = parse(body);
  TEST_ASSERT_EQUAL(Engine::VLLM, identify(s, "uvicorn", ServerInfo{}).engine);
  TEST_ASSERT_EQUAL_STRING("glm-5.3", s.model_name);
  TEST_ASSERT_EQUAL_FLOAT(3, s.get(F_RUNNING));
  TEST_ASSERT_FLOAT_WITHIN(1e-6, 0.116, s.get(F_KV_POOL));
}

static void test_identify_unknown() {
  const char* html = "<!doctype html><html><body>404 Not Found</body></html>\n";
  TEST_ASSERT_EQUAL(Engine::UNKNOWN, identify(parse(html), "nginx", ServerInfo{}).engine);
  TEST_ASSERT_EQUAL(Engine::UNKNOWN, identify(parse(""), nullptr, ServerInfo{}).engine);
  const char* node = "node_cpu_seconds_total{cpu=\"0\"} 12\n";  // another exporter
  TEST_ASSERT_EQUAL(Engine::UNKNOWN, identify(parse(node), nullptr, ServerInfo{}).engine);
}

// --- derivation -----------------------------------------------------------

struct Rig {
  Deriver d;
  Sample base;
  ServerInfo info;
  Identity id;
  Rig() {
    base = parse(readFixture("metrics.txt"));
    info = dgxInfo();
    id = identify(base, "TensorFold", info);
  }
  // A sample t_ms after the base with counters advanced.
  Sample at(uint32_t t_ms, float gen, float gen_running, float prompt, float decode_s,
            float prefill_s, float running = 0) {
    Sample s = base;
    s.t_ms = t_ms;
    s.v[F_GEN_TOKENS] += gen;
    s.v[F_GEN_RUNNING] = gen_running;
    s.v[F_PROMPT_TOKENS] += prompt;
    s.v[F_DECODE_S] += decode_s;
    s.v[F_PREFILL_S] += prefill_s;
    s.v[F_RUNNING] = running;
    return s;
  }
  View view(uint32_t now, bool wifi = true, uint32_t retry = 0) {
    View v;
    d.fill(v, now, 2000, wifi ? WifiLink::UP : WifiLink::LOST, retry);
    return v;
  }
};

static void test_rates() {
  Rig r;
  r.d.onSample(r.at(10000, 0, 0, 0, 0, 0), r.id, r.info);
  View v = r.view(10000);
  TEST_ASSERT_TRUE(std::isnan(v.tg_live));  // one sample: no rates yet
  TEST_ASSERT_EQUAL(ServerState::IDLE, v.state);

  r.d.onSample(r.at(12000, 200, 20, 3000, 2.0f, 0.5f, 1), r.id, r.info);
  v = r.view(12400);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 110, v.tg_live);  // (200 + 20 in flight) / 2 s
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 100, v.tg_eng);   // 200 / 2 s of decode
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 1500, v.pp_live);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 6000, v.pp_eng);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);
  TEST_ASSERT_EQUAL_STRING("poll 2s \xC2\xB7 ok 0.4s ago", v.status);
  TEST_ASSERT_EQUAL_FLOAT(4, v.max_batch);
  TEST_ASSERT_EQUAL_FLOAT(1048576, v.ctx_window);
  TEST_ASSERT_FLOAT_WITHIN(0.05, 60.46, v.mtp_pct);       // 9175 / 15175
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 93.039729 / 42, v.ttft_cum);
  TEST_ASSERT_TRUE(std::isnan(v.cache_hit_pct));          // not exported by 1.1.8
  TEST_ASSERT_EQUAL_STRING("TensorFold", v.engine);
  TEST_ASSERT_EQUAL_STRING("deepseek-v4.1-flash-1017", v.model);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 110, v.tg_hist[RING_LEN - 1]);  // newest ring slot
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 110, v.tg_max);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 110, v.tg_avg);  // one generating poll so far

  // A slower poll doesn't lower the peak; the average covers both.
  r.d.onSample(r.at(14000, 250, 10, 3000, 3.0f, 0.5f, 1), r.id, r.info);
  v = r.view(14000);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 20, v.tg_live);  // (250 + 10) − (200 + 20) = 40 / 2 s
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 110, v.tg_max);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 65, v.tg_avg);   // (110 + 20) / 2

  // Idle polls don't drag the average down.
  r.d.onSample(r.at(16000, 250, 10, 3000, 3.0f, 0.5f, 0), r.id, r.info);
  v = r.view(16000);
  TEST_ASSERT_EQUAL_FLOAT(0, v.tg_live);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 65, v.tg_avg);
}

static void test_idle_wall_rate_is_zero_engine_rate_no_data() {
  Rig r;
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0), r.id, r.info);
  r.d.onSample(r.at(2000, 0, 0, 0, 0, 0), r.id, r.info);
  View v = r.view(2000);
  TEST_ASSERT_EQUAL_FLOAT(0, v.tg_live);       // a real idle 0.0
  TEST_ASSERT_TRUE(std::isnan(v.tg_eng));      // no decode time advanced
}

static void test_restart_detected() {
  Rig r;
  r.d.onSample(r.at(0, 500, 0, 5000, 5, 1), r.id, r.info);
  r.d.onSample(r.at(2000, 600, 0, 6000, 6, 1.2f), r.id, r.info);
  Sample fresh = r.at(4000, 0, 0, 0, 0, 0);
  fresh.v[F_GEN_TOKENS] = 10;  // counters went back to near zero
  fresh.v[F_PROMPT_TOKENS] = 100;
  TEST_ASSERT_TRUE(r.d.onSample(fresh, r.id, r.info));
  View v = r.view(5000);
  TEST_ASSERT_EQUAL(ServerState::RESTART, v.state);
  TEST_ASSERT_TRUE(std::isnan(v.tg_live));  // new baseline
  TEST_ASSERT_EQUAL_STRING("restarted 1s ago", v.status);
  TEST_ASSERT_TRUE(std::isnan(v.tg_max));  // peak and average reset with the server
  TEST_ASSERT_TRUE(std::isnan(v.tg_avg));
  v = r.view(4000 + Deriver::RESTART_SHOW_MS + 1000);
  TEST_ASSERT_NOT_EQUAL(ServerState::RESTART, v.state);
}

// Only the server on screen is polled (2026-11-08). Coming back to one
// keeps its history and TG max/avg, leaves a gap, and computes no rate
// across the pause.
static void test_resume_after_pause() {
  Rig r;
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0, 1), r.id, r.info);
  r.d.onSample(r.at(2000, 200, 0, 0, 2, 0, 1), r.id, r.info);  // 100 tok/s
  View v = r.view(2000);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 100, v.tg_max);

  r.d.onResume();  // off screen for ~5 min, then back
  v = r.view(300000);
  TEST_ASSERT_EQUAL(ServerState::CONNECTING, v.state);  // not "stale 298s"
  TEST_ASSERT_EQUAL_STRING("connecting\xE2\x80\xA6", v.status);
  TEST_ASSERT_TRUE(std::isnan(v.tg_live));
  TEST_ASSERT_TRUE(std::isnan(v.tg_hist[RING_LEN - 1]));            // the gap
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 100, v.tg_hist[RING_LEN - 2]);     // history kept

  // 30,000 tokens were generated meanwhile: over the 298 s gap that would
  // read as ~100 tok/s, which isn't a rate anyone saw. The first sample
  // after the pause gives no rate; the second does.
  r.d.onSample(r.at(300000, 30200, 0, 0, 300, 0, 1), r.id, r.info);
  v = r.view(300000);
  TEST_ASSERT_TRUE(std::isnan(v.tg_live));
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 100, v.tg_max);  // peak kept (shown again once a sample is in)
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);
  r.d.onSample(r.at(302000, 30300, 0, 0, 301, 0, 1), r.id, r.info);  // 50 tok/s
  v = r.view(302000);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 50, v.tg_live);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 100, v.tg_max);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 75, v.tg_avg);  // (100 + 50) / 2
}

static void test_restart_while_paused() {
  Rig r;
  r.d.onSample(r.at(0, 500, 0, 5000, 5, 1), r.id, r.info);
  r.d.onSample(r.at(2000, 700, 0, 6000, 6, 1.2f), r.id, r.info);  // TG 100
  r.d.onResume();
  Sample fresh = r.at(200000, 0, 0, 0, 0, 0);
  fresh.v[F_GEN_TOKENS] = 10;  // the server restarted while off screen
  fresh.v[F_PROMPT_TOKENS] = 100;
  TEST_ASSERT_TRUE(r.d.onSample(fresh, r.id, r.info));
  View v = r.view(201000);
  TEST_ASSERT_EQUAL(ServerState::RESTART, v.state);
  TEST_ASSERT_TRUE(std::isnan(v.tg_max));  // reset with the server, as before
}

static void test_failures_stale_down_nowifi() {
  Rig r;
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0), r.id, r.info);
  r.d.onFailure(2000, "timeout");
  View v = r.view(7000);
  TEST_ASSERT_EQUAL(ServerState::STALE, v.state);
  TEST_ASSERT_EQUAL_STRING("stale 7s \xC2\xB7 timeout", v.status);
  r.d.onFailure(4000, "timeout");
  r.d.onFailure(6000, "timeout");
  v = r.view(8000, true, 8000);
  TEST_ASSERT_EQUAL(ServerState::DOWN, v.state);
  TEST_ASSERT_EQUAL_STRING("timeout \xC2\xB7 retry 8s", v.status);
  TEST_ASSERT_TRUE(std::isnan(v.tg_hist[RING_LEN - 1]));  // failures are gaps
  v = r.view(8000, false);
  TEST_ASSERT_EQUAL(ServerState::NO_WIFI, v.state);
  TEST_ASSERT_EQUAL_STRING("wifi lost \xC2\xB7 retry", v.status);
}

// PAUSED: DOWN, with the server's word (sdm-shim's X-SDM-Paused) that it is on purpose.
static void test_paused_stale_hold_and_recovery() {
  Rig r;
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0, 1), r.id, r.info);
  r.d.onSample(r.at(2000, 100, 50, 0, 0, 0, 1), r.id, r.info);
  // One or two failures read STALE as always; the third is PAUSED, not DOWN.
  r.d.onFailure(4000, "http 503", "hold");
  View v = r.view(9000);
  TEST_ASSERT_EQUAL(ServerState::STALE, v.state);
  r.d.onFailure(6000, "http 503", "hold");
  r.d.onFailure(8000, "http 503", "hold");
  v = r.view(10000, true, 9000);
  TEST_ASSERT_EQUAL(ServerState::PAUSED, v.state);
  TEST_ASSERT_EQUAL_STRING("hold \xC2\xB7 retry 9s", v.status);
  TEST_ASSERT_TRUE(alerts::top(v).level == alerts::NONE);  // neither SERVER DOWN nor REQUEST STUCK
  // Nothing that would look live; the history and the model name stay.
  TEST_ASSERT_TRUE(std::isnan(v.tg_live) && std::isnan(v.running) && std::isnan(v.kv_pct) && std::isnan(v.tg_avg));
  TEST_ASSERT_EQUAL_INT(0, v.n_streams);
  TEST_ASSERT_FALSE(std::isnan(v.tg_hist[RING_LEN - 4]));
  // The hold goes stale (the shim drops the header): DOWN, with the alert.
  r.d.onFailure(20000, "http 503", "");
  v = r.view(20000);
  TEST_ASSERT_EQUAL(ServerState::DOWN, v.state);
  TEST_ASSERT_TRUE(alerts::top(v).level == alerts::CRIT);
  // A new lease: paused again. Then the engine is back: normal by itself.
  r.d.onFailure(22000, "http 503", "lease flash");
  v = r.view(22000);
  TEST_ASSERT_EQUAL(ServerState::PAUSED, v.state);
  TEST_ASSERT_EQUAL_STRING("lease flash \xC2\xB7 retry 0s", v.status);
  r.d.onSample(r.at(30000, 200, 100, 0, 0, 0, 1), r.id, r.info);
  v = r.view(30000);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);  // not STUCK on the pre-pause progress clock
  TEST_ASSERT_EQUAL_FLOAT(1, v.running);
  // Wi-Fi loss still wins over a remembered pause.
  for (int i = 0; i < 3; i++) r.d.onFailure(32000, "http 503", "hold");
  v = r.view(32000, false);
  TEST_ASSERT_EQUAL(ServerState::NO_WIFI, v.state);
}

static void test_paused_from_boot() {
  Deriver d;  // switched on while a hold is already on: no sample ever
  View v;
  for (int i = 0; i < 3; i++) d.onFailure(2000 * i, "http 503", "hold");
  d.fill(v, 6000, 2000, WifiLink::UP, 4000);
  TEST_ASSERT_EQUAL(ServerState::PAUSED, v.state);
  TEST_ASSERT_EQUAL_STRING("planned", v.engine);
}

static void test_paused_header() {
  // New shim, new firmware: the header line carries the reason.
  char paused[24] = "";
  http::pausedHeader("Server: BaseHTTP/0.6", paused, sizeof paused);
  TEST_ASSERT_EQUAL_STRING("", paused);
  http::pausedHeader("x-sdm-paused: lease nano-sparkles", paused, sizeof paused);
  TEST_ASSERT_EQUAL_STRING("lease nano-sparkles", paused);
  http::pausedHeader("Content-Length: 0", paused, sizeof paused);
  TEST_ASSERT_EQUAL_STRING("lease nano-sparkles", paused);  // other lines leave it
  // Old shim, new firmware: a bare 503 leaves it empty, which is DOWN.
  Deriver d;
  View v;
  char none[24] = "";
  http::pausedHeader("Content-Type: text/html;charset=utf-8", none, sizeof none);
  for (int i = 0; i < 3; i++) d.onFailure(2000 * i, "http 503", none);
  d.fill(v, 6000, 2000, WifiLink::UP, 4000);
  TEST_ASSERT_EQUAL(ServerState::DOWN, v.state);
  TEST_ASSERT_EQUAL_STRING("http 503 \xC2\xB7 retry 4s", v.status);
}

static void test_wifi_connecting_at_boot() {
  // Right after boot the link isn't up yet: that's "connecting", not an error.
  Deriver d;
  View v;
  d.fill(v, 1000, 2000, WifiLink::JOINING, 0);
  TEST_ASSERT_EQUAL(ServerState::CONNECTING, v.state);
  TEST_ASSERT_EQUAL_STRING("wifi connecting\xE2\x80\xA6", v.status);
  Grid g;
  pages::overview(g, v);
  TEST_ASSERT_TRUE(g.dump().find("CONNECTING") != std::string::npos);
  // Never joined within the grace period: an error, with a hint.
  d.fill(v, 30000, 2000, WifiLink::CANT_JOIN, 0);
  TEST_ASSERT_EQUAL(ServerState::NO_WIFI, v.state);
  TEST_ASSERT_EQUAL_STRING("check SSID / password", v.status);
  // Wi-Fi up, server not answered yet: CONNECTING too, not UNKNOWN.
  d.fill(v, 30000, 2000, WifiLink::UP, 0);
  TEST_ASSERT_EQUAL(ServerState::CONNECTING, v.state);
  TEST_ASSERT_EQUAL_STRING("connecting\xE2\x80\xA6", v.status);
}

static void test_not_an_engine() {
  Rig r;
  Sample s;  // a response with nothing recognisable
  s.t_ms = 1000;
  r.d.onSample(s, identify(s, "nginx", ServerInfo{}), ServerInfo{});
  View v = r.view(1000);
  TEST_ASSERT_EQUAL(ServerState::UNKNOWN, v.state);
  TEST_ASSERT_EQUAL_STRING("not TensorFold or vLLM", v.status);
  TEST_ASSERT_EQUAL_STRING("???", v.engine);
}

static void test_finished_stream_lingers() {
  // dgx042 exports only kv_cache_usage_perc{stream}: a stream is active while
  // it holds cache. When it frees it, the row stays (marked done) for 10 s.
  Rig r;
  Sample s = r.at(0, 0, 0, 0, 0, 0, 1);
  s.streams[0].kv = 0.126f;
  r.d.onSample(s, r.id, r.info);
  View v = r.view(500);
  TEST_ASSERT_EQUAL(StreamState::NO_DATA, v.streams[0].state);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 12.6, v.streams[0].ctx_pct);

  Sample done = r.at(2000, 0, 0, 0, 0, 0, 0);
  done.streams[0].kv = 0;
  r.d.onSample(done, r.id, r.info);
  v = r.view(2000 + Deriver::STREAM_LINGER_MS - 1);
  TEST_ASSERT_EQUAL(StreamState::DONE, v.streams[0].state);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 12.6, v.streams[0].ctx_pct);  // the last active values

  v = r.view(2000 + Deriver::STREAM_LINGER_MS);
  TEST_ASSERT_EQUAL(StreamState::NO_DATA, v.streams[0].state);  // back to the live row
  TEST_ASSERT_EQUAL_FLOAT(0, v.streams[0].ctx_pct);

  // A new request in the slot ends the linger at once.
  Sample again = r.at(4000, 0, 0, 0, 0, 0, 1);
  again.streams[0].kv = 0.02f;
  r.d.onSample(again, r.id, r.info);
  v = r.view(4500);
  TEST_ASSERT_EQUAL(StreamState::NO_DATA, v.streams[0].state);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 2.0, v.streams[0].ctx_pct);
}

// A vLLM-style sample from the feed: one row per slot, as sdm_shim.py writes it.
static Sample feed(uint32_t t_ms, const char* state0, float kv, float gen, float ttft_s, float start,
                   float ttft_sum, float ttft_count, int running, const char* model = "m") {
  char body[1024];
  snprintf(body, sizeof body,
           "vllm:num_requests_running{model_name=\"%s\"} %d\n"
           "vllm:time_to_first_token_seconds_sum{model_name=\"%s\"} %g\n"
           "vllm:time_to_first_token_seconds_count{model_name=\"%s\"} %g\n"
           "vllm:stream_state{stream=\"0\",state=\"%s\"} 1\n"
           "vllm:kv_cache_usage_perc{stream=\"0\"} %g\n"
           "vllm:stream_generation_tokens{stream=\"0\"} %g\n"
           "vllm:stream_ttft_seconds{stream=\"0\"} %g\n"
           "vllm:stream_request_start_seconds{stream=\"0\"} %g\n",
           model, running, model, ttft_sum, model, ttft_count, state0, kv, gen, ttft_s, start);
  Sample s = parse(body);
  s.t_ms = t_ms;
  return s;
}

static void feedTo(Deriver& d, const Sample& s) {
  ServerInfo info;
  d.onSample(s, identify(s, "vllm", info), info);
}

static View viewOf(const Deriver& d, uint32_t now) {
  View v;
  d.fill(v, now, 2000, WifiLink::UP, 0);
  return v;
}

static void test_done_rows_count_as_nothing_running() {
  // A request that ran entirely between two polls arrives as a done row.
  Deriver d;
  feedTo(d, feed(0, "idle", 0, 0, NAN, 0, 0, 0, 0));
  feedTo(d, feed(2000, "done", 0.25f, 40, 0.61f, 7, 0.61f, 1, 0));
  View v = viewOf(d, 2500);
  TEST_ASSERT_EQUAL(StreamState::DONE, v.streams[0].state);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 25.0, v.streams[0].ctx_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.001, 0.61, v.streams[0].ttft_s);
  TEST_ASSERT_EQUAL_FLOAT(0, v.running);
  TEST_ASSERT_EQUAL(ServerState::IDLE, v.state);
  TEST_ASSERT_EQUAL(Activity::IDLE, v.activity);
  TEST_ASSERT_TRUE(std::isnan(v.kv_pct));  // a finished request holds no cache
  // The feed drops it: the screen still shows it for the rest of its linger.
  feedTo(d, feed(4000, "idle", 0, 0, NAN, 0, 0.61f, 1, 0));
  v = viewOf(d, 4500);
  TEST_ASSERT_EQUAL(StreamState::DONE, v.streams[0].state);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 25.0, v.streams[0].ctx_pct);
  v = viewOf(d, 2000 + Deriver::STREAM_LINGER_MS);
  TEST_ASSERT_EQUAL(StreamState::IDLE, v.streams[0].state);
}

static void test_done_linger_never_hides_a_queued_row() {
  Deriver d;
  feedTo(d, feed(0, "done", 0.25f, 40, 0.6f, 7, 0.6f, 1, 0));
  feedTo(d, feed(2000, "queued", NAN, NAN, NAN, NAN, 0.6f, 1, 0));
  View v = viewOf(d, 2100);
  TEST_ASSERT_EQUAL(StreamState::NO_DATA, v.streams[0].state);
  TEST_ASSERT_TRUE(std::isnan(v.streams[0].ctx_pct));
}

static void test_done_row_has_the_final_figures() {
  Deriver d;
  feedTo(d, feed(0, "decoding", 0.10f, 10, 0.5f, 3, 0.5f, 1, 1));
  feedTo(d, feed(2000, "decoding", 0.11f, 110, 0.5f, 3, 0.5f, 1, 1));
  feedTo(d, feed(4000, "done", 0.12f, 150, 0.5f, 3, 0.5f, 1, 0));
  View v = viewOf(d, 4100);
  TEST_ASSERT_EQUAL(StreamState::DONE, v.streams[0].state);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 12.0, v.streams[0].ctx_pct);  // not the last poll's 11 %
  TEST_ASSERT_FLOAT_WITHIN(0.1, 50.0, v.streams[0].tg);        // the last rate seen stays
  TEST_ASSERT_EQUAL(Activity::IDLE, v.activity);
  // Another request that came and went in the same slot replaces it, without that rate.
  feedTo(d, feed(6000, "done", 0.01f, 5, 0.9f, 4, 1.4f, 2, 0));
  v = viewOf(d, 6100);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 1.0, v.streams[0].ctx_pct);
  TEST_ASSERT_TRUE(std::isnan(v.streams[0].tg));
}

static void test_first_token_time_is_kept() {
  Deriver d;
  feedTo(d, feed(0, "idle", 0, 0, NAN, 0, 10, 5, 0));
  TEST_ASSERT_TRUE(std::isnan(viewOf(d, 0).ttft_live));  // nothing new seen yet
  feedTo(d, feed(2000, "idle", 0, 0, NAN, 0, 11.5f, 6, 0));
  TEST_ASSERT_FLOAT_WITHIN(0.001, 1.5, viewOf(d, 2000).ttft_live);
  feedTo(d, feed(4000, "idle", 0, 0, NAN, 0, 11.5f, 6, 0));  // no new request
  TEST_ASSERT_FLOAT_WITHIN(0.001, 1.5, viewOf(d, 4000).ttft_live);
  d.onFailure(6000, "timeout");
  d.onFailure(8000, "timeout");
  TEST_ASSERT_FLOAT_WITHIN(0.001, 1.5, viewOf(d, 8000).ttft_live);  // a blip is not DOWN
  d.onFailure(10000, "timeout");
  TEST_ASSERT_TRUE(std::isnan(viewOf(d, 10000).ttft_live));
  feedTo(d, feed(12000, "idle", 0, 0, NAN, 0, 11.5f, 6, 0));
  TEST_ASSERT_TRUE(std::isnan(viewOf(d, 12000).ttft_live));
}

static void test_first_token_time_is_cleared_for_another_model_or_engine() {
  Deriver d;
  feedTo(d, feed(0, "idle", 0, 0, NAN, 0, 10, 5, 0));
  feedTo(d, feed(2000, "idle", 0, 0, NAN, 0, 11.5f, 6, 0));
  feedTo(d, feed(4000, "idle", 0, 0, NAN, 0, 11.5f, 6, 0, "other"));
  TEST_ASSERT_TRUE(std::isnan(viewOf(d, 4000).ttft_live));
  feedTo(d, feed(6000, "idle", 0, 0, NAN, 0, 13.5f, 7, 0, "other"));
  TEST_ASSERT_FLOAT_WITHIN(0.001, 2.0, viewOf(d, 6000).ttft_live);
  // Same model name, another engine.
  Sample s = feed(8000, "idle", 0, 0, NAN, 0, 13.5f, 7, 0, "other");
  ServerInfo info;
  Identity id = identify(s, "vllm", info);
  id.engine = Engine::TENSORFOLD;
  d.onSample(s, id, info);
  TEST_ASSERT_TRUE(std::isnan(viewOf(d, 8000).ttft_live));
  // A restart (the totals went down) clears it too.
  feedTo(d, feed(10000, "idle", 0, 0, NAN, 0, 14.5f, 8, 0, "other"));
  feedTo(d, feed(12000, "idle", 0, 0, NAN, 0, 0, 0, 0, "other"));
  TEST_ASSERT_TRUE(std::isnan(viewOf(d, 12000).ttft_live));
}

static void test_prefilling_and_per_request_pp() {
  // From the 2026-11-01 load test: a 127K-token prompt prefilled for ~38 s
  // with prompt_tokens_total only advancing when the request finished.
  Rig r;
  Sample idle = r.at(0, 0, 0, 0, 0, 0);
  r.d.onSample(idle, r.id, r.info);
  for (uint32_t t = 2000; t <= 38000; t += 2000) {
    Sample s = r.at(t, 0, 0, 0, 0, 0, 1);
    s.v[F_KV_POOL] = 0.119f;
    r.d.onSample(s, r.id, r.info);
  }
  View v = r.view(38500);
  TEST_ASSERT_TRUE(v.pp_per_request);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 36.5, v.prefilling_s);  // since the first prefill poll (t=2 s)
  TEST_ASSERT_TRUE(std::isnan(v.pp_last));                // nothing finished yet
  TEST_ASSERT_EQUAL_FLOAT(0, v.pp_hist[RING_LEN - 1]);    // no completion this poll

  Sample done = r.at(40000, 900, 0, 127000, 18, 38);  // finished: prompt + prefill time land
  r.d.onSample(done, r.id, r.info);
  v = r.view(40000);
  TEST_ASSERT_TRUE(std::isnan(v.prefilling_s));
  TEST_ASSERT_FLOAT_WITHIN(1, 3342.1, v.pp_last);                 // 127000 / 38 s
  TEST_ASSERT_FLOAT_WITHIN(1, 3342.1, v.pp_hist[RING_LEN - 1]);   // per-request point
  Grid g;
  pages::overview(g, v);
  TEST_ASSERT_TRUE(g.dump().find("PP last 3,342/s") != std::string::npos);
}

// --- TensorFold with tensorfold_health:* (dgx042 capture, 2026-11-03) ------
// This build dropped generation_tokens_running and
// request_prefill_time_seconds, mirrors /health into /metrics, and serves the
// {"ok": true, "backend": "tensorfold"} /health with no version.

static std::string readTfNew(const char* name) { return readFixtureIn("tensorfold-2026-11-03-idle", name); }

static ServerInfo tfNewInfo() {
  ServerInfo info;
  std::string h = readTfNew("health.json"), m = readTfNew("v1_models.json");
  TEST_ASSERT_TRUE(parseHealth(h.data(), h.size(), info));
  TEST_ASSERT_TRUE(parseModels(m.data(), m.size(), info));
  return info;
}

static void test_tf_health_build_values() {
  Sample s = parse(readTfNew("metrics.txt"));
  TEST_ASSERT_FALSE(s.has(F_GEN_RUNNING));                      // dropped
  TEST_ASSERT_EQUAL_FLOAT(2530, s.get(F_GEN_LIVE));             // tensorfold_health:completion_tokens_total
  TEST_ASSERT_EQUAL_FLOAT(2530, s.get(F_GEN_TOKENS));
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 30.6395, s.get(F_PREFILL_S));  // from prefill_seconds_total
  TEST_ASSERT_EQUAL_FLOAT(106816, s.get(F_CACHED_TOKENS));      // from cached_tokens_total
  TEST_ASSERT_EQUAL_FLOAT(157669, s.get(F_PROMPT_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_RUNNING));

  ServerInfo info = tfNewInfo();
  TEST_ASSERT_TRUE(info.health_ok);
  TEST_ASSERT_TRUE(info.tf_backend);
  TEST_ASSERT_EQUAL_STRING("", info.version);  // not reported
  TEST_ASSERT_EQUAL_FLOAT(4, info.max_batch);  // streams.max
  TEST_ASSERT_EQUAL_FLOAT(1048576, info.context_length);  // /health; /v1/models no longer has it
  TEST_ASSERT_EQUAL_STRING("glm5.3-flash", info.model);

  Identity id = identify(s, "BaseHTTP/0.6 Python/3.12.3", info);
  TEST_ASSERT_EQUAL(Engine::TENSORFOLD, id.engine);
  TEST_ASSERT_TRUE(id.confirmed);  // by backend "tensorfold"

  // 1.1.8's /health format still parses the same way.
  ServerInfo old = dgxInfo();
  TEST_ASSERT_TRUE(old.health_ok);
  TEST_ASSERT_FALSE(old.tf_backend);  // 1.1.8 says "cuda"
  TEST_ASSERT_EQUAL_STRING("1.1.8", old.version);
}

// dgx042, 2026-11-08: /health grew to 2710 B (kv spill, kept-prompt and
// per-conversation details). Over the old 2048 B buffer it was truncated and
// failed to parse; see Buffer in src/net/poller.cpp.
static void test_tf_health_large() {
  std::string h = readFixtureIn("tensorfold-2026-11-08-idle", "health.json");
  TEST_ASSERT_GREATER_THAN(2048, (int)h.size());
  ServerInfo info;
  TEST_ASSERT_TRUE(parseHealth(h.data(), h.size(), info));
  TEST_ASSERT_TRUE(info.health_ok);
  TEST_ASSERT_TRUE(info.tf_backend);
  TEST_ASSERT_EQUAL_FLOAT(4, info.max_batch);
  TEST_ASSERT_EQUAL_FLOAT(1048576, info.context_length);  // last key: only seen if nothing is cut

  ServerInfo cut;  // what the 2048 B buffer passed on
  TEST_ASSERT_FALSE(parseHealth(h.data(), 2047, cut));
}

static void test_tf_health_build_live_tg_and_pp() {
  Sample base = parse(readTfNew("metrics.txt"));
  ServerInfo info = tfNewInfo();
  Identity id = identify(base, "BaseHTTP/0.6 Python/3.12.3", info);
  Deriver d;
  auto at = [&](uint32_t t, float live, float finished, float prompt, float prefill_s, float running, float kv,
                float cached = 0) {
    Sample s = base;
    s.v[F_CACHED_TOKENS] += cached;
    s.t_ms = t;
    s.v[F_GEN_LIVE] += live;
    s.v[F_GEN_TOKENS] += finished;
    s.v[F_PROMPT_TOKENS] += prompt;
    s.v[F_PREFILL_S] += prefill_s;
    s.v[F_RUNNING] = running;
    s.v[F_KV_POOL] = kv;
    return s;
  };
  auto view = [&](uint32_t now) {
    View v;
    d.fill(v, now, 2000, WifiLink::UP, 0);
    return v;
  };
  d.onSample(at(0, 0, 0, 0, 0, 0, 0), id, info);
  d.onSample(at(2000, 0, 0, 0, 0, 1, 0.02f), id, info);  // prefill: nothing generated yet
  View v = view(2000);
  TEST_ASSERT_FALSE(std::isnan(v.prefilling_s));  // "prefilling" shown

  // Decoding: the reply's tokens count while it runs, though no request finished.
  d.onSample(at(4000, 100, 0, 0, 0, 1, 0.03f), id, info);
  v = view(4000);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 50, v.tg_live);
  TEST_ASSERT_TRUE(std::isnan(v.prefilling_s));  // not mistaken for a prefill
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);

  // Finished: the finished counter catches up (no jump in TG), and the prompt
  // and prefill time land, so PP last updates.
  d.onSample(at(6000, 200, 200, 8000, 2.0f, 0, 0), id, info);
  v = view(6000);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 50, v.tg_live);
  TEST_ASSERT_FLOAT_WITHIN(1, 4000, v.pp_last);  // 8000 / 2 s
  TEST_ASSERT_EQUAL_FLOAT(4, v.max_batch);
  TEST_ASSERT_EQUAL_FLOAT(1048576, v.ctx_window);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 106816.0f / 165669 * 100, v.cache_hit_pct);
  TEST_ASSERT_EQUAL_STRING("glm5.3-flash", v.model);

  // Cached prompt tokens take no prefill time: the request seen live on
  // dgx042 had 50,953 prompt tokens, 50,112 of them cached, and 0.691 s of
  // prefill, so PP is 841 / 0.691 s, not 50,953 / 0.691 s (73,749).
  d.onSample(at(8000, 300, 300, 8000 + 50953, 2.691f, 0, 0, 50112), id, info);
  v = view(8000);
  TEST_ASSERT_FLOAT_WITHIN(1, 1217, v.pp_last);
}

// --- vLLM (dick6000 capture, 2026-11-01) ---------------------------------

static ServerInfo vllmInfo() {
  ServerInfo info;
  std::string h = readVllm("health.txt"), m = readVllm("v1_models.json"), ver = readVllm("version.json");
  TEST_ASSERT_FALSE(parseHealth(h.data(), h.size(), info));  // vLLM's /health is an empty 200
  TEST_ASSERT_TRUE(parseModels(m.data(), m.size(), info));
  TEST_ASSERT_TRUE(parseVersion(ver.data(), ver.size(), info));
  return info;
}

static void test_vllm_fixture_values() {
  Sample s = parse(readVllm("metrics.txt"));
  TEST_ASSERT_EQUAL_STRING("qwen3.8-flash-next", s.model_name);
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_RUNNING));
  TEST_ASSERT_EQUAL_FLOAT(98189253, s.get(F_PROMPT_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(812177, s.get(F_GEN_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(82323200, s.get(F_CACHED_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(355241, s.get(F_KV_POOL_TOKENS));   // from the 1.1 KB cache_config_info line
  TEST_ASSERT_EQUAL_FLOAT(98189253, s.get(F_REQ_PROMPT));
  TEST_ASSERT_EQUAL_FLOAT(812177, s.get(F_REQ_GEN));
  TEST_ASSERT_EQUAL_FLOAT(15866053, s.get(F_REQ_COMPUTED));  // prompt − cached
  TEST_ASSERT_EQUAL_FLOAT(953736, s.get(F_DRAFT_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(494477, s.get(F_ACCEPTED_TOKENS));
  TEST_ASSERT_EQUAL_FLOAT(317912, s.get(F_DRAFTS));
  TEST_ASSERT_EQUAL_FLOAT(81, s.get(F_PREEMPTIONS));
  TEST_ASSERT_EQUAL_FLOAT(830, s.get(F_TTFT_COUNT));
  TEST_ASSERT_EQUAL_FLOAT(0, s.get(F_KV_POOL));
  TEST_ASSERT_TRUE(std::isnan(s.get(F_GEN_RUNNING)));  // TensorFold only
  for (const StreamSample& st : s.streams) TEST_ASSERT_FALSE(st.present);
  TEST_ASSERT_EQUAL(0, s.n_tensorfold);
  TEST_ASSERT_TRUE(s.n_vllm > 10);  // lines the suffix table recognises
}

static void test_vllm_identified_and_confirmed() {
  ServerInfo info = vllmInfo();
  TEST_ASSERT_EQUAL_STRING("0.33.0rc1.dev229+g3966924d5.d20261029", info.version);
  TEST_ASSERT_EQUAL_STRING("qwen3.8-flash-next", info.model);
  TEST_ASSERT_EQUAL_FLOAT(262144, info.context_length);  // max_model_len
  Identity id = identify(parse(readVllm("metrics.txt")), "uvicorn", info);
  TEST_ASSERT_EQUAL(Engine::VLLM, id.engine);
  TEST_ASSERT_TRUE(id.confirmed);
  TEST_ASSERT_FALSE(identify(parse(readVllm("metrics.txt")), "uvicorn", ServerInfo{}).confirmed);
}

static void test_vllm_derived_view() {
  ServerInfo info = vllmInfo();
  Sample a = parse(readVllm("metrics.txt"));
  Identity id = identify(a, "uvicorn", info);
  a.t_ms = 0;
  Sample b = a;
  b.t_ms = 2000;
  b.v[F_GEN_TOKENS] += 120;           // live counter moves while decoding
  b.v[F_REQ_GEN] += 400;              // a request finished: its tokens …
  b.v[F_DECODE_S] += 5;               // … and its decode time
  b.v[F_REQ_PROMPT] += 20000;
  b.v[F_PROMPT_TOKENS] += 20000;
  b.v[F_REQ_COMPUTED] += 5000;        // 15,000 of the prompt came from the cache
  b.v[F_PREFILL_S] += 2.5f;
  b.v[F_RUNNING] = 1;
  b.v[F_KV_POOL] = 0.25f;
  Deriver d;
  d.onSample(a, id, info);
  d.onSample(b, id, info);
  View v;
  d.fill(v, 2000, 2000, WifiLink::UP, 0);
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 60, v.tg_live);    // 120 live tokens / 2 s
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 80, v.tg_eng);     // 400 finished tokens / 5 s decode
  TEST_ASSERT_FLOAT_WITHIN(1e-3, 2000, v.pp_last);  // 5000 computed / 2.5 s prefill
  TEST_ASSERT_TRUE(v.pp_per_request);
  TEST_ASSERT_FLOAT_WITHIN(1, 88810, v.kv_tokens);  // 25 % of the 355,241-token pool
  TEST_ASSERT_EQUAL_FLOAT(355241, v.kv_capacity);
  TEST_ASSERT_FLOAT_WITHIN(0.05, 83.84, v.cache_hit_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.05, 51.85, v.mtp_pct);
  TEST_ASSERT_EQUAL(0, v.n_streams);
  Grid g;
  pages::overview(g, v);
  std::string dump = g.dump();
  printf("\n--- vLLM overview ---\n%s", dump.c_str());
  TEST_ASSERT_TRUE(dump.find("vLLM \xC2\xB7 qwen3.8-flash-next") != std::string::npos);
  TEST_ASSERT_TRUE(dump.find("89K/355K tok") != std::string::npos);
  // cache-hit / MTP are deriver-level (asserted above on v); the overview
  // Engine box is KV-only (owner decision, option B), so they are not rendered.
  TEST_ASSERT_TRUE(dump.find("nan") == std::string::npos);
}

static void test_footer_shows_server_position() {
  View v;
  v.server_index = 1;
  v.server_count = 2;
  Grid g;
  pages::overview(g, v);
  TEST_ASSERT_TRUE(g.dump().find("\xE2\x94\x98" "2/2" "\xE2\x94\x94") != std::string::npos);  // ┘2/2└, no ‹ ›
}

static void test_derived_view_renders_cleanly() {
  Rig r;
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0), r.id, r.info);
  r.d.onSample(r.at(2000, 180, 0, 0, 1.9f, 0, 1), r.id, r.info);
  View v = r.view(2100);
  Grid g;
  for (auto p : {pages::Page::OVERVIEW, pages::Page::GRAPHS}) {
    pages::draw(p, g, v);
    std::string d = g.dump();
    TEST_ASSERT_TRUE(d.find("nan") == std::string::npos);
    TEST_ASSERT_TRUE(d.find("TensorFold") != std::string::npos);
  }
  pages::draw(pages::Page::OVERVIEW, g, v);
  printf("\n--- live-derived overview ---\n%s", g.dump().c_str());
}

static void test_live_activity_states() {
  Rig r;
  // Idle
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0, 0), r.id, r.info);
  View v = r.view(500);
  TEST_ASSERT_EQUAL(Activity::IDLE, v.activity);
  TEST_ASSERT_EQUAL(ServerState::IDLE, v.state);

  // Queued (none running, requests waiting)
  Sample q = r.at(2000, 0, 0, 0, 0, 0, 0);
  q.v[F_WAITING] = 2;
  r.d.onSample(q, r.id, r.info);
  v = r.view(2500);
  TEST_ASSERT_EQUAL(Activity::QUEUED, v.activity);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);

  // Prefilling (running, no generated tokens yet, below stuck threshold)
  Sample pf = r.at(4000, 0, 0, 0, 0, 0, 1);
  pf.v[F_KV_POOL] = 0.05f;
  r.d.onSample(pf, r.id, r.info);
  v = r.view(4500);
  TEST_ASSERT_EQUAL(Activity::PREFILLING, v.activity);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);

  // Generating (tokens advancing)
  r.d.onSample(r.at(6000, 120, 0, 0, 1.5f, 0, 1), r.id, r.info);
  v = r.view(6500);
  TEST_ASSERT_EQUAL(Activity::GENERATING, v.activity);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);

  // Stale / Wi-Fi lost -> NO_DATA (never fake idle or stuck)
  v = r.view(20000);
  TEST_ASSERT_EQUAL(ServerState::STALE, v.state);
  TEST_ASSERT_EQUAL(Activity::NO_DATA, v.activity);
  v = r.view(6500, false);
  TEST_ASSERT_EQUAL(ServerState::NO_WIFI, v.state);
  TEST_ASSERT_EQUAL(Activity::NO_DATA, v.activity);
}

static void test_stuck_detection_and_recovery() {
  Rig r;
  r.d.setStuckAfterS(30);
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0, 0), r.id, r.info);
  // Request starts running at t=2s with no tokens generated.
  for (uint32_t t = 2000; t <= 30000; t += 2000) {
    Sample s = r.at(t, 0, 0, 0, 0, 0, 1);
    s.v[F_KV_POOL] = 0.1f;
    r.d.onSample(s, r.id, r.info);
  }
  // At t=30s elapsed since first running poll (t=2s) is 28s < 30s -> still prefilling.
  View v = r.view(30000);
  TEST_ASSERT_EQUAL(Activity::PREFILLING, v.activity);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);
  TEST_ASSERT_TRUE(std::isnan(v.stuck_s));

  // At t=32s elapsed is 30s >= 30s -> STUCK!
  Sample s32 = r.at(32000, 0, 0, 0, 0, 0, 1);
  s32.v[F_KV_POOL] = 0.1f;
  r.d.onSample(s32, r.id, r.info);
  v = r.view(32000);
  TEST_ASSERT_EQUAL(Activity::STUCK, v.activity);
  TEST_ASSERT_EQUAL(ServerState::STUCK, v.state);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 30.0f, v.stuck_s);
  TEST_ASSERT_TRUE(std::isnan(v.prefilling_s));

  // Tokens resume at t=34s -> recovers to GENERATING immediately.
  r.d.onSample(r.at(34000, 80, 0, 0, 1.0f, 0, 1), r.id, r.info);
  v = r.view(34000);
  TEST_ASSERT_EQUAL(Activity::GENERATING, v.activity);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);
  TEST_ASSERT_TRUE(std::isnan(v.stuck_s));

  // Now hang mid-decode (running stays 1, tokens stop advancing after t=34s).
  for (uint32_t t = 36000; t <= 64000; t += 2000) {
    r.d.onSample(r.at(t, 80, 0, 0, 1.0f, 0, 1), r.id, r.info);
  }
  v = r.view(64000);
  TEST_ASSERT_EQUAL(Activity::STUCK, v.activity);
  TEST_ASSERT_EQUAL(ServerState::STUCK, v.state);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 30.0f, v.stuck_s);

  // Request clears (running=0) -> recovers to IDLE.
  r.d.onSample(r.at(66000, 80, 0, 0, 1.0f, 0, 0), r.id, r.info);
  v = r.view(66000);
  TEST_ASSERT_EQUAL(Activity::IDLE, v.activity);
  TEST_ASSERT_EQUAL(ServerState::IDLE, v.state);

  // Disabled threshold (0) never marks STUCK.
  r.d.setStuckAfterS(0);
  for (uint32_t t = 68000; t <= 140000; t += 2000) {
    r.d.onSample(r.at(t, 80, 0, 0, 1.0f, 0, 1), r.id, r.info);
  }
  v = r.view(140000);
  TEST_ASSERT_EQUAL(Activity::PREFILLING, v.activity);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);

  // Missing generated-token counter: never falsely marks STUCK.
  Deriver no_tok(10);
  Sample m1 = r.at(0, 0, 0, 0, 0, 0, 1);
  m1.v[F_GEN_TOKENS] = NAN;
  m1.v[F_GEN_RUNNING] = NAN;
  m1.v[F_GEN_LIVE] = NAN;
  no_tok.onSample(m1, r.id, r.info);
  Sample m2 = m1;
  m2.t_ms = 20000;
  no_tok.onSample(m2, r.id, r.info);
  no_tok.fill(v, 20000, 2000, WifiLink::UP, 0);
  TEST_ASSERT_NOT_EQUAL(Activity::STUCK, v.activity);
}

static void test_prom_counter_keeps_single_tokens() {
  Sample s = parse("vllm:generation_tokens_total{model_name=\"m\"} 1000000002\n");
  TEST_ASSERT_TRUE(s.get(F_GEN_TOKENS) == 1000000002.0);
  Sample s2 = parse("vllm:generation_tokens_total{model_name=\"m\"} 1e39\n");
  TEST_ASSERT_TRUE(std::isnan(s2.get(F_GEN_TOKENS)));
}

// A counter past 2^24 loses single tokens while stored as float; with a slow
// stream (2 tokens per 2 s poll) the stuck timer must still see progress and
// never mark the request stuck.
static void test_stuck_with_huge_counters() {
  Rig r;
  r.d.setStuckAfterS(30);
  Sample s0 = r.at(0, 0, 0, 0, 0, 0, 0);
  s0.v[F_GEN_TOKENS] = 1e9;
  r.d.onSample(s0, r.id, r.info);
  for (int k = 1; k <= 40; k++) {
    Sample s = r.at(k * 2000u, 1, 0, 0, 0, 0, 1);  // running = 1 (the last argument)
    s.v[F_GEN_TOKENS] = 1e9 + 2.0 * k;             // 2 tokens per poll
    r.d.onSample(s, r.id, r.info);
  }
  View v = r.view(80000);
  TEST_ASSERT_NOT_EQUAL(Activity::STUCK, v.activity);
  TEST_ASSERT_NOT_EQUAL(ServerState::STUCK, v.state);
}

// millis() wraps after ~49.7 days: stuck timing must use unsigned differences.
static void test_stuck_across_millis_wrap() {
  Rig r;
  r.d.setStuckAfterS(30);
  const uint32_t t0 = 0xFFFFFFFFu - 9000u;  // wraps between the 5th and 6th poll
  r.d.onSample(r.at(t0, 0, 0, 0, 0, 0, 0), r.id, r.info);
  for (uint32_t k = 1; k <= 15; k++) r.d.onSample(r.at(t0 + k * 2000u, 0, 0, 0, 0, 0, 1), r.id, r.info);
  View v = r.view(t0 + 30000u);
  TEST_ASSERT_EQUAL(Activity::PREFILLING, v.activity);  // 28 s since the first running poll
  r.d.onSample(r.at(t0 + 32000u, 0, 0, 0, 0, 0, 1), r.id, r.info);
  v = r.view(t0 + 32000u);
  TEST_ASSERT_EQUAL(Activity::STUCK, v.activity);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 30.0f, v.stuck_s);
}

static HealthSample parseHealthProm(const std::string& body, size_t chunk = 4096) {
  HealthSample hs;
  HealthPromParser p(hs);
  for (size_t i = 0; i < body.size(); i += chunk) p.feed(body.data() + i, std::min(chunk, body.size() - i));
  p.finish();
  return hs;
}

static void test_health_prom_dgx_spark_fixture() {
  const std::string body = readFixtureIn("nv-monitor-dgx-spark", "metrics.txt");
  HealthSample a = parseHealthProm(body);
  HealthSample b = parseHealthProm(body, 1);  // byte-by-byte streaming must match
  TEST_ASSERT_EQUAL_STRING("NVIDIA GB10", a.gpu_name);
  TEST_ASSERT_EQUAL_STRING(a.gpu_name, b.gpu_name);
  TEST_ASSERT_EQUAL_UINT8(1, a.gpu_count);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 72.0f, a.gpu_temp_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 48.5f, a.gpu_power_w);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 84.0f, a.gpu_util_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 2100.0f, a.gpu_clock_mhz);  // graphics only, not 2500 memory clock
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 84.0f, a.gpu_temp_peak_30m);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 92.4f, a.gpu_power_peak_30m);
  TEST_ASSERT_TRUE(std::isnan(a.gpu_mem_total_b));  // GB10 unified memory omits NVML VRAM
  TEST_ASSERT_TRUE(std::isnan(a.gpu_mem_used_b));
  TEST_ASSERT_FALSE(a.has_throttle);

  // Hottest thermal zone, ConnectX NIC, CPU overall (not summed per core), 1m load, root "/" disk
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 86.0f, a.cpu_temp_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 91.0f, a.cpu_temp_peak_30m);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 54.0f, a.nic_temp_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 34.5f, a.cpu_util_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 3900.0f, a.cpu_freq_mhz);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 4.12f, a.load_1m);
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 137438953472.0f, a.mem_total_b);
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 101146480640.0f, a.mem_used_b);
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 19756849561.0f, a.mem_bufcache_b);
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 1023275991040.0f, a.disk_total_b);  // "/" preferred over "/boot/efi"
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 657129996288.0f, a.disk_used_b);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 388800.0f, a.uptime_s);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, a.gpu_power_w, b.gpu_power_w);
  TEST_ASSERT_EQUAL_UINT16(a.matched, b.matched);
}

static void test_health_prom_discrete_multi_gpu_and_throttle() {
  const char* body =
      "nv_gpu_info{gpu=\"0\",name=\"RTX 6000 Ada\"} 1\n"
      "nv_gpu_info{gpu=\"1\",name=\"RTX 6000 Ada\"} 1\n"
      "nv_gpu_temperature_celsius{gpu=\"0\"} 68\n"
      "nv_gpu_temperature_celsius{gpu=\"1\"} 79\n"
      "nv_gpu_power_watts{gpu=\"0\"} 180.5\n"
      "nv_gpu_power_watts{gpu=\"1\"} 210.0\n"
      "nv_gpu_utilization_percent{gpu=\"0\"} 50\n"
      "nv_gpu_utilization_percent{gpu=\"1\"} 92\n"
      "nv_gpu_memory_total_bytes{gpu=\"0\"} 51539607552\n"
      "nv_gpu_memory_total_bytes{gpu=\"1\"} 51539607552\n"
      "nv_gpu_memory_used_bytes{gpu=\"0\"} 25769803776\n"
      "nv_gpu_memory_used_bytes{gpu=\"1\"} 38654705664\n"
      "nv_gpu_fan_speed_percent{gpu=\"0\"} 55\n"
      "nv_gpu_fan_speed_percent{gpu=\"1\"} 70\n"
      "nv_gpu_throttle_reasons{gpu=\"0\"} 1\n"   // GpuIdle (harmless)
      "nv_gpu_throttle_reasons{gpu=\"1\"} 32\n"  // 0x20 SW Thermal Slowdown
      "nv_cpu_temperature_celsius 0\n"           // unreadable sysfs -> must stay NaN!
      "nv_cpu_frequency_mhz 0\n";                // unreadable sysfs -> must stay NaN!
  HealthSample hs = parseHealthProm(body);
  TEST_ASSERT_EQUAL_UINT8(2, hs.gpu_count);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 79.0f, hs.gpu_temp_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 390.5f, hs.gpu_power_w);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 92.0f, hs.gpu_util_pct);
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 103079215104.0f, hs.gpu_mem_total_b);
  TEST_ASSERT_FLOAT_WITHIN(1e6f, 64424509440.0f, hs.gpu_mem_used_b);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 70.0f, hs.gpu_fan_pct);
  TEST_ASSERT_TRUE(hs.has_throttle);
  TEST_ASSERT_EQUAL_STRING("SW thermal", healthThrottleLabel(hs.gpu_throttle_mask));
  TEST_ASSERT_NULL(healthThrottleLabel(0x01u | 0x02u));  // idle + app clocks are not slowdowns
  TEST_ASSERT_EQUAL_STRING("SW power cap", healthThrottleLabel(0x04u));
  TEST_ASSERT_EQUAL_STRING("HW thermal", healthThrottleLabel(0x40u | 0x20u));
  TEST_ASSERT_TRUE(std::isnan(hs.cpu_temp_c));
  TEST_ASSERT_TRUE(std::isnan(hs.cpu_freq_mhz));
}

// Hostile / broken nv-monitor replies: out-of-range values are dropped (they
// would overrun the page's fixed-width fields), sums that overflow become
// "no data", and the throttle cast never sees an out-of-range double.
static void test_health_prom_hostile_values() {
  std::string body =
      "nv_gpu_temperature_celsius{gpu=\"0\"} 1e30\n"
      "nv_cpu_temperature_celsius 999.7\n"
      "nv_nic_asic_temperature_celsius -5\n"
      "nv_gpu_utilization_percent{gpu=\"0\"} 500\n"
      "nv_gpu_fan_speed_percent{gpu=\"0\"} NaN\n"
      "nv_gpu_power_watts{gpu=\"0\"} 3e38\n"
      "nv_gpu_power_watts{gpu=\"1\"} 3e38\n"
      "nv_gpu_memory_total_bytes{gpu=\"0\"} 3e38\n"
      "nv_gpu_memory_total_bytes{gpu=\"1\"} 3e38\n"
      "nv_gpu_clock_mhz{gpu=\"0\",type=\"graphics\"} +Inf\n"
      "nv_cpu_frequency_mhz 1e9\n"
      "nv_load_average{interval=\"1m\"} 1e12\n"
      "nv_gpu_throttle_reasons{gpu=\"0\"} 1e20\n"
      "nv_cpu_usage_percent{cpu=\"overall\"} 100\n";
  body += "nv_gpu_info{name=\"" + std::string(2000, 'A') + "\"} 1\n";  // overlong line: skipped
  for (int i = 0; i < 300; i++) body += "nv_gpu_info{gpu=\"" + std::to_string(i) + "\",name=\"X\"} 1\n";
  const HealthSample hs = parseHealthProm(body, 7);
  TEST_ASSERT_TRUE(std::isnan(hs.gpu_temp_c));
  TEST_ASSERT_TRUE(std::isnan(hs.cpu_temp_c));
  TEST_ASSERT_TRUE(std::isnan(hs.nic_temp_c));
  TEST_ASSERT_TRUE(std::isnan(hs.gpu_util_pct));
  TEST_ASSERT_TRUE(std::isnan(hs.gpu_fan_pct));
  TEST_ASSERT_TRUE(std::isnan(hs.gpu_power_w));
  TEST_ASSERT_TRUE(std::isnan(hs.gpu_mem_total_b));
  TEST_ASSERT_TRUE(std::isnan(hs.gpu_clock_mhz));
  TEST_ASSERT_TRUE(std::isnan(hs.cpu_freq_mhz));
  TEST_ASSERT_TRUE(std::isnan(hs.load_1m));
  TEST_ASSERT_FALSE(hs.has_throttle);
  TEST_ASSERT_EQUAL_FLOAT(100.0f, hs.cpu_util_pct);
  TEST_ASSERT_EQUAL_UINT8(255, hs.gpu_count);  // saturates instead of wrapping to 0
  TEST_ASSERT_EQUAL_STRING("X", hs.gpu_name);
}

// Cheap fuzz: random mutations of the real fixture, fed in random chunk sizes,
// never crash and never produce a value the page cannot lay out.
static void test_health_prom_fuzz() {
  const std::string base = readFixtureIn("nv-monitor-dgx-spark", "metrics.txt");
  uint32_t seed = 12345;
  auto rnd = [&]() { return seed = seed * 1103515245u + 12345u, (seed >> 16) & 0x7FFF; };
  const char junk[] = "{}\"\\=, \n\r\t#e+-.9Inf\xC3\xFF";
  for (int iter = 0; iter < 400; iter++) {
    std::string b = base;
    for (int m = 0; m < 20; m++) {
      const size_t at = rnd() % b.size();
      switch (rnd() % 3) {
        case 0: b[at] = junk[rnd() % (sizeof junk - 1)]; break;
        case 1: b.erase(at, 1 + rnd() % 8); break;
        default: b.insert(at, std::string(1 + rnd() % 600, junk[rnd() % (sizeof junk - 1)]));
      }
      if (b.empty()) b = "x";
    }
    const HealthSample hs = parseHealthProm(b, 1 + rnd() % 97);
    for (float t : {hs.gpu_temp_c, hs.cpu_temp_c, hs.nic_temp_c, hs.gpu_temp_peak_30m, hs.cpu_temp_peak_30m})
      TEST_ASSERT_TRUE(std::isnan(t) || (t > 0 && t < 999.5f));
    for (float p : {hs.gpu_util_pct, hs.gpu_fan_pct, hs.cpu_util_pct}) TEST_ASSERT_TRUE(std::isnan(p) || (p >= 0 && p <= 100));
    TEST_ASSERT_TRUE(std::isnan(hs.gpu_power_w) || (hs.gpu_power_w >= 0 && hs.gpu_power_w < 10000));
    TEST_ASSERT_TRUE(strlen(hs.gpu_name) < sizeof hs.gpu_name);
  }
}

// The UI reads millis() before taking the lock, so the poller may have stored a
// later time; and millis() wraps after ~49.7 days. Neither may flip health to
// stale or fire / hide the stuck hint.
static void test_health_timing_race_and_wrap() {
  for (uint32_t t0 : {2000u, 0xFFFFFFFFu - 20000u}) {
    Rig r;
    HealthThresholds th;
    th.stuck_s = 15;
    r.d.setHealthConfig(true, th);
    HealthSample hs = parseHealthProm(readFixtureIn("nv-monitor-dgx-spark", "metrics.txt"));
    hs.gpu_util_pct = 95.0f;
    hs.gpu_power_w = 22.0f;
    for (uint32_t k = 0; k <= 10; k++) {  // running, 0 tok/s, low power, 20 s
      const uint32_t t = t0 + k * 2000u;
      r.d.onSample(r.at(t, 100, 0, 0, 1.0f, 0, 1), r.id, r.info);
      hs.t_ms = t;
      r.d.onHealthSample(hs);
    }
    const uint32_t last = t0 + 20000u;
    View v = r.view(last - 5);  // UI clock read just before the poller's
    TEST_ASSERT_TRUE(v.health.ok);
    TEST_ASSERT_FALSE(v.health.stale);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, v.health.age_s);
    v = r.view(last + 1000u);
    TEST_ASSERT_TRUE(v.health.stuck_hint);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 19.0f, v.health.stuck_s);  // tracking starts at the 2nd sample
  }
}

static void test_health_deriver_and_stuck_hint() {
  Rig r;
  // Disabled by default -> shows nothing
  r.d.onSample(r.at(0, 0, 0, 0, 0, 0), r.id, r.info);
  TEST_ASSERT_FALSE(r.view(1000).health.enabled);

  HealthThresholds th;
  th.stuck_util_pct = 80.0f;
  th.stuck_power_w = 30.0f;
  th.stuck_s = 15;
  r.d.setHealthConfig(true, th);

  HealthSample hs = parseHealthProm(readFixtureIn("nv-monitor-dgx-spark", "metrics.txt"));
  hs.t_ms = 2000;
  r.d.onSample(r.at(2000, 100, 0, 0, 1.0f, 0, 1), r.id, r.info);  // active decode (tg = 50/s)
  r.d.onHealthSample(hs);
  View v = r.view(2500);
  TEST_ASSERT_TRUE(v.health.enabled);
  TEST_ASSERT_TRUE(v.health.ok);
  TEST_ASSERT_TRUE(v.health.unified_mem);
  TEST_ASSERT_FALSE(v.health.stuck_hint);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 73.6f, v.health.mem_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 64.2f, v.health.disk_pct);

  // Active prefill: running=1, tg=0, high util (95%), HIGH power (75W) -> NOT stuck!
  hs.gpu_util_pct = 95.0f;
  hs.gpu_power_w = 75.0f;
  hs.t_ms = 4000;
  r.d.onSample(r.at(4000, 100, 0, 0, 1.0f, 0, 1), r.id, r.info);
  r.d.onHealthSample(hs);
  TEST_ASSERT_FALSE(r.view(25000).health.stuck_hint);

  // Hung engine: running=1, tg=0, high util (95%), LOW power (22W)
  hs.gpu_power_w = 22.0f;
  hs.t_ms = 10000;
  r.d.onSample(r.at(10000, 100, 0, 0, 1.0f, 0, 1), r.id, r.info);
  r.d.onHealthSample(hs);
  TEST_ASSERT_FALSE(r.view(18000).health.stuck_hint);  // only 8s (< 15s)

  hs.t_ms = 26000;
  r.d.onSample(r.at(26000, 100, 0, 0, 1.0f, 0, 1), r.id, r.info);
  r.d.onHealthSample(hs);
  v = r.view(26000);
  TEST_ASSERT_TRUE(v.health.stuck_hint);
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 16.0f, v.health.stuck_s);

  // Tokens advance again -> stuck hint clears immediately
  hs.t_ms = 28000;
  r.d.onSample(r.at(28000, 150, 0, 0, 1.5f, 0, 1), r.id, r.info);
  r.d.onHealthSample(hs);
  TEST_ASSERT_FALSE(r.view(28500).health.stuck_hint);

  // 3 health failures mark health stale with error while LLM engine stays OK BUSY
  r.d.onHealthFailure(30000, "http 401");
  r.d.onHealthFailure(32000, "http 401");
  r.d.onHealthFailure(34000, "http 401");
  r.d.onSample(r.at(34000, 200, 0, 0, 2.0f, 0, 1), r.id, r.info);
  v = r.view(34500);
  TEST_ASSERT_EQUAL(ServerState::BUSY, v.state);
  TEST_ASSERT_FALSE(v.health.ok);
  TEST_ASSERT_TRUE(v.health.stale);
  TEST_ASSERT_EQUAL_STRING("http 401", v.health.error);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_fixture_values);
  RUN_TEST(test_byte_by_byte_feed_matches);
  RUN_TEST(test_overlong_line_skipped);
  RUN_TEST(test_appendix_a_streams);
  RUN_TEST(test_labels);
  RUN_TEST(test_health_and_models);
  RUN_TEST(test_identify_tensorfold);
  RUN_TEST(test_identify_vllm);
  RUN_TEST(test_identify_unknown);
  RUN_TEST(test_rates);
  RUN_TEST(test_idle_wall_rate_is_zero_engine_rate_no_data);
  RUN_TEST(test_restart_detected);
  RUN_TEST(test_resume_after_pause);
  RUN_TEST(test_restart_while_paused);
  RUN_TEST(test_failures_stale_down_nowifi);
  RUN_TEST(test_not_an_engine);
  RUN_TEST(test_prefilling_and_per_request_pp);
  RUN_TEST(test_tf_health_build_values);
  RUN_TEST(test_tf_health_large);
  RUN_TEST(test_tf_health_build_live_tg_and_pp);
  RUN_TEST(test_vllm_fixture_values);
  RUN_TEST(test_vllm_identified_and_confirmed);
  RUN_TEST(test_vllm_derived_view);
  RUN_TEST(test_footer_shows_server_position);
  RUN_TEST(test_derived_view_renders_cleanly);
  RUN_TEST(test_finished_stream_lingers);
  RUN_TEST(test_done_rows_count_as_nothing_running);
  RUN_TEST(test_done_row_has_the_final_figures);
  RUN_TEST(test_done_linger_never_hides_a_queued_row);
  RUN_TEST(test_first_token_time_is_kept);
  RUN_TEST(test_first_token_time_is_cleared_for_another_model_or_engine);
  RUN_TEST(test_paused_stale_hold_and_recovery);
  RUN_TEST(test_paused_from_boot);
  RUN_TEST(test_paused_header);
  RUN_TEST(test_wifi_connecting_at_boot);
  RUN_TEST(test_live_activity_states);
  RUN_TEST(test_stuck_detection_and_recovery);
  RUN_TEST(test_prom_counter_keeps_single_tokens);
  RUN_TEST(test_stuck_with_huge_counters);
  RUN_TEST(test_stuck_across_millis_wrap);
  RUN_TEST(test_health_prom_dgx_spark_fixture);
  RUN_TEST(test_health_prom_discrete_multi_gpu_and_throttle);
  RUN_TEST(test_health_deriver_and_stuck_hint);
  RUN_TEST(test_health_prom_hostile_values);
  RUN_TEST(test_health_prom_fuzz);
  RUN_TEST(test_health_timing_race_and_wrap);
  return UNITY_END();
}
