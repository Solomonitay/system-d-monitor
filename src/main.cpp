// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// SYSTEM-D Monitor
//
//   tap left third / right third   previous / next server (with > 1 server)
//   tap centre                     next page (anywhere with 1 server); on NO WIFI: retry now
//   swipe left / right             next / previous page (footer dots show where you are)
//   tap SYSTEM-D (top-left)        back to Overview (Graphs and Health pages)
//   hold 0.7-2.2 s, then lift      back to Overview (every page; Overview itself ignores it)
//   tap bottom-left corner (≡)     settings: refresh rate, brightness, theme, interface
//   hold 2.2 s anywhere            screen off (backlight); a tap turns it back on
//   finger on the screen at boot   forget saved settings (back to config.h)
//
// Tiled interface (Settings → Interface → tiled; src/tile/ui.h), every page:
//   tap a pane (dashboard)         focus it full-size; tap again (or swipe down) to go back
//   tap ▦ (top-left), swipe up,    the launcher: home, every page, theme, brightness, settings,
//     or hold 0.7-2.2 s              classic interface, sleep
//   tap ⌂ (top-left, pages)        back to the dashboard
//   swipe left / right             dashboard: previous / next server (one server: page); pages: page
//
// One poller task per server (core 0) fetches the data; this loop (core 1)
// handles touch and redraws after every poll and every clock second. Theme,
// page and server are saved in NVS. Configuration: include/config.h (see
// config.example.h).

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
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
#include "tile/pages.h"
#include "tile/ui.h"
#include "net/agents.h"
#include "net/poller.h"
#include "net/wifi.h"
#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"
#include "ui/nav.h"
#include "ui/ota_ui.h"
#include "ui/pages.h"
#include "ui/widgets.h"

