// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "poller.h"
#include "serial_log.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <atomic>

#include "http_get.h"
#include "metrics/derive.h"
#include "metrics/health_prom.h"
#include "metrics/prom.h"
#include "metrics/server_info.h"
#include "wifi.h"

namespace poller {

namespace {

constexpr uint32_t INFO_EVERY_MS = 30000;
constexpr uint32_t HEALTH_BACKOFF_MS = 10000;  // retry cap when health endpoint is down
constexpr uint32_t BACKOFF_MS[] = {2000, 4000, 9000};  // SPEC.md §8; capped at 9 s (user, 2026-11-08)
constexpr int BACKOFF_N = sizeof BACKOFF_MS / sizeof BACKOFF_MS[0];

struct Timing {
  std::atomic<uint32_t> poll_ms;
  uint32_t connect_ms, read_ms;
} g_timing;

// Collects a small JSON body. TensorFold's /health grew to 2.7 KB on the
// 2026-11 build (per-stream details), so the default 8 KB leaves headroom.
struct Buffer {
  char data[JSON_BUF_BYTES];
  size_t len = 0;
  bool truncated = false;
};
void toBuffer(const char* d, size_t n, void* ctx) {
  Buffer* b = (Buffer*)ctx;
  size_t room = sizeof b->data - 1 - b->len;
  if (n > room) {
    n = room;
    b->truncated = true;
  }
  memcpy(b->data + b->len, d, n);
  b->len += n;
}
void toParser(const char* d, size_t n, void* ctx) { ((PromParser*)ctx)->feed(d, n); }
void toHealthParser(const char* d, size_t n, void* ctx) { ((HealthPromParser*)ctx)->feed(d, n); }

HealthThresholds configuredThresholds() {
  HealthThresholds t;
  t.temp_warn_c = (float)HEALTH_TEMP_WARN_C;
  t.temp_crit_c = (float)HEALTH_TEMP_CRIT_C;
  t.power_warn_w = (float)HEALTH_POWER_WARN_W;
  t.power_crit_w = (float)HEALTH_POWER_CRIT_W;
  t.mem_warn_pct = (float)HEALTH_MEM_WARN_PCT;
  t.mem_crit_pct = (float)HEALTH_MEM_CRIT_PCT;
  t.cpu_warn_pct = (float)HEALTH_CPU_WARN_PCT;
  t.cpu_crit_pct = (float)HEALTH_CPU_CRIT_PCT;
  t.disk_warn_pct = (float)HEALTH_DISK_WARN_PCT;
  t.disk_crit_pct = (float)HEALTH_DISK_CRIT_PCT;
  t.stuck_util_pct = (float)HEALTH_STUCK_UTIL_PCT;
  t.stuck_power_w = (float)HEALTH_STUCK_POWER_W;
  t.stuck_s = (uint16_t)HEALTH_STUCK_S;
  return t;
}

// Everything for one server. Allocated once at start-up.
struct Slot {
  int index;
  ServerCfg cfg;
  char label[24];          // for the serial log
  SemaphoreHandle_t lock;
  Deriver deriver;         // guarded by lock
  uint32_t retry_at = 0;   // guarded by lock
  char ip[16] = "";        // guarded by lock: last resolved address
  char json_note[40] = "";  // guarded by lock: why an info reply was unusable, for the footer
  const char* note_path = nullptr;  // task only: the request json_note is about
  ServerInfo info;         // task only
  Sample sample;           // task only
  Buffer json;             // task only
  View log_view;           // task only (serial value line)
  TaskHandle_t handle = nullptr;
  std::atomic<uint32_t> poll_after{0};  // millis(): first poll after a switch waits for this
};

static_assert(sizeof Slot::json_note == sizeof View::status, "json_note is copied into the footer");

Slot* g_slots[4];
int g_count = 0;
std::atomic<uint32_t> g_generation[4];
std::atomic<int> g_active{0};  // only this server is polled (the one on screen)
std::atomic<bool> g_proven{false};  // a /metrics read succeeded since boot (confirms an OTA trial boot)
// On a switch the UI redraws the whole screen at once; the new server's
// first poll waits this long so the two PSRAM bursts don't overlap
// (bring-up §2.9; user request, 2026-11-08).
constexpr uint32_t SWITCH_POLL_DELAY_MS = 150;

// Sleeps up to ms; setActive() wakes it early.
void nap(uint32_t ms) { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms)); }

