// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Pulls in include/config.h, or the example (Wi-Fi off) if it's missing.
#if __has_include("config.h")
#include "config.h"
#define CONFIG_PRESENT 1
#else
#warning "include/config.h not found: copy include/config.example.h and fill it in. Building with Wi-Fi disabled."
#include "config.example.h"
#define CONFIG_PRESENT 0
#endif

// An OTA build with no Wi-Fi config would flash firmware that can't be reached again over OTA.
#ifdef OTA_BUILD
#if !CONFIG_PRESENT
#error "OTA build needs include/config.h (copy include/config.example.h, set WIFI_SSID and OTA_PASSWORD)."
#endif
static_assert(sizeof(WIFI_SSID) > 1, "OTA build: WIFI_SSID in include/config.h is empty");
#endif

// One monitored server. name == nullptr → SERVER host up to the first dot.
// Optional nv-monitor health endpoint: empty/nullptr health_host disables it.
struct ServerCfg {
  const char* name;
  const char* host;
  uint16_t port;
  const char* health_host = nullptr;   // nullptr or "" = off (shows nothing)
  uint16_t health_port = 0;            // 0 defaults to 9101 when health_host is set
  const char* health_token = nullptr;  // optional Bearer token for nv-monitor
};

constexpr uint16_t HEALTH_DEFAULT_PORT = 9101;
constexpr bool hasHealth(const ServerCfg& s) { return s.health_host && s.health_host[0] != '\0'; }
constexpr uint16_t healthPort(const ServerCfg& s) { return s.health_port ? s.health_port : HEALTH_DEFAULT_PORT; }

#ifdef SERVERS
static constexpr ServerCfg kServers[] = SERVERS;
#else  // older single-server config: SERVER_HOST / SERVER_PORT [/ SERVER_NAME]
#ifdef SERVER_NAME
static constexpr ServerCfg kServers[] = {{SERVER_NAME, SERVER_HOST, SERVER_PORT}};
#else
static constexpr ServerCfg kServers[] = {{nullptr, SERVER_HOST, SERVER_PORT}};
#endif
#endif
constexpr int kServerCount = sizeof kServers / sizeof kServers[0];
static_assert(kServerCount >= 1 && kServerCount <= 4, "SERVERS: 1 to 4 entries");
// A health token goes into an HTTP header: printable ASCII only, no space (a CR or LF would let it add headers).
constexpr bool validToken(const char* t) { return !t || !*t || (*t > ' ' && *t < 0x7f && validToken(t + 1)); }
constexpr bool validTokens(int i = 0) { return i >= kServerCount || (validToken(kServers[i].health_token) && validTokens(i + 1)); }
static_assert(validToken(nullptr) && validToken("") && validToken("abc-123_XYZ.~") && !validToken("a\r\nX: y") && !validToken("a b") && !validToken("a\x7f"), "validToken self-check");
static_assert(validTokens(), "SERVERS: health_token must be printable ASCII with no spaces or control characters");

#ifndef BRIGHTNESS_PCT
#define BRIGHTNESS_PCT 100  // first-boot backlight; then set in Settings
#endif

#ifndef ROTATE_S
#define ROTATE_S 0  // auto-advance to the next server every N s (0 = off)
#endif

#ifndef HTTP_MAX_MS
#define HTTP_MAX_MS 5000  // hard cap on one request, start to finish
#endif
#ifndef JSON_BUF_BYTES
#define JSON_BUF_BYTES 8192  // per server, for /health, /version and /v1/models
#endif
#ifndef API_TOKEN
#define API_TOKEN ""  // sent as "Authorization: Bearer <token>" when not empty
#endif

// Ranges. Poll and brightness match what Settings offers (1-30 s, 60-100 %;
// below 60 % the panel is too dark to read), and the same limits clamp the
// values saved in NVS (main.cpp).
constexpr uint32_t kPollMsMin = 1000, kPollMsMax = 30000;
constexpr uint8_t kBrightnessMin = 60, kBrightnessMax = 100;
static_assert(POLL_MS >= kPollMsMin && POLL_MS <= kPollMsMax, "POLL_MS: 1000 to 30000");
static_assert(BRIGHTNESS_PCT >= kBrightnessMin && BRIGHTNESS_PCT <= kBrightnessMax,
              "BRIGHTNESS_PCT: 60 to 100");
static_assert(ROTATE_S == 0 || (ROTATE_S >= 5 && ROTATE_S <= 3600), "ROTATE_S: 0 (off) or 5 to 3600");
static_assert(HTTP_MAX_MS >= 1000 && HTTP_MAX_MS <= 30000, "HTTP_MAX_MS: 1000 to 30000");
static_assert(CONNECT_MS >= 100 && CONNECT_MS <= HTTP_MAX_MS, "CONNECT_MS: 100 to HTTP_MAX_MS");
static_assert(READ_MS >= 100 && READ_MS <= HTTP_MAX_MS, "READ_MS: 100 to HTTP_MAX_MS");
static_assert(JSON_BUF_BYTES >= 1024 && JSON_BUF_BYTES <= 32768, "JSON_BUF_BYTES: 1024 to 32768");