namespace {

#ifndef GIT_SHA
#define GIT_SHA "unknown"  // set by tools/git_sha.py; a trailing "+" means uncommitted changes
#endif
// Shown top-right in Settings as "v0.1.8 abc1234"; keep the version in step with CHANGELOG.md.
constexpr char FW_VERSION[] = "v0.1.8 " GIT_SHA;
constexpr uint32_t TOUCH_POLL_MS = 33;  // ~30 Hz
constexpr uint32_t HOLD_MS = 700;
// Hold this long: screen off. 2.2 s on the board; the README says "3 s" so a
// user who counts to three is sure to get there (user request).
constexpr uint32_t SLEEP_HOLD_MS = 2200;
// Tap / swipe thresholds: touch::classify() (touch_gt911.h); the sleep hold uses the tap's travel limit.
constexpr int TAP_MAX_MOVE = touch::TAP_MAX_MOVE;
constexpr uint32_t ROTATE_PAUSE_MS = 60000;  // a touch pauses auto-rotate (SPEC.md §9)
// Local additions: the agent alert and night dimming.
constexpr uint32_t JUMP_GUARD_MS = 1000;    // taps ignored after an alert's jump: the finger was aimed at the old page
constexpr uint32_t PULSE_MS = 1000;         // alert pulse: PULSE_DIPS backlight dips over this long
constexpr uint32_t PULSE_DIPS = 3, PULSE_DIM = 4;  // a dip is 1/PULSE_DIM of the duty
constexpr uint32_t NIGHT_TOUCH_MS = 60000;  // a touch at night gives normal brightness this long
constexpr uint32_t BACKLIGHT_MS = 30;       // how often the backlight level is re-evaluated
constexpr uint32_t PRESS_MS = 120;          // tap feedback: how long a pressed button stays inverted
constexpr uint32_t ANIM_MS = 280;           // TG heartbeat step (~3.5 Hz); 6 frames in widgets::animFrame()
constexpr uint32_t RETRY_MIN_MS = 2000;     // tap-to-retry on NO WIFI: at most one per this, status shows for it
// The pages the config leaves in the cycle (Overview is always there); what is reachable is checked live.
constexpr uint8_t kPagesEnabled = (ENABLE_PAGE_GRAPHS ? pages::pageBit(pages::Page::GRAPHS) : 0) |
                                  (ENABLE_PAGE_HEALTH ? pages::pageBit(pages::Page::HEALTH) : 0) |
                                  (ENABLE_PAGE_AGENTS ? pages::pageBit(pages::Page::AGENTS) : 0) |
                                  (ENABLE_PAGE_KEYS ? pages::pageBit(pages::Page::KEYS) : 0) |
                                  (ENABLE_PAGE_ASK ? pages::pageBit(pages::Page::ASK) : 0) |
                                  (ENABLE_PAGE_MODELS ? pages::pageBit(pages::Page::MODELS) : 0);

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
bool tiled = false;  // Settings → Interface: the tiled interface replaces the Overview
bool saved_tiled = false;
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
  const uint8_t p = auto_jumped ? saved_page
                    : dash == pages::Page::GRAPHS ? 1
                    : dash == pages::Page::AGENTS || dash == pages::Page::KEYS || dash == pages::Page::MODELS ||
                              dash == pages::Page::ASK ? 2
                    : dash == pages::Page::HEALTH ? 3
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
  if (tiled != saved_tiled) {
    prefs.putUChar("ui", tiled ? 1 : 0);
    saved_tiled = tiled;
    LOGF("saved interface %s\n", tiled ? "tiled" : "classic");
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

uint32_t retry_ms = 0;  // when a tap last started a Wi-Fi reconnect (0 = none yet)

// The pages a swipe or tap can reach on this server: the config's choice, minus what is not set up.
uint8_t pageMask() {
  uint8_t m = kPagesEnabled;
  if (!hasHealth(kServers[server])) m &= (uint8_t)~pages::pageBit(pages::Page::HEALTH);
  if (!agents::enabled())
    m &= (uint8_t)~(pages::pageBit(pages::Page::AGENTS) | pages::pageBit(pages::Page::KEYS) |
                    pages::pageBit(pages::Page::ASK) | pages::pageBit(pages::Page::MODELS));
  return m;
}

void refreshView() {
  net::clock(view.clock, sizeof view.clock);
  serverName(kServers[server], view.server, sizeof view.server);
  net::info(view.ip, sizeof view.ip, &view.wifi_bars);
  view.server_index = (uint8_t)server;
  view.server_count = (uint8_t)kServerCount;
  poller::snapshot(server, view, net::link());
  if (!CONFIG_PRESENT) snprintf(view.status, sizeof view.status, "no include/config.h");
  if (retry_ms && millis() - retry_ms < RETRY_MIN_MS) snprintf(view.status, sizeof view.status, "retrying wifi\xE2\x80\xA6");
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

pages::Settings settingsState() {
  return {poller::pollMs(), brightness_pct, theme_index, list_page, FW_VERSION, tiled ? "tiled" : "classic"};
}

void trackAlertBand();  // below, with the backlight

// ---- tiled interface (src/tile) -----------------------------------------------------------
// It draws its own pixels: two display lists (in PSRAM, allocated on first use) and a
// presenter that redraws only what changed, through the classic screen's band buffer.
tile::Ui tui;
tile::Scene* tscene[2] = {nullptr, nullptr};
int tshown = 0;
tile::Presenter tpres(SCREEN_W, SCREEN_H);
bool tile_on_screen = false;  // the last frame was the tiled interface's (else the classic grid's)
uint32_t tile_frame_ms = 0;   // when it last drew
// Frame log (serial, with the mem line): frames drawn, pixels, time, and the largest frame, so the
// board's real frame costs can be read once it runs this build.
uint32_t tile_frames = 0, tile_px = 0, tile_us = 0, tile_us_max = 0, tile_px_max = 0;
pages::Settings tile_settings;       // what the tiled Settings page shows (tileModel keeps it current)
const char* tile_ota = nullptr;      // an update's message, drawn by the tiled interface while set
bool tile_ota_error = false;

bool tiledHome() { return tiled && page == pages::Page::OVERVIEW; }

tile::Model tileModel(uint32_t now) {
  tile::Model m;
  m.v = &view;
  m.agents = agents::enabled() ? &agents_view : nullptr;
  m.theme = &theme::get(theme_index);
  m.brightness_pct = brightness_pct;
  m.page_mask = pageMask();
  m.now = now;
  m.page = page;
  m.ota = tile_ota;
  m.ota_error = tile_ota_error;
  switch (page) {
    case pages::Page::AGENTS:
      m.agent_sel = agentsSel();
      m.presets = agents_presets_open;
      m.frame = agents_frame;
      m.agents_arm = agentsArmed(agents_arm, now) ? &agents_arm : nullptr;
      break;
    case pages::Page::KEYS:
      m.keys = &keys_view;
      m.armed = keys_view.prompt ? keys_arm.index : -1;
      break;
    case pages::Page::ASK:
      m.ask = &ask_view;
      m.armed = ask_view.list.prompt ? ask_arm.index : -1;
      break;
    case pages::Page::MODELS: m.models = &models_view; break;
    case pages::Page::SETTINGS:
      tile_settings = settingsState();
      m.settings = &tile_settings;
      break;
    default: break;
  }
  return m;
}

// agents_fresh: the Agents page has just taken (and prepared) its own snapshot; every other page takes
// one here for the agents chip and the dashboard's agents list.
void tiledDraw(bool agents_fresh = false) {
  if (!tscene[0]) {
    tscene[0] = new tile::Scene;
    tscene[1] = new tile::Scene;
  }
  refreshView();
  pages::setCycleMask(pageMask());
  if (agents::enabled() && !agents_fresh) agents::snapshot(agents_view);
  const uint32_t t0 = micros();
  if (!tile_on_screen) tpres.invalidate();  // the grid was on screen: everything is new
  tile_on_screen = true;
  tile::Scene& next = *tscene[tshown ^ 1];
  tui.build(next, tileModel(millis()));
  int band_px = 0;
  uint16_t* band = screen::band(&band_px);
  const int px = tpres.present(next, *tscene[tshown], screen::framebuffer(), band, band_px);
  tshown ^= 1;
  const uint32_t us = micros() - t0;
  tile_frames++;
  tile_px += px;
  tile_us += us;
  if (us > tile_us_max) tile_us_max = us;
  if ((uint32_t)px > tile_px_max) tile_px_max = px;
  tile_frame_ms = millis();
  trackAlertBand();
}

// The classic grid is about to be presented: if the tiled interface drew last, repaint it all.
void classicTakesOver() {
  if (!tile_on_screen) return;
  tile_on_screen = false;
  screen::invalidate();
}

void redraw() {
  if (page == pages::Page::SETTINGS) {
    if (tiled) return tiledDraw();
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
    if (tiled) return tiledDraw(true);
    pages::agents(grid, agents_view, clock, sel, agents_frame, agents_presets_open);
  } else if (page == pages::Page::KEYS) {
    char clock[sizeof view.clock];
    net::clock(clock, sizeof clock);
    agents::keysSnapshot(keys_view);
    keysExpireResult(keys_view, millis());
    keys_view.prompt = keysArmLive(keys_view, keys_arm, millis());
    if (keys_view.prompt) keysArmStatus(keys_view, keys_arm, keys_view.status, sizeof keys_view.status);
    else keys_arm = {};  // expired: or it would read as armed again when millis() wraps
    if (tiled) return tiledDraw();
    pages::keys(grid, keys_view, clock);
  } else if (page == pages::Page::ASK) {
    char clock[sizeof view.clock];
    net::clock(clock, sizeof clock);
    agents::askSnapshot(ask_view);
    keysExpireResult(ask_view.list, millis());
    ask_view.list.prompt = keysArmLive(ask_view.list, ask_arm, millis());
    if (ask_view.list.prompt) keysArmStatus(ask_view.list, ask_arm, ask_view.list.status, sizeof ask_view.list.status);
    else ask_arm = {};  // expired: or it would read as armed again when millis() wraps
    if (tiled) return tiledDraw();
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
    if (tiled) return tiledDraw();
    pages::models(grid, models_view, clock);
  } else if (tiled) {
    return tiledDraw();
  } else {
    refreshView();
    pages::setCycleMask(pageMask());
    pages::draw(page, grid, view);
    trackAlertBand();
  }
  classicTakesOver();
  screen::present(grid, theme::get(theme_index));
}

// The one place the backlight level is decided while awake: the user's setting,
// capped at night, dipped by an alert pulse. Only writes the PWM on a change.
uint8_t backlight_duty = 0;  // the level asked for (a fade may still be on its way)
bool pulsing = false;
uint32_t pulse_ms = 0;
uint32_t pulse_dips = PULSE_DIPS, pulse_div = PULSE_DIM;  // the agent alert: 3 deep dips; the alert band: 2 gentle ones
void startPulse(uint32_t dips, uint32_t div) {
  pulsing = true;
  pulse_ms = millis();
  pulse_dips = dips;
  pulse_div = div;
}
void updateBacklight(uint32_t now) {
  // Settings shows the user's percentage, so the backlight matches it while that page is open.
  const bool user = page == pages::Page::SETTINGS || now - last_touch_ms < NIGHT_TOUCH_MS;
  const uint8_t pct = pages::nightBrightness(brightness_pct, net::hour(), user, NIGHT_START_H, NIGHT_END_H, NIGHT_PCT);
  uint8_t duty = pages::brightnessDuty(pct);
  if (pulsing && now - pulse_ms >= PULSE_MS) pulsing = false;
  if (pulsing && (now - pulse_ms) * 2 * pulse_dips / PULSE_MS % 2 == 0) duty /= pulse_div;  // dip, back, dip, ...
  // A pulse dips at once; every other change (wake, sleep, night, Settings) is a short ramp.
  if (duty != backlight_duty) {
    backlight_duty = duty;
    if (pulsing) backlight::set(duty);
    else backlight::fadeTo(duty);
  }
}

// An alert band (REQUEST STUCK / GPU HOT / SERVER DOWN) that has just appeared: one gentle double
// dip of the backlight, from the night-capped level, so it respects dimming. Never while asleep
// (nothing redraws then), and an agent alert's pulse is left to finish.
uint8_t band_level = alerts::NONE;
void trackAlertBand() {
  const uint8_t level = alerts::top(view).level;
  if (level != alerts::NONE && band_level == alerts::NONE && !pulsing && !asleep) startPulse(2, 2);
  band_level = level;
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
  if (tiled) {  // the tiled interface draws its own update card
    tile_ota = text;
    tile_ota_error = error;
    tiledDraw();
    tile_ota = nullptr;
    return;
  }
  otaDraw(grid, text, error);
  classicTakesOver();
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
    const bool fresh = !ota_listening;
    ArduinoOTA.begin();
    // The running build as an mDNS TXT record on _arduino._tcp, so `tools/ota-build.sh` can confirm a flash
    // without looking at the screen. begin() is a no-op on repeat calls, so set it once per start.
    if (fresh) MDNS.addServiceTxt("arduino", "tcp", "build", FW_VERSION);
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
  tui.closeLauncher();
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
  list_page = pages::themePageOf(theme_index);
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
  const int i = pages::pollStep(poller::pollMs(), dir);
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

void onSettingsTap(const pages::SettingsHit& h) {
  [[maybe_unused]] static const char* const KIND[] = {"none",  "refresh -", "refresh +", "brightness -", "brightness +",
                                     "theme", "page -",    "page +",    "done", "interface -", "interface +"};
  LOGF("  -> %s%s\n", KIND[h.kind], h.kind == pages::SettingsHit::THEME ? theme::get(h.theme).name : "");
  switch (h.kind) {
    case pages::SettingsHit::POLL_PREV: return stepPoll(-1);
    case pages::SettingsHit::POLL_NEXT: return stepPoll(+1);
    case pages::SettingsHit::BRIGHT_PREV: return stepBrightness(-1);
    case pages::SettingsHit::BRIGHT_NEXT: return stepBrightness(+1);
    case pages::SettingsHit::UI_PREV:
    case pages::SettingsHit::UI_NEXT: {
      const bool want = h.kind == pages::SettingsHit::UI_NEXT;
      if (want == tiled) return redraw();
      tiled = want;
      tui.reset();
      markChanged();
      LOGF("interface -> %s\n", tiled ? "tiled" : "classic");
      return redraw();
    }
    case pages::SettingsHit::THEME: return setTheme(h.theme);
    case pages::SettingsHit::PAGE_PREV:
      if (list_page > 0) list_page--;
      else if (!tiled) return;  // the tiled page redraws to drop the press highlight
      return redraw();
    case pages::SettingsHit::PAGE_NEXT:
      if (list_page + 1 < pages::themePages()) list_page++;
      else if (!tiled) return;
      return redraw();
    case pages::SettingsHit::DONE:
      page = back_to;
      agents::setActive(page == pages::Page::AGENTS);
      agents::setKeys(page == pages::Page::KEYS);
      agents::setModels(page == pages::Page::MODELS);
      agents::setAsk(page == pages::Page::ASK);
      return redraw();
    case pages::SettingsHit::NONE:
      if (tiled) redraw();  // drop the press highlight
      return;
  }
}

void showServer(int index) {
  const int from = server;
  server = (index + kServerCount) % kServerCount;
  if (tiledHome() && from != server) tui.serverChanged(from, server, millis());
  if (page == pages::Page::HEALTH && !hasHealth(kServers[server])) page = pages::Page::OVERVIEW;
  poller::setActive(server);
  markChanged();
  LOGF("server -> %d (%s)\n", server, kServers[server].host);
  redraw();
}

// Moves to a page of the cycle (swipe, tap, or a bridge page's NAV button): drops what the page
// left behind (armed buttons, the preset list, the grid's page offset) and tells the bridge which
// page it has to poll for.
void gotoPage(pages::Page next) {
  tui.closeLauncher();
  if (next == page) return redraw();
  if (page == pages::Page::AGENTS) agentsQuery(agents_filter, 0);  // leaving: back to the first page
  agents_presets_open = false;
  agents_arm = {};
  keys_arm = {};
  models_arm = {};
  ask_arm = {};
  page = next;
  auto_jumped = false;
  agents::setActive(page == pages::Page::AGENTS);
  agents::setKeys(page == pages::Page::KEYS);
  agents::setAsk(page == pages::Page::ASK);
  agents::setModels(page == pages::Page::MODELS);
  markChanged();
  redraw();
}

// A horizontal swipe: left = next page, right = previous. Not on Settings, and not while an agent's
// detail or the preset list is open (their own BACK button leaves those).
void onSwipe(int dir, uint32_t press_ms) {
  LOGF("swipe %s\n", dir > 0 ? "left (next)" : "right (previous)");
  if (auto_jumped && millis() - jump_ms < JUMP_GUARD_MS) return;
  if (agentsTapTooEarly(press_ms, millis(), answered_ms, answered_advanced)) return;
  if (page == pages::Page::SETTINGS || (page == pages::Page::AGENTS && (agentsSel() >= 0 || agents_presets_open))) return;
  // Tiled: a horizontal swipe changes server (a workspace), with one server it moves page as before.
  if (tiledHome() && kServerCount > 1) return showServer(server + dir);
  gotoPage(pages::cycleStep(page, dir, pageMask()));
}

// What a launcher button opens.
void onLaunch(tile::Item it) {
  LOGF("  -> launch %d\n", (int)it);
  switch (it) {
    case tile::Item::HOME:
      if (page == pages::Page::SETTINGS) back_to = pages::Page::OVERVIEW;
      return gotoPage(pages::Page::OVERVIEW);
    case tile::Item::GRAPHS: return gotoPage(pages::Page::GRAPHS);
    case tile::Item::HEALTH: return gotoPage(pages::Page::HEALTH);
    case tile::Item::AGENTS: return gotoPage(pages::Page::AGENTS);
    case tile::Item::MODELS: return gotoPage(pages::Page::MODELS);
    case tile::Item::KEYS: return gotoPage(pages::Page::KEYS);
    case tile::Item::ASK: return gotoPage(pages::Page::ASK);
    case tile::Item::SETTINGS:
      if (page == pages::Page::SETTINGS) return redraw();  // already there: "done" still returns where it came from
      return openSettings();
    case tile::Item::CLASSIC:
      tiled = false;
      tui.reset();
      markChanged();
      LOGLN("interface -> classic");
      return redraw();
    case tile::Item::SLEEP: return;  // pollTouch puts the screen to sleep once the finger is up
    default: return redraw();
  }
}

bool sleep_after_tap = false;  // the launcher's Sleep: off once this tap is handled

// ---- page taps: the classic and the tiled pages give the same hit results (tile/pages.h) -------------

void onAgentsPresetTap(const AgentsHit& h) {  // pick what + NEW launches; BACK launches nothing
  if (h.kind == AgentsHit::PRESET) agents::act("all", "new", false, h.index);
  if (h.kind != AgentsHit::NONE) agents_presets_open = false;
  redraw();
}

void onAgentsTap(const AgentsHit& h) {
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
  return gotoPage(pages::cycleStep(page, +1, pageMask()));  // agents -> keys -> ask -> models -> overview
}

void onKeysTap(const KeysHit& h) {
  if (h.kind == KeysHit::NAV) return gotoPage(pages::cycleStep(page, +1, pageMask()));
  // Taps for a moment after the buttons changed under the finger were meant for the old ones.
  if (h.kind == KeysHit::KEY && keysTapGuard(millis(), keys_view.changed_ms)) {
    keys_arm = {};
    if (tiled) redraw();  // drop the press highlight
    return;
  }
  const AgentsTap tap = keysConfirm(keys_view, h, millis(), keys_arm);  // every tap: others disarm
  if (h.kind == KeysHit::KEY) LOGF("  -> key %d %s%s\n", h.index + 1, keys_view.label[h.index], tap == AgentsTap::SEND ? "" : " (armed)");
  if (tap == AgentsTap::SEND) agents::keyTap(keys_view.id, h.index + 1);
  redraw();
}

void onAskTap(const AskHit& h) {
  if (h.kind == AskHit::NAV) return gotoPage(pages::cycleStep(page, +1, pageMask()));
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
    if (tiled) redraw();
    return;
  }
  const AgentsTap tap = keysConfirm(ask_view.list, kh, millis(), ask_arm);  // every tap: others disarm
  if (kh.kind == KeysHit::KEY) LOGF("  -> ask %d %s%s\n", h.index + 1, ask_view.list.label[h.index], tap == AgentsTap::SEND ? "" : " (armed)");
  if (tap == AgentsTap::SEND) agents::askTap(ask_view.list.id, h.index + 1, ask_view.list.label[h.index]);
  redraw();
}

void onModelsTap(const ModelsHit& h) {
  if (h.kind == ModelsHit::NAV) return gotoPage(pages::cycleStep(page, +1, pageMask()));
  // Taps for a moment after the rows changed under the finger were meant for the old ones.
  if (h.kind == ModelsHit::ROW && keysTapGuard(millis(), models_view.changed_ms)) {
    models_arm = {};
    if (tiled) redraw();
    return;
  }
  const AgentsTap tap = modelsConfirm(models_view, h, millis(), models_arm);  // every tap: an arrow or a stray one disarms
  if (h.kind == ModelsHit::PAGE) models_page = modelsPage(models_view.page, models_view.n, h.index);
  if (h.kind == ModelsHit::ROW)
    LOGF("  -> model %d %s%s%s\n", h.index + 1, models_view.label[h.index], models_view.force[h.index] ? " (force)" : "",
         tap == AgentsTap::SEND ? "" : " (armed)");
  if (tap == AgentsTap::SEND) agents::modelTap(models_view.id, h.index + 1, models_view.force[h.index]);
  redraw();
}

// No Wi-Fi: a tap asks for a reconnect now rather than waiting out the driver's retry timer (the
// footer says so for a moment). True when it did.
bool retryWifi() {
  if (view.state != ServerState::NO_WIFI || (retry_ms && millis() - retry_ms < RETRY_MIN_MS) || !net::reconnectNow())
    return false;
  retry_ms = millis();
  LOGLN("wifi: retry on tap");
  return true;
}

// A tap on a tiled page below the status bar: the page's own hit test.
void onTiledPageTap(int x, int y) {
  switch (page) {
    case pages::Page::SETTINGS: return onSettingsTap(tile::settingsHit(x, y, settingsState()));
    case pages::Page::AGENTS:
      if (agents_presets_open) return onAgentsPresetTap(tile::agentsPresetHit(x, y, agents_view));
      return onAgentsTap(tile::agentsHit(x, y, agents_view, agentsSel()));
    case pages::Page::KEYS:
      agents::keysSnapshot(keys_view);  // the page and id as they are now, not as last drawn
      return onKeysTap(tile::keysHit(x, y, keys_view));
    case pages::Page::ASK:
      agents::askSnapshot(ask_view);
      return onAskTap(tile::askHit(x, y, ask_view));
    case pages::Page::MODELS:
      modelsRefresh();  // the list and id as they are now, not as last drawn
      return onModelsTap(tile::modelsHit(x, y, models_view));
    default:
      retryWifi();
      return redraw();  // Graphs, Health: nothing to tap but the status bar
  }
}

void onTiledTap(int x, int y) {
  const tile::Action a = tui.tap(x, y, tileModel(millis()));
  switch (a.kind) {
    case tile::Action::SERVER:
      if (a.arg != server) return showServer(a.arg);
      return redraw();
    case tile::Action::THEME: return setTheme((theme_index + a.arg + theme::count()) % theme::count());
    case tile::Action::BRIGHTNESS: return stepBrightness(a.arg);
    case tile::Action::LAUNCH:
      if ((tile::Item)a.arg == tile::Item::SLEEP) {
        sleep_after_tap = true;
        return redraw();
      }
      return onLaunch((tile::Item)a.arg);
    case tile::Action::PAGE: return onTiledPageTap(x, y);
    default:
      // No Wi-Fi: as on the classic Overview, a tap asks for a reconnect now.
      retryWifi();
      return redraw();
  }
}

// The visible home button (nav.h) is hidden where a BACK bar covers the bottom row.
bool onHomeButton(int x, int y) {
  const bool sub_view = (page == pages::Page::AGENTS && (agentsSel() >= 0 || agents_presets_open)) ||
                        (page == pages::Page::ASK && ask_view.mode != AskView::LIST);
  return pages::isHomeButton(page, sub_view, x, y);
}

void onTap(int x, int y, uint32_t press_ms) {
  LOGF("tap x=%d y=%d (col %d, row %d) on %s\n", x, y, x / 10, y / 24,
       page == pages::Page::SETTINGS ? "settings" : "dashboard");
  if (auto_jumped && millis() - jump_ms < JUMP_GUARD_MS) return;  // aimed at the page the alert replaced
  // A bounce of the answering tap would open a tile; after an advance, a second tap would answer the next agent.
  if (agentsTapTooEarly(press_ms, millis(), answered_ms, answered_advanced)) return;
  if (tiled) return onTiledTap(x, y);
  if (page == pages::Page::SETTINGS) return onSettingsTap(pages::settingsHit(x, y, settingsState()));
  // The visible home button, before every other handler: its tap must not also reach what is under it.
  if (onHomeButton(x, y)) return gotoPage(pages::Page::OVERVIEW);
  // The detail view has a full-width BACK button where the settings corner is.
  if (pages::isSettingsCorner(x, y) && !(page == pages::Page::AGENTS && (agentsSel() >= 0 || agents_presets_open)))
    return openSettings();
  if (page == pages::Page::AGENTS && agents_presets_open) return onAgentsPresetTap(agentsPresetHit(x, y, agents_view));
  if (page == pages::Page::AGENTS) return onAgentsTap(agentsHit(x, y, agents_view, agentsSel()));
  if (page == pages::Page::KEYS) {
    agents::keysSnapshot(keys_view);  // the page and id as they are now, not as last drawn
    return onKeysTap(keysHit(x, y, keys_view));
  }
  if (page == pages::Page::ASK) {
    agents::askSnapshot(ask_view);  // the page and id as they are now, not as last drawn
    return onAskTap(askHit(x, y, ask_view));
  }
  if (page == pages::Page::MODELS) {
    modelsRefresh();  // the list and id as they are now, not as last drawn
    return onModelsTap(modelsHit(x, y, models_view));
  }
  // Quick-home: the SYSTEM-D logo goes back to Overview from the Graphs and Health pages.
  if (page != pages::Page::OVERVIEW && pages::isHomeCorner(x, y)) return gotoPage(pages::Page::OVERVIEW);
  if (kServerCount > 1 && x < SCREEN_W / 3) return showServer(server - 1);
  if (kServerCount > 1 && x >= SCREEN_W * 2 / 3) return showServer(server + 1);
  // No Wi-Fi: a tap in the main area asks for a reconnect now; the page stays put, there is nothing to see.
  if (view.state == ServerState::NO_WIFI) {
    if (retryWifi()) redraw();
    return;
  }
  gotoPage(pages::cycleStep(page, +1, pageMask()));
}

// More agents need the user than at the last poll: pulse the backlight, and
// show the agents grid unless the user is busy (settings, or a recent touch).
void onAgentsAlert(uint32_t now) {
  const bool jump = agentsJump(page, now - last_touch_ms);
  LOGF("agents alert%s\n", jump ? ": showing the grid" : "");
  if (jump) {
    tui.closeLauncher();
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
  startPulse(PULSE_DIPS, PULSE_DIM);  // after the redraw, so it does not eat the first dip
}

void sleepScreen() {
  asleep = true;
  agents_arm = {};
  keys_arm = {};
  models_arm = {};
  agents::setPaused(true);
  backlight::fadeTo(backlight_duty = 0);  // loop() keeps ticking the ramp while asleep
  LOGLN("screen -> off");
}

void wakeScreen() {
  asleep = false;
  agents::setPaused(false);
  tui.reset();  // wake to the plain dashboard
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
  if (tile_frames) {  // the tiled interface since the last line: real frame costs on the board
    LOGF("tile %s: %u frames, avg %u px / %u us, max %u us, max %u px (page %d)\n", when, (unsigned)tile_frames,
         (unsigned)(tile_px / tile_frames), (unsigned)(tile_us / tile_frames), (unsigned)tile_us_max,
         (unsigned)tile_px_max, (int)page);
    tile_frames = tile_px = tile_us = tile_us_max = tile_px_max = 0;
  }
}

// Tap feedback: the pressed button or the ≡ corner is inverted for PRESS_MS, drawn on the finger-down
// so the touch feels immediate; loop() redraws (or the tap's own redraw does) to put it back.
uint32_t press_until = 0;  // 0 = nothing inverted
void pressFeedback(int x, int y) {
  if (tiled) {  // the pane or button under the finger lights up until it lifts
    tui.press(x, y, tileModel(millis()));
    return redraw();
  }
  const int col = x * GRID_COLS / pages::GRID_PX_W, row = y / pages::CELL_PX_H;
  const bool tiles = page == pages::Page::SETTINGS || page == pages::Page::AGENTS || page == pages::Page::KEYS ||
                     page == pages::Page::MODELS || page == pages::Page::ASK;
  const bool detail = page == pages::Page::AGENTS && (agentsSel() >= 0 || agents_presets_open);  // BACK bar, no ≡
  const bool corner = page != pages::Page::SETTINGS && !detail && !onHomeButton(x, y) && pages::isSettingsCorner(x, y);
  if (corner) pages::pressSpan(grid, GRID_ROWS - 1, tiles ? 1 : 2, tiles ? 2 : 4);  // the ≡ (dashboards: "┘≡└")
  else if (page == pages::Page::SETTINGS && pages::settingsPress(grid, x, y, settingsState())) {
  } else if (!tiles || !pages::pressRun(grid, col, row)) return;
  screen::present(grid, theme::get(theme_index));
  press_until = (millis() + PRESS_MS) | 1;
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
      else pressFeedback(p.x, p.y);
    }
    last_x = p.x;
    last_y = p.y;
  } else if (p.fresh && pressed) {  // released
    pressed = false;
    const bool tiled_ui = tiled;
    if (tiled_ui) tui.release();
    const int moved = abs(last_x - press_x) + abs(last_y - press_y);
    if (!swallow && tiled_ui && now - press_ms >= HOLD_MS && now - press_ms < SLEEP_HOLD_MS && moved < TAP_MAX_MOVE) {
      tui.toggleLauncher(tileModel(now));  // hold 0.7-2.2 s, lift: the launcher (every tiled page)
      redraw();
    } else if (!swallow && pages::isHomeHold(page, now - press_ms, moved, HOLD_MS, SLEEP_HOLD_MS, TAP_MAX_MOVE)) {
      gotoPage(pages::Page::OVERVIEW);  // hold 0.7-2.2 s, lift: home from any page
    } else if (!swallow && !hold_fired) {
      const int dx = last_x - press_x, dy = last_y - press_y;
      const touch::Gesture gesture = touch::classify(dx, dy, now - press_ms);
      if (gesture == touch::Gesture::TAP) onTap(press_x, press_y, press_ms);
      else if (gesture != touch::Gesture::NONE) onSwipe(gesture == touch::Gesture::SWIPE_LEFT ? +1 : -1, press_ms);
      else if (tiled_ui && abs(dy) >= touch::SWIPE_MIN_PX && 2 * abs(dy) >= 3 * abs(dx) &&
               now - press_ms <= touch::SWIPE_MAX_MS) {  // vertical swipe: up opens the launcher, down closes
        if (dy < 0) tui.swipeUp(tileModel(now));
        else tui.swipeDown(tileModel(now));
        redraw();
      } else if (tiled_ui) {
        redraw();  // nothing happened: drop the press highlight
      }
    } else if (tiled_ui) {
      redraw();
    }
    if (sleep_after_tap) {
      sleep_after_tap = false;
      sleepScreen();
    }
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
  saved_tiled = tiled = prefs.getUChar("ui", 0) == 1;
  saved_server = prefs.getUChar("server", 0);
  server = saved_server % kServerCount;
  saved_page = prefs.getUChar("page", 0);
  if (saved_page > 3 || (saved_page == 2 && !agents::enabled()) ||
      (saved_page == 3 && !hasHealth(kServers[server])))
    saved_page = 0;
  page = saved_page == 3 ? pages::Page::HEALTH
         : saved_page == 2 ? pages::Page::AGENTS
         : saved_page ? pages::Page::GRAPHS : pages::Page::OVERVIEW;
  if (!(pageMask() & pages::pageBit(page))) page = pages::Page::OVERVIEW;  // a page the config hides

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
  backlight::tick(now);  // wake / sleep / dim ramps, also while asleep
  if (asleep) {  // nothing visible: skip auto-rotate and redraws
    delay(1);
    return;
  }
  if (press_until && (int32_t)(now - press_until) >= 0) {  // tap feedback over: draw the page again
    press_until = 0;
    redraw();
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
  // The TG heartbeat on Overview ticks on its own beat (only while the server is generating or
  // prefilling, and only then does it cost a redraw); the frame is set before every draw.
  const uint8_t beat = (now / ANIM_MS) % 6;
  const bool beating = page == pages::Page::OVERVIEW && !tiled &&
                       (view.activity == Activity::GENERATING || view.activity == Activity::PREFILLING);
  const bool beat_step = beating && beat != widgets::animFrame();
  widgets::setAnimFrame(beat);
  // The tiled interface asks for frames while something moves (token flow, a glide, a pulse, the
  // launcher, Ask's progress bar).
  const uint32_t due = tiled ? tui.frameDue(tileModel(now)) : 0;
  const bool tile_step = due && now - tile_frame_ms >= due;
  if (page == pages::Page::SETTINGS && !tiled) {
    // static screen: only redraws on touch (the tiled one redraws only what changed, its status bar)
  } else if (gen != seen_gen || now - last_tick >= 1000 || step || beat_step || tile_step) {
    seen_gen = gen;
    last_tick = now;
    redraw();
  }
  delay(1);
}
