// Agent grid networking (local addition, not upstream). See agents.h.
#include "agents.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <atomic>

#include "app_config.h"
#include "http_get.h"
#include "serial_log.h"
#include "wifi.h"

namespace agents {

namespace {

constexpr uint32_t POLL_EVERY_MS = 2000, BACKGROUND_EVERY_MS = 5000;  // page shown / another page shown

struct Body {
  char data[7168];  // 16 lines of at most 414 bytes (the bridge's field caps + 8 bars + newline) = 6624
  size_t len = 0;
};
void toBody(const char* d, size_t n, void* ctx) {
  Body* b = (Body*)ctx;
  const size_t room = sizeof b->data - 1 - b->len;
  if (n > room) n = room;
  memcpy(b->data + b->len, d, n);
  b->len += n;
  b->data[b->len] = '\0';
}

SemaphoreHandle_t g_lock;
AgentsView g_view;          // guarded by g_lock
bool g_pending_show = false;  // guarded by g_lock: the pending tap is a "show"
char g_pending[96] = "";    // guarded by g_lock: "/act?..." path waiting to be sent
uint32_t g_pending_ms = 0;  // guarded by g_lock: when it was queued
std::atomic<bool> g_active{false}, g_paused{false}, g_kick{false};
std::atomic<uint8_t> g_filter{0};
std::atomic<int> g_offset{0};
std::atomic<uint32_t> g_gen{0}, g_alerts{0};
uint32_t g_connect_ms, g_read_ms;

void setStatus(const char* s, bool result = false) {  // result: a tap's outcome, which later gives way to health
  xSemaphoreTake(g_lock, portMAX_DELAY);
  snprintf(g_view.status, sizeof g_view.status, "%s", s);
  g_view.status_ms = result ? millis() : 0;
  xSemaphoreGive(g_lock);
  g_gen++;
}

http::Result fetch(const char* path, Body& body, bool error_body = false) {
  body.len = 0;
  body.data[0] = '\0';
  // Taps wait on the Orca CLI, so allow far longer than a metrics read.
  return http::get(AGENTS_HOST, AGENTS_PORT, path, toBody, &body, g_connect_ms, g_read_ms + 8000, error_body);
}

void task(void*) {
  static Body body;
  static AgentsView parsed;
  char path[96];
  int need = -1;  // agents needing the user at the last successful poll; -1 = none yet
  for (;;) {
    if (!net::up()) {
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    // Taps go out even while the poll is paused, and never late: one that
    // waited too long (slow fetch, Wi-Fi down) is dropped, not sent on wake.
    xSemaphoreTake(g_lock, portMAX_DELAY);
    memcpy(path, g_pending, sizeof path);
    g_pending[0] = '\0';
    const bool fresh = agentsTapFresh(g_pending_ms, millis());
    xSemaphoreGive(g_lock);
    if (path[0] && !fresh) {
      LOGF("[agents] %s expired unsent\n", strchr(path, 'k'));
      setStatus("tap expired", true);
    } else if (path[0]) {
      const http::Result r = fetch(path, body, true);
      LOGF("[agents] %s -> %d %s\n", strchr(path, 'k'), r.status, body.data);
      // A short reply says what happened ("stopped 3", or why a tap failed); show it instead of a bare "sent".
      char msg[sizeof g_view.status];
      agentsTapStatus(r.status, r.err == http::Err::OK, body.data, msg, sizeof msg);
      setStatus(msg, true);
    }
    // Asleep on another page: nothing to refresh. The agents page keeps polling, so it never wakes stale.
    if (g_paused && !g_active) {
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    // Worst case 25 bytes + the token: "/agents?t=" 10, "&o=" 3 + 5 digits, "&f=" 3 + "need" 4.
    static_assert(sizeof(AGENTS_TOKEN) - 1 + 25 < sizeof path, "AGENTS_TOKEN too long for path");
    const uint8_t filter = g_filter;
    const int offset = g_offset;
    snprintf(path, sizeof path, "/agents?t=%s&o=%d&f=%s", AGENTS_TOKEN, offset, agentsFilterName(filter));
    const http::Result r = fetch(path, body);
    if (r.err == http::Err::OK && r.status == 200) {
      parseAgents(body.data, parsed);
      xSemaphoreTake(g_lock, portMAX_DELAY);
      if (filter == g_filter && offset == g_offset) {  // else the answer is for a page no longer asked for
        memcpy(g_view.a, parsed.a, sizeof g_view.a);
        g_view.n = parsed.n;
        g_view.total = parsed.total;
        g_view.need = parsed.need;
        memcpy(g_view.health, parsed.health, sizeof g_view.health);
      }
      if (strcmp(g_view.status, "connecting") == 0 || strncmp(g_view.status, "bridge", 6) == 0)
        g_view.status[0] = '\0';
      xSemaphoreGive(g_lock);
      g_gen++;
      const int now = agentsNeed(parsed);
      if (agentsAlert(need, now)) g_alerts++;
      need = now;
    } else {
      LOGF("[agents] poll failed: err %d status %d\n", (int)r.err, r.status);
      setStatus(r.status == 403 ? "bridge: wrong token" : r.status == 503 ? "bridge: orca down" : "bridge unreachable");
    }
    // Wake early for a tap, or for the page being opened, so neither waits out the interval.
    for (uint32_t waited = 0; waited < (g_active ? POLL_EVERY_MS : BACKGROUND_EVERY_MS) && (g_active || !g_paused);
         waited += 50) {
      xSemaphoreTake(g_lock, portMAX_DELAY);
      const bool tap = g_pending[0];
      xSemaphoreGive(g_lock);
      if (tap || g_kick.exchange(false)) break;
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
}

}  // namespace

bool enabled() { return AGENTS_HOST[0] != '\0'; }

void begin(uint32_t connect_ms, uint32_t read_ms) {
  if (!enabled()) return;
  g_connect_ms = connect_ms;
  g_read_ms = read_ms;
  g_lock = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(task, "agents", 8192, nullptr, 1, nullptr, 0);
}

void setActive(bool on) { g_active = on && enabled(); }
void setPaused(bool on) { g_paused = on; }
void setQuery(uint8_t filter, int offset) {
  g_filter = filter;
  g_offset = offset;
  g_kick = true;
}

bool act(const char* key, const char* action, bool confirmed) {
  if (!enabled()) return false;
  const bool show = strcmp(action, "show") == 0;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  const AgentsSlot slot = agentsSlot(g_pending[0], g_pending_show, show);
  if (slot != AgentsSlot::STORE) {  // never overwrite an answer that has not gone out yet
    if (slot == AgentsSlot::REJECT) {
      snprintf(g_view.status, sizeof g_view.status, "busy: tap again");
      g_view.status_ms = millis();
    }
    xSemaphoreGive(g_lock);
    if (slot == AgentsSlot::REJECT) g_gen++;
    return slot == AgentsSlot::DROP;
  }
  // Worst case 35 bytes + the token: "/act?t=" 7, "&k=" 3 + key 11, "&a=" 3 + "stopall" 7, "&x=1" 4;
  // a longer path would lose its tail, and without x=1 the bridge refuses a risky approval.
  static_assert(sizeof(AGENTS_TOKEN) - 1 + 35 < sizeof g_pending, "AGENTS_TOKEN too long for g_pending");
  snprintf(g_pending, sizeof g_pending, "/act?t=%s&k=%s&a=%s%s", AGENTS_TOKEN, key, action, confirmed ? "&x=1" : "");
  g_pending_show = show;
  g_pending_ms = millis();
  snprintf(g_view.status, sizeof g_view.status, "sending %s...", action);
  g_view.status_ms = g_pending_ms;
  xSemaphoreGive(g_lock);
  g_gen++;
  return true;
}

void snapshot(AgentsView& v) {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  v = g_view;
  xSemaphoreGive(g_lock);
}

uint32_t generation() { return g_gen; }
uint32_t alerts() { return g_alerts; }

}  // namespace agents