// Printable ASCII, no spaces: anything else could break the request header.
constexpr bool validToken(const char* s, int n) {
  for (int i = 0; i < n; i++)
    if (s[i] <= ' ' || s[i] > '~') return false;
  return n <= 200;
}
static_assert(validToken(API_TOKEN, sizeof(API_TOKEN) - 1),
              "API_TOKEN: up to 200 printable characters, no spaces");
#ifndef STUCK_AFTER_S
#define STUCK_AFTER_S 60  // seconds with running requests and no token progress -> STUCK (0 = off)
#endif
static_assert(STUCK_AFTER_S >= 0 && STUCK_AFTER_S <= 3600, "STUCK_AFTER_S: 0 (off) or 1 to 3600 seconds");

#ifndef SERIAL_LOG
#define SERIAL_LOG 0  // 1 = log to USB serial for troubleshooting; 0 = silent (release)
#endif
static_assert(SERIAL_LOG == 0 || SERIAL_LOG == 1, "SERIAL_LOG: 0 or 1");

// Time sync for the header clock (src/net/wifi.h).
// Agent grid (local addition): host of agent_grid.py; empty = page disabled.
#ifndef AGENTS_HOST
#define AGENTS_HOST ""
#endif
#ifndef AGENTS_PORT
#define AGENTS_PORT 30003
#endif
#ifndef AGENTS_TOKEN
#define AGENTS_TOKEN ""
#endif

// Page cycle (local addition): 0 hides a page from the swipe / tap cycle and the footer dots.
// Overview is always there, Settings is reached with the ≡ corner. A page that needs
// something not configured (Health: health_host; Agents, Keys, Ask, Models: AGENTS_HOST)
// is hidden anyway. All 1 = the order and pages of every earlier build.
#ifndef ENABLE_PAGE_GRAPHS
#define ENABLE_PAGE_GRAPHS 1
#endif
#ifndef ENABLE_PAGE_HEALTH
#define ENABLE_PAGE_HEALTH 1
#endif
#ifndef ENABLE_PAGE_AGENTS
#define ENABLE_PAGE_AGENTS 1
#endif
#ifndef ENABLE_PAGE_KEYS
#define ENABLE_PAGE_KEYS 1
#endif
#ifndef ENABLE_PAGE_ASK
#define ENABLE_PAGE_ASK 1
#endif
#ifndef ENABLE_PAGE_MODELS
#define ENABLE_PAGE_MODELS 1
#endif
static_assert((ENABLE_PAGE_GRAPHS | ENABLE_PAGE_HEALTH | ENABLE_PAGE_AGENTS | ENABLE_PAGE_KEYS | ENABLE_PAGE_ASK |
               ENABLE_PAGE_MODELS) <= 1, "ENABLE_PAGE_*: 0 or 1");

// Over-the-air updates (local addition): empty password = OTA off, no listener.
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif
#ifndef OTA_HOSTNAME
#define OTA_HOSTNAME "sdm-screen"  // mDNS name: sdm-screen.local
#endif

// Night dimming (local addition): from NIGHT_START_H to NIGHT_END_H local time
// the backlight is capped at NIGHT_PCT; a touch lifts it for a minute.
#ifndef NIGHT_START_H
#define NIGHT_START_H 23
#endif
#ifndef NIGHT_END_H
#define NIGHT_END_H 7  // same as NIGHT_START_H = never dim
#endif
#ifndef NIGHT_PCT
#define NIGHT_PCT 15
#endif
static_assert(NIGHT_START_H >= 0 && NIGHT_START_H <= 23 && NIGHT_END_H >= 0 && NIGHT_END_H <= 23, "NIGHT_*_H: 0 to 23");
static_assert(NIGHT_PCT >= 1 && NIGHT_PCT <= 100, "NIGHT_PCT: 1 to 100");

#ifndef NTP_SERVERS
#define NTP_SERVERS {"pool.ntp.org", "time.cloudflare.com"}  // tried in turn; names or IPs
#endif
#ifndef NTP_SYNC_H
#define NTP_SYNC_H 1  // re-sync every N hours
#endif
static const char* const kNtpServers[] = NTP_SERVERS;
constexpr int kNtpServerCount = sizeof kNtpServers / sizeof kNtpServers[0];
static_assert(kNtpServerCount >= 1 && kNtpServerCount <= 4, "NTP_SERVERS: 1 to 4 entries");
static_assert(NTP_SYNC_H >= 1 && NTP_SYNC_H <= 168, "NTP_SYNC_H: 1 to 168 hours");