bool fetchJson(Slot& s, const char* path, bool (*parse)(const char*, size_t, ServerInfo&)) {
  s.json.len = 0;
  s.json.truncated = false;
  http::Result r = http::get(s.cfg.host, s.cfg.port, path, toBuffer, &s.json, g_timing.connect_ms,
                             g_timing.read_ms, false, HTTP_MAX_MS, API_TOKEN);
  const bool got = r.err == http::Err::OK && !s.json.truncated;
  const bool ok = got && parse(s.json.data, s.json.len, s.info);
  // A reply that arrived but can't be used goes on the footer; vLLM's empty
  // /health is normal (the engine is told by /version), so it doesn't count.
  const char* screen_note = s.json.truncated ? "too large" : got && !ok && s.json.len ? "bad JSON" : nullptr;
  [[maybe_unused]] const char* log_note =
      s.json.truncated ? "truncated (over JSON_BUF_BYTES)" : got && !ok && s.json.len ? "invalid JSON" : nullptr;
  const bool clears = ok && s.note_path &&
                      (strcmp(s.note_path, path) == 0 ||
                       (strcmp(path, "/version") == 0 && strcmp(s.note_path, "/health") == 0));
  if (screen_note || clears) {
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (screen_note) snprintf(s.json_note, sizeof s.json_note, "%s %s", path, screen_note);
    else s.json_note[0] = '\0';
    xSemaphoreGive(s.lock);
    s.note_path = screen_note ? path : nullptr;
  }
  LOGF("[%s] %-11s %s, %u B, %u ms%s%s\n", s.label, path, ok ? "ok" : "failed",
       (unsigned)r.bytes, (unsigned)r.ms, log_note ? ": " : "", log_note ? log_note : "");
  return ok;
}

// One line of derived values per poll, for checking the screen against the
// server (and the Wi-Fi bars against the real signal).
void logValues(Slot& s) {
  if (!SERIAL_LOG) return;  // the fill() below is only for the log line
  View& v = s.log_view;
  xSemaphoreTake(s.lock, portMAX_DELAY);
  s.deriver.fill(v, millis(), g_timing.poll_ms, WifiLink::UP, 0);
  xSemaphoreGive(s.lock);
  LOGF("[%s]   tg %.1f (eng %.1f) pp last %.1f%s%s run %.0f wait %.0f kv %.1f%% "
       "ttft %.2fs mtp %.1f%% rssi %d dBm\n",
       s.label, v.tg_live, v.tg_eng, v.pp_last, isnan(v.prefilling_s) ? "" : " PREFILLING",
       v.activity == Activity::STUCK ? " STUCK" : "",
       v.running, v.waiting, v.kv_pct, v.ttft_cum, v.mtp_pct, net::rssi());
}

