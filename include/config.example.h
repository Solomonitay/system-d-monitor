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

// Servers to monitor, 1–4:
//   { name, host, port }
//   { name, host, port, health_host, health_port, health_token }
// name nullptr = host up to the first dot. Use a host name your router's DNS
// knows (e.g. "gpu-box.lan") or an IP: the ESP32 has no DNS search domain, so
// a bare "gpu-box" won't resolve. Engines are detected automatically (vLLM or
// TensorFold). Optional health fields point at nv-monitor's Prometheus /metrics
// (default port 9101, optional Bearer token); empty/nullptr health_host = off.
#define SERVERS {                                            \
    {nullptr, "gpu-box.lan", 8000},     /* e.g. vLLM (default port 8000) */ \
    /* {"spark", "dgx.lan", 40000, "dgx.lan", 9101, "my-secret-token"}, */  \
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

// Page cycle (local addition): swipe left / right (or tap) steps through the pages and the
// footer dots show where you are. Set a page to 0 to hide it; Overview always stays, Settings
// is the ≡ corner. Health needs a health_host, Agents / Keys / Ask / Models need AGENTS_HOST.
// #define ENABLE_PAGE_GRAPHS 1
// #define ENABLE_PAGE_HEALTH 1
// #define ENABLE_PAGE_AGENTS 1
// #define ENABLE_PAGE_KEYS   1
// #define ENABLE_PAGE_ASK    1
// #define ENABLE_PAGE_MODELS 1

// Over-the-air updates (local addition): set a password to allow
// `pio run -e ota -t upload` over Wi-Fi (USB still works). Empty = OTA off.
// #define OTA_PASSWORD "choose-a-password"
// #define OTA_HOSTNAME "sdm-screen"   // mDNS name, sdm-screen.local

// GPU & machine health thresholds (SPEC.md §4.4, §7.5; tuned for DGX Spark GB10).
// Warning / critical colours appear past these values. Set POWER_* to 0 to
// disable GPU power colour warnings, or STUCK_S to 0 to disable the stuck hint.
// #define HEALTH_TEMP_WARN_C    85    // GPU die & hottest thermal zone (°C)
// #define HEALTH_TEMP_CRIT_C    95
// #define HEALTH_POWER_WARN_W   90    // GPU die power draw (GPU W; 0 = off)
// #define HEALTH_POWER_CRIT_W   115
// #define HEALTH_MEM_WARN_PCT   80    // RAM / VRAM usage (%)
// #define HEALTH_MEM_CRIT_PCT   92
// #define HEALTH_CPU_WARN_PCT   85    // CPU usage (%)
// #define HEALTH_CPU_CRIT_PCT   95
// #define HEALTH_DISK_WARN_PCT  80    // root filesystem usage (%)
// #define HEALTH_DISK_CRIT_PCT  90
// #define HEALTH_STUCK_UTIL_PCT 80    // stuck hint: GPU util >= this (%) ...
// #define HEALTH_STUCK_POWER_W  30    // ... while GPU power <= this (GPU W) and 0 tok/s
// #define HEALTH_STUCK_S        15    // sustained seconds before flagging stuck (0 = off)
