// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
// SYSTEM-D Monitor configuration (SPEC.md §10).
//
// Copy this file to include/config.h and fill it in. config.h is gitignored,
// so your Wi-Fi password never ends up in the repo. Without a config.h the
// firmware still builds (from this file) and shows NO WIFI.

#define WIFI_SSID   ""          // 2.4 GHz network (the ESP32-S3 has no 5 GHz)
#define WIFI_PASS   ""
#define TZ_POSIX    "PST8PDT,M3.2.0,M11.1.0"   // header clock; POSIX TZ string
#define HOSTNAME    "system-d-monitor"         // name on the router (DHCP); up to 31 letters, digits, hyphens

// Servers to monitor, 1–4: { name, host, port }. name nullptr = host up to
// the first dot. Use a host name your router's DNS knows (e.g. "gpu-box.lan")
// or an IP: the ESP32 has no DNS search domain, so a bare "gpu-box" won't
// resolve. Engines are detected automatically (vLLM or TensorFold).
#define SERVERS {                                            \
    {nullptr, "gpu-box.lan", 8000},     /* e.g. vLLM (default port 8000) */ \
}
#define ROTATE_S    0             // auto-advance to the next server every N s (0 = off, or 5–3600)

#define POLL_MS     2000          // /metrics every N ms (1000–30000); Settings can override until changed here
#define CONNECT_MS  800           // max wait for a server to accept the connection (100–HTTP_MAX_MS); longer = "refused"
#define READ_MS     1500          // max silence from the server while reading a reply (100–HTTP_MAX_MS); longer = "timeout"
#define STUCK_AFTER_S 60          // seconds with running requests and no token progress -> STUCK (0 = off)
#define HTTP_MAX_MS 5000          // hard cap on one HTTP request, start to finish (1000–30000)
#define JSON_BUF_BYTES 8192       // per-server buffer for /health, /version and /v1/models (1024–32768)
#define API_TOKEN   ""            // optional bearer token ("Authorization: Bearer <token>"); keep in gitignored config.h
#define BRIGHTNESS_PCT 100        // default backlight, % (60–100); Settings can override until changed here
#define SERIAL_LOG  0             // 1 = log to USB serial (115200) for troubleshooting; 0 = silent

// Time sync for the header clock. Servers are tried in turn (1–4, names or
// IPs); on a network without internet, point this at a local NTP server.
#define NTP_SERVERS { "pool.ntp.org", "time.cloudflare.com" }
#define NTP_SYNC_H  1             // re-sync every N hours (1–168)

// Agent grid (local addition): host running agent_grid.py and its token.
// Leave the host empty to turn the agents page off. The token is a signing key: it is never sent,
// requests carry an HMAC and the time, so the screen needs NTP and the bridge a correct clock.
#define AGENTS_HOST  ""
#define AGENTS_PORT  30003
#define AGENTS_TOKEN ""

// Night dimming (local addition): cap the backlight at NIGHT_PCT between these
// local hours (0-23); a touch restores it for a minute. Same hour twice = off.
// #define NIGHT_START_H 23
// #define NIGHT_END_H   7
// #define NIGHT_PCT     15

// Over-the-air updates (local addition): set a password to allow
// `pio run -e ota -t upload` over Wi-Fi (USB still works). Empty = OTA off.
// #define OTA_PASSWORD "choose-a-password"
// #define OTA_HOSTNAME "sdm-screen"   // mDNS name, sdm-screen.local