void task(void* arg) {
  Slot& s = *(Slot*)arg;
  std::atomic<uint32_t>& gen = g_generation[s.index];
  bool need_models = true, need_info = true;
  uint32_t last_info = 0;
  uint32_t health_next_ms = 0;
  Engine engine = Engine::UNKNOWN;

  for (;;) {
    if (g_active.load() != s.index) {  // off screen: don't poll (setActive() wakes us)
      nap(1000);
      continue;
    }
    const int32_t hold = (int32_t)(s.poll_after.load() - millis());
    if (hold > 0) {  // just switched to: let the redraw finish first
      nap(hold);
      continue;
    }
    net::waitTimeSync();  // another task's time sync still on the air: let it finish
    const uint32_t start = millis();
    if (!net::up()) {
      nap(500);
      gen++;
      continue;
    }

    // Engine facts: TensorFold has /health, vLLM has /version (its /health
    // is an empty 200). Until the engine is known, try both.
    if (need_info || start - last_info >= INFO_EVERY_MS) {
      bool ok = false;
      if (engine != Engine::VLLM) ok = fetchJson(s, "/health", parseHealth);
      if (!ok && engine != Engine::TENSORFOLD) ok = fetchJson(s, "/version", parseVersion);
      need_info = !ok;
      last_info = start;
    }
    if (need_models) need_models = !fetchJson(s, "/v1/models", parseModels);

    s.sample = Sample();
    PromParser parser(s.sample);
    http::Result r = http::get(s.cfg.host, s.cfg.port, "/metrics", toParser, &parser,
                               g_timing.connect_ms, g_timing.read_ms, false, HTTP_MAX_MS, API_TOKEN);
    parser.finish();
    s.sample.t_ms = millis();
    if (r.ip[0]) {
      xSemaphoreTake(s.lock, portMAX_DELAY);
      memcpy(s.ip, r.ip, sizeof s.ip);
      xSemaphoreGive(s.lock);
    }

    uint32_t wait = g_timing.poll_ms;
    bool steady = true;  // false while backing off: that wait is not the poll interval
    if (r.err == http::Err::OK) {
      g_proven = true;
      Identity id = identify(s.sample, r.server, s.info);
      if (id.engine != engine && id.engine != Engine::UNKNOWN) {
        engine = id.engine;  // re-read the engine's own info endpoint
        need_info = true;
      }
          xSemaphoreTake(s.lock, portMAX_DELAY);
      bool restart = s.deriver.onSample(s.sample, id, s.info);
      xSemaphoreGive(s.lock);
      if (restart) need_models = need_info = true;
      LOGF("[%s] /metrics    ok, %u B, %u ms, %s%s, %u lines (%u used)%s\n", s.label,
           (unsigned)r.bytes, (unsigned)r.ms, engineName(id.engine),
           id.confirmed ? "" : " (unconfirmed)", (unsigned)prom_lines,
           (unsigned)prom_matched, restart ? ", RESTART" : "");
      logValues(s);
    } else {
      char why[32];
      http::describe(r, s.cfg.host, why, sizeof why);
      xSemaphoreTake(s.lock, portMAX_DELAY);
      s.deriver.onFailure(s.sample.t_ms, why, r.paused);
      int fails = s.deriver.consecutiveFailures();
      xSemaphoreGive(s.lock);
      if (fails >= 3) {
        int i = fails - 3;
        wait = BACKOFF_MS[i < BACKOFF_N ? i : BACKOFF_N - 1];
        steady = false;
        need_models = need_info = true;  // re-read everything when it comes back
      }
      LOGF("[%s] /metrics    FAILED: %s (%u ms), retry in %u ms\n", s.label, why,
           (unsigned)r.ms, (unsigned)wait);
    }

    // Optional nv-monitor health poll (never affects engine state; backs off on failure).
    if (hasHealth(s.cfg) && (health_next_ms == 0 || (int32_t)(millis() - health_next_ms) >= 0)) {
      HealthSample hs;
      http::Result hr;
      [[maybe_unused]] uint32_t hlines = 0;
      {
        HealthPromParser hparser(hs);
        hr = http::get(s.cfg.health_host, healthPort(s.cfg), "/metrics", toHealthParser, &hparser,
                       g_timing.connect_ms, g_timing.read_ms, false, HTTP_MAX_MS, s.cfg.health_token);
        hparser.finish();
        hlines = hparser.lines();
      }
      hs.t_ms = millis();
      if (hr.err == http::Err::OK && hs.matched > 0) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        s.deriver.onHealthSample(hs);
        xSemaphoreGive(s.lock);
        health_next_ms = 0;
        LOGF("[%s] health      ok, %u B, %u ms, %u lines (%u used), gpu %.0fC %.1fW %.0f%% zone %.0fC\n",
             s.label, (unsigned)hr.bytes, (unsigned)hr.ms, (unsigned)hlines, (unsigned)hs.matched,
             hs.gpu_temp_c, hs.gpu_power_w, hs.gpu_util_pct, hs.cpu_temp_c);
      } else {
        char hwhy[32];
        if (hr.err == http::Err::OK) snprintf(hwhy, sizeof hwhy, "not nv-monitor");
        else http::describe(hr, s.cfg.health_host, hwhy, sizeof hwhy);
        xSemaphoreTake(s.lock, portMAX_DELAY);
        s.deriver.onHealthFailure(hs.t_ms, hwhy);
        int hfails = s.deriver.healthConsecutiveFailures();
        xSemaphoreGive(s.lock);
        if (hfails >= 3) health_next_ms = (hs.t_ms + HEALTH_BACKOFF_MS) | 1;
        LOGF("[%s] health      FAILED: %s (%u ms)\n", s.label, hwhy, (unsigned)hr.ms);
      }
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.retry_at = start + wait;
    xSemaphoreGive(s.lock);
    gen++;

    net::syncTimeIfDue();  // in the gap between polls; a slow answer delays the next poll
    // A Settings step wakes this nap (setPollMs): the new interval counts from the poll's start, not after the old one.
    for (;;) {
      const uint32_t w = steady ? g_timing.poll_ms.load() : wait;
      const uint32_t elapsed = millis() - start;
      if (elapsed >= w || g_active.load() != s.index) break;
      nap(w - elapsed);
    }
  }
}

}  // namespace

