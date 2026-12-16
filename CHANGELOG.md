# Changelog

**Unreleased**

- Alert band: the header's status row shows the most important active alert — server **DOWN** (bad), a **stuck request** (`STUCK_AFTER_S` with no token progress, warning), or **GPU / hottest-zone temperature** past the Health page's `HEALTH_TEMP_*` thresholds (warning, critical in the bad colour); no alert keeps the header as before
- **Overview rework (owner decision, 2026-12-16):** the pre-#3 activity look is back — no 2× activity hero, no live tok/s box; the freed rows go to **5 stream rows**. Stuck detection is kept: while stuck the header shows the alert band's `REQUEST STUCK`, and with no alert the state label carries a `· no tok 1m14s` suffix; the compact GPU health badge now rides the **Averages** box top edge (the Engine box is gone). Overview rows: header 0–3, Throughput 4–8 (PP · run/wait + TG avg/max · KV bar), Streams 9–15, Averages 16–19
- **Throughput page** (new, in the tap cycle after Graphs; `1-5` in the terminal mirror): TG 2× hero + tok/s + 2-row sparkline, TG avg/max, PP, run/wait, 2× cumulative totals (Today / Since boot with the `clock not set` handling), the compact since-boot line on the Cumulative box's bottom edge (PR #11's data, kept), and the KV bar with peak
- Optional per-server GPU & machine health monitoring via [`nv-monitor`](https://github.com/wentbackward/nv-monitor) Prometheus `/metrics` (`health_host`, `health_port`, optional Bearer `health_token` in `SERVERS`; empty = off, shows nothing)
- Dedicated **Health** page (`Overview → Graphs → Throughput → Health`) with 2× hero GPU temperature (°C) and GPU die power (`GPU W`), GPU utilization bar, hottest thermal zone (`Zone`, catching CPU hotspots on DGX Spark), ConnectX NIC temp, discrete VRAM or GB10 unified RAM, CPU, disk, optional throttle flag, and low-power + high-util + 0 tok/s `STUCK?` hint
- Compact GPU health status notch on Overview's **Averages** top edge when health is enabled (moved from the Engine box, 2026-12-16), with configurable warning/critical thresholds (`HEALTH_*` in `config.h`)
- Optional Bearer token header support in `http::get()` and `°` degree glyph in Terminus font
- **MODELS page** (after `KEYS` in the page cycle): shows the DGX Spark's serving/switching status banner, an active-agents strip (working/blocked/waiting agents with honest `no data` when unreachable), loaded/working counts in the divider, 4 readable model cards per page with distinct status pills (`serving`/`loaded` green, `loading`/`switching` and `CF` force-load orange, `C` load value, display-only dim), full-card highlight while armed for two-tap load/unload, and `N need you` reminder in the footer
- **AGENTS page readability pass:** bold red `!` badge on risky blocked tiles, calmer `LABEL` names on `DONE` tiles so active agents stand out, centred empty-filter messages, bold confirmation prompts on grid and detail, clipped detail header (no overlap with long names/ages), higher-contrast `LABEL` usage line, and honest `no data` on empty detail bodies
- **Polling & reliability fixes:** immediate fetch on entering `MODELS`, `KEYS`, or `AGENTS` and on waking from sleep (`agentsNextPoll`), unfiltered background `/agents?o=0&f=all` polling off `AGENTS` so `MODELS` always sees active agents, armed states cleared on display sleep, and `models_page` clamped when the model list shrinks
- **Security:** never display unauthenticated `403` bodies from the bridge; unsigned `403` replies (missing `X-Mac`) discard their body and always map to `"bridge: wrong token"` across `agentsTapStatus`, `keysError`, and `/text`
- Clock sync every hour by default (`NTP_SYNC_H 1`, was 12)
- When the agents bridge refuses a request as "clock off", the screen asks for an NTP sync at once (at most once a minute, still sent in the gap after a poll) and shows how far its clock is from the bridge's (`bridge: clock off +42s`)
- If that NTP query gets no answer, the clock is set from the bridge's own time, taken only from a reply whose MAC verifies
- Prominent 2× live activity state (`IDLE`, `GENERATING`, `PREFILLING`, `QUEUED`, `STUCK`) alongside live tok/s, running/waiting counts, and the 120 s speed trend on the overview
- Stuck detection from token progress (`STUCK_AFTER_S` in `config.h`, default 60 s, `0` = off; shown in the theme warning colour and orange `STUCK` in the header, with an optional `View::gpu_power_w` hook for future GPU power telemetry)
- Cumulative work throughput totals (tokens generated and requests finished) for **Today** (reset at local midnight via NTP) and **Since boot** (promoting **Since boot** when the clock is not set)
- Since-boot totals ride the **Throughput** page's Cumulative box (PR #11, 2026-12-16): a compact `boot 892K tok · 112 req` line on the box's bottom edge once the clock is set (the 2× totals then read **Today**); while the clock is unset the top edge keeps `clock not set` and the 2× totals show **Since boot**. A missing value shows `-`, never `no data`
- Overview readability pass: 2× hero state, live speed, and throughput totals; wider KV bar; uncramped `Engine` section; session `boot` avg and `peak` moved to the `TG live` graph

**v0.1.8 - 2026-11-15**

- Clock sync never overlaps a metrics request: the NTP query is sent in the gap after a poll
- `NTP_SERVERS` and `NTP_SYNC_H` in `config.h` (defaults: `pool.ntp.org`, `time.cloudflare.com`, every 12 hours); use a local NTP server on a network without internet
- If NTP doesn't answer, retry after 1 minute, doubling up to 1 hour
- Comments on `CONNECT_MS` and `READ_MS` in `config.h`

**v0.1.7 - 2026-11-15**

- Header clock re-syncs with NTP every 12 hours (was the SDK default of 3 hours)

**v0.1.6 - 2026-11-08**

- Release firmware is silent on serial; `SERIAL_LOG 1` in `config.h` turns the log back on for troubleshooting
- Fix three compiler warnings

**v0.1.5 - 2026-11-08**

- Serial `mem` line shows totals as well as free memory (internal RAM and PSRAM)
- Memory reference for this firmware in the bring-up notes
- How the two cores are used, documented in SPEC
- Updated screenshots and social preview
- SKILL.md: troubleshooting for DOWN, STALE and a stuck shifted image; optional hostname check

**v0.1.4 - 2026-11-08**

- Start Wi-Fi before the display, so boot-time flash access can't leave the image shifted
- Poll only the server on screen
- Down servers retry every 9 s at most
- Server state and Wi-Fi bars in fixed colours (green OK, orange in progress / fair signal, red down / weak signal), also in the Settings theme preview
- No glitch on server switches (page and server saved after 9 s, first poll 150 ms after the redraw)

**v0.1.3 - 2026-11-08**

- Fix the image sometimes staying shifted after boot (40-line bounce buffers)
- Free memory in the serial log

**v0.1.2 - 2026-11-08**

- Set the board's network hostname with `HOSTNAME`
- Read TensorFold's larger `/health`

**v0.1.1 - 2026-11-03**

- Support for the later TensorFold build
- PP counts only computed prompt tokens

**v0.1 - 2026-11-02**

- Initial release
