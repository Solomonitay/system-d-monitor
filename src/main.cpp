// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// SYSTEM-D Monitor
//
//   tap left third / right third   previous / next server (with > 1 server)
//   tap centre                     overview ↔ graphs (anywhere with 1 server)
//   tap bottom-left corner (≡)     settings: refresh rate, brightness, theme
//   hold 2.2 s anywhere            screen off (backlight); a tap turns it back on
//   finger on the screen at boot   forget saved settings (back to config.h)
//
// One poller task per server (core 0) fetches the data; this loop (core 1)
// handles touch and redraws after every poll and every clock second. Theme,
// page and server are saved in NVS. Configuration: include/config.h (see
// config.example.h).

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_ota_ops.h>

#include "app_config.h"
#include "serial_log.h"
#include "board_pins.h"
#include "gfx/grid.h"
#include "gfx/theme.h"
#include "hw/backlight.h"
#include "hw/panel.h"
#include "hw/screen.h"
#include "hw/touch_gt911.h"
#include "net/agents.h"
#include "net/poller.h"
#include "net/wifi.h"
#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"
#include "ui/ota_ui.h"
#include "ui/pages.h"

namespace {

constexpr char FW_VERSION[] = "v0.1.8";  // shown top-right in Settings; keep in step with CHANGELOG.md
constexpr uint32_t TOUCH_POLL_MS = 33;  // ~30 Hz
constexpr uint32_t TAP_MAX_MS = 500;    // SPEC.md §9
constexpr uint32_t HOLD_MS = 700;
// Hold this long: screen off. 2.2 s on the board; the README says "3 s" so a
// user who counts to three is sure to get there (user request).
constexpr uint32_t SLEEP_HOLD_MS = 2200;
constexpr int TAP_MAX_MOVE = 24;
constexpr uint32_t ROTATE_PAUSE_MS = 60000;  // a touch pauses auto-rotate (SPEC.md §9)
// Local additions: the agent alert and night dimming.
constexpr uint32_t JUMP_GUARD_MS = 1000;    // taps ignored after an alert's jump: the finger was aimed at the old page
constexpr uint32_t PULSE_MS = 1000;         // alert pulse: PULSE_DIPS backlight dips over this long
constexpr uint32_t PULSE_DIPS = 3, PULSE_DIM = 4;  // a dip is 1/PULSE_DIM of the duty
constexpr uint32_t NIGHT_TOUCH_MS = 60000;  // a touch at night gives normal brightness this long
constexpr uint32_t BACKLIGHT_MS = 30;       // how often the backlight level is re-evaluated

Arduino_RGB_Display* gfx = nullptr;
Preferences prefs;
Grid grid;
View view;
pages::Page page = pages::Page::OVERVIEW;
pages::Page back_to = pages::Page::OVERVIEW;  // where "done" in Settings returns
int theme_index = 0;
int list_page = 0;  // settings: page of the theme list
uint8_t brightness_pct = BRIGHTNESS_PCT;
int server = 0;  // index into kServers

// Server, page and the Settings choices are saved to NVS only once they've
// stayed put for SAVE_DELAY_MS, and only if they changed. A flash write holds
// off the LCD interrupts and can glitch the image (bring-up §2.10); this
// keeps it away from the redraw and poll a switch causes, and rapid switching
// writes nothing (user request, 2026-11-08: 9 s).
constexpr uint32_t SAVE_DELAY_MS = 9000;
uint8_t saved_server = 0, saved_page = 0;  // what NVS holds (no read-back)
int saved_theme = 0;
uint32_t saved_poll_ms = 0;
uint8_t saved_bright_pct = 0;
bool save_pending = false;
bool auto_jumped = false;  // on the agents page because of an alert, until the user changes page
uint32_t jump_ms = 0;      // when that jump happened
uint32_t answered_ms = 0;  // when an answer last left the detail page
bool answered_advanced = false;  // ... and it opened the next agent rather than the grid
uint32_t changed_ms = 0;
void markChanged() {
  save_pending = true;
  changed_ms = millis();
}
void saveIfSettled(uint32_t now) {
  if (!save_pending || now - changed_ms < SAVE_DELAY_MS) return;
  save_pending = false;
  // An alert's jump is not the user's choice: the saved page stays as it was.
  const pages::Page dash = page == pages::Page::SETTINGS ? back_to : page;
  // NVS ids: 0 overview, 1 graphs, 2 agents-family, 3 health, 4 throughput.
  const uint8_t p = auto_jumped ? saved_page
                    : dash == pages::Page::GRAPHS ? 1
                    : dash == pages::Page::AGENTS || dash == pages::Page::KEYS || dash == pages::Page::MODELS ||
                              dash == pages::Page::ASK ? 2
                    : dash == pages::Page::HEALTH ? 3
                    : dash == pages::Page::THROUGHPUT ? 4
                    : 0;
  if (server != saved_server) {
    prefs.putUChar("server", (uint8_t)server);
    saved_server = (uint8_t)server;
    LOGF("saved server %d\n", server);
  }
  if (p != saved_page) {
    prefs.putUChar("page", p);
    saved_page = p;
    LOGF("saved page %u\n", p);
  }
  if (theme_index != saved_theme) {
    prefs.putString("theme", theme::get(theme_index).name);
    saved_theme = theme_index;
    LOGF("saved theme %s\n", theme::get(theme_index).name);
  }
  if (poller::pollMs() != saved_poll_ms) {
    saved_poll_ms = poller::pollMs();
    prefs.putUInt("poll_ms", saved_poll_ms);
    LOGF("saved poll %u ms\n", (unsigned)saved_poll_ms);
  }
  if (brightness_pct != saved_bright_pct) {
    prefs.putUChar("bright_pct", brightness_pct);
    saved_bright_pct = brightness_pct;
    LOGF("saved brightness %u%%\n", brightness_pct);
  }
}

// A config.h value that Settings can override wins again after a reflash
// when it changed: the saved choice is dropped. An unchanged one leaves the
// saved choice alone (cfg_key remembers which value was compiled in).
void dropIfDefaultChanged(const char* cfg_key, const char* key, uint32_t compiled) {
  const bool known = prefs.isKey(cfg_key);
  if (known && prefs.getUInt(cfg_key) == compiled) return;
  if (known && prefs.isKey(key)) {
    prefs.remove(key);
    LOGF("config.h changed: dropped saved %s\n", key);
  }
  prefs.putUInt(cfg_key, compiled);
}

// A finger on the screen at power-on or reset clears everything saved
// (Settings, page, server), so config.h applies again.
constexpr uint32_t BOOT_RESET_WINDOW_MS = 250;
bool touchedAtBoot() {
  for (const uint32_t t0 = millis(); millis() - t0 < BOOT_RESET_WINDOW_MS; delay(TOUCH_POLL_MS)) {
    const touch::Point p = touch::read();
    if (p.fresh && p.down) return true;
  }
  return false;
}
uint32_t last_rotate = 0, last_touch_ms = 0;
bool touch_ok = false;
// Screen sleep: only the backlight goes off. The poller tasks keep running so
// history and averages are current on wake; redraws pause meanwhile.
bool asleep = false;

// Gesture state
bool pressed = false;
bool hold_fired = false;
bool swallow = false;  // this press woke or slept the screen: it does nothing else
uint32_t press_ms = 0;
int press_x = 0, press_y = 0, last_x = 0, last_y = 0;

// Header label: the configured name, or the host up to the first dot.
void serverName(const ServerCfg& s, char* out, size_t len) {
  if (s.name) {
    snprintf(out, len, "%s", s.name);
    return;
  }
  const char* dot = strchr(s.host, '.');
  snprintf(out, len, "%.*s", dot ? (int)(dot - s.host) : (int)strlen(s.host), s.host);
}

void refreshView() {
  net::clock(view.clock, sizeof view.clock);
  serverName(kServers[server], view.server, sizeof view.server);
  net::info(view.ip, sizeof view.ip, &view.wifi_bars);
  view.server_index = (uint8_t)server;
  view.server_count = (uint8_t)kServerCount;
  poller::snapshot(server, view, net::link());
  if (!CONFIG_PRESENT) snprintf(view.status, sizeof view.status, "no include/config.h");
}

AgentsView agents_view;
char agents_sel[sizeof(Agent::key)] = "";  // agent shown full-screen; empty = the grid
int agentsSel() { return agents_sel[0] ? agentIndex(agents_view, agents_sel) : -1; }
AgentsRead agents_read;  // pages of the open M agent shown so far
char agents_text_key[sizeof(Agent::key)] = "";  // the M agent whose text was asked for; empty = none
bool agents_presets_open = false;  // the preset page (from + NEW) instead of the grid
AgentsArm agents_arm;  // risky approval or bulk button waiting for its second tap
KeysView keys_view;    // the keypad page, as last drawn
KeysArm keys_arm;      // a two-tap key waiting for its second tap
ModelsView models_view;  // the models page, as last drawn
KeysArm models_arm;      // a model row waiting for its second tap
int models_page = 0;     // the page of the list the user chose
// The list as it is now, on the user's page (the last one if the list got shorter).
void modelsRefresh() {
  agents::modelsSnapshot(models_view);
  models_view.page = modelsPage(models_page, models_view.n, 0);
  if (models_view.n > 0) models_page = models_view.page;  // clamp so a later growth does not jump pages
}
AskView ask_view;      // the quick prompts page, as last drawn
KeysArm ask_arm;       // a two-tap prompt (one that copies its answer) waiting for its second tap
int agents_frame = 0;  // creature animation step, bumped once a second by loop()
uint8_t agents_filter = AGENTS_ALL;  // grid filter and page offset: what the poll asks for
int agents_offset = 0;
void agentsQuery(uint8_t filter, int offset) {
  agents_filter = filter;
  agents_offset = offset;
  agents::setQuery(filter, offset);
}

pages::Settings settingsState() { return {poller::pollMs(), brightness_pct, theme_index, list_page, FW_VERSION}; }

void redraw() {
  if (page == pages::Page::SETTINGS) {
    pages::settings(grid, settingsState());
  } else if (page == pages::Page::AGENTS) {
    char clock[sizeof view.clock];
    net::clock(clock, sizeof clock);
    agents::snapshot(agents_view);
    // The open M agent's text is fetched on opening and dropped on leaving (or when its key changes).
    // sel and the key come from the snapshot that is drawn, so a poll cannot slip another agent's page in.
    int sel = agentsSel();
    if (sel < 0) agents_sel[0] = '\0';  // the agent went away: back to the grid
    char text_key[sizeof agents_text_key];
    snprintf(text_key, sizeof text_key, "%s", sel >= 0 && agents_view.a[sel].more ? agents_view.a[sel].key : "");
    if (strcmp(agents_text_key, text_key) != 0) {
      snprintf(agents_text_key, sizeof agents_text_key, "%s", text_key);
      agents_read = {};
      if (text_key[0]) agents::wantText(text_key, 0);
      else agents::dropText();
      agents::snapshot(agents_view);
      sel = agentsSel();
      if (sel < 0) agents_sel[0] = '\0';
    }
    if (sel >= 0 || !agents_view.presets.n) agents_presets_open = false;
    const AgentText& t = agents_view.text;
    if (sel >= 0 && !strcmp(agents_view.a[sel].key, agents_text_key) && agents_text_key[0])
      agentsMarkRead(agents_read, agents_text_key, t.state == AgentText::READY && !strcmp(t.key, agents_text_key) ? t.page : -1);
    agents_view.read = agents_read;
    // A shorter list can leave the page shown past its end: step back.
    const int off = agentsPageOffset(agents_offset, agents_view.total, 0);
    if (off != agents_offset) agentsQuery(agents_filter, off);
    agents_view.filter = agents_filter;
    agents_view.offset = agents_offset;
    agentsExpireResult(agents_view, millis());
    agents_view.quiet = agentsQuiet(agents_view, millis());
    // Drawn over the bridge's status, so it goes away by itself when the arming expires.
    if (agentsArmed(agents_arm, millis())) {
      agentsArmStatus(agents_arm, agents_view.status, sizeof agents_view.status);
      agents_view.quiet = false;
      agents_view.prompt = true;
    } else agents_arm = {};  // expired: or it would read as armed again when millis() wraps
    pages::agents(grid, agents_view, clock, sel, agents_frame, agents_presets_open);
  } else if (page == pages::Page::KEYS) {
    char clock[sizeof view.clock];
    net::clock(clock, sizeof clock);
    agents::keysSnapshot(keys_view);
    keysExpireResult(keys_view, millis());
    keys_view.prompt = keysArmLive(keys_view, keys_arm, millis());
    if (keys_view.prompt) keysArmStatus(keys_view, keys_arm, keys_view.status, sizeof keys_view.status);
    else keys_arm = {};  // expired: or it would read as armed again when millis() wraps
    pages::keys(grid, keys_view, clock);
  } else if (page == pages::Page::ASK) {
    char clock[sizeof view.clock];
    net::clock(clock, sizeof clock);
    agents::askSnapshot(ask_view);
    keysExpireResult(ask_view.list, millis());
    ask_view.list.prompt = keysArmLive(ask_view.list, ask_arm, millis());
    if (ask_view.list.prompt) keysArmStatus(ask_view.list, ask_arm, ask_view.list.status, sizeof ask_view.list.status);
    else ask_arm = {};  // expired: or it would read as armed again when millis() wraps
    pages::ask(grid, ask_view, clock);
  } else if (page == pages::Page::MODELS) {
    char clock[sizeof view.clock];
    net::clock(clock, sizeof clock);
    modelsRefresh();
    modelsExpireResult(models_view, millis());
    models_view.prompt = modelsArmLive(models_view, models_arm, millis());
    models_view.armed = models_view.prompt ? models_arm.index : -1;
    if (models_view.prompt) modelsArmStatus(models_view, models_arm, models_view.status, sizeof models_view.status);
    else models_arm = {};  // expired: or it would read as armed again when millis() wraps
    pages::models(grid, models_view, clock);
  } else {
    refreshView();
    pages::draw(page, grid, view);
  }
  screen::present(grid, theme::get(theme_index));
}

// The one place the backlight level is decided while awake: the user's setting,
// capped at night, dipped by an alert pulse. Only writes the PWM on a change.
uint8_t backlight_duty = 0;
bool pulsing = false;
uint32_t pulse_ms = 0;
void updateBacklight(uint32_t now) {
  // Settings shows the user's percentage, so the backlight matches it while that page is open.
  const bool user = page == pages::Page::SETTINGS || now - last_touch_ms < NIGHT_TOUCH_MS;
  const uint8_t pct = pages::nightBrightness(brightness_pct, net::hour(), user, NIGHT_START_H, NIGHT_END_H, NIGHT_PCT);
  uint8_t duty = pages::brightnessDuty(pct);
  if (pulsing && now - pulse_ms >= PULSE_MS) pulsing = false;
  if (pulsing && (now - pulse_ms) * 2 * PULSE_DIPS / PULSE_MS % 2 == 0) duty /= PULSE_DIM;  // dip, back, dip, ...
  if (duty != backlight_duty) backlight::set(backlight_duty = duty);
}

// Over-the-air update. ArduinoOTA's handle() blocks the whole loop while a transfer runs, so the progress
// page is drawn from its callbacks; touch is not read meanwhile. The password is never logged or drawn.
static_assert(OTA_AUTH_ERROR == 0 && OTA_BEGIN_ERROR == 1 && OTA_CONNECT_ERROR == 2 && OTA_RECEIVE_ERROR == 3 &&
              OTA_END_ERROR == 4, "otaErrorText indexes ota_error_t");
bool ota_listening = false;
bool ota_trial = false;  // the running image is still pending verify (set in setup, cleared on confirm)
bool ota_started = false;     // otaStart ran for the attempt in progress
bool ota_was_asleep = false;  // the screen was off before it
bool ota_sleep_after = false;  // a failed update woke a sleeping screen: sleep again when its message ends
uint32_t ota_msg_until = 0;  // an update failure stays on screen until then (0 = none)
void otaShow(const char* text, bool error) {
  otaDraw(grid, text, error);
  screen::present(grid, theme::get(theme_index));
}
void otaStart() {
  ota_started = true;
  ota_was_asleep = asleep;
  asleep = false;
  agents::setActive(false);
  agents::setPaused(true);
  backlight::set(backlight_duty = pages::brightnessDuty(brightness_pct));  // on and at the user's level, not night-capped
  otaShow("UPDATING  0%", false);
  LOGLN("ota: start");
}
void otaProgress(unsigned done, unsigned total) {
  static unsigned last = ~0u;
  char t[24];
  otaProgressText(done, total, t, sizeof t);
  if (done == 0) last = ~0u;
  const unsigned pct = total ? (unsigned)((unsigned long long)done * 100 / total) : 0;
  if (pct == last) return;
  last = pct;
  otaShow(t, false);
}
void otaError(ota_error_t e) {
  char t[32];
  otaErrorText((int)e, t, sizeof t);
  LOGF("ota: %s\n", t);
  const OtaAfterError plan = otaAfterError(ota_started, ota_was_asleep);
  ota_started = false;
  if (!plan.show) return;  // refused before it started (a wrong password): the device is untouched
  otaShow(t, true);
  ota_msg_until = (millis() + 4000) | 1;
  ota_sleep_after = plan.sleep_again;
  agents::setActive(page == pages::Page::AGENTS);
  agents::setPaused(false);
}
// Called every loop: starts the listener once Wi-Fi is up (again after a reconnect), serves a transfer.
void otaPoll() {
  if (!OTA_PASSWORD[0]) return;
  const bool run = otaShouldRun(OTA_PASSWORD, net::up(), ota_trial);
  // begin() returns void, so a failed bind cannot be seen; it is a no-op once it worked, so it is simply
  // called again every 30 s while Wi-Fi is up.
  static uint32_t begun_ms = 0;
  if (run && (!ota_listening || millis() - begun_ms >= 30000)) {
    begun_ms = millis();
    if (!ota_listening) {
      ArduinoOTA.setHostname(OTA_HOSTNAME);
      ArduinoOTA.setPassword(OTA_PASSWORD);
      ArduinoOTA.onStart(otaStart).onProgress(otaProgress).onError(otaError);
      LOGF("ota: listening as %s\n", OTA_HOSTNAME);
    }
    ArduinoOTA.begin();
    ota_listening = true;
  } else if (!run && ota_listening) {
    ArduinoOTA.end();
    ota_listening = false;
  }
  if (ota_listening) ArduinoOTA.handle();
}

// First boot after an OTA: confirm the image once the network proves it works, else roll back (see
// verifyRollbackLater). Checked once per loop until it is decided; the flags are set by the poller tasks.
void otaTrialPoll() {
  static bool done = false;
  if (done) return;
  const bool bridge = agents::proven(), metrics = poller::proven();
  switch (otaTrialStep(ota_trial, bridge || metrics, millis())) {
    case OtaTrial::WAIT: return;
    case OtaTrial::CONFIRM: {
      const esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
      if (e != ESP_OK) {  // still pending: no OTA over the previous image; the next reset rolls back
        LOGF("ota: confirm failed: %s\n", esp_err_to_name(e));
        break;
      }
      LOGF("ota: confirmed (%s)\n", bridge ? "bridge" : "metrics");
      ota_trial = false;  // otaPoll may listen now
      break;
    }
    case OtaTrial::ROLLBACK: {
      LOGLN("ota: not confirmed in 10 min, rolling back");
      const esp_err_t e = esp_ota_mark_app_invalid_rollback_and_reboot();
      // Only returns on failure: a plain reset still makes the bootloader drop the unconfirmed image.
      LOGF("ota: rollback failed: %s, restarting\n", esp_err_to_name(e));
      (void)e;  // unused when SERIAL_LOG is off
      esp_restart();
    }
    case OtaTrial::NONE: break;
  }
  done = true;
}

void openSettings() {
  back_to = page;
  agents_arm = {};
  agents_presets_open = false;
  keys_arm = {};
  models_arm = {};
  ask_arm = {};
  agents::setActive(false);
  agents::setKeys(false);
  agents::setModels(false);
  agents::setAsk(false);
  page = pages::Page::SETTINGS;
  list_page = theme_index / pages::THEMES_PER_PAGE;
  redraw();
}

void setTheme(int index) {
  theme_index = index;
  markChanged();
  LOGF("theme -> %s\n", theme::get(theme_index).name);
  screen::invalidate();
  redraw();
}

void stepPoll(int dir) {
  int i = 0;
  while (i < pages::POLL_OPTION_COUNT - 1 && pages::POLL_OPTIONS_MS[i] < poller::pollMs()) i++;
  i += dir;
  if (i < 0 || i >= pages::POLL_OPTION_COUNT) return;
  poller::setPollMs(pages::POLL_OPTIONS_MS[i]);
  markChanged();
  LOGF("poll -> %u ms\n", (unsigned)pages::POLL_OPTIONS_MS[i]);
  redraw();
}

void stepBrightness(int dir) {
  int i = 0;
  while (i < pages::BRIGHTNESS_OPTION_COUNT - 1 && pages::BRIGHTNESS_OPTIONS_PCT[i] < brightness_pct) i++;
  i += dir;
  if (i < 0 || i >= pages::BRIGHTNESS_OPTION_COUNT) return;
  brightness_pct = pages::BRIGHTNESS_OPTIONS_PCT[i];
  updateBacklight(millis());  // just touched, so this is the chosen brightness even at night
  markChanged();
  LOGF("brightness -> %u%% (duty %u)\n", brightness_pct, pages::brightnessDuty(brightness_pct));
  redraw();
}

void onSettingsTap(int x, int y) {
  pages::SettingsHit h = pages::settingsHit(x, y, settingsState());
  [[maybe_unused]] static const char* const KIND[] = {"none",  "refresh -", "refresh +", "brightness -", "brightness +",
                                     "theme", "page -",    "page +",    "done"};
  LOGF("  -> %s%s\n", KIND[h.kind], h.kind == pages::SettingsHit::THEME ? theme::get(h.theme).name : "");
  switch (h.kind) {
    case pages::SettingsHit::POLL_PREV: return stepPoll(-1);
    case pages::SettingsHit::POLL_NEXT: return stepPoll(+1);
    case pages::SettingsHit::BRIGHT_PREV: return stepBrightness(-1);
    case pages::SettingsHit::BRIGHT_NEXT: return stepBrightness(+1);
    case pages::SettingsHit::THEME: return setTheme(h.theme);
    case pages::SettingsHit::PAGE_PREV:
      if (list_page > 0) { list_page--; redraw(); }
      return;
    case pages::SettingsHit::PAGE_NEXT:
      if (list_page + 1 < pages::themePages()) { list_page++; redraw(); }
      return;
    case pages::SettingsHit::DONE:
      page = back_to;
      agents::setActive(page == pages::Page::AGENTS);
      agents::setKeys(page == pages::Page::KEYS);
      agents::setModels(page == pages::Page::MODELS);
      agents::setAsk(page == pages::Page::ASK);
      return redraw();
    case pages::SettingsHit::NONE: return;
  }
}

void showServer(int index) {
  server = (index + kServerCount) % kServerCount;
  if (page == pages::Page::HEALTH && !hasHealth(kServers[server])) page = pages::Page::OVERVIEW;
  poller::setActive(server);
  markChanged();
  LOGF("server -> %d (%s)\n", server, kServers[server].host);
  redraw();
}

void onTap(int x, int y, uint32_t press_ms) {
  LOGF("tap x=%d y=%d (col %d, row %d) on %s\n", x, y, x / 10, y / 24,
       page == pages::Page::SETTINGS ? "settings" : "dashboard");
  if (auto_jumped && millis() - jump_ms < JUMP_GUARD_MS) return;  // aimed at the page the alert replaced
  // A bounce of the answering tap would open a tile; after an advance, a second tap would answer the next agent.
  if (agentsTapTooEarly(press_ms, millis(), answered_ms, answered_advanced)) return;
  if (page == pages::Page::SETTINGS) return onSettingsTap(x, y);
  // The detail view has a full-width BACK button where the settings corner is.
  if (pages::isSettingsCorner(x, y) && !(page == pages::Page::AGENTS && (agentsSel() >= 0 || agents_presets_open)))
    return openSettings();
  if (page == pages::Page::AGENTS && agents_presets_open) {  // pick what + NEW launches; BACK launches nothing
    const AgentsHit h = agentsPresetHit(x, y, agents_view);
    if (h.kind == AgentsHit::PRESET) agents::act("all", "new", false, h.index);
    if (h.kind != AgentsHit::NONE) agents_presets_open = false;
    return redraw();
  }
  if (page == pages::Page::AGENTS) {
    const AgentsHit h = agentsHit(x, y, agents_view, agentsSel());
    if (h.kind == AgentsHit::OPEN) {
      snprintf(agents_sel, sizeof agents_sel, "%s", agents_view.a[h.index].key);
      agents::act(agents_sel, "show");  // the desktop follows: Orca switches to this agent
    }
    if (h.kind == AgentsHit::BACK) agents_sel[0] = '\0';
    if (h.kind == AgentsHit::PRESETS) {
      agents_presets_open = true;
      answered_ms = millis(), answered_advanced = false;  // the existing guard: taps for 500 ms go nowhere
    }
    if (h.kind == AgentsHit::RETRY) agents::wantText(agents_sel, agents_view.text.page);
    if (h.kind == AgentsHit::LOCKED) agents::note("read to the last page first");
    if (h.kind == AgentsHit::TEXT) {  // a pager arrow: the next page is fetched on demand, no wrap
      const int p = agentsTextPage(agents_view.text.page, agents_view.text.pages, h.index);
      if (p != agents_view.text.page) agents::wantText(agents_sel, p);
    }
    const AgentsTap tap = agentsConfirm(agents_view, h, millis(), agents_arm);  // every tap: others disarm
    const bool send = tap != AgentsTap::HOLD;
    if (h.kind == AgentsHit::ACT) {
      const bool bulk = h.index < 0;  // + NEW / STOP ALL / CLEAR DONE go to the bridge with key "all"
      LOGF("  -> %s %s%s\n", h.action, bulk ? "all" : agents_view.a[h.index].name, send ? "" : " (armed)");
      const bool sent = send && agents::act(bulk ? "all" : agents_view.a[h.index].key, h.action, tap == AgentsTap::CONFIRMED);
      if (sent && !bulk) {  // answered: on to the next agent needing the user, else the grid
        const AgentsQueue q = agentsQueue(agents_view, agents_view.a[h.index].key);
        if (q.next >= 0) snprintf(agents_sel, sizeof agents_sel, "%s", agents_view.a[q.next].key);
        else agents_sel[0] = '\0';
        if (q.need_filter) agentsQuery(AGENTS_NEED, 0);
        answered_ms = millis();
        answered_advanced = q.next >= 0;
      }
    }
    if (h.kind == AgentsHit::FILTER) agentsQuery(agentsFilterNext(agents_filter), 0);
    if (h.kind == AgentsHit::PAGE) agentsQuery(agents_filter, agentsPageOffset(agents_offset, agents_view.total, h.index));
    if (h.kind != AgentsHit::NAV) return redraw();
    agentsQuery(agents_filter, 0);  // leaving the page: back to the first
    agents_presets_open = false;
    page = pages::Page::KEYS;  // agents -> keys -> ask -> models -> overview
    auto_jumped = false;
    agents::setActive(false);
    agents::setKeys(true);
    markChanged();
    return redraw();
  }
  if (page == pages::Page::KEYS) {
    agents::keysSnapshot(keys_view);  // the page and id as they are now, not as last drawn
    const KeysHit h = keysHit(x, y, keys_view);
    if (h.kind == KeysHit::NAV) {
      keys_arm = {};
      page = pages::Page::ASK;  // agents -> keys -> ask -> models -> overview
      agents::setKeys(false);
      agents::setAsk(true);
      markChanged();
      return redraw();
    }
    // Taps for a moment after the buttons changed under the finger were meant for the old ones.
    if (h.kind == KeysHit::KEY && keysTapGuard(millis(), keys_view.changed_ms)) {
      keys_arm = {};
      return;
    }
    const AgentsTap tap = keysConfirm(keys_view, h, millis(), keys_arm);  // every tap: others disarm
    if (h.kind == KeysHit::KEY) LOGF("  -> key %d %s%s\n", h.index + 1, keys_view.label[h.index], tap == AgentsTap::SEND ? "" : " (armed)");
    if (tap == AgentsTap::SEND) agents::keyTap(keys_view.id, h.index + 1);
    return redraw();
  }
  if (page == pages::Page::ASK) {
    agents::askSnapshot(ask_view);  // the page and id as they are now, not as last drawn
    const AskHit h = askHit(x, y, ask_view);
    if (h.kind == AskHit::NAV) {
      ask_arm = {};
      page = pages::Page::MODELS;  // agents -> keys -> ask -> models -> overview
      agents::setAsk(false);
      agents::setModels(true);
      markChanged();
      return redraw();
    }
    if (h.kind == AskHit::BACK) {
      ask_arm = {};
      agents::askBack();
      return redraw();
    }
    if (h.kind == AskHit::PAGE) {
      agents::askPage(h.index);
      return redraw();
    }
    const KeysHit kh = {h.kind == AskHit::KEY ? KeysHit::KEY : KeysHit::NONE, h.index};
    if (kh.kind == KeysHit::KEY && keysTapGuard(millis(), ask_view.list.changed_ms)) {
      ask_arm = {};
      return;
    }
    const AgentsTap tap = keysConfirm(ask_view.list, kh, millis(), ask_arm);  // every tap: others disarm
    if (kh.kind == KeysHit::KEY) LOGF("  -> ask %d %s%s\n", h.index + 1, ask_view.list.label[h.index], tap == AgentsTap::SEND ? "" : " (armed)");
    if (tap == AgentsTap::SEND) agents::askTap(ask_view.list.id, h.index + 1, ask_view.list.label[h.index]);
    return redraw();
  }
  if (page == pages::Page::MODELS) {
    modelsRefresh();  // the list and id as they are now, not as last drawn
    const ModelsHit h = modelsHit(x, y, models_view);
    if (h.kind == ModelsHit::NAV) {
      models_arm = {};
      page = pages::Page::OVERVIEW;
      agents::setModels(false);
      markChanged();
      return redraw();
    }
    // Taps for a moment after the rows changed under the finger were meant for the old ones.
    if (h.kind == ModelsHit::ROW && keysTapGuard(millis(), models_view.changed_ms)) {
      models_arm = {};
      return;
    }
    const AgentsTap tap = modelsConfirm(models_view, h, millis(), models_arm);  // every tap: an arrow or a stray one disarms
    if (h.kind == ModelsHit::PAGE) models_page = modelsPage(models_view.page, models_view.n, h.index);
    if (h.kind == ModelsHit::ROW)
      LOGF("  -> model %d %s%s%s\n", h.index + 1, models_view.label[h.index], models_view.force[h.index] ? " (force)" : "",
           tap == AgentsTap::SEND ? "" : " (armed)");
    if (tap == AgentsTap::SEND) agents::modelTap(models_view.id, h.index + 1, models_view.force[h.index]);
    return redraw();
  }
  if (kServerCount > 1 && x < SCREEN_W / 3) return showServer(server - 1);
  if (kServerCount > 1 && x >= SCREEN_W * 2 / 3) return showServer(server + 1);
  if (page == pages::Page::OVERVIEW) page = pages::Page::GRAPHS;
  else if (page == pages::Page::GRAPHS) page = pages::Page::THROUGHPUT;
  else if (page == pages::Page::THROUGHPUT)
    page = hasHealth(kServers[server]) ? pages::Page::HEALTH
                                       : agents::enabled() ? pages::Page::AGENTS : pages::Page::OVERVIEW;
  else if (page == pages::Page::HEALTH)
    page = agents::enabled() ? pages::Page::AGENTS : pages::Page::OVERVIEW;
  else page = pages::Page::OVERVIEW;
  agents::setActive(page == pages::Page::AGENTS);
  auto_jumped = false;
  markChanged();
  redraw();
}

// More agents need the user than at the last poll: pulse the backlight, and
// show the agents grid unless the user is busy (settings, or a recent touch).
void onAgentsAlert(uint32_t now) {
  const bool jump = agentsJump(page, now - last_touch_ms);
  LOGF("agents alert%s\n", jump ? ": showing the grid" : "");
  if (jump) {
    page = pages::Page::AGENTS;
    auto_jumped = true;  // no markChanged(): not the user's choice
    agents_sel[0] = '\0';
    agentsQuery(AGENTS_ALL, 0);  // where the agent that needs the user is visible
    keys_arm = {};
    models_arm = {};
    ask_arm = {};
    agents::setKeys(false);
    agents::setModels(false);
    agents::setAsk(false);
    agents::setActive(true);
    redraw();
    jump_ms = millis();
  }
  pulsing = true;
  pulse_ms = millis();  // after the redraw, so it does not eat the first dip
}

void sleepScreen() {
  asleep = true;
  agents_arm = {};
  keys_arm = {};
  models_arm = {};
  agents::setPaused(true);
  backlight::set(backlight_duty = 0);
  LOGLN("screen -> off");
}

void wakeScreen() {
  asleep = false;
  agents::setPaused(false);
  redraw();  // catch up first, so the backlight comes on over a fresh frame
  updateBacklight(millis());
  LOGLN("screen -> on");
}

// Free memory on the serial log. Internal RAM is shared by Wi-Fi, the LCD
// bounce buffers and the task stacks; "min" is the lowest it has been since
// boot (bring-up §2.10).
constexpr uint32_t MEM_LOG_MS = 10000;
constexpr uint32_t WIFI_START_WAIT_MS = 2000;  // cap on the wait before the display starts
void logMemory(const char* when) {
  if (!SERIAL_LOG) return;
  [[maybe_unused]] const auto kb = [](size_t b) { return (unsigned)(b / 1024); };
  LOGF("mem %s: internal %u of %u KB free (min %u, largest block %u), dma %u KB, psram %u of %u KB free\n",
       when, kb(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
       kb(heap_caps_get_total_size(MALLOC_CAP_INTERNAL)),
       kb(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
       kb(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
       kb(heap_caps_get_free_size(MALLOC_CAP_DMA)), kb(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
       kb(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)));
}

void pollTouch(uint32_t now) {
  touch::Point p = touch::read();
  if (p.fresh && p.down) {
    last_touch_ms = now;
    if (!pressed) {
      pressed = true;
      hold_fired = false;
      press_ms = now;
      press_x = p.x;
      press_y = p.y;
      swallow = asleep;
      if (asleep) wakeScreen();  // on touch-down, so it feels immediate
    }
    last_x = p.x;
    last_y = p.y;
  } else if (p.fresh && pressed) {  // released
    pressed = false;
    const int moved = abs(last_x - press_x) + abs(last_y - press_y);
    if (!swallow && !hold_fired && now - press_ms <= TAP_MAX_MS && moved < TAP_MAX_MOVE)
      onTap(press_x, press_y, press_ms);
  }
  if (pressed && !hold_fired && now - press_ms >= HOLD_MS) hold_fired = true;  // a hold isn't a tap
  // Sleep fires while the finger is still down, so it's clear it worked;
  // lifting that finger doesn't wake it. A drag doesn't count.
  if (pressed && !swallow && now - press_ms >= SLEEP_HOLD_MS &&
      abs(last_x - press_x) + abs(last_y - press_y) < TAP_MAX_MOVE) {
    swallow = true;
    sleepScreen();
  }
}

}  // namespace

// Arduino would mark a fresh OTA image valid at boot; leave that to otaTrialPoll.
extern "C" bool verifyRollbackLater() { return true; }

void setup() {
#if SERIAL_LOG
  Serial.begin(115200);
  delay(200);
#else
  esp_log_level_set("*", ESP_LOG_NONE);  // silent release: no ESP-IDF / driver logs either
#endif
  LOGF("\n\nsystem-d monitor — %d server(s), poll %u ms%s\n", kServerCount,
       (unsigned)POLL_MS, CONFIG_PRESENT ? "" : " (no config.h: Wi-Fi off)");
  for (int i = 0; i < kServerCount; i++)
    LOGF("  [%d] %s:%u\n", i, kServers[i].host, (unsigned)kServers[i].port);

  logMemory("at boot");
  esp_ota_img_states_t ota_state;
  ota_trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &ota_state) == ESP_OK &&
              ota_state == ESP_OTA_IMG_PENDING_VERIFY;
  if (ota_trial) LOGLN("ota: trial boot, confirming within 10 min");

  touch::Info tinfo;
  touch_ok = touch::begin(&tinfo);
  LOGF("touch %s\n", touch_ok ? "ok" : "not found");

  prefs.begin("sysd", false);
  if (touch_ok && touchedAtBoot()) {
    prefs.clear();
    pressed = swallow = true;  // the finger still down does nothing when lifted
    press_ms = millis();
    LOGLN("touched at boot: saved settings cleared");
  }
  dropIfDefaultChanged("cfg_poll_ms", "poll_ms", POLL_MS);
  dropIfDefaultChanged("cfg_bright", "bright_pct", BRIGHTNESS_PCT);
  saved_theme = theme_index = theme::find(prefs.getString("theme", theme::DEFAULT_NAME).c_str());
  // Clamped: NVS may hold a value from an older build or a bad write.
  const uint32_t raw_poll = prefs.getUInt("poll_ms", POLL_MS);
  const uint8_t raw_bright = prefs.getUChar("bright_pct", BRIGHTNESS_PCT);
  saved_poll_ms = constrain(raw_poll, kPollMsMin, kPollMsMax);
  saved_bright_pct = constrain(raw_bright, kBrightnessMin, kBrightnessMax);
  brightness_pct = saved_bright_pct;
  saved_server = prefs.getUChar("server", 0);
  server = saved_server % kServerCount;
  saved_page = prefs.getUChar("page", 0);
  if (saved_page > 4 || (saved_page == 2 && !agents::enabled()) ||
      (saved_page == 3 && !hasHealth(kServers[server])))
    saved_page = 0;
  page = saved_page == 4 ? pages::Page::THROUGHPUT
         : saved_page == 3 ? pages::Page::HEALTH
         : saved_page == 2 ? pages::Page::AGENTS
         : saved_page == 1 ? pages::Page::GRAPHS : pages::Page::OVERVIEW;

  // Wi-Fi before the display: its start-up reads and writes flash (PHY
  // calibration, saved config), and a long flash operation while the RGB
  // stream runs can leave the image shifted until a reset (bring-up §2.10).
  // The internal RAM the bounce buffers need is still free (§2.8).
  net::begin(WIFI_SSID, WIFI_PASS, TZ_POSIX, HOSTNAME);
  const uint32_t wait_from = millis();
  while (!net::started() && millis() - wait_from < WIFI_START_WAIT_MS) delay(10);
  LOGF("wifi: started after %u ms\n", (unsigned)(millis() - wait_from));

  gfx = panel::begin();
  if (!gfx) {
    LOGLN("FATAL panel begin failed (psram / RGB bus)");
    return;
  }
  screen::begin(gfx);
  logMemory("after panel");

  poller::begin(kServers, kServerCount, server, saved_poll_ms, CONNECT_MS, READ_MS, STUCK_AFTER_S);
  agents::begin(CONNECT_MS, READ_MS);
  agents::setActive(page == pages::Page::AGENTS);

  redraw();
  backlight::begin();  // after panel::begin(), see backlight.h
  updateBacklight(millis());
  logMemory("after setup");
}

void loop() {
  otaTrialPoll();  // before the panel check: a new image whose panel fails to start still rolls back
  if (!gfx) return;
  static uint32_t last_touch = 0, last_tick = 0, seen_gen = 0, last_mem = 0, last_light = 0, seen_alerts = 0,
                  last_frame = 0;
  const uint32_t now = millis();
  if (now - last_mem >= MEM_LOG_MS) {
    last_mem = now;
    logMemory("now");
  }
  saveIfSettled(now);
  otaPoll();
  if (ota_msg_until) {  // "update failed" is showing: nothing else draws or reads touch until it times out
    if ((int32_t)(millis() - ota_msg_until) < 0) {
      delay(10);
      return;
    }
    ota_msg_until = 0;
    if (ota_sleep_after) {  // it was asleep before the failed update
      ota_sleep_after = false;
      return sleepScreen();
    }
    screen::invalidate();
    redraw();
  }

  if (touch_ok && now - last_touch >= TOUCH_POLL_MS) {
    last_touch = now;
    pollTouch(now);
  }
  if (asleep) {  // nothing visible: skip auto-rotate and redraws
    delay(1);
    return;
  }
  if (agents::alerts() != seen_alerts) {
    seen_alerts = agents::alerts();
    onAgentsAlert(now);
  }
  if (now - last_light >= BACKLIGHT_MS) {
    last_light = now;
    updateBacklight(millis());  // not now: a pulse may have started after it was taken
  }
  if (ROTATE_S > 0 && kServerCount > 1 && now - last_rotate >= ROTATE_S * 1000u &&
      now - last_touch_ms >= ROTATE_PAUSE_MS) {
    last_rotate = now;
    showServer(server + 1);
  }
  const bool bridge_page = page == pages::Page::AGENTS || page == pages::Page::KEYS || page == pages::Page::MODELS ||
                          page == pages::Page::ASK;
  const uint32_t gen = bridge_page ? agents::generation() : poller::generation(server);
  // The creatures step on their own second, which a poll's redraw does not restart.
  const bool step = page == pages::Page::AGENTS && now - last_frame >= 1000;
  if (step) {
    last_frame = now;
    agents_frame++;
  }
  if (page == pages::Page::SETTINGS) {
    // static screen: only redraws on touch
  } else if (gen != seen_gen || now - last_tick >= 1000 || step) {
    seen_gen = gen;
    last_tick = now;
    redraw();
  }
  delay(1);
}