void begin(const ServerCfg* servers, int count, int active, uint32_t poll_ms, uint32_t connect_ms,
           uint32_t read_ms, uint32_t stuck_after_s) {
  g_active = active;
  g_timing.poll_ms = poll_ms;
  g_timing.connect_ms = connect_ms;
  g_timing.read_ms = read_ms;
  g_count = count < 4 ? count : 4;
  for (int i = 0; i < g_count; i++) {
    Slot* s = new Slot();
    s->index = i;
    s->cfg = servers[i];
    s->deriver.setStuckAfterS(stuck_after_s);
    if (s->cfg.name) {
      snprintf(s->label, sizeof s->label, "%s", s->cfg.name);
    } else {
      const char* dot = strchr(s->cfg.host, '.');
      snprintf(s->label, sizeof s->label, "%.*s", dot ? (int)(dot - s->cfg.host) : 23, s->cfg.host);
    }
    s->lock = xSemaphoreCreateMutex();
    s->deriver.setHealthConfig(hasHealth(s->cfg), configuredThresholds());
    g_slots[i] = s;
    char name[16];
    snprintf(name, sizeof name, "poll%d", i);
    xTaskCreatePinnedToCore(task, name, 10240, s, 1, &s->handle, 0);  // parser holds a 2 KB line
  }
}

int count() { return g_count; }

void setActive(int index) {
  if (index < 0 || index >= g_count || index == g_active.load()) return;
  Slot& s = *g_slots[index];
  // Before the caller redraws: keep the history, but show no rates that
  // span the pause, and "connecting…" until the first poll is in.
  xSemaphoreTake(s.lock, portMAX_DELAY);
  s.deriver.onResume();
  xSemaphoreGive(s.lock);
  s.poll_after = millis() + SWITCH_POLL_DELAY_MS;
  g_active = index;
  if (s.handle) xTaskNotifyGive(s.handle);  // polls after SWITCH_POLL_DELAY_MS
  LOGF("[%s] polling (others paused)\n", s.label);
}

void setPollMs(uint32_t ms) {
  g_timing.poll_ms = ms;
  for (int i = 0; i < g_count; i++)
    if (g_slots[i]->handle) xTaskNotifyGive(g_slots[i]->handle);  // a poll napping out the old interval re-checks it
}
uint32_t pollMs() { return g_timing.poll_ms; }

void snapshot(int index, View& v, WifiLink link) {
  if (index < 0 || index >= g_count) return;
  Slot& s = *g_slots[index];
  const uint32_t now = millis();
  xSemaphoreTake(s.lock, portMAX_DELAY);
  const uint32_t retry = (int32_t)(s.retry_at - now) > 0 ? s.retry_at - now : 0;
  s.deriver.fill(v, now, g_timing.poll_ms, link, retry);
  memcpy(v.server_ip, s.ip, sizeof v.server_ip);
  const bool healthy = v.state == ServerState::IDLE || v.state == ServerState::BUSY ||
                       v.state == ServerState::WARMING;
  if (healthy && s.json_note[0]) memcpy(v.status, s.json_note, sizeof v.status);
  xSemaphoreGive(s.lock);
}

uint32_t generation(int index) {
  return (index >= 0 && index < g_count) ? g_generation[index].load() : 0;
}

bool proven() { return g_proven; }

}  // namespace poller
