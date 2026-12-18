// Agent grid networking (local addition, not upstream). See agents.h.
#include "agents.h"
#include <esp_random.h>

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <atomic>

#include "app_config.h"
#include "http_get.h"
#include "ui/sign.h"
#include "serial_log.h"
#include "wifi.h"

namespace agents {

namespace {

constexpr uint32_t POLL_EVERY_MS = 2000, BACKGROUND_EVERY_MS = 5000;  // page shown / another page shown
// The KEYS page polls /keys once a second; /agents still gets its turn every KEYS_AGENTS_EVERY_MS, so an agent
// that needs the user is noticed (agentsAlert) as it is on any page that is not the agents one.
constexpr uint32_t KEYS_EVERY_MS = 1000, KEYS_AGENTS_EVERY_MS = 5000;
// The MODELS page polls in the keypad's place, a turn every 2 s (a switch takes minutes). /agents takes a turn once
// KEYS_AGENTS_EVERY_MS has passed, which is every third one: /models at 2 s and 4 s, /agents at 6 s, so the list is
// up to 4 s old then and /agents is asked about every 6 s.
constexpr uint32_t MODELS_EVERY_MS = 2000;

// Longest request path before signing: /act with x=1 and p=N is 32 bytes; /text is 29 bytes; /model with x=1 is 27;
// /key is 24. Signing adds
// "&ts=" 4 + 10 digits and "&s=" 3 + 32 hex.
constexpr size_t PATH_LEN = 128;

struct Body {
  // 16 lines of at most AGENTS_MAX_ROW bytes (the bridge's field caps + 9 bars + newline) and a meta line;
  // a /text reply is at most 16 lines x 61 bytes + its meta line, and /presets 8 short lines: both far below.
  char data[AGENTS_BODY_BYTES];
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
char g_pending[PATH_LEN] = "";  // guarded by g_lock: "/act?..." path waiting to be sent
// The text page wanted (guarded by g_lock): its own slot, so a fetch can never displace a pending answer.
char g_want_key[sizeof(Agent::key)] = "";
int g_want_page = 0;
bool g_want_new = false;  // not fetched yet
std::atomic<bool> g_want_presets{false};
uint32_t g_pending_ms = 0;  // guarded by g_lock: when it was queued
KeysView g_keys;            // guarded by g_lock
ModelsView g_models;        // guarded by g_lock
AskView g_ask;              // guarded by g_lock: the quick prompts page
std::atomic<bool> g_active{false}, g_paused{false}, g_kick{false}, g_keys_on{false}, g_models_on{false},
    g_ask_on{false}, g_page_fresh{false};
std::atomic<uint8_t> g_filter{0};
std::atomic<int> g_offset{0};
std::atomic<uint32_t> g_gen{0}, g_alerts{0};
std::atomic<bool> g_proven{false};  // a reply passed the MAC check since boot (confirms an OTA trial boot)
uint32_t g_connect_ms, g_read_ms;

void setStatus(const char* s, bool result = false) {  // result: a tap's outcome, which later gives way to health
  xSemaphoreTake(g_lock, portMAX_DELAY);
  snprintf(g_view.status, sizeof g_view.status, "%s", s);
  g_view.status_ms = result ? millis() : 0;
  xSemaphoreGive(g_lock);
  g_gen++;
}
bool isKeyPath(const char* path) { return strncmp(path, "/key?", 5) == 0; }
bool isModelPath(const char* path) { return strncmp(path, "/model?", 7) == 0; }
bool isAskPath(const char* path) { return strncmp(path, "/askrun?", 8) == 0; }
// A tap's outcome goes to the page the tap came from.
void setTapStatus(const char* path, const char* s) {
  const bool model = isModelPath(path), ask = isAskPath(path);
  if (!model && !ask && !isKeyPath(path)) return setStatus(s, true);
  xSemaphoreTake(g_lock, portMAX_DELAY);
  KeysView& v = ask ? g_ask.list : g_keys;
  snprintf(model ? g_models.status : v.status, sizeof g_keys.status, "%s", s);
  (model ? g_models.status_ms : v.status_ms) = millis();
  xSemaphoreGive(g_lock);
  g_gen++;
}
static_assert(sizeof g_models.status == sizeof g_keys.status, "one size for both pages' tap results");

// The token never goes on the wire: the bridge gets a timestamp and an HMAC of the path (sign.h). With no
// clock yet (before the first NTP answer) nothing can be signed, so nothing is sent and the body says why.
uint32_t g_clock_since = 0;  // millis() (|1) of the first refusal of a run of them; 0 = none (agents task only)
constexpr uint32_t CLOCK_GRACE_MS = 30000;  // a refusal reads "syncing clock..." this long, then "clock off"

http::Result fetch(const char* path, Body& body, bool error_body = false, uint32_t extra_ms = 8000, bool retried = false) {
  const char* const wanted = path;  // not signed_path: a retry signs it again with the corrected clock
  body.len = 0;
  body.data[0] = '\0';
  static char signed_path[PATH_LEN + 50];  // one task calls this
  // No clock yet: sign with a fixed past time anyway. The bridge refuses it with its own time, which sets the clock
  // (below); without this a board whose NTP never answers could not sign, so never be told, and never recover.
  const uint32_t ts = net::unixTime() ? net::unixTime() : AGENTS_PROBE_TS + (esp_random() & 0xFFFFF);  // random: a captured refusal cannot be replayed
  if ( !sign::request(AGENTS_TOKEN, path, ts, signed_path, sizeof signed_path)) {
    snprintf(body.data, sizeof body.data, "no clock");
    body.len = strlen(body.data);
    http::Result r;
    r.err = http::Err::BAD_RESPONSE;
    return r;
  }
  path = signed_path;
  // Taps wait on the Orca CLI, so allow far longer than a metrics read.
  http::Result r = http::get(AGENTS_HOST, AGENTS_PORT, path, toBody, &body, g_connect_ms, g_read_ms + extra_ms, error_body);
  // The bridge MACs every reply to a signed request, so someone on the Wi-Fi cannot rewrite what the screen
  // acts on, a 409 or 503 included (http::get gives every non-200 the err STATUS). Only a 403 with no X-Mac at
  // all passes without one (a bridge that could not verify us: "wrong token").
  if ((r.err == http::Err::OK || r.err == http::Err::STATUS) &&
      !sign::replyTrusted(AGENTS_TOKEN, path + strlen(path) - 32, r.status, body.data, body.len, r.bytes, r.mac)) {
    snprintf(body.data, sizeof body.data, "bad reply");
    body.len = strlen(body.data);
    r.err = http::Err::BAD_RESPONSE;
    r.status = 0;
  } else if ((r.err == http::Err::OK || r.err == http::Err::STATUS) && r.mac[0]) {
    // Any verified status proves Wi-Fi, clock and key; replyTrusted lets a 403 through only with no MAC (anyone could send it).
    g_proven = true;
  } else if ((r.err == http::Err::OK || r.err == http::Err::STATUS) && r.status == 403 && !r.mac[0]) {
    // Unsigned 403: never display or parse its body (anyone on the LAN could send it).
    body.data[0] = '\0';
    body.len = 0;
  }
  // A MAC-verified "clock off" refusal: the bridge's own time becomes the clock at once (its MAC covers this
  // request's signature, so an old refusal cannot be replayed to set it), the request goes out again with it, and an
  // NTP sync is asked for (wifi.cpp, at most once a minute; the poller sends it in its next gap) to refine it. The
  // refusal only shows, as "syncing clock...", if that did not help, and as "clock off +Ns" once it lasts.
  char text[24];
  int32_t offset = 0;
  const bool refused = r.err == http::Err::STATUS && r.status == 403 && r.mac[0] &&
                       agentsClockOff(body.data, true, ts, text, sizeof text, &offset);
  if (!refused) {
    if (r.mac[0]) g_clock_since = 0;  // a verified answer of any other kind: the clock is fine
    return r;
  }
  if (!g_clock_since) g_clock_since = millis() | 1;
  const bool syncing = millis() - g_clock_since < CLOCK_GRACE_MS;
  snprintf(body.data, sizeof body.data, "%s", syncing ? "syncing clock..." : text);
  body.len = strlen(body.data);
  net::requestTimeSync();
  const bool set = clockFallback(true, offset) && net::setTimeFromBridge(ts - (uint32_t)offset);
  LOGF("[agents] %s%s\n", body.data, set ? ": clock set from the bridge" : "");
  if (set && !retried) return fetch(wanted, body, error_body, extra_ms, true);
  return r;
}

// fetch() turned a verified clock refusal into "syncing clock..." or "clock off +Ns".
bool clockRefusal(const http::Result& r, const char* text) {
  return r.status == 403 && r.mac[0] && (strncmp(text, "syncing clock", 13) == 0 || strncmp(text, "clock off", 9) == 0);
}

// One /text page, kept only if it is still the page wanted (else the user moved on while it was in flight).
void fetchText(const char* key, int page, Body& body) {
  static AgentText t;
  char path[PATH_LEN];
  snprintf(path, sizeof path, "/text?k=%s&p=%d&w=%d&h=%d", key, page, AGENT_TEXT_W, AGENT_TEXT_H);
  const http::Result r = fetch(path, body, true, 0);
  const bool ok = r.err == http::Err::OK && r.status == 200 && parseText(body.data, page, t);
  xSemaphoreTake(g_lock, portMAX_DELAY);
  if (strcmp(g_want_key, key) == 0 && g_want_page == page) {
    if (ok) {
      snprintf(t.key, sizeof t.key, "%s", key);
      g_view.text = t;
    } else {
      g_view.text.state = AgentText::FAILED;
      if (r.status == 403 && !r.mac[0]) snprintf(g_view.text.err, sizeof g_view.text.err, "bridge: wrong token");
      else agentsTextError(r.status == 200 ? "" : body.data, g_view.text.err, sizeof g_view.text.err);
    }
  }
  xSemaphoreGive(g_lock);
  g_gen++;
}

// /presets: a reply with none (or a 404 from an older bridge) means + NEW launches the default; a failure keeps the list.
void fetchPresets(Body& body) {
  static AgentPresets p;
  char path[PATH_LEN];
  snprintf(path, sizeof path, "/presets");
  const http::Result r = fetch(path, body, true, 0);
  if (r.err == http::Err::OK && r.status == 200) parsePresets(body.data, p);
  else if (r.status == 404) p.n = 0;
  else return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  g_view.presets = p;
  xSemaphoreGive(g_lock);
  g_gen++;
}

// /keys: the page for the Mac app in front. Any failure (the bridge, the laptop unseen, a body that is not a page)
// clears the buttons and says why, so a tap never goes out for an app that may no longer be in front.
// `to` is g_keys, or the ASK page's list (same format, from /ask), which the caller only fetches in its LIST mode.
void fetchKeys(Body& body, const char* path = "/keys", KeysView& to = g_keys) {
  const http::Result r = fetch(path, body, true, 2000);
  xSemaphoreTake(g_lock, portMAX_DELAY);
  char was[sizeof to.id];
  memcpy(was, to.id, sizeof was);
  if (!(r.err == http::Err::OK && r.status == 200 && parseKeys(body.data, to))) {
    if (clockRefusal(r, body.data) && to.id[0]) {  // keep the buttons (a tap carries id, so a stale one is refused)
      snprintf(to.status, sizeof to.status, "%s", body.data);
      to.status_ms = millis();
    } else {
    char msg[sizeof to.msg];
    keysError(r.status, body.data, msg, sizeof msg, &to == &g_keys ? "keys unavailable" : "ask unavailable", r.mac[0] != '\0');
    keysClear(to, msg);
    }
  }
  if (strcmp(was, to.id) != 0) to.changed_ms = millis();
  xSemaphoreGive(g_lock);
  g_gen++;
}

// The ASK page: its list while LIST; while WAIT, the answer's first page until the bridge has one; in ANSWER, the
// page wanted. Whatever it learns is kept only if the page is still in the mode and for the list it was asked in.
void fetchAsk(Body& body) {
  static AgentText t;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  const AskView::Mode mode = g_ask.mode;
  char id[sizeof g_ask.id];
  memcpy(id, g_ask.id, sizeof id);
  const int page = mode == AskView::ANSWER ? g_ask.want : 0;
  const bool have = g_ask.ans.state == AgentText::READY && g_ask.ans.page == page;
  const bool late = askTimedOut(g_ask.started_ms, millis());
  xSemaphoreGive(g_lock);
  if (mode == AskView::LIST) return fetchKeys(body, "/ask", g_ask.list);
  if (mode == AskView::FAILED || (mode == AskView::ANSWER && have)) return;
  AskRes res = AskRes::BAD;
  char err[sizeof g_ask.err] = "";
  if (mode == AskView::WAIT && late) {
    snprintf(err, sizeof err, "model timeout");
  } else {
    char path[PATH_LEN];
    snprintf(path, sizeof path, "/askres?id=%s&p=%d&w=%d&h=%d", id, page, AGENT_TEXT_W, AGENT_TEXT_H);
    const http::Result r = fetch(path, body, true, 2000);
    if (r.err == http::Err::OK && r.status == 200) res = parseAskResult(body.data, page, t);
    if (res == AskRes::BAD) agentsTextError(r.status ? (r.status == 200 ? "" : body.data) : "bridge unreachable", err, sizeof err);
  }
  xSemaphoreTake(g_lock, portMAX_DELAY);
  if (g_ask.mode == mode && strcmp(g_ask.id, id) == 0 && !(mode == AskView::ANSWER && g_ask.want != page)) {
    if (res == AskRes::TEXT) {
      g_ask.ans = t;
      g_ask.mode = AskView::ANSWER;
    } else if (res == AskRes::BAD) {
      snprintf(g_ask.err, sizeof g_ask.err, "%s", err);
      g_ask.mode = AskView::FAILED;
    }
  }
  xSemaphoreGive(g_lock);
  g_gen++;
}

// /models: what the Spark can serve. Any failure clears the rows, so a tap never goes out for a list that may
// have changed, and says why in the bridge's own words: a 403, 404, 409 or 503 here is about the models
// ("cockpit down"), not about Orca, so the agents poll's fixed words would be wrong. A 200 that is not a list has
// no reason to show. Parsed straight into g_models: nothing of its size goes on this task's stack.
void fetchModels(Body& body) {
  const http::Result r = fetch("/models", body, true, 2000);
  xSemaphoreTake(g_lock, portMAX_DELAY);
  char was[sizeof g_models.id];
  memcpy(was, g_models.id, sizeof was);
  if (!(r.err == http::Err::OK && r.status == 200 && parseModelsPage(body.data, g_models))) {
    if (clockRefusal(r, body.data) && g_models.id[0]) {  // keep the rows; the problem goes on the status line
      snprintf(g_models.status, sizeof g_models.status, "%s", body.data);
      g_models.status_ms = millis();
    } else {
      char msg[sizeof g_models.msg];
      keysError(r.status, r.status == 200 ? "" : body.data, msg, sizeof msg, "models unavailable", r.mac[0] != '\0');
      modelsClear(g_models, msg);
    }
  }
  if (strcmp(was, g_models.id) != 0) g_models.changed_ms = millis();
  xSemaphoreGive(g_lock);
  g_gen++;
}

// /swap: where a model swap stands (phase, and the new model's first measured speed). Polled after /models while a
// swap runs, on entering the page, and once more when it ends (swapWanted). A failed or unparsable answer reads as no
// swap: never a stale "loading" that would block the rows.
void fetchSwap(Body& body) {
  const http::Result r = fetch("/swap", body, true, 2000);
  SwapView got;
  const bool ok = r.err == http::Err::OK && r.status == 200 && parseSwap(body.data, got);
  xSemaphoreTake(g_lock, portMAX_DELAY);
  g_models.swap = ok ? got : SwapView();
  xSemaphoreGive(g_lock);
  g_gen++;
}

// One /agents poll: the tiles, active-agent summary for MODELS, and the alert when more agents need the user.
void pollAgents(Body& body, AgentsView& parsed, int& need) {
  char path[PATH_LEN];
  // While AGENTS is not visible, poll o=0&f=all so MODELS always sees all active agents even if the user left
  // AGENTS on a narrower filter; g_view is only overwritten when the answer matches g_filter/g_offset.
  const bool on_grid = g_active;
  const uint8_t filter = on_grid ? g_filter.load() : (uint8_t)AGENTS_ALL;
  const int offset = on_grid ? g_offset.load() : 0;
  snprintf(path, sizeof path, "/agents?o=%d&f=%s", offset, agentsFilterName(filter));
  const http::Result r = fetch(path, body, true);  // a refusal's word says which
  if (r.err == http::Err::OK && r.status == 200) {
    parseAgents(body.data, parsed);
    xSemaphoreTake(g_lock, portMAX_DELAY);
    if (filter == AGENTS_ALL && offset == 0) modelsSetAgents(g_models, parsed, true);
    if (filter == g_filter && offset == g_offset) {  // else the answer is for a page no longer asked for
      memcpy(g_view.a, parsed.a, sizeof g_view.a);
      g_view.n = parsed.n;
      g_view.total = parsed.total;
      g_view.need = parsed.need;
      memcpy(g_view.health, parsed.health, sizeof g_view.health);
    }
    if (strcmp(g_view.status, "connecting") == 0 || strncmp(g_view.status, "bridge", 6) == 0 ||
        strncmp(g_view.status, "waiting", 7) == 0 || strncmp(g_view.status, "syncing", 7) == 0)
      g_view.status[0] = '\0';
    xSemaphoreGive(g_lock);
    g_gen++;
    const int now = agentsNeed(parsed);
    if (agentsAlert(need, now)) g_alerts++;
    need = now;
  } else {
    LOGF("[agents] poll failed: err %d status %d\n", (int)r.err, r.status);
    xSemaphoreTake(g_lock, portMAX_DELAY);
    g_models.agents_known = false;  // honest "no data" on MODELS while the bridge is unreachable
    xSemaphoreGive(g_lock);
    char clock_off[sizeof "bridge: clock off +99999s"];  // the refusal as fetch() worded it, offset included
    snprintf(clock_off, sizeof clock_off, "bridge: %.17s", body.data);  // 17: "clock off +99999s"
    setStatus(strcmp(body.data, "no clock") == 0 ? "waiting for clock"
              : strncmp(body.data, "syncing", 7) == 0 ? "syncing clock..."
              : strcmp(body.data, "bad reply") == 0 ? "bad reply"
              : r.status == 403 ? (strncmp(body.data, "clock", 5) == 0 ? clock_off : "bridge: wrong token")
              : r.status == 503 ? "bridge: orca down" : "bridge unreachable");
  }
}

void task(void*) {
  static Body body;
  static AgentsView parsed;
  char path[PATH_LEN];
  int need = -1;  // agents needing the user at the last successful poll; -1 = none yet
  uint32_t last_agents = 0;  // millis() of the last /agents poll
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
    char text_key[sizeof g_want_key];
    int text_page = g_want_page;
    memcpy(text_key, g_want_key, sizeof text_key);
    const bool want_text = g_want_new && text_key[0];
    if (agentsNextReq(path[0], want_text) == AgentsReq::TEXT) g_want_new = false;  // an answer first: text waits
    xSemaphoreGive(g_lock);
    if (path[0] && !fresh) {
      LOGF("[agents] %s expired unsent\n", path + 1);
      setTapStatus(path, "tap expired");
    } else if (path[0]) {
      const http::Result r = fetch(path, body, true);
      LOGF("[agents] %s -> %d %s\n", path + 1, r.status, body.data);
      // A short reply says what happened ("stopped 3", or why a tap failed); show it instead of a bare "sent".
      char msg[sizeof g_view.status];
      agentsTapStatus(r.status, r.err == http::Err::OK, body.data, msg, sizeof msg, r.mac[0] != '\0');
      // A show that worked stays off the status line, which would hide the risky warning; a failure is shown.
      if (!agentsShowQuiet(strstr(path, "&a=show"), r.err == http::Err::OK && r.status == 200)) setTapStatus(path, msg);
      if (isAskPath(path) && r.err == http::Err::OK && r.status == 200) {  // started: wait for the answer
        xSemaphoreTake(g_lock, portMAX_DELAY);
        g_ask.mode = AskView::WAIT;
        g_ask.ans = AgentText{};
        g_ask.want = 0;
        g_ask.started_ms = millis();
        xSemaphoreGive(g_lock);
        g_gen++;
      }
    }
    if (agentsNextReq(path[0], want_text) == AgentsReq::TEXT) fetchText(text_key, text_page, body);
    if (g_want_presets.exchange(false)) fetchPresets(body);
    // Asleep on another page: nothing to refresh. The agents page keeps polling, so it never wakes stale.
    if (g_paused && !g_active) {
      if (g_ask_on) {  // asleep: the list may be another by morning (an answer in view is kept)
        xSemaphoreTake(g_lock, portMAX_DELAY);
        if (g_ask.mode == AskView::LIST && g_ask.list.id[0]) {
          keysClear(g_ask.list, "loading...");
          g_ask.list.changed_ms = millis();
        }
        xSemaphoreGive(g_lock);
      }
      if (g_keys_on) {  // asleep: no stale buttons on wake
        xSemaphoreTake(g_lock, portMAX_DELAY);
        if (g_keys.id[0]) {
          keysClear(g_keys, "loading...");
          g_keys.changed_ms = millis();
        }
        xSemaphoreGive(g_lock);
      }
      if (g_models_on) {  // asleep: no stale rows on wake
        xSemaphoreTake(g_lock, portMAX_DELAY);
        g_models.swap = SwapView();
        if (g_models.id[0]) {
          modelsClear(g_models, "loading...");
          g_models.changed_ms = millis();
        }
        xSemaphoreGive(g_lock);
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }
    // ASK shares the KEYS cadence (its list is a keypad page, fetched at the same 1 s rate), so it rides the
    // KEYS branch of the poll decision; main.cpp shows one of AGENTS/KEYS/ASK/MODELS at a time.
    const bool keys = g_keys_on || g_ask_on, models = g_models_on;
    const bool page_fresh = (keys || models) && g_page_fresh.exchange(false);
    switch (agentsNextPoll(keys, models, page_fresh, millis() - last_agents, KEYS_AGENTS_EVERY_MS)) {
      case AgentsPoll::MODELS: {
        fetchModels(body);
        xSemaphoreTake(g_lock, portMAX_DELAY);
        const bool swap = g_models.id[0] && swapWanted(g_models.state, g_models.swap, page_fresh);
        xSemaphoreGive(g_lock);
        if (swap) fetchSwap(body);
        break;
      }
      case AgentsPoll::KEYS: g_ask_on ? fetchAsk(body) : fetchKeys(body); break;
      case AgentsPoll::AGENTS:
        last_agents = millis();
        pollAgents(body, parsed, need);
        break;
    }
    // Wake early for a tap, or for the page being opened, so neither waits out the interval. g_active is read
    // each time round: the grid opened during a background wait refreshes within POLL_EVERY_MS, not 5 s later.
    for (uint32_t waited = 0;
         waited < (keys ? KEYS_EVERY_MS : models ? MODELS_EVERY_MS : g_active ? POLL_EVERY_MS : BACKGROUND_EVERY_MS) && (g_active || !g_paused);
         waited += 50) {
      xSemaphoreTake(g_lock, portMAX_DELAY);
      const bool tap = g_pending[0] || g_want_new;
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

void setActive(bool on) {
  if (on && enabled() && !g_active) {
    g_want_presets = true;  // each time the page is entered
    g_kick = true;          // refresh immediately instead of waiting out the interval
  }
  g_active = on && enabled();
}
void setPaused(bool on) {
  const bool was = g_paused.exchange(on);
  if (was && !on && enabled()) {
    if (g_keys_on || g_models_on) g_page_fresh = true;  // fetch the cleared page first on wake
    g_kick = true;
  }
}
void setKeys(bool on) {
  if (on && enabled() && !g_keys_on) {  // each time the page is entered: no buttons until the first answer
    xSemaphoreTake(g_lock, portMAX_DELAY);
    g_keys = KeysView{};
    keysClear(g_keys, "loading...");
    g_keys.changed_ms = millis();
    xSemaphoreGive(g_lock);
    g_page_fresh = true;
    g_kick = true;
  }
  g_keys_on = on && enabled();
}
void setModels(bool on) {
  if (on && enabled() && !g_models_on) {  // each time the page is entered: no rows until the first answer
    xSemaphoreTake(g_lock, portMAX_DELAY);
    g_models.swap = SwapView();
    modelsClear(g_models, "loading...");  // field by field: a whole ModelsView{} would be 4 KB on the caller's stack
    g_models.status[0] = '\0';
    g_models.status_ms = 0;
    g_models.changed_ms = millis();
    xSemaphoreGive(g_lock);
    g_page_fresh = true;
    g_kick = true;
  }
  g_models_on = on && enabled();
}
void setAsk(bool on) {
  if (on && enabled() && !g_ask_on) {  // each time the page is entered: no buttons until the first answer
    xSemaphoreTake(g_lock, portMAX_DELAY);
    g_ask = AskView{};
    keysClear(g_ask.list, "loading...");
    g_ask.list.changed_ms = millis();
    xSemaphoreGive(g_lock);
    g_page_fresh = true;
    g_kick = true;
  }
  g_ask_on = on && enabled();
}
void setQuery(uint8_t filter, int offset) {
  g_filter = filter;
  g_offset = offset;
  g_kick = true;
}

void wantText(const char* key, int page) {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  snprintf(g_want_key, sizeof g_want_key, "%s", key);
  g_want_page = page;
  g_want_new = true;
  const int pages = strcmp(g_view.text.key, key) == 0 ? g_view.text.pages : 0;  // known once page 0 came
  g_view.text = AgentText{};
  g_view.text.state = AgentText::LOADING;
  snprintf(g_view.text.key, sizeof g_view.text.key, "%s", key);
  g_view.text.page = page;
  g_view.text.pages = pages;
  xSemaphoreGive(g_lock);
  g_gen++;
}

void dropText() {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  g_want_key[0] = '\0';
  g_want_new = false;
  g_view.text = AgentText{};
  xSemaphoreGive(g_lock);
}

void note(const char* s) {
  if (enabled()) setStatus(s, true);
}

bool act(const char* key, const char* action, bool confirmed, int preset) {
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
  // Worst case 32 bytes: "/act?k=" 7 + key 11, "&a=" 3 + "stopall" 7, "&x=1" 4, "&p=N" 4;
  // a longer path would lose its tail, and without x=1 the bridge refuses a risky approval.
  char p[8] = "";
  if (preset > 0 && preset <= AGENT_PRESETS) snprintf(p, sizeof p, "&p=%d", preset);
  snprintf(g_pending, sizeof g_pending, "/act?k=%s&a=%s%s%s", key, action, confirmed ? "&x=1" : "", p);
  g_pending_show = show;
  g_pending_ms = millis();
  if (!show) {
    snprintf(g_view.status, sizeof g_view.status, "sending %s...", action);
    g_view.status_ms = g_pending_ms;
  }
  xSemaphoreGive(g_lock);
  g_gen++;
  return true;
}

bool keyTap(const char* id, int n) {
  if (!enabled()) return false;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  const AgentsSlot slot = agentsSlot(g_pending[0], g_pending_show, false);
  if (slot != AgentsSlot::STORE) {  // never overwrite a tap that has not gone out yet
    snprintf(g_keys.status, sizeof g_keys.status, "busy: tap again");
    g_keys.status_ms = millis();
    xSemaphoreGive(g_lock);
    g_gen++;
    return false;
  }
  snprintf(g_pending, sizeof g_pending, "/key?id=%s&i=%d", id, n);
  g_pending_show = false;
  g_pending_ms = millis();
  snprintf(g_keys.status, sizeof g_keys.status, "sending...");
  g_keys.status_ms = g_pending_ms;
  xSemaphoreGive(g_lock);
  g_gen++;
  return true;
}

bool askTap(const char* id, int n, const char* label) {
  if (!enabled()) return false;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  const AgentsSlot slot = agentsSlot(g_pending[0], g_pending_show, false);
  if (slot != AgentsSlot::STORE) {  // never overwrite a tap that has not gone out yet
    snprintf(g_ask.list.status, sizeof g_ask.list.status, "busy: tap again");
    g_ask.list.status_ms = millis();
    xSemaphoreGive(g_lock);
    g_gen++;
    return false;
  }
  snprintf(g_pending, sizeof g_pending, "/askrun?id=%s&i=%d", id, n);
  g_pending_show = false;
  g_pending_ms = millis();
  snprintf(g_ask.label, sizeof g_ask.label, "%s", label);
  snprintf(g_ask.id, sizeof g_ask.id, "%s", id);
  snprintf(g_ask.list.status, sizeof g_ask.list.status, "sending...");
  g_ask.list.status_ms = g_pending_ms;
  xSemaphoreGive(g_lock);
  g_gen++;
  return true;
}

void askPage(int dir) {
  xSemaphoreTake(g_lock, portMAX_DELAY);
  if (g_ask.mode == AskView::ANSWER) g_ask.want = agentsTextPage(g_ask.ans.page, g_ask.ans.pages, dir);
  xSemaphoreGive(g_lock);
  g_kick = true;
}

void askBack() {
  xSemaphoreTake(g_lock, portMAX_DELAY);
  g_ask.mode = AskView::LIST;
  g_ask.ans = AgentText{};
  g_ask.list.status[0] = '\0';
  xSemaphoreGive(g_lock);
  g_kick = true;
  g_gen++;
}

void askSnapshot(AskView& v) {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  v = g_ask;
  xSemaphoreGive(g_lock);
}

void keysSnapshot(KeysView& v) {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  v = g_keys;
  xSemaphoreGive(g_lock);
}

bool modelTap(const char* id, int n, bool force) {  // keyTap, for the MODELS page
  if (!enabled()) return false;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  const AgentsSlot slot = agentsSlot(g_pending[0], g_pending_show, false);
  if (slot != AgentsSlot::STORE) {  // never overwrite a tap that has not gone out yet
    snprintf(g_models.status, sizeof g_models.status, "busy: tap again");
    g_models.status_ms = millis();
    xSemaphoreGive(g_lock);
    g_gen++;
    return false;
  }
  // 27 bytes at most: "/model?id=" 10 + 8, "&i=" 3 + 2 digits, "&x=1" 4. Without x=1 the bridge refuses a forced load.
  snprintf(g_pending, sizeof g_pending, "/model?id=%s&i=%d%s", id, n, force ? "&x=1" : "");
  g_pending_show = false;
  g_pending_ms = millis();
  snprintf(g_models.status, sizeof g_models.status, "sending...");
  g_models.status_ms = g_pending_ms;
  xSemaphoreGive(g_lock);
  g_gen++;
  return true;
}

void modelsSnapshot(ModelsView& v) {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  v = g_models;
  xSemaphoreGive(g_lock);
}

void snapshot(AgentsView& v) {
  if (!enabled()) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  v = g_view;
  xSemaphoreGive(g_lock);
}

uint32_t generation() { return g_gen; }
uint32_t alerts() { return g_alerts; }
bool proven() { return g_proven; }

}  // namespace agents