#ifndef HOSTNAME
#define HOSTNAME "system-d-monitor"  // name the board gives the router (DHCP)
#endif

// RFC 1123 label: letters, digits and hyphens, no hyphen at either end. The
// core keeps 31 characters and silently cuts the rest, so longer is an error.
constexpr bool validHostname(const char* s, int n) {
  if (n < 1 || n > 31 || s[0] == '-' || s[n - 1] == '-') return false;
  for (int i = 0; i < n; i++) {
    const char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'))
      return false;
  }
  return true;
}
static_assert(validHostname(HOSTNAME, sizeof(HOSTNAME) - 1),
              "HOSTNAME: 1-31 letters, digits or hyphens, no hyphen at either end");
static_assert(validHostname(OTA_HOSTNAME, sizeof(OTA_HOSTNAME) - 1),
              "OTA_HOSTNAME: 1-31 letters, digits or hyphens, no hyphen at either end");

// GPU & machine health thresholds (DGX Spark GB10 defaults; override in config.h).
#ifndef HEALTH_TEMP_WARN_C
#define HEALTH_TEMP_WARN_C 85
#endif
#ifndef HEALTH_TEMP_CRIT_C
#define HEALTH_TEMP_CRIT_C 95
#endif
#ifndef HEALTH_POWER_WARN_W
#define HEALTH_POWER_WARN_W 90
#endif
#ifndef HEALTH_POWER_CRIT_W
#define HEALTH_POWER_CRIT_W 115
#endif
#ifndef HEALTH_MEM_WARN_PCT
#define HEALTH_MEM_WARN_PCT 80
#endif
#ifndef HEALTH_MEM_CRIT_PCT
#define HEALTH_MEM_CRIT_PCT 92
#endif
#ifndef HEALTH_CPU_WARN_PCT
#define HEALTH_CPU_WARN_PCT 85
#endif
#ifndef HEALTH_CPU_CRIT_PCT
#define HEALTH_CPU_CRIT_PCT 95
#endif
#ifndef HEALTH_DISK_WARN_PCT
#define HEALTH_DISK_WARN_PCT 80
#endif
#ifndef HEALTH_DISK_CRIT_PCT
#define HEALTH_DISK_CRIT_PCT 90
#endif
#ifndef HEALTH_STUCK_UTIL_PCT
#define HEALTH_STUCK_UTIL_PCT 80
#endif
#ifndef HEALTH_STUCK_POWER_W
#define HEALTH_STUCK_POWER_W 30
#endif
#ifndef HEALTH_STUCK_S
#define HEALTH_STUCK_S 15
#endif

static_assert(HEALTH_TEMP_WARN_C > 0 && HEALTH_TEMP_WARN_C < HEALTH_TEMP_CRIT_C && HEALTH_TEMP_CRIT_C <= 150,
              "HEALTH_TEMP_*: 0 < warn < crit <= 150");
static_assert(HEALTH_POWER_WARN_W >= 0 && HEALTH_POWER_CRIT_W >= 0 &&
                  (HEALTH_POWER_CRIT_W == 0 || HEALTH_POWER_WARN_W <= HEALTH_POWER_CRIT_W),
              "HEALTH_POWER_*: >= 0 and warn <= crit (or 0 = off)");
static_assert(HEALTH_MEM_WARN_PCT >= 1 && HEALTH_MEM_WARN_PCT < HEALTH_MEM_CRIT_PCT && HEALTH_MEM_CRIT_PCT <= 100,
              "HEALTH_MEM_*_PCT: 1 <= warn < crit <= 100");
static_assert(HEALTH_CPU_WARN_PCT >= 1 && HEALTH_CPU_WARN_PCT < HEALTH_CPU_CRIT_PCT && HEALTH_CPU_CRIT_PCT <= 100,
              "HEALTH_CPU_*_PCT: 1 <= warn < crit <= 100");
static_assert(HEALTH_DISK_WARN_PCT >= 1 && HEALTH_DISK_WARN_PCT < HEALTH_DISK_CRIT_PCT && HEALTH_DISK_CRIT_PCT <= 100,
              "HEALTH_DISK_*_PCT: 1 <= warn < crit <= 100");
static_assert(HEALTH_STUCK_UTIL_PCT >= 1 && HEALTH_STUCK_UTIL_PCT <= 100, "HEALTH_STUCK_UTIL_PCT: 1 to 100");
static_assert(HEALTH_STUCK_POWER_W >= 0, "HEALTH_STUCK_POWER_W: >= 0");
static_assert(HEALTH_STUCK_S >= 0 && HEALTH_STUCK_S <= 3600, "HEALTH_STUCK_S: 0 to 3600");
