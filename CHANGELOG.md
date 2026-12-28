# Changelog

**Unreleased**

- **Streams: first-token time and just-finished requests.** The tiled interface's Streams table (tap the Activity pane) has `ctx`, `tokens`, `TTFT` and `TG` columns and room for all 8 rows. A new per-stream state `done` (`stream_state{state="done"}`) is a request that has just finished: drawn dimmed with its final figures in both interfaces, never counted as running and left out of the KV figure. The tiled footer's `TTFT` keeps the last value seen between requests (it read `no data`), and drops it when the engine or model changes, restarts, or the server is down or paused. A server that sends `done` needs this firmware: an older build counts a state it does not know as active
- **PAUSED state:** a planned GPU job no longer looks like a crashed engine. When the failed reply carries `X-SDM-Paused: <reason>` (`sdm-shim` on the Spark, while nothing is listening on the engine port and a `spark-lane` hold or lease is fresh), the third failure shows a blue `PAUSED` in both interfaces and every theme instead of `DOWN`: no `SERVER DOWN` alert, no live numbers, graphs keep their history. It clears on the first good poll, and turns into `DOWN` when the server stops sending the header (stale pause file, or an engine that hangs, errors or cannot be read). A server without the header behaves as before. New theme role `STATE_PAUSED` (fixed blue)
- **Tiled pages:** the tiled interface now draws its own Graphs, Health, Agents (grid, detail with answer buttons, presets), Keys, Ask, Models (with the swap ladder) and Settings, so nothing opens in the classic look any more. They share a page status bar (`▦` launcher, `⌂` home, a need-you chip that opens Agents, the clock and the state); stuck, stale and down turn it into the filled band on every page. Each page answers taps with the classic page's own result, so two-tap confirmations, read-to-the-end locks, guards and network calls are the same code in both interfaces. Motion stays small: a working agent's creature steps once a second, the Ask wait ticks at 5 Hz, the swap ladder's current step breathes; everything else is still. The launcher gains Home and marks the current page. A page change repaints once (≈ 150–300 µs host, ≈ 32–62 ms est. on the board); the frame log line now names the page. Classic screens and every theme stay byte-identical (48 themes × 29 screens compared against main). Costs +24 KB flash, +64 B static RAM and +9.5 KB PSRAM over the dashboard-only prototype (+107 KB flash, +0.5 KB static RAM and 49 KB PSRAM over main, PSRAM only once the tiled interface has drawn)
- **Tiled interface (prototype), a second interface chosen in Settings → Interface (`classic ‹ › tiled`, saved in NVS as `ui`).** It replaces the Overview with a slim status bar (launcher button, one chip per server, clock, state, Wi-Fi) and three panes in a master / stack layout: **Activity** (tok/s or the state word in 46 px, a token flow that moves with the decode speed, the TG history, PP / TTFT / KV), **Model & agents** (model, streams in use, agents needing you first) and **GPU** (temperature arc gauge, power, utilisation, clock; throughput and a KV gauge without a health exporter). Tap a pane to focus it full-size; tap `▦`, swipe up or hold for a launcher (other pages, theme, brightness, Settings, Classic, Sleep); swipe or tap a chip to change server. Stuck, stale and down turn the whole status bar into an orange / red band with the reason, thicken and pulse the activity pane's frame and freeze the token flow. Every theme colours it, the six original ones included. The classic screens and all themes render byte-identical (48 themes × 29 screens compared)
- New renderer for it (`src/tile`): anti-aliased DejaVu Sans Mono at five sizes and 22 original icons (4-bit coverage, `tools/tile/mkassets.py`), anti-aliased rounded panes, dithered gradients, alpha blending, an arc gauge and an area chart, drawn from a display list that is diffed frame to frame so only changed rectangles are redrawn (a token-flow frame redraws ~3.5 K pixels; nothing moves or redraws while stuck). Costs +82 KB flash, +2.5 KB IRAM, +0.5 KB static RAM and 40 KB PSRAM once used; it shares the classic screen's band buffer. Feasibility, measurements and limits: `docs/plans/2026-12-20-tiled-interface-design.md`; preview page: `tools/tile/preview.py`; with `SERIAL_LOG 1` a `tile now:` line logs real frame costs every 10 s
- **Terminal dashboard for Omarchy:** `tui/` builds `sdm-tui` (`cd tui && make && make install`, then `sdm-tui --init`), a read-only, keyboard-driven terminal version of the screen: dashboard, streams, graphs, health, agents, models; `1`–`6`, `h` `j` `k` `l`, `?`, `q`. It links the firmware's parser, `Deriver`, alert rules, health parser, bridge signing and theme tables (nothing re-implemented), follows the active Omarchy theme (`colors.toml`, else `btop.theme`), offers all 48 screen themes, and says stuck / stale / down in words and reverse video where there is no colour. Config in `~/.config/sdm-tui/config.toml`; a file holding a token must be owner-only. See [`tui/README.md`](tui/README.md)
- `tools/mirror/fetch.cpp`: a Bearer token now reaches `curl` on its standard input (`-H @-`), not in its command line, where other local users could read it from the process list (the terminal mirror and `sdm-tui`). `MirrorPoller::setStuckAfterS` passes the stuck threshold through
- **6 original themes**, in their own **Original themes** section of the Settings menu (page 1; SYSTEM-D and the btop themes follow under **btop themes**, ‹ / › name the section they lead into; a new theme in `tools/themes/original_themes.py` joins the section automatically): `dark-cockpit`, `cyanotype`, `bench-scope`, `drafting-film` (daylight), `night-watch` (dark room), `okabe-ito` (colour-blind safe). Text ≥ 4.5:1 on the background in all of them (`tools/themes/original_themes.py` checks it)
- In those themes the header box lights up while the model is busy and turns orange / red when it is stuck, stale or down (or the GPU is hot); `STALE` / `DOWN` become filled badges and the alert band (`REQUEST STUCK`, `GPU HOT`, `SERVER DOWN`) a filled band. SYSTEM-D and the btop themes look exactly as before
- `tools/render/theme_preview.py`: one HTML page with every original theme, busy and stuck
- **Visible HOME button:** Agents, Keys, Ask (list) and Models show a filled `HOME` on the bottom row (cols 4–9, right of the `≡`); a tap goes straight to Overview. The finger zone is 68 × 44 px (x 36–103, y 436–479) and is checked before every other tap handler, so it never also hits a tile, the `≡` or the page cycle. Hidden where a `BACK` bar covers the bottom row (agent detail, presets, Ask answer) and on Overview, Settings (has `done`), Graphs and Health (`SYSTEM-D` tap). Hold-to-home and the 2.2 s screen-off hold are unchanged. Agents' footer status text now starts at col 10 (`pages::isHomeButton`, `drawHomeButton`; test `test_home_button`)
- **Clock recovery with no clock at all:** a board whose NTP never answered had no time, so it could not sign a request, so the bridge never refused it and never told it the time (Agents showed `waiting for clock` for ever). It now signs with a fixed 2024 time (`AGENTS_PROBE_TS`) until it has a clock; the bridge's `clock off <time>` refusal then sets the clock and the request is retried
- **Hold = home:** on every page except Overview, hold a finger still for 0.7–2.2 s and lift to go back to Overview (the SYSTEM-D header tap only works on Graphs/Health; the bridge pages' row 0 holds tiles). Fires on release, so the 2.2 s screen-off hold still works (`pages::isHomeHold`, test in `test_home_press_and_ramp`)
- **Build over mDNS:** the OTA listener now advertises the running `FW_VERSION` as TXT `build=` on `_arduino._tcp`; `tools/ota-build.sh [mdns-name] [ssh-host]` prints it through the Mini's `dns-sd` (default `sdm-screen`, `mini`), e.g. after `tools/ota-upload.sh`, to confirm a flash remotely. Or by hand: `ssh mini "perl -e 'alarm 5; exec @ARGV' dns-sd -L sdm-screen _arduino._tcp local"`
- **Clock skew heals itself:** a MAC-verified "clock off" refusal now sets the clock from the bridge's own time at once (it no longer waits for a failed NTP query, and a clock days off is set too) and the request is sent again, so the page usually never notices. If it still fails, the status line says `syncing clock...` for 30 s, then `clock off +Ns`; KEYS and MODELS keep their buttons and rows and show it on the status line instead of clearing the page
- **Settings Refresh "next" feels immediate:** a step now wakes the poller (it used to finish sleeping the old interval, so 30 s → 1 s took up to 30 s to show); the finger-down flash covers the whole ‹ / › half and inverts the arrow (a tap on the blank part, or on the top edge, flashed nothing or inverted the build ID); a Refresh value between two options steps to the option beyond it instead of skipping one; ‹ / › are dim at the ends (Refresh and Brightness) (`tests: test_settings_refresh_next`, `docs/images/settings-refresh/`)
- **Build SHA:** `tools/git_sha.py` bakes the git short SHA (a trailing `+` = uncommitted changes) into `GIT_SHA`; Settings shows it top-right beside the version (`v0.1.8 4c026c8`), and `tools/ota-upload.sh` prints the SHA it uploads, so an OTA flash can be verified on the screen
- Agents tiles: status text is `WAIT` / `WORK` / `DONE` + age (`APPROVE?` alone), kept one column inside the bar; the age drops when it would not fit (`tests: test_agent_tile_labels`)
- **OTA safety guard:** `[env:ota]` defines `OTA_BUILD`, and `src/app_config.h` stops the build (`#error` / `static_assert`) when `include/config.h` is missing or `WIFI_SSID` is empty; `tools/ota-upload.sh` also refuses to run without `include/config.h` holding a non-empty `WIFI_SSID` and `OTA_PASSWORD`, so a fresh worktree can't flash Wi-Fi-less firmware. `board`, `mirror` and `native` still build without `config.h`
- Removed the dead Today / Since-boot token and request totals (`View::has_today`, `tokens_today`, `reqs_today`, `tokens_boot`, `reqs_boot`), the `local_day` argument of `Deriver::onSample` / `fill`, and `net::localDay()`; the NTP clock, night dimming, bridge time fallback and `TG avg` / `TG max` are unchanged
- Docs: SPEC.md and this changelog now describe the restored upstream Overview (Throughput / Streams `(n)` / Averages), the alert band, GPU health and the eight firmware pages; the 2026-12-13 Activity/Throughput-totals Overview entries below were reverted by PR #15
- Alert band: the header's status row shows the most important active alert — server **DOWN** (bad), a **stuck request** (`STUCK_AFTER_S` with no token progress, warning), or **GPU / hottest-zone temperature** past the Health page's `HEALTH_TEMP_*` thresholds (warning, critical in the bad colour); no alert keeps the header as before
- Optional per-server GPU & machine health monitoring via [`nv-monitor`](https://github.com/wentbackward/nv-monitor) Prometheus `/metrics` (`health_host`, `health_port`, optional Bearer `health_token` in `SERVERS`; empty = off, shows nothing)
- Dedicated **Health** page (`Overview → Graphs → Health`) with 2× hero GPU temperature (°C) and GPU die power (`GPU W`), GPU utilization bar, hottest thermal zone (`Zone`, catching CPU hotspots on DGX Spark), ConnectX NIC temp, discrete VRAM or GB10 unified RAM, CPU, disk, optional throttle flag, and low-power + high-util + 0 tok/s `STUCK?` hint
- Compact GPU health status notch on Overview's Throughput border when health is enabled, with configurable warning/critical thresholds (`HEALTH_*` in `config.h`)
- Optional Bearer token header support in `http::get()` and `°` degree glyph in Terminus font
- **MODELS page** (after `KEYS` in the page cycle): shows the DGX Spark's serving/switching status banner, an active-agents strip (working/blocked/waiting agents with honest `no data` when unreachable), loaded/working counts in the divider, 4 readable model cards per page with distinct status pills (`serving`/`loaded` green, `loading`/`switching` and `CF` force-load orange, `C` load value, display-only dim), full-card highlight while armed for two-tap load/unload, and `N need you` reminder in the footer
- **AGENTS page readability pass:** bold red `!` badge on risky blocked tiles, calmer `LABEL` names on `DONE` tiles so active agents stand out, centred empty-filter messages, bold confirmation prompts on grid and detail, clipped detail header (no overlap with long names/ages), higher-contrast `LABEL` usage line, and honest `no data` on empty detail bodies
- **Polling & reliability fixes:** immediate fetch on entering `MODELS`, `KEYS`, or `AGENTS` and on waking from sleep (`agentsNextPoll`), unfiltered background `/agents?o=0&f=all` polling off `AGENTS` so `MODELS` always sees active agents, armed states cleared on display sleep, and `models_page` clamped when the model list shrinks
- **Security:** never display unauthenticated `403` bodies from the bridge; unsigned `403` replies (missing `X-Mac`) discard their body and always map to `"bridge: wrong token"` across `agentsTapStatus`, `keysError`, and `/text`
- Clock sync every hour by default (`NTP_SYNC_H 1`, was 12)
- When the agents bridge refuses a request as "clock off", the screen asks for an NTP sync at once (at most once a minute, still sent in the gap after a poll) and shows how far its clock is from the bridge's (`bridge: clock off +42s`)
- If that NTP query gets no answer, the clock is set from the bridge's own time, taken only from a reply whose MAC verifies
- *(reverted by PR #15)* Prominent 2× live activity state (`IDLE`, `GENERATING`, `PREFILLING`, `QUEUED`, `STUCK`) alongside live tok/s, running/waiting counts, and the 120 s speed trend on the overview
- Stuck detection from token progress (`STUCK_AFTER_S` in `config.h`, default 60 s, `0` = off; shown in the theme warning colour and orange `STUCK` in the header, with an optional `View::gpu_power_w` hook for future GPU power telemetry)
- *(reverted by PR #15)* Cumulative work throughput totals (tokens generated and requests finished) for **Today** (reset at local midnight via NTP) and **Since boot** (promoting **Since boot** when the clock is not set)
- *(reverted by PR #15)* Since-boot totals are back on the Overview **Throughput** box: a compact `boot 892K tok · 112 req` line rides the box's top edge once the clock is set (the 2× totals then read **Today**); while the clock is unset the edge keeps `clock not set` and the 2× totals show **Since boot**. A missing value shows `-`, never `no data`
- *(reverted by PR #15)* Overview readability pass: 2× hero state, live speed, and throughput totals; wider KV bar; uncramped `Engine` section; session `boot` avg and `peak` moved to the `TG live` graph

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
