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

// One monitored server. name == nullptr → SERVER host up to the first dot.
struct ServerCfg {
  const char* name;
  const char* host;
  uint16_t port;
};

#ifdef SERVERS
static const ServerCfg kServers[] = SERVERS;
#else  // older single-server config: SERVER_HOST / SERVER_PORT [/ SERVER_NAME]
#ifdef SERVER_NAME
static const ServerCfg kServers[] = {{SERVER_NAME, SERVER_HOST, SERVER_PORT}};
#else
static const ServerCfg kServers[] = {{nullptr, SERVER_HOST, SERVER_PORT}};
#endif
#endif
constexpr int kServerCount = sizeof kServers / sizeof kServers[0];
static_assert(kServerCount >= 1 && kServerCount <= 4, "SERVERS: 1 to 4 entries");

#ifndef BRIGHTNESS_PCT
#define BRIGHTNESS_PCT 100  // first-boot backlight; then set in Settings
#endif

#ifndef ROTATE_S
#define ROTATE_S 0  // auto-advance to the next server every N s (0 = off)
#endif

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
#define NTP_SYNC_H 12  // re-sync every N hours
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
