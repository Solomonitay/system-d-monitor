# SYSTEM-D Monitor

A 4.0″ desk dashboard (Guition **ESP32-S3-4848S040**, 480×480 touch) that
shows live **vLLM** and **TensorFold** inference metrics (decode/prefill
tok/s, KV/context fill, per-stream state, request queue, MTP acceptance,
TTFT) for up to 4 servers. The screen is a
btop-style character TUI using the metric vocabulary of
[EngineMetrics](https://github.com/0rand/EngineMetrics) (layout in §7).

No broker, no exporter, no cloud: the ESP32 polls the engine's own HTTP
endpoints every 2 s and works out rates on the device from the change
between polls (delta-sampling).

**Status:** working (M1–M4 done, M5 in progress). This is the design
document; for setup see [`README.md`](README.md). It was written for the
author's two servers (`dgx042`: TensorFold, `dick6000`: vLLM), which appear
as worked examples throughout. Decisions are in §12.

---

## 1. Scope

**v1: TensorFold and vLLM, up to 4 servers**
- Started with one server (`dgx042`, TensorFold 1.1.8). Since 2026-11-01
  it monitors two: `dgx042` (TensorFold) and `dick6000` (vLLM 0.33). Tap
  left or right to switch between them.
- Eight firmware pages: **overview** (§7.1) and **graphs** (§7.2, 120 s
  braille charts) on every server, **health** (§7.6, per server with
  `health_host`), **settings** (§7.3), and the bridge pages **agents**,
  **keys**, **models** and **ask** (§7.5, when `AGENTS_HOST` is set).
- Honest numbers: anything unavailable reads **`no data`** (§5), never a
  fake 0. Restarts and outages show as gaps, not spikes.
- Survives Wi-Fi drops, server restarts and server downtime without a
  reboot. Runs for weeks.

**Inspired by EngineMetrics, not a copy.** Borrow its metric vocabulary
(TG/PP live vs engine, window avg, honest gaps, sparklines with `·`
gaps, bars) and its default colours. The layout is our own (§7): btop-style
section rules, a 2× hero decode number and a per-stream table. Only the
metrics that matter at a glance on a 4″ screen are shown. Not carried over:
totals, engine-time totals, multi-prefill, kept prompts, spill tier,
latency percentiles, model card, process/VRAM memory.

**Later:** an all-servers summary page, web config, OTA, p50/p99
from histogram buckets, auto-dim on idle, 90° screen rotation (on hold,
§12). (vLLM support and multiple
servers with left/right navigation and optional auto-rotate were "later"
items; both landed 2026-11-01.) §10 keeps
the code shaped so these can be added without rewrites.

Never: auth/HTTPS (the server is plain HTTP on the LAN), battery operation.

---

## 2. Hardware

- Guition/JCZN ESP32-4848S040, relay-less "no bottom shell" variant
  (ESP32-S3-WROOM-1 **N16R8**: 16 MB QIO flash, 8 MB **OPI** PSRAM)
- 480×480 ST7701 RGB panel, GT911 capacitive touch (polled, INT/RST not wired)
- USB-C power (5 V, 210 mA ≈ 1 W measured) + flashing through CH340, serial @ 115200
- **Mounting: native orientation (rotation 0).** No display or touch
  transforms.

### Pin map used by the firmware

> Verified on the panel 2026-11-01 (bring-up log: `docs/hardware-bringup.md`).
> Red is GPIO 11–14,0 and blue is 4–7,15, matching the vendor demo and
> Arduino_GFX's 86BOX config. The display snippet in
> `docs/board-guide.md` §3 originally had them swapped (now corrected).

| Function | GPIO |
|---|---|
| RGB R0–R4 | 11, 12, 13, 14, 0 |
| RGB G0–G5 | 8, 20, 3, 46, 9, 10 |
| RGB B0–B4 | 4, 5, 6, 7, 15 |
| DE / VSYNC / HSYNC / PCLK | 18 / 17 / 16 / 21 |
| ST7701 init SPI: CS / SCK / MOSI | 39 / 48 / 47 |
| Backlight PWM (LEDC) | 38 |
| GT911 SDA / SCL (I²C @ 0x5D) | 19 / 45 |

**Bounce buffers** (2 × 40 lines, 77 KB of internal SRAM, `BOUNCE_PX` in
`src/hw/panel.cpp`): without them the LCD DMA reads PSRAM directly and the
screen flickers every poll once Wi-Fi is active (bring-up log §2.7). With
two servers, 10-line buffers weren't enough (§2.9). With 20, the image now
and then stayed shifted after boot until a reset (§2.10); 40 lines
(v0.1.3) and starting Wi-Fi before the display (v0.1.4, so its boot-time
flash work is done before the RGB stream runs) fixed it, though it may
come back (next steps in §2.10). With `SERIAL_LOG 1` the serial log prints free memory every 10 s (`mem …`).
Reference (v0.1.4, idle): internal RAM 101 of 285 KB free (lowest 95 KB,
largest block 57 KB), PSRAM 7692 of 8192 KB free; the full table is in
bring-up §1.
With bounce buffers the framebuffer is read through the CPU cache, so
`screen::present()` does **no** cache writeback.

Timing starting point: PCLK 12–14 MHz, HSYNC pol 1 / fp 10 / pw 8 / bp 50,
VSYNC pol 1 / fp 10 / pw 8 / bp 20. ST7701 needs Arduino_GFX's "type 9" init
sequence **plus an explicit `0x20` INVOFF** (found by the display diag,
2026-11-01). Without it colours come out inverted. `0x21` and MADCTL's BGR
bit have no visible effect. The firmware sends INVOFF inside the sequence
and again after the RGB bus starts.
Unused: SD (41/42), I²S (1/2/40).

> **Backlight PWM at 1 kHz, not 20 kHz.** At 20 kHz the LEDC channel on
> GPIO38 never starts (duty and frequency read back 0) and the screen looks
> completely black. 1 kHz and 200 Hz work.

---

## 3. Software stack

| Layer | Choice |
|---|---|
| Build | PlatformIO, Arduino framework |
| Display | Arduino_GFX `Arduino_RGB_Display`, full 480×480 RGB565 framebuffer in PSRAM (460,800 B) |
| UI | **Custom character grid** (§6). No LVGL. |
| Touch | Minimal GT911 polling driver (or TAMC_GT911), ~30 Hz |
| Network | `WiFi` + `WiFiClient`, hand-written HTTP/1.0 GET with a streaming line parser |
| JSON | ArduinoJson with a filter document (`/health`, `/v1/models`, both < 1 KB) |
| Time | Own SNTP query + POSIX TZ string (header clock only). The poller sends it in the gap after a poll, so it never overlaps a metrics request: right after the first poll, then every `NTP_SYNC_H` hours (default 1; after a failure: 1 min, doubling up to 1 h, moving on to the next of `NTP_SERVERS`, default `pool.ntp.org`, `time.cloudflare.com`) |
| Persistence | `Preferences` (NVS): theme, last page |

Versions: pin the exact Arduino_GFX release, the matching ESP32 Arduino core,
and the platform in `platformio.ini` during M1. Don't float them.

Board settings: `memory_type = qio_opi`, `flash_mode = qio`,
`psram_type = opi`, 16 MB flash, a partition table with a large app slot,
`-DBOARD_HAS_PSRAM`, `-DARDUINO_USB_CDC_ON_BOOT=0` (note **-D**, not the
guide's `-U`).

---

## 4. Data source

### 4.1 Server (captured 2026-11-01)

`http://dgx042:40000/` → **TensorFold 1.1.8**, CUDA backend
(`Server: TensorFold`), model `deepseek-v4.1-flash-1017`, 1 M context,
`max_batch_size` 4. The responses, all served with `Content-Length` and not
chunked, are saved in `test/fixtures/tensorfold-1.1.8-idle/`.

| Endpoint | Size | Use |
|---|---|---|
| `GET /metrics` | ~14 KB (116 `_bucket` lines) | **All counters and gauges.** Every poll. |
| `GET /health` | 353 B | `status`, `warming`, `max_batch_size`. On connect, then every 30 s. |
| `GET /v1/models` | 334 B | `data[0].id` (model), `context_length`. On connect and after a restart. |

> **Hostname:** the ESP32's DNS resolver has no search domain, so bare
> `dgx042` won't resolve. Use `dgx042.lan` (this Mac resolves it to
> 192.168.50.192) or the IP, preferably with a DHCP reservation.

This TensorFold's `/health` is **not** the schema EngineMetrics reads (no
`busy`, `streams{}`, pool or token counters). `/metrics` is the source of
truth.

#### Later TensorFold build (dgx042, captured 2026-11-03)

dgx042 later ran a TensorFold build (model `glm5.3-flash`, 4 streams, 1 M
context; `Server: BaseHTTP/0.6 Python/3.12.3`, no version reported) whose
exports differ. Saved in `test/fixtures/tensorfold-2026-11-03-idle/`.

- **`/health` is EngineMetrics' format:** `{"ok": true, "backend":
  "tensorfold", "busy", "streams": {"max", …}, "context_length",
  "prompt_tokens_total", "completion_tokens_total", "cached_tokens_total",
  "prefill_seconds_total", "pool_tokens", …}` (929 B). No `status`,
  `version`, `max_batch_size` or `warming`. The monitor reads `ok` as
  health, `backend: "tensorfold"` as the confirming signal (§4.3),
  `streams.max` as the batch size and `context_length`, which
  `/v1/models` (97 B) no longer has.
- **`/metrics` dropped** `generation_tokens_running` and
  `request_prefill_time_seconds_*` (plus memory, disconnection and
  time-per-token metrics the monitor doesn't use).
- **`/metrics` added `tensorfold_health:*`**, a copy of the `/health`
  counters. Three stand in for what was dropped:

| `tensorfold_health:` suffix | Meaning (from `HELP`) | Used for |
|---|---|---|
| `completion_tokens_total` | reply tokens, the running replies' tokens so far included | **TG live** (replaces total + running) |
| `prefill_seconds_total` | engine prefill seconds, finished requests | PP eng, when `request_prefill_time_seconds_sum` is absent |
| `cached_tokens_total` | prompt tokens found cached, finished requests | cache-hit, when `prompt_tokens_cached_total` is absent |
| `requests_total` | finished requests | finished-request throughput totals, when `e2e_request_latency_seconds_count` is absent |

Without these, TG read 0 while a reply was being written (and every reply
looked like a prefill, §5), PP last never updated, and `/health` failed to
parse on every poll.

### 4.2 Metrics read

Every name is prefixed `tensorfold:`. The prefix is kept as a parameter
because vLLM uses the same suffixes under `vllm:`, which makes vLLM a later
addition (a prefix plus a few quirks) rather than a rewrite.

| Suffix | Type | Meaning (from `HELP`) | Combine series |
|---|---|---|---|
| `num_requests_running` | gauge | requests in prefill or decode | sum |
| `num_requests_waiting` | gauge | queued requests | sum |
| `prompt_tokens_total` | counter | prompt tokens | sum |
| `generation_tokens_total` | counter | generated tokens, finished requests | sum |
| `generation_tokens_running` | gauge | generated tokens held by live streams | sum |
| `request_prefill_time_seconds_sum` | hist sum | prefill seconds, finished requests | sum |
| `request_decode_time_seconds_sum` | hist sum | decode seconds, finished requests | sum |
| `time_to_first_token_seconds_{sum,count}` | hist | TTFT | sum |
| `e2e_request_latency_seconds_{sum,count}` | hist | request latency | sum |
| `spec_decode_num_draft_tokens_total` | counter | MTP drafted | sum |
| `spec_decode_num_accepted_tokens_total` | counter | MTP accepted | sum |
| `kv_cache_usage_perc{stream=…}` | gauge 0–1 | a stream's cache occupancy (vLLM's name) | **kept per stream** (id from the label, up to 8) |
| `kv_cache_usage_ratio{pool=…}` | gauge 0–1 | tokens in a stream cache ÷ its context window | **max** over pools ⚠ §12 |
| `prompt_tokens_cached_total` | counter | prompt tokens served from cache — **App. A** | sum |
| `stream_state{stream=…,state=…}` | gauge (1) | current state of a stream slot — **App. A** | per stream |
| `stream_generation_tokens{stream=…}` | gauge | tokens generated by the slot's current request — **App. A** | per stream |
| `stream_ttft_seconds{stream=…}` | gauge | TTFT of the slot's current request — **App. A** | per stream |
| `stream_request_start_seconds{stream=…}` | gauge | Unix start time of the slot's current request — **App. A** | per stream |

Rows marked **App. A** don't exist in TF 1.1.8. They are the additions
specified in Appendix A, and they read `no data` until TensorFold emits them.

**Parsing rules:**
- Read one line at a time from the socket into a 1 KB buffer. Skip any
  overlong line up to the next `\n`.
- Skip blank lines, `#…`, `*_bucket` and `*_created`.
- The format is `name[{labels}] value [timestamp]`. Parse the value with
  `strtod`; treat `NaN`/`+Inf` as absent.
- Labels are ignored, except `stream=` on `kv_cache_usage_perc` and
  `stream_*` (selects the stream slot, 0–7) and `state=` on `stream_state`.
  Unknown names are ignored.
- The request is `GET … HTTP/1.0` with `Connection: close`.

### 4.3 Engine identification: TensorFold or vLLM

The monitor never assumes the engine. It identifies the engine on connect,
after every DOWN → up transition, and after a restart. It shows the result
on the server rule (`TensorFold` / `vLLM`) and on the boot screen with the
version.

| Step | TensorFold | vLLM |
|---|---|---|
| 1. `/metrics` names (deciding) | known names with prefix `tensorfold:` | known names with prefix `vllm:` |
| 2. confirm | `Server: TensorFold` response header, or `/health` JSON with `version` | `GET /version` → `{"version": …}` |
| version shown | `/health.version` (`1.1.8`) | `/version.version` |

- The engine is the prefix with the most recognised names in one
  `/metrics` scan. A tie, or no recognised names → **UNKNOWN**.
- If step 2 disagrees with step 1, the engine is still taken from step 1.
  A dim `unconfirmed` is added on the footer rule.
- **UNKNOWN** (anything that isn't TensorFold or vLLM — wrong port, another
  server, an HTML page): row 2 reads `??? · host:port ─── UNKNOWN ┤`, the
  footer rule reads `not TensorFold or vLLM`, every value is `no data`, and
  the server is re-checked every 30 s. Nothing from a non-engine response
  is ever shown as a metric.
- If the engine changes between polls (e.g. something else took the port),
  treat it as a restart and identify again.
- **vLLM (since 2026-11-01, `dick6000`):** `/health` is an empty 200, so
  the poller falls back to **`GET /version`** (`{"version": "0.33.0rc1…"}`).
  That confirms the engine and gives the version. The model and
  `max_model_len` (262,144) come from `/v1/models`. `/metrics` is ~67 KB
  and ~511 lines; its longest line, `cache_config_info` at ~1.1 KB, is why
  the parser's line buffer is 2 KB. The extra vLLM names read are
  `request_prompt_tokens_sum`, `request_generation_tokens_sum`,
  `request_prefill_kv_computed_tokens_sum` (per-request token sums; the last
  excludes cache hits and feeds PP) and the `kv_cache_size_tokens` label on
  `cache_config_info` (KV pool size, 355,241 tokens on dick6000). Captured
  in `test/fixtures/vllm-0.33.0rc1-idle/`.

### 4.4 Optional GPU & machine health (`nv-monitor`)

Each server in `SERVERS` may optionally configure `health_host` (empty /
`nullptr` = disabled, shows nothing), `health_port` (default `9101`) and
`health_token` (optional `Authorization: Bearer <token>` header, never logged).
The active server's poller task scrapes `GET /metrics` from
[`nv-monitor`](https://github.com/wentbackward/nv-monitor) using a dedicated
streaming parser (`src/metrics/health_prom.cpp`, 512 B line buffer).

| Metric | Labels / Rule | Notes |
|---|---|---|
| `nv_gpu_info` | `name` (first GPU) | GPU box title; counts GPUs |
| `nv_gpu_temperature_celsius` | max across GPUs (`<= 0` ignored) | GPU die temperature (°C) |
| `nv_gpu_power_watts` | sum across GPUs | GPU die power draw (`GPU W`, not wall power) |
| `nv_gpu_utilization_percent` | max across GPUs | GPU compute utilization (%) |
| `nv_gpu_clock_mhz` | `type="graphics"`, max (`<= 0` ignored) | GPU graphics clock |
| `nv_gpu_memory_{used,total}_bytes` | sum across GPUs | Discrete VRAM; omitted by `nv-monitor` on GB10 unified memory |
| `nv_gpu_fan_speed_percent` | max across GPUs | Discrete GPUs (omitted on Spark) |
| `nv_gpu_{temperature,power}_peak_30m_*` | max temp / sum power | Shown in GPU box on unified-memory hosts |
| `nv_gpu_throttle_reasons` | bitwise OR across GPUs (optional) | NVML `clocksThrottleReasons` bitmask; ignores `0x01`/`0x02`, flags active thermal/power slowdowns if exported |
| `nv_cpu_temperature_celsius` | `<= 0` ignored | Hottest `/sys/class/thermal/thermal_zone*` sensor (catches ~95 °C CPU hotspots on Spark) |
| `nv_cpu_temperature_peak_30m_celsius` | `<= 0` ignored | 30-minute hottest thermal-zone peak |
| `nv_nic_asic_temperature_celsius` | `<= 0` ignored | ConnectX NIC ASIC temperature |
| `nv_cpu_usage_percent` | `cpu="overall"` only | Aggregate CPU % (per-core series ignored) |
| `nv_cpu_frequency_mhz` | `<= 0` ignored | CPU frequency |
| `nv_load_average` | `interval="1m"` only | 1-minute load average |
| `nv_memory_{total,used,bufcache}_bytes` | — | System / unified RAM (HugePages-aware on GB10) |
| `nv_swap_{total,used}_bytes` | — | Swap (omitted when total is 0) |
| `nv_disk_{total,used}_bytes` | `mountpoint="/"` preferred, else first real mount | Root filesystem usage |
| `nv_uptime_seconds` | — | Host uptime |

**Failure isolation & stuck hint:**
- Health polling failures back off to 10 s after 3 consecutive failures and never
  affect the LLM engine's `ServerState` or `/metrics` cadence; conversely, an
  unreachable LLM engine does not stop health polling.
- An HTTP 200 body with zero recognised `nv_*` lines is reported as `not nv-monitor`.
- **Stuck hint (`HealthView::stuck_hint`):** set when health is fresh,
  `gpu_util_pct >= HEALTH_STUCK_UTIL_PCT` (80 %), `gpu_power_w <= HEALTH_STUCK_POWER_W`
  (30 W), and the engine reports `running > 0` with `tg_live == 0` continuously
  for at least `HEALTH_STUCK_S` seconds (15 s; `0` disables). Clears immediately
  when tokens advance, power rises, utilization drops, or the request ends.

---

## 5. Derived metrics

Each successful poll produces a `Sample`: `t_ms` (from `millis()` at
response end) plus the values above. `prev` is the previous good sample and
`win` is the last 15 good samples (≈ 30 s).

| Shown as | Formula |
|---|---|
| **Activity** | prominent live server state when healthy: **STUCK** (`running > 0` with zero generated-token progress for `>= STUCK_AFTER_S` s across `>= 2` samples, never from GPU utilization; optional `View::gpu_power_w` hook annotates low power when populated), **GENERATING** (`running > 0` and `tg_live > 0`), **PREFILLING** (`running > 0` and no tokens yet, `< STUCK_AFTER_S`), **QUEUED** (`running == 0` and `waiting > 0`), **IDLE** (`running == waiting == 0`), or `no data` when unreachable / gauges absent |
| **TG avg / TG max** | average (over generating polls) and peak of live TG since the monitor started or the server restarted (`tg_sum_`, `tg_peak_`); shown on the Overview `run … · TG avg … · max …` row and as `boot` / `peak` on Graphs. The Today / Since-boot token and request totals (and the `net::localDay()` midnight rollover behind them) were removed 2026-12-16: nothing on screen used them. The NTP clock stays for the header and night dimming |
| **TG live** (hero) | Δ(`generation_tokens_total` + `generation_tokens_running`) / Δt, so in-flight tokens count. Verified under load (§12 Q1). Builds with `tensorfold_health:completion_tokens_total` (§4.1): Δ of that counter, which already includes running replies |
| TG eng ("engine-time"; **serial log only**, removed from the screen 2026-11-01 because it was confusing) | Δ finished-request tokens / Δ`request_decode_time_seconds_sum`: tokens per second of the engine's own decode time for the requests that finished this poll, i.e. roughly single-request speed. Finished-request tokens = `request_generation_tokens_sum` (vLLM) or `generation_tokens_total` (TensorFold, which only counts finished requests). vLLM's `generation_tokens_total` moves live, so pairing it with the finish-time decode sum would mix timings |
| PP live | Δ`prompt_tokens_total` / Δt. **Not shown on either engine:** TensorFold counts prompt tokens at request end (§12 Q2), vLLM when the prefill completes, so it reads 0 during a prefill and then spikes |
| PP eng | Δ finished-request prompt tokens (`request_prompt_tokens_sum` on vLLM, else `prompt_tokens_total`) / Δ`request_prefill_time_seconds_sum` (or `tensorfold_health:prefill_seconds_total`, §4.1): prefill speed of the request(s) that finished in this poll. Cache hits take no prefill time, so only computed tokens count: vLLM's `request_prefill_kv_computed_tokens_sum` (finish-timed, cache hits excluded) when exported; on TensorFold builds that report cached tokens, prompt − cached (seen 2026-11-03: 50,953 prompt tokens, 50,112 cached, 0.69 s → 1,217 tok/s, not 73,749) |
| **PP last** | the most recent non-`no data` PP eng, kept until the next request finishes |
| **prefilling Ns** | shown while `num_requests_running` > 0, live TG = 0 and KV > 0; N = seconds since the first poll that matched. On vLLM a prefill alongside other decoding requests isn't flagged (TG > 0) |
| **TG avg** | mean of live TG over the polls where it was > 0, **since the monitor started or the server last restarted**. Idle polls are excluded, or the number would mostly measure idle time (user request, 2026-11-01; it was a 30 s window before). Since 2026-11-08 only the server on screen is polled (§10), so this covers the time the server was on screen; switching away and back keeps it |
| **TG max** | highest live TG over the same span |
| PP `avg` | first-vs-last over `win` (not shown in per-request PP mode) |
| run / wait | `num_requests_running` / `max_batch_size` (`/health`) · `num_requests_waiting` |
| **KV** | TensorFold: max over pools of `kv_cache_usage_ratio`; vLLM: `kv_cache_usage_perc` (one shared pool); × 100. A snapshot of cache held by **running** requests, read every poll: it drops to 0 as soon as a request ends (vLLM counts reusable prefix-cache blocks as free), so it is 0 most of the time when idle, and a request that starts and ends between two polls is never seen |
| **KV peak** | the highest KV reading in the history window (the same `RING_LEN` = 60 polls as the KV graph: 60 s at a 1 s refresh, 2 min at 2 s). After a request ends the live value drops to 0 but the peak holds until that reading ages out. Not shown when there's no KV data. The KV bar shrinks (3–16 cells) so the row fits with worst-case values (user request, 2026-11-02) |
| KV tokens | KV ratio × capacity / capacity. Capacity = `kv_cache_size_tokens` (vLLM pool) or `context_length` (TensorFold, whose ratio is per stream) |
| **Stream n** ctx / tokens | `kv_cache_usage_perc{stream=n}` × 100 / × `context_length`; state `used` if > 0, else `free` |
| **Stream linger** | when a stream's request ends (it was prefilling or decoding, or, without `stream_state`, held cache; now it doesn't), the row keeps its **last active values** (ctx, tokens, TTFT, TG) for `Deriver::STREAM_LINGER_MS` = **10 s** after the poll that saw it end, with the state shown as `done` (LABEL colour). A new request in the slot replaces it at once; a restart or a slot that disappears clears it. Requests that start and end between two polls are never seen (user request, 2026-11-02) |
| **TTFT / lat** | sum / count (cumulative) of TTFT / e2e latency, `n` = TTFT count |
| live TTFT | Δsum / Δcount; `no data` when nothing finished in the window |
| **cache-hit** | `prompt_tokens_cached_total` (or `tensorfold_health:cached_tokens_total`, §4.1) / `prompt_tokens_total` (cumulative), App. A |
| Stream state | the `state` label of `stream_state{stream=n}` = 1, App. A |
| Stream TTFT | `stream_ttft_seconds{stream=n}`, App. A |
| Stream TG | Δ`stream_generation_tokens{stream=n}` / Δt while `stream_request_start_seconds` is unchanged; `no data` on the first poll of a new request |
| **MTP** | accepted / drafted (cumulative), with both counts |
| Busy | running > 0 or waiting > 0 |
| Wi-Fi bars | `WiFi.RSSI()`, thresholds in §7.1 |

**Rules**
- No `prev`, or Δt ≤ 0 → `no data`.
- A wall rate with zero token progress is a real **0.0** (idle), not
  `no data`. An engine-time rate with Δdenominator = 0 is `no data`. Both
  engine rates count
  finished requests only, so they update in steps as requests complete.
- **Restart:** if `prompt_tokens_total`, `generation_tokens_total` or any
  `_count` goes **down**, clear `win` and `prev`, push a gap into the rings,
  show `OK RESTART` on the server rule for 30 s, and re-fetch `/v1/models`
  and `/health`.
- **Rings:** 60 slots (120 s at 2 s) each for TG live, PP and KV.
  A missed poll pushes a gap (NaN), so time spacing is preserved. The PP
  ring holds PP live on vLLM. On TensorFold it holds **PP eng at the poll a
  request finished, and 0 otherwise**: one point per finished request.

**Colours** (EngineMetrics thresholds):
- TG live: ≥ 30 good, > 0 warn, otherwise dim.
- KV and per-stream ctx: < 70 good, < 90 warn, otherwise bad.
- MTP: ≥ 70 good, ≥ 50 warn, otherwise bad; dim if nothing was ever drafted.

**Number format** (as in the sketch):
- Speeds: `100.9` below 1,000; `1,331` from 1,000 to 99,999 (thousands
  separator); `120K` and `1.20M` above that. The hero always uses one
  decimal below 1,000.
- Durations: `312ms`, `8.16s`.
- Counts: `9.2K`.

**`no data`** (dim) replaces any value that is unavailable: the metric isn't
exported, nothing has been received yet, or there was no progress in the
window. Placement:
- **One cell:** `eng no data`.
- **Several adjacent cells in a row:** one `no data` spans them (stream
  row 1 in §7.1). This keeps narrow columns readable.
- **Whole section** (e.g. no `stream_*` series at all): the section shows a
  single `│ no data │` row.
- **Hero:** `no data` at 1×, dim, centred vertically in the 2-row hero area.
- **Graphs:** gaps stay as `·` / a baseline dot. A graph with no samples
  shows `no data` centred.

Not `no data`: a real idle 0.0, and blank TTFT/TG on `idle` stream rows
(there's no request to measure).

---

## 6. Renderer

Built in M2 (2026-11-01); code in `src/gfx/`, `src/ui/`, `src/hw/screen.cpp`.

- **Grid:** 48 × 20 cells of 10 × 24 px = exactly 480 × 480. (Until
  2026-11-01 it was 48 × 24 cells of 10 × 20 px; the user found the lines
  too tight.) Each 20 px Terminus glyph sits centred in its 24 px cell, with
  4 px of leading. The padding rows repeat the glyph's first and last row:
  blank for text, but a continuous stroke for box drawing and blocks, so
  frame lines and bars still join. The 2× hero is 40 px tall, centred in its
  48 px two-cell block.
  Each cell = `{uint16 codepoint, uint8 fg, uint8 bg, uint8 attr}`, with
  colours stored as theme roles. Pages draw the whole screen into a `Grid`.
  `screen::present()` diffs it against what's shown and repaints only the
  changed cells.
- **Font:** Terminus 10×20 (`ter-u20n` regular, `ter-u20b` bold for titles,
  the server state and the hero; SIL OFL, `third_party/terminus/`).
  `tools/font/mkfont.py` converts it into `src/gfx/font_ter10x20.h`: ASCII,
  `· — … ● ○`, box drawing `─│┌┐└┘├┤┬┴┼`, blocks `▁▂▃▄▅▆▇█░` and the full
  braille range U+2800–28FF. That's 376 regular + 97 bold glyphs, ~19 KB.
  Terminus's box and block glyphs tile exactly in the 10×20 glyph box, so nothing
  is drawn procedurally except the hero and the TG pixel bars.
- **Hero text:** `ter-u20b` glyphs pixel-doubled to 20 × 40, each covering a
  2 × 2 block of cells (`ATTR_BIG` + quadrant). Used only for TG live.
- **TG sparkline** (overview, next to the hero): **pixel bars**, one bar per
  sample (60 bars → 120 s), 3 bars per cell (3, 3, 4 px wide), 20 cells × 2
  rows → 48 px = 48 levels, scaled to the window max. `ATTR_PIXBARS` packs
  the three heights into the cell's `ch`; the rasteriser fills them from the
  cell bottom; the text dump shows the block element for the tallest bar.
  0 is a 1 px baseline and a gap (NaN) is empty. It replaced block cells
  (each the max of 3 samples, 16 levels) because the regrouping every poll
  made the shape wriggle "like a worm" (user, 2026-11-01).
- **Graphs** (graphs page): braille, one cell = 2 samples × 4 levels, so
  30 columns = 60 samples = 120 s. A gap leaves its dot column empty.
- **Blit:** the dirty cells of each cell row are rasterised into a 19 KB
  band buffer in internal SRAM. The span from the first to the last dirty
  column is then copied to the PSRAM framebuffer, and that band is written
  ~~back out of the CPU cache~~ (dropped 2026-11-01: with bounce buffers the
  driver reads the framebuffer through the cache, so no writeback is needed,
  and its PSRAM bursts caused glitches; bring-up §2.9).
- **Speed on the board** (`-O2`, font tables in DRAM and raster code in
  IRAM, `gfx/platform.h`):

  | Operation | Time |
  |---|---|
  | Full-page repaint (theme or page switch) | ~28 ms |
  | Clock tick (1 cell) | ~0.3 ms |
  | Laying out a page into the grid | ~1.5 ms |

  The full repaint is bound by PSRAM bandwidth (~10 ms copy + ~8.5 ms cache
  writeback), which the LCD DMA shares, so the original ≤ 10 ms target isn't
  reachable this way.
- Redraw on change only: after each poll, on touch, and once a second for
  the clock. The poller never touches the grid.
- Tearing: not visible in testing. If it shows up, switch to double
  framebuffers with a swap on VSYNC (`num_fbs = 2`, another 450 KB PSRAM).

### Themes (chosen in Settings, saved in NVS by name)

48 themes: 42 from btop and 6 original ones (below). From btop: its built-in **Default** palette, shown as
**SYSTEM-D** (first in the list, and the default on first boot or for an
unknown saved name), and its **41 bundled themes** (nord, gruvbox, dracula,
tokyo-night, solarized, …). The EngineMetrics palette was removed and
`Default` was renamed `System-D`, both at the user's request (2026-11-01), then
capitalized to `SYSTEM-D` like the brand (2026-11-02). A board with any old
name saved (`EngineMetrics`, `Default`, `System-D`) falls back to SYSTEM-D. The btop themes are vendored in
`third_party/btop/` (Apache-2.0, commit in `SOURCE.txt`) and converted into
`src/gfx/themes_btop.h` by `tools/themes/import_btop.py`. As in btop, any key
a theme doesn't set comes from Default; `"#gg"` is grey shorthand and an
empty `main_bg` means black.

| Role | btop key | Used for |
|---|---|---|
| BG | `main_bg` | background |
| VALUE / TITLE / LABEL / DIM | `main_fg` / `title` / `graph_text` / `inactive_fg` | text; DIM and LABEL are lifted towards `main_fg` to at least 4.5:1 and 3.5:1 contrast on BG, because btop's `inactive_fg` (and often `graph_text`) is near-invisible (user request: secondary text was too faint, first in dracula) |
| BORDER, BOX2, BOX3, BOX4 | `cpu_box`, `mem_box`, `net_box`, `proc_box` | the header / Throughput (and TG graph) / Streams (and PP graph) / Averages (and KV graph) boxes, one colour each as in btop |
| GOOD / WARN / BAD | `cpu_start` / `cpu_mid` / `cpu_end` | thresholds and states (btop's low → high gradient) |
| DECODE | `proc_misc` | TG numbers and graphs |
| BRAND | — (fixed `#ff3b30`) | `SYSTEM-D` in the header: the same red in every theme (user request) |
| STATE_OK | — (fixed `#34c759` green) | server state `OK IDLE`, `OK BUSY`, `OK WARM`: the same in every theme, light or dark (user request, 2026-11-08) |
| STATE_WAIT | — (fixed `#ff9500` orange) | `OK RESTART`, `CONNECTING`, `STALE`: in progress / waiting |
| STATE_BAD | — (fixed `#ff3b30` red) | `DOWN`, `NO WIFI`, `UNKNOWN`: no data getting through |
| STATE_PAUSED | — (fixed `#287cff` blue) | `PAUSED`: the header row and box; text on it is FILL_INK |
| PREFILL | `temp_mid`, or the fallback (`temp_end`, `upload_end`, `hi_fg`, …) most distinct from DECODE and the background | PP numbers and graphs |

| FRAME_BUSY / FRAME_WAIT / FRAME_BAD | — (= BORDER in btop themes) | the header box while OK BUSY / while STUCK, OK RESTART, CONNECTING, STALE / while DOWN, NO WIFI, UNKNOWN (OK IDLE and OK WARM keep BORDER). An active alert sets it by level: WARN → FRAME_WAIT, CRIT → FRAME_BAD |
| BADGE_{OK,WAIT,BAD}_FG / _BG | — (= STATE_* on BG in btop themes) | the state word (header, Settings preview): text / background, with one cell of padding each side |
| ALERT_{WARN,CRIT}_FG / _BG | — (= WARN / BAD on BG in btop themes) | the alert band (§7.1.1): text / background of the whole status row |
| FILL_INK | — (= BG in btop themes) | text on a pill, tile or button filled with a STATE_* colour (Agents, Models, Keys); `theme::inkOn(fill)` picks it, BG for any other fill |

Tune the colours on the real panel, because RGB565 shifts them.

#### Original themes (2026-12-20)

Listed in their own **Original themes** section of the Settings menu (§7.3),
apart from SYSTEM-D and btop's; in index order they follow the btop themes.
Made for this screen's priorities:
(1) is the model busy or stuck, (2) which model and stream is doing what,
(3) throughput. Defined in `tools/themes/original_themes.py`, which writes
`src/gfx/themes_original.h` and refuses to if a check fails: every text
role ≥ 4.5:1 on BG and the state badges ≥ 4.5:1 (WCAG AA), BRAND ≥ 3:1
(bold 20 px), all measured on the RGB565 values. BRAND and STATE_* keep
their fixed colours. All six use **state emphasis**: the header box takes
FRAME_BUSY (a theme accent) while busy and the fixed orange / red while
waiting / failing, a waiting or failing state word is a filled badge
(dark ink on the state colour), and so is the alert band (`REQUEST STUCK`,
`GPU HOT`, `SERVER DOWN`), so "stuck" doesn't depend on telling green from
orange. Pills on the state colours take dark ink (FILL_INK). `tools/render/theme_preview.py` renders them all, busy and
stuck, into one HTML page.

| Theme | Idea |
|---|---|
| `dark-cockpit` | airliner "dark cockpit": nominal is quiet grey, colour only means something (cyan decode, magenta prefill, amber caution, red warning) |
| `cyanotype` | sun-print blueprint: Prussian-blue ground, paper-white lines; decode is the cream "exposed" highlight, prefill a pale cyan wash |
| `bench-scope` | oscilloscope: each box wears its probe colour (TG CH1 yellow, PP CH2 cyan, KV CH3 magenta) on a dark graticule |
| `drafting-film` | daylight / glare: matte green-grey film, technical-pen ink; every state (OK too) is a filled stamp, since green text is too faint on a light ground |
| `night-watch` | dark room: no blue, low-emission warm greys on true black; the only bright thing left is a stuck or failing server |
| `okabe-ito` | colour-blind safe: every data colour from the Okabe–Ito set |

Not verified on the panel yet: the near-black backgrounds of `night-watch`
and `dark-cockpit` against the IPS glow, and the fixed green Wi-Fi bars on
`drafting-film` (≈ 2:1 on its light ground; they are not text). On
`drafting-film` the few places that print the fixed orange / red as plain
text (Models `FORCE: …`, Keys `NEEDS YOU`, `n need you`, Health `LOW W!`)
are ≈ 2–3:1, as in the bundled light themes (`paper`, `whiteout`).

---

## 7. Screens (48 × 20)

The layout follows the 2026-11-01 sketch, drawn **the way btop draws**
(user's choice, 2026-11-01; it replaced a single frame with `├─┤ Title ├`
junctions, which the user didn't like):
- every section is its **own box** with rounded corners `╭ ╮ ╰ ╯`;
- titles and labels sit in **notches** on the border: `╭─┐Throughput┌──╮`
  on top, `╰─┘poll 2s · ok 0.4s ago└──╯` on the bottom (btop's
  `title_left/right` and `title_left/right_down` symbols);
- each box has its own colour (`cpu_box`, `mem_box`, `net_box`, `proc_box`);
- the last box's bottom edge is the footer, with the **`≡` settings notch**
  in the bottom-left corner;
- a 2× "hero" decode number and a per-stream table (nv-monitor style).

The mockups below are the real renders of the demo data: the golden files
in `test/test_render/golden.h`, checked by `pio test -e native`.

Values are illustrative, and assume TensorFold already exports Appendix A.

### 7.1 Overview

```
╭─┐SYSTEM-D┌─────┐11-02-26 12:47:33 PM┌─┐⣀⣤⣶⣿┌─╮
│ gpu-box · 192.168.1.50               OK BUSY │
│ TensorFold · deepseek-v4.1-flash-1017        │
╰──────────────────────────────────────────────╯
╭─┐Throughput┌─────────────────────────────────╮
│ TG １０１．３ tok/s   █▆▄▄▅▆███▇ ▄▄▆███        │
│           live      ▁▁▁██████████ ██████     │
│ PP last 3,354/s · prefilling 12s             │
│ run 2/4 · wait 1 · TG avg 95.1 · max 104.2   │
│ KV 31.4% ██████░░░ · peak 40.1% · 329K/1.0M  │
╰──────────────────────────────────────────────╯
╭─┐Streams (4)┌────────────ctx─tokens─TTFT───TG─╮
│ #1  decoding   …                             │
╰──────────────────────────────────────────────╯
╭─┐Averages┌────────────────────────────────────╮
│ TTFT 1.85s · MTP 48.9% · cache-hit 75.4%     │
╰─┘≡└─┘poll 2s · ok 0.4s ago└────┘tap: graphs└─╯
```

(Illustrative; the hero speed is drawn at 2×. Header rows as in the table. With `health_host` set, a GPU health notch rides the **Averages** top border, §7.6.)

| Rows | Box | Content |
|---|---|---|
| 0–3 | header (BORDER) | top edge: `┐SYSTEM-D┌─────┐11-02-26 7:42:10 PM┌─┐` (the date is **MM-DD-YY**) and the Wi-Fi strength as braille bars `┐⣀⣤⣶⣿┌` in the top-right notch (RSSI ≥ −55/−67/−75/−85 dBm → 4/3/2/1 lit; lit bars in the fixed state colours); row 1: **server name · IP**, state right-aligned (§8), replaced by the alert band when something is wrong (§7.1.1); row 2: **engine · model** |
| 4–10 | Throughput (BOX2) | rows 5–6: `TG` 2× live decode speed (`tok/s` / `live`) and the 120 s speed trend; row 7: `PP last … · prefilling Ns` (or `PP live … avg …`); row 8: `run x/max · wait n · TG avg … · max …`; row 9: `KV …% bar · peak … · used/cap tok` |
| 11–16 | Streams (BOX3) | title `Streams (n)` (n = every slot the server reports; 4 rows fit), column labels `ctx` / `tokens` / `TTFT` / `TG` in the top edge, up to 4 stream rows, `no data` when the server reports none |
| 17–19 | Averages (BOX4) | `TTFT … · MTP … · cache-hit …`; the optional GPU health badge sits in the top edge; the bottom edge is the footer: `┘≡└` settings notch, `┘poll 2s · ok 0.4s ago└` (or the problem, §8), `┘tap: graphs└` or `┘1/2└` |

**Decode ≠ prefill:** the decode (TG) and prefill (PP) numbers and graphs
always use two distinct colours (`decode`, `prefill` in §6), so the two
rates can't be confused at a glance.

**History:** a 2026-12-13 rework (Activity state box, Today / Since boot
totals, no Streams table) was reverted on this fork by PR #15, which restored
the upstream tokens/second Overview above plus the `Streams (n)` count. The
`Deriver` stuck detection (`STUCK_AFTER_S`) still drives the alert band, and
`TG avg` / `TG max` stay on both Overview and Graphs.

### 7.1.1 Alert band

When something is wrong, the header's status row (row 2) shows the most
important active alert centred across the full width in the theme's warning
(**WARN**) or bad (**CRIT**) colour (`alerts::top()`, `src/ui/alerts.h`).
With no alert the row shows the usual `server · IP` and state, exactly as
before. Rules, most important first: the server on screen is **DOWN**
(3 failed polls) → CRIT `SERVER DOWN`; a **request stuck** (the deriver's
STUCK state: running requests with no token progress for `STUCK_AFTER_S`)
→ WARN `REQUEST STUCK`; the **GPU die or hottest thermal zone** at or past
the Health page's temperature thresholds (`HEALTH_TEMP_WARN_C` /
`HEALTH_TEMP_CRIT_C`) → WARN `GPU 87°C` / `ZONE 96°C`, CRIT with the value
in the bad colour. The alert replaces the state on row 2; the footer keeps
the reason.

### 7.2 Graphs

```
╭─┐SYSTEM-D┌─────┐11-02-26 12:47:33 PM┌─┐⣀⣤⣶⣿┌─╮
│ gpu-box · 192.168.1.50               OK BUSY │
│ TensorFold · deepseek-v4.1-flash-1017        │
╰──────────────────────────────────────────────╯
╭─┐TG live tok/s┌───────────────────────┐120s┌─╮
│ ⠀⠀⠀⠀⢸⣤⡀⠀⠀⠀⠀⠀⠀⣠⣾⣾⣿⣧⣄⠀⠀⠀⠀⠀⠀⢀⣴⣷⣿⣿ now  101.3    │
│ ⠀⠀⠀⠀⢸⣿⣿⣧⣄⣀⣀⣴⣿⣿⣿⣿⣿⣿⣿⠀⠀⣀⣀⣠⣾⣿⣿⣿⣿⣿ avg   73.7    │
│ ⠀⠀⠀⠀⢸⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿ max  102.0    │
│ ⠀⠀⠀⠀⢸⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿ min    0.0    │
│ ⠀⠀⠀⠀⢸⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿ boot  95.1    │
│ ⠀⠀⠀⠀⢸⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿ peak 104.2    │
╰──────────────────────────────────────────────╯
╭─┐PP per request tok/s┌────────────────┐120s┌─╮
│ ⠀⠀⠀⠀⠀⠀⠀⡇⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀ last 3,354    │
│ ⠀⠀⠀⠀⠀⠀⠀⡇⠀⠀⠀⠀⠀⠀⡇⠀⠀⠀⠀⠀⠀⠀⡇⠀⠀⠀⠀⠀⠀⠀ avg  4,385    │
╰──────────────────────────────────────────────╯
╭─┐KV %┌────────────────────────────────┐120s┌─╮
│ ⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀ now  31.4%    │
│ ⠀⠀⠀⠀⢀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣀⣤⠀⠀⣤⣤⣤⣤⣤⣤⣤⣤⣴ max  31.4%    │
╰─┘≡└─┘poll 2s · ok 0.4s ago└──┘tap: overview└─╯
```

(Monospace terminals render braille at varying widths, so the mockup may
look ragged. On the device every glyph is one 10×24 cell.)

- Rows 1–2 and the footer rule are the same as the overview.
- Boxes: TG live 6 rows (BOX2), PP 2 (BOX3), KV 2 (BOX4, its bottom edge
  is the footer). Stats are shown for as many lines as the graph has rows
  (`now/avg/max/min` for the window plus `boot/peak` since monitor boot or
  last server restart for TG, `last/avg` for PP, `now/max` for KV).
- The span in each box's right notch is 60 samples × the refresh rate:
  `60s` at 1 s, `120s` at 2 s, `5m` at 5 s, `30m` at 30 s.
- Braille is stretched over the full 24 px cell instead of padded, so the
  dot rows stack without gaps. Right column: `now / avg / max / min` for the window.
- The PP graph is titled **PP per request tok/s**: one bar
  per finished request. Its stats cover finished requests only, and
  `last` replaces `now`.
- The y-scale is the window max, with a floor (TG 10, PP 100) so idle noise
  doesn't fill the box. KV is fixed at 0–100 %.
- The column gap in TG is a missed poll or a restart.
- A graph with no samples in the window shows `no data` centred in its box.

### 7.3 Settings

Opened by tapping the **bottom-left corner** (`≡`, row 20, x < 120); the
same corner or **done** goes back.

```
╭─┐Settings┌───────────────────────────────────╮
│ Refresh     ‹        2 s       ›             │
│ Brightness  ‹        80%       ›             │
│ TG 101.3 · PP 3,354 · KV ██░ · OK STALE DOWN │
╰──────────────────────────────────────────────╯
╭─┐Original themes┌──────────────────────┐1/3┌─╮
│  dark-cockpit                                │
│ ▶cyanotype                                   │
│  bench-scope                                 │
│  drafting-film                               │
│  night-watch                                 │
│  okabe-ito                                   │
│                                              │
│                                              │
│                                              │
│                                              │
│                                              │
│                                              │
│ ‹ prev             done               btop › │
╰─┘≡└─┘tap a theme to apply└───────────────────╯
```

| Row | Tap | Does |
|---|---|---|
| 1–2 (top edge + Refresh, 48 px) | left / right half | refresh rate down / up: **1, 2, 3, 5, 10, 30 s** (default `POLL_MS`). `‹` is drawn in the left half (col 15) and `›` in the right half (col 34), matching the zones. Saved in NVS (`poll_ms`); the poller tasks pick it up on their next cycle |
| 3–5 (Brightness + preview + bottom edge, 72 px) | left / right half | backlight down / up: **60 … 100 % in 5 % steps** (default `BRIGHTNESS_PCT`, 100), applied at once and saved in NVS (`bright_pct`). The percentage is perceived brightness (CIE L\*), so the PWM duty runs 72, 87, 104, 123, 145, 168, 195, 223, 255 of 255. The floor is 60 % because at 50 % (duty 47) the screen was barely visible on the panel (user, 2026-11-01). The 1 kHz PWM is fixed (§2.1 of the bring-up notes) |
| 5–6 (Interface + the theme box's top edge, 48 px) | left / right half | **Interface**: `classic` / `tiled` (local addition, 2026-12-20). Row 5 holds this stepper in place of the Settings box's bottom edge, the theme box's top edge (row 6) joins it (`├ … ┤`), and Brightness takes rows 3–4 (48 px). Saved in NVS (`ui`). The tiled interface replaces the Overview (§7.7). Rendered without an interface value (`Settings::ui` unset, tests and tools), the screen is the one above |
| 4 | — | live preview of the current theme's roles: `TG 101.3 · PP 3,354 · KV ██░ · OK STALE DOWN`. The state words use the fixed state colours (green, orange, red) and the theme's badges, as in the header; they used the theme's good/warn/bad before (user report, 2026-11-08) |
| 5–18 | a name | apply that theme immediately (screen repaints in it), saved in NVS by **name** (`theme`) so adding themes never shifts the choice. Two columns × 12 rows = 24 per page; `▶` marks the current one. The list is split into **sections** (`theme::section`, user request 2026-12-20), each starting on its own page and naming the box: **Original themes** (this fork's own, page 1) and **btop themes** (SYSTEM-D + btop's, pages 2–3). `‹ prev` / `next ›` read `‹ Original` / `btop ›` where they cross into the other section. Settings opens on the current theme's page (`pages::themePageOf`). A theme added to `tools/themes/original_themes.py` lands in Original with nothing else to change |
| 19–20 (nav row + bottom edge, 48 px) | left / centre / right third | previous page / done / next page; the `≡` corner (row 20, x < 120) also closes Settings |

### 7.7 Tiled interface (local addition, prototype)

Chosen in Settings (row 5 above); replaces the Overview and draws its own
version of every other page (Graphs, Health, Agents, Keys, Ask, Models,
Settings). Each tiled page's hit test (`src/tile/pages.h`) returns the
classic page's result type, so the two-tap confirmations, guards and
network calls in `main.cpp` are shared, and the data each page shows is
the one described in this section. The tiled pages have no NAV zone: pages
change through the launcher, `⌂`, the need-you chip and horizontal swipes
(with one server). It does not use the character grid: `src/tile`
draws anti-aliased pixels from a display list that is diffed frame to frame
(only changed rectangles are redrawn, through the classic screen's band
buffer). Layout, states, motion and touch:
`docs/plans/2026-12-20-tiled-interface-design.md`.

### 7.4 Boot

Full-screen log lines in the label/value colours, in this order:

1. `system-d monitor v0.1`
2. `wifi  <ssid> … ok 192.168.50.x`
3. `ntp   ok 14:05`
4. `srv   dgx042.lan:40000 … TensorFold 1.1.8 ok`
5. `model deepseek-v4.1-flash-1017`

Then the overview opens. A failure stays on screen with its reason; an
unrecognised server shows `srv … not TensorFold or vLLM`. The overview
opens anyway after 10 s, in the matching state (§8).

### 7.5 Agents, Keys & Models

When `AGENTS_HOST` is configured in `include/config.h`, tapping through pages cycles:
`OVERVIEW → GRAPHS → AGENTS → KEYS → MODELS → OVERVIEW` (`HEALTH` joins after `GRAPHS` for servers with `health_host`; `ASK` is reached from the bridge pages). The bridge pages talk to the LAN hub bridge (`AGENTS_HOST:AGENTS_PORT`) via a single `agents` task on core 0 (`src/net/agents.cpp`).

- **Signing & reply authentication (`src/ui/sign.cpp`):** Requests carry `&ts=<unix>&s=<32-hex HMAC-SHA256>` and replies carry `X-Mac` over `sig\nstatus\nbody`. Every non-403 status (including 409/503) requires a valid MAC. An unsigned `403` (missing `X-Mac`, e.g. wrong token) is allowed through `sign::replyTrusted()` **only** to distinguish a bad token from a corrupted reply: `fetch()` discards its body immediately, and `agentsTapStatus()`, `keysError()`, and `/text` errors map unsigned `403` replies to the fixed string `"bridge: wrong token"` so an unauthenticated LAN peer can never inject text onto the screen.
- **Clock-off recovery:** A MAC-verified `403` `"clock off <unix>"` shows the signed offset (`clock off +42s`), asks the poller for an immediate NTP sync (rate-limited to once a minute), and falls back to the bridge's monotonic signed time if that NTP query fails.
- **AGENTS page (`src/ui/page_agents.cpp`):**
  - **Grid:** 4 × 4 tiles (12 × 4 cells each) with per-type animated creatures, state pills (`APPROVE?` red, `WAITING` orange, `WORKING` green, `DONE` dim), bold red `!` top-left on risky blocked tiles, `L` top-right on remote laptop agents, calmer `LABEL` names on `DONE` tiles so active agents stand out, and bulk buttons (`+ NEW`, filter, `STOP ALL`, `CLR DONE`). Empty filter states are centred; armed bulk confirmation prompts render in bold `STATE_WAIT`.
  - **Detail:** Header draws the state pill and age first and clips long agent names/types before them; the usage line inside the divider uses `LABEL`; empty task+text shows honest `no data`; risky approvals, cut button labels, and reply tiles require two taps (`AGENTS_CONFIRM_MIN_MS`..`AGENTS_CONFIRM_MS`); confirmation prompts render bold.
- **MODELS page (`src/ui/page_models.cpp`):** Polls `/models` (`#M1`) every 2 s (immediate on page entry and wake via `agentsNextPoll()`, yielding every ~5–6 s to `/agents` so alerts and active agents stay current). While off `AGENTS`, `/agents` polls `o=0&f=all` so `MODELS` always has an unfiltered active-agents snapshot.
  - **Row 0:** `MODELS` title + right-aligned clock.
  - **Row 1 (Serving banner):** Colour-coded pill from `v.state`: `SERVING` (`STATE_OK` green + bold `TITLE` model), `SWITCH`/`LOADING` (`STATE_WAIT` orange), `IDLE` (`DIM`), `DOWN` (`STATE_BAD` red).
  - **Row 2 (Active agents strip):** Active agents sorted working (`W`, green `●`), approve (`B`, red `!`), waiting (`Q`, orange `?`), with `+N` overflow. Shows honest `Agents  no data` until `/agents` answers (or while unreachable), and `Agents  none active` when zero agents are active.
  - **Row 3 (Divider):** `BORDER` rule with right-aligned loaded-model count (`STATE_OK`) and working-agent count (`DECODE`).
  - **Rows 4–14 (4 model cards per page, 2 rows each + 1-row gap):** Status glyph (`●`/`▶`/`○`), bold model name, right-aligned status pill (`STATE_OK` for `serving` and `loaded`, `STATE_WAIT` for `loading`/`switching` and `CF` force-load rows, `VALUE` for plain `C` rows, plain `DIM` text with no pill for display-only rows), and clipped note below. Every tappable row (`C`/`CF`) requires two taps; the armed card highlights full-width (`STATE_WAIT` for `CF`, `VALUE` for `C`) with a bold prompt on row 17.
  - **Rows 18–19:** `N need you` alert reminder (bold red) or model count, `≡` settings corner, and `< 1/N >` pager (cols 27–47) when `n > 4` (else `tap: next`). Armed states clear on settings, alert jump, page leave, and display sleep; `models_page` clamps when the list shrinks.

### 7.6 Health (optional, per server)

Shown in the centre-tap cycle (`overview → graphs → health → …`) only for
servers with `health_host` configured in `SERVERS`. Switching to a server
without a health source returns to `overview`. When enabled, Overview's
`Averages` top border also shows a compact right-hand health notch
(`GPU 72°C · 48W · 84%`, or `ZONE 95°C · 48W`, `THROTTLE …`, `STUCK? …`,
`GPU offline`); when disabled, Overview and Graphs are unchanged.

```
╭─┐SYSTEM-D┌─────┐11-02-26 12:47:33 PM┌─┐⣀⣤⣶⣿┌─╮
│ dgx-spark · 192.168.1.50             OK BUSY │
│ TensorFold · deepseek-v4.1-flash-1017        │
╰──────────────────────────────────────────────╯
╭─┐GPU · NVIDIA GB10┌────────────────┐unified┌─╮
│ TEMP  ７２ °C      PWR  ４８．５ GPU W       │
│ GPU                draw                      │
│ Util  84.0% ██████████████████░░░░  2100 MHz │
│ Zone  86°C · NIC 54°C                        │
│ 30m   pk 84°C · 92.4 GPU W · zone 91°C       │
╰──────────────────────────────────────────────╯
╭─┐Machine┌──────────────────────────┐up 4d12h┌╮
│ CPU   34.5% ████████░░░░░░░░░░░    load 4.12 │
│ RAM   94.2G/128G  73.6% ███████████░░░░░░░░░ │
│       cache 18.4G · swap 0/8.0G · 3.9 GHz    │
│ Disk  612G/953G   64.2% ██████████░░░░░░░░░░ │
╰──────────────────────────────────────────────╯
╭─┐Status┌─────────────────────────────────────╮
│ WARN: Zone 86°C                              │
╰─┘≡└─┘poll 2s · ok 0.4s ago└──┘tap: overview└─╯
```

- Uses the same four btop boxes (`BORDER`, `BOX2`, `BOX3`, `BOX4`) on rows
  0–3, 4–10, 11–16, 17–19 as Overview.
- Threshold colours use the active theme's `GOOD` / `WARN` / `BAD` roles
  (defaults: temps 85/95 °C, GPU power 90/115 W, RAM/VRAM 80/92 %, CPU
  85/95 %, disk 80/90 %; all configurable via `HEALTH_*` in `config.h`).
- On discrete GPUs (`nv_gpu_memory_total_bytes` present), row 9 shows a `VRAM`
  usage bar; on unified-memory GPUs (DGX Spark GB10), the GPU box shows the
  `unified` notch and 30-minute peaks on row 9.
- The `Status` box highlights the highest-priority condition in fixed state
  colours (`STATE_OK` / `STATE_WAIT` / `STATE_BAD`): endpoint errors, `STUCK?`,
  `THROTTLE`, critical/warning threshold offenders, or nominal threshold reminder.

---

## 8. States and errors

The state sits on the right of the server rule (row 2). Its colour is fixed
in every theme (user request, 2026-11-08; roles `STATE_OK` / `STATE_WAIT` /
`STATE_BAD`, §6): green for OK, orange for in progress or waiting, red when
no data is getting through. The detail goes on
the footer rule (row 24).

| State | Condition | Row 2 | Row 24 | Body |
|---|---|---|---|---|
| IDLE | ok, running = waiting = 0 | `OK IDLE` **green** | `poll 2s · ok 0.4s ago` | normal |
| BUSY | ok, running or waiting > 0 | `OK BUSY` **green** | same | normal |
| WARMING | `/health.warming == true` | `OK WARM` **green** | same | normal |
| STUCK | ok, `running > 0` with zero token progress for `>= STUCK_AFTER_S` s | `STUCK` **orange** | same | Activity shows `STUCK` + elapsed time in `WARN` |
| RESTART | counter went down (§5), for 30 s | `OK RESTART` **orange** | `restarted 12s ago` | windows reset |
| STALE | last good sample > 3 × poll ago | `STALE` **orange** | `stale 9s · <reason>` | values dim |
| DOWN | 3 consecutive failures | `DOWN` **red** | `<reason> · retry 8s` | last values dim. Retries back off 2, 4, then every **9 s** (capped, user 2026-11-08; was 2, 4, 8, 16, 30 s) |
| PAUSED | as DOWN, and the latest failed reply carries `X-SDM-Paused: <reason>` (`sdm-shim`: nothing listening on the engine port and a fresh `spark-lane` pause file) | `PAUSED · planned GPU job`, a **blue** band | `hold · retry 8s` / `lease flash · retry 8s` | no live numbers (`no data`), graphs keep their history. No alert, no pulse. A stale pause file, or an engine that hangs, errors or cannot be read, drops the header: DOWN |
| CONNECTING | after boot, Wi-Fi not joined yet, within `net::JOIN_GRACE_MS` (20 s) | `CONNECTING` **orange** | `wifi connecting…` | `no data`; header shows no bars. Was `NO WIFI`, which read like an error on every boot (user request, 2026-11-02) |
| CONNECTING | Wi-Fi up, the server's first poll not in yet: after boot, or on switching to it (only the server on screen is polled, §10) | `CONNECTING` **orange** | `connecting…` | `no data` for rates; graphs keep their history with a gap. Was `UNKNOWN` (user request, 2026-11-08) |
| NO WIFI | never joined within 20 s, or no SSID configured | `NO WIFI` **red** | `check SSID / password` | values dim; header shows no bars |
| NO WIFI | was connected, then `WiFi.status() != WL_CONNECTED` | `NO WIFI` **red** | `wifi lost · retry` | values dim; header shows no bars |
| UNKNOWN | responds, but isn't TensorFold or vLLM (§4.3) | `??? · host:port` … `UNKNOWN` **red** | `not TensorFold or vLLM` | all `no data` |

Reasons are short: `dns dgx042.lan`, `refused`, `timeout`, `http 503`,
`no metrics`.
While DOWN, the server is retried with backoff 2 → 4 → 8 → 16 → 30 s. It
returns to the 2 s cadence on the first success, and that sample becomes
the new baseline (so it can trigger restart detection).

---

## 9. Touch (native orientation)

| Gesture | Action |
|---|---|
| tap left third (x < 160) | previous server (with > 1 server) |
| tap right third (x ≥ 320) | next server (with > 1 server) |
| tap centre (anywhere with 1 server) | overview ↔ graphs |
| tap bottom-left corner (`≡`, row 20, x < 120) | Settings (§7.3) |
| hold 0.7–2.2 s, then lift (still, < 24 px) | **Overview**, from every page except Overview (the SYSTEM-D header tap only works where row 0 is the logo: Graphs, Health; the bridge pages' row 0 holds tiles). A hold hits no tile, so it collides with nothing; it fires on release so the 2.2 s screen-off hold still works (`isHomeHold`, `nav.h`) |
| hold ≥ 2.2 s, without dragging | **screen off** (`SLEEP_HOLD_MS`; the README says "3 s" on purpose, so counting to three always works): the backlight goes off as soon as the 2.2 s pass (finger still down; lifting it doesn't wake). Only the backlight: polling continues, so history and averages are current on wake; redraws and auto-rotate pause. Not saved, so a reboot comes back on (user request, 2026-11-02) |
| any touch while off | **screen on**: wakes on touch-down, redraws, then the backlight returns at the Settings brightness. That press does nothing else (no server/page change) |
| `ROTATE_S > 0` | auto-advance to the next server every N s; any touch pauses it for 60 s |

A tap is a press and release within 500 ms, with movement < 24 px.
GT911 is polled at ~30 Hz. Touch coordinates match the display at rotation
0 with no transform (verified in M1). Theme (by name), refresh rate,
brightness, page and the current server are saved in NVS; screen sleep is not.
Theme, refresh rate and brightness are saved at once. **Page and server are
saved only once they've stayed put for 9 s, and only if they changed**
(`SAVE_DELAY_MS`, `main.cpp`; user request, 2026-11-08): a flash write holds
off the LCD interrupts (bring-up §2.10), so this keeps it away from the
redraw and poll a switch causes, and rapid switching writes nothing. A
power cut within 9 s of a switch boots on the previous server or page. The footer's right label shows `‹ 1/2 ›` (current/total)
(`┘1/2└`) instead of `tap: graphs` when more than one server is configured. It
has no `‹ ›`: it isn't a button, and a `‹` drawn in the right third would point
the wrong way. Every tap is logged on serial (`tap x=… y=… (col, row)` plus the
Settings action) for checking touch targets.

---

## 10. Firmware architecture

### Config — `include/config.h` (gitignored; template `include/config.example.h`)

```cpp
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
// the first dot. Use host names the router's DNS knows ("dgx042.lan"): the
// ESP32 has no DNS search domain, so a bare "dgx042" won't resolve.
#define SERVERS {                                \
    {nullptr, "dgx042.lan", 40000},              \
}
#define ROTATE_S    0             // auto-advance to the next server every N s (0 = off)

#define POLL_MS     2000          // /metrics every 2 s
#define CONNECT_MS  800           // max wait for a server to accept the connection; longer = "refused"
#define READ_MS     1500          // max silence from the server while reading a reply; longer = "timeout"
#define STUCK_AFTER_S 60          // seconds with running requests and no token progress -> STUCK (0 = off)
#define BRIGHTNESS_PCT 100        // first-boot backlight, % (then set in Settings)
#define SERIAL_LOG  0             // 1 = log to USB serial (115200) for troubleshooting; 0 = silent

// Time sync for the header clock. Servers are tried in turn (1–4, names or
// IPs); on a network without internet, point this at a local NTP server.
#define NTP_SERVERS { "pool.ntp.org", "time.cloudflare.com" }
#define NTP_SYNC_H  1             // re-sync every N hours (1–168)
```

`src/app_config.h` turns `SERVERS` into `kServers[]` (1–4 entries,
checked at compile time). `HOSTNAME` defaults to `system-d-monitor` and is
checked at compile time too: 1–31 letters, digits or hyphens, no hyphen at
either end (the core keeps 31 characters and silently drops the rest). It is
set with `WiFi.setHostname()` before `WiFi.mode()`, which is where the core
applies it. `SERIAL_LOG` defaults to 0 (user, 2026-11-08: "release
firmware should not be writing to serial"): every log call goes through
`LOGF()` / `LOGLN()` in `src/serial_log.h`, which compile to nothing,
`Serial.begin()` is skipped, and `esp_log_level_set("*", ESP_LOG_NONE)`
silences ESP-IDF and driver logs. Only the chip's ROM boot lines
(`ESP-ROM:esp32s3…`, 9 lines) still appear; firmware can't turn those off.
`1` restores the full log (polls, values, taps, switches, saves, `mem`).
Logging off is 12 KB less flash. An older single-server config with
`SERVER_HOST`/`SERVER_PORT` still works. It uses `config.h` if it exists. Otherwise it builds from
the example with Wi-Fi off, the footer reads `no include/config.h`, and the
compiler prints a `#warning`.

### Tasks

| Task | Core | Job |
|---|---|---|
| `poller` (one per server) | 0 (with Wi-Fi) | **Only the server on screen is polled** (user, 2026-11-08): the other tasks sleep. Every `POLL_MS`: GET `/metrics` (stream-parse), plus `/health` / `/v1/models` when due. Build a `Sample`, run `derive`, push rings, publish a `View` snapshot under a mutex. Switching servers (`poller::setActive()`) calls `Deriver::onResume()` on the new one, which keeps its graphs, TG max and avg (so those cover the time it was on screen), leaves a one-poll gap in the graphs, clears the 30 s window so no rate spans the pause, and keeps the last sample to catch a restart meanwhile; then wakes its task, whose first poll waits `SWITCH_POLL_DELAY_MS` (150 ms) so it doesn't overlap the full-screen redraw the switch causes (both burst into PSRAM; user request, 2026-11-08). A server that went down while off screen shows DOWN only once you switch to it. |
| `ui` (Arduino `loop`) | 1 | Poll touch (~30 Hz), copy the `View` under the mutex, render the page into the back grid, diff-blit, drive the backlight, save page/server 9 s after a switch, print the `mem` line every 10 s. |

The UI only reads published snapshots. The poller never draws.

### Cores (documented 2026-11-08)

Network work stays on core 0, screen and touch on core 1, so a slow or dead
server can't freeze the screen and a full redraw can't delay a poll.

| | Core 0: network | Core 1: screen |
|---|---|---|
| Tasks | ESP-IDF's Wi-Fi driver and lwIP TCP/IP task (pinned to core 0 by the core's sdkconfig: `ESP_WIFI_TASK_PINNED_TO_CORE_0`, `LWIP_TCPIP_TASK_AFFINITY_CPU0`), esp_timer; the poller tasks (`xTaskCreatePinnedToCore(…, 0)`, priority 1, 10 KB stack each) | Arduino's `loopTask` running `setup()` / `loop()` (`ARDUINO_RUNNING_CORE=1`, 8 KB stack) |
| Interrupts | Wi-Fi | LCD + GDMA: the bounce-buffer refills run here, because `panel::begin()` (which allocates them) is called from `setup()` on core 1 |

**Handoff between the cores** (all in `poller.cpp`):
- each server's `Slot` has a mutex; the poller holds it to store results,
  the UI holds it only to copy a `View` (`poller::snapshot()`), then draws
  from the copy;
- a per-server generation counter (atomic) goes up after every poll; the UI
  redraws when the shown server's counter changes, and once a second for
  the clock;
- the only call the other way is `poller::setActive()` on a server switch:
  it runs `Deriver::onResume()` under the lock and wakes that task with a
  task notification.

**Shared by both cores, so where they can still affect each other:**
- **flash:** any flash write (NVS) suspends the cache on both cores and holds
  off the non-IRAM-safe LCD/GDMA interrupts (bring-up §2.10). Hence
  Wi-Fi before the panel at boot and the 9 s delayed page/server save;
- **PSRAM:** lwIP buffers (`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`, core 0), the
  framebuffer writes (core 1) and the bounce refills (core 1 ISR) share its
  bandwidth (bring-up §2.7, §2.9). Hence 40-line bounce buffers and the
  150 ms delay before the first poll after a switch.

**Load: estimated, not measured.** Core 0 is mostly waiting on the network
(a dgx042 poll is ~60 ms per 1 s refresh, mostly I/O; parsing 22 KB is a few
ms of CPU), and only the server on screen is polled, so more servers don't
add load. Core 1 draws a few cells per second (a full repaint is 28 ms); its
steady load is likely the bounce refills, ~500 × 38 KB PSRAM copies a second
in the LCD ISR, guessed at 10–20 %. So the cores probably aren't evenly
loaded, but neither should be near full; the split is for isolation, not
balance. **To measure** (deferred by the user, 2026-11-08): the core has
FreeRTOS run-time stats on (`CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS=y`,
esp_timer clock), so a `cpu` line next to `mem` can report each core's busy
share from its idle task's run-time counter over 10 s
(`xTaskGetIdleTaskHandleForCore()` + `ulTaskGetRunTimeCounter()`). Capture
idle, while switching servers, and with dick6000's 67 KB `/metrics`.

**Memory:** each server's `Slot` (config, `Deriver` with the 15-sample
window and three rings, an 8 KB JSON buffer, `Sample`, `View` for the log)
is allocated once in `poller::begin()`; it's over the 4 KB
`SPIRAM_MALLOC_ALWAYSINTERNAL` threshold, so the heap puts it in PSRAM. The
poller stacks are internal RAM. The grids are 2 × 48 × 20 × 5 B ≈ 10 KB.
There's no heap allocation in steady state, so a 24 h soak should show flat
free heap (reference numbers: bring-up §1).

### Layout

```
platformio.ini            env:board, env:diag (archived diagnostics), env:native (host tests)
include/board_pins.h      pin map
include/config.example.h  (M3) Wi-Fi + server; copy to config.h (gitignored)
src/main.cpp
src/hw/       panel.cpp (ST7701 + RGB bus)  backlight.cpp  touch_gt911.cpp
              screen.cpp (diff + band blit to the PSRAM framebuffer)
src/gfx/      grid.cpp  raster.cpp  font.cpp  font_ter10x20.h (generated)
              theme.cpp  platform.h (FAST_DATA / FAST_CODE)
src/net/      (M3) wifi.cpp  http_get.cpp  poller.cpp  agents.cpp
src/metrics/  (M3–M4) prom.cpp  health_prom.cpp  tf_health.cpp  sample.h  derive.cpp  ring.h
src/ui/       view.h  fmt.cpp  widgets.cpp  chrome.cpp  alerts.cpp  page_overview.cpp
              page_graphs.cpp  page_agents.cpp  page_keys.cpp  page_models.cpp
              page_health.cpp  sign.cpp  demo_view.cpp
src/tile/     (tiled interface, §7.7) canvas.cpp (AA primitives)  scene.cpp (display list +
              dirty-rectangle presenter)  ui.cpp (layout, panes, status bar, launcher,
              motion)  kit.cpp (shared cards, buttons, pagers)  page_data.cpp (Graphs,
              Health)  page_agents.cpp  page_bridge.cpp (Keys, Ask, Models)
              page_settings.cpp  pages.h (hit tests)  assets.h (generated fonts + icons)
test/fixtures/tensorfold-1.1.8-idle/  metrics.txt health.json v1_models.json
test/fixtures/tensorfold-2026-11-03-idle/  (same files, later build, §4.1)
test/fixtures/tensorfold-2026-11-08-idle/  health.json (2.7 KB /health, §4.1)
test/test_render/ (golden page dumps)  test/test_fmt/   (PlatformIO native, Unity)
tools/font/mkfont.py  tools/update_golden.py  tools/display-diag/  tools/capture.sh (M3)
tools/themes/import_btop.py  (themes + fixed BRAND / STATE_* colours)
tools/render/screens.py  (README screenshots)  tools/render/social_preview.sh  (social preview, ffmpeg)
third_party/terminus/  ter-u20n.bdf ter-u20b.bdf OFL.TXT
third_party/dejavu/    DejaVuSansMono(-Bold).ttf LICENSE (tiled interface)
tools/tile/  mkassets.py (fonts + icons)  render_tile.cpp  preview.py  facts.json
tools/render/demo_pages.h  (demo agents, models, prompts, keypads for both renderers)
test/test_tile/  (tiled interface: pixels, dirty redraw, motion, touch, page hit tests)
```

- `ui/widgets` holds the §7 visual language: the closed `├─┤ title ├──┤`
  frame with an optional right-hand label, `│ … │` rows, the 2× hero, bars, 1- and 2-row
  sparklines, the stream table and braille graphs. Pages only compose
  widgets.
- `metrics/`, `gfx/grid` and `ui/` compile without Arduino headers, so they
  can be tested on the host.
- `test_render` renders each page to a 48×20 text dump and compares it with
  a golden file, so layout regressions show up without hardware.
- `tools/capture.sh host:port N` curls `/metrics`, `/health` and
  `/v1/models` N times, 2 s apart, into a new fixture directory. That gives
  the derive tests real sequences.

---

## 11. Milestones

| # | Deliverable | Done when |
|---|---|---|
| M0 | Hardware sanity | Factory demo shows UI, touch responds (data cable) |
| M1 ✅ 2026-11-01 | Skeleton | `platformio.ini` pinned; colour bars show **R/G/B in the right places**; backlight PWM works; touch dot follows the finger; serial log at 115200 |
| M2 ✅ 2026-11-01 | Renderer | Font + widgets; static §7.1 / §7.2 on the panel in both themes; tap/hold gestures; host golden tests. Full-page repaint ~28 ms (PSRAM-bound, §6), incremental < 1 ms |
| M3 ✅ 2026-11-01 | Data in | Wi-Fi + SNTP; streaming HTTP; parser passes native tests on the idle fixture; engine identification passes tests for TensorFold (real fixture), vLLM (synthetic `/metrics`) and UNKNOWN (an HTML page, an empty body, another exporter); serial prints parsed samples from dgx042. *Differences:* the load behaviour was checked from the live serial log, not a saved load fixture; the vLLM `/version` confirmation is deferred with vLLM support |
| M3a | TensorFold exports (in the TensorFold repo) | Appendix A metrics live on dgx042; a load capture with ≥ 2 concurrent requests saved as `test/fixtures/tensorfold-<ver>-load/` |
| M4 ✅ 2026-11-01 | Derive | Rates, window, rings, restart detection, prefill detection; native tests on sequences built from the real capture (rates, idle, restart, stale/down/no-wifi, not-an-engine, prefill), plus the live load test |
| M5 (in progress) | Live UI | Both pages fed by real data; tap/hold work; every §8 state reachable (pull Wi-Fi, stop the server) |
| M6 | Hardening | NVS persistence; backoff; 24 h soak with flat heap and no stuck states |

---

## 12. Decisions & open questions

**Decided (2026-12-13)**
- **Live activity + throughput-totals Overview (superseded 2026-12-16):**
  PR #15 restored the upstream Overview (Throughput / Streams / Averages);
  the Today / Since-boot totals and their NTP day rollover were then removed
  as dead code. `docs/plans/2026-12-13-live-activity-and-throughput-design.md`
  is historical.
- **Stuck defined strictly from token progress (`STUCK_AFTER_S`, default
  60 s, 0 = off):** never from GPU utilization (hung local engines on DGX
  Spark can report ~95% GPU util while power drops to 16–27 W). `View::gpu_power_w`
  leaves a zero-dependency optional hook so future GPU power telemetry can
  annotate the `STUCK` sub-line (e.g. `no tok 1m14s · 22W`).

**Decided (2026-11-01)**
- v1 started with one TensorFold server (dgx042); vLLM (dick6000) and
  multiple servers were added the same day.
- Overview layout follows the sketch: a header with clock / server name /
  signal, a server rule with state, Throughput with a 2× TG hero, Cache,
  Streams table and Averages, closed into one btop-style frame (§7).
  EngineMetrics supplies the metric vocabulary and colours, not the
  layout.
- Decode and prefill always use distinct colours.
- Unavailable values read `no data` (rules in §5), never `—` or a hidden
  column.
- The monitor confirms that the server is TensorFold or vLLM (§4.3),
  spells out which one on screen, and treats anything else as UNKNOWN.
- TensorFold's exports will be extended (Appendix A) to fill the Streams
  table and cache-hit. Deferred for now: those values read `no data`.
- Config: compile-time `config.h`.
- Renderer: custom char grid on Arduino_GFX, no LVGL.
- Density: 48 × 20 cells of 10 × 24 px (Terminus 10 × 20 + 4 px leading; was 48 × 24 until the user asked for more line spacing).
- Orientation: native (rotation 0).
- **90° rotation: on hold (user, 2026-11-08)** for a possible performance
  hit. Wanted: `SCREEN_ROTATION` in `config.h` only (not in Settings), `0`
  = USB-C on the right (today), `90` = USB-C at the bottom with the screen
  facing the user; `180`/`270` would cost a few lines more. It has to be
  software: the ST7701 on the RGB bus can only mirror, and Arduino_GFX's
  rotation only applies to its own drawing calls, which the renderer
  bypasses. Planned shape:
  - `screen::present()` walks cell columns instead of cell rows when
    rotated: each cell is rasterised as now, transposed into a 480 × 10
    band in internal SRAM (10 × 24 temp), and a column becomes 10 full,
    sequential framebuffer lines, so PSRAM writes stay long like today.
  - Touch: one transform in `pollTouch()` (`lx = 479 − py`, `ly = px`
    for USB-C at the bottom, derived on paper, not verified). The 48 × 20
    grid is square, so no page layout changes.
  - Rotation is compile-time, so a `0` build is unchanged.
  - Estimated cost at `90`: ~1–2 µs per cell for the transpose (~1–2 ms on
    the 28 ms full repaint), and partial updates split into more, shorter
    PSRAM writes (an 8-digit number: 80 × 48 B instead of 24 × 160 B).
  - **Why on hold:** PSRAM is shared by the framebuffer, the LCD bounce
    refills and Wi-Fi, and the extra write bursts could bring back the
    §2.9 glitches with two servers (bring-up notes). If resumed: log
    redraw time per present, compare `0` and `90`, and soak with both
    servers polling.
- **Header shows the server's name** (`dgx042`), not the monitor's IP.
- **PP on both engines:** no live prefill rate. The PP row shows `PP last
  <rate>` plus `prefilling Ns` while a prefill runs, and the PP
  sparkline/graph plots per-request prefill speed (§5, §7). The user chose
  this for TensorFold, over keeping Δprompt/Δt and over a per-request-only
  display. It was extended to vLLM when dick6000 was added, because vLLM
  also counts prompt tokens only when a prefill completes.
- **Throughput row 9 is `TG avg · max`**, both since start (§5). The
  engine-time `eng` rate is off the screen (user: "eng is kind of
  confusing"); it's still in the serial log.
- **Clock is 12-hour** (`2:47:33 PM`).
- **No SD card (2026-11-01):** the microSD slot (SPI: CS 42, MOSI 47,
  SCK 48, MISO 41) shares MOSI/SCK with the ST7701 init bus, and the board
  guide reports it as finicky. The user decided to leave it out as
  unreliable, so config stays in `config.h` and Settings stay in NVS.
- **btop boxes + btop themes + Settings (2026-11-01):** separate rounded
  boxes with notched titles instead of `├─┤` dividers; all 42 btop themes
  (btop's Default renamed SYSTEM-D and made the default; EngineMetrics
  palette removed); a Settings screen (bottom-left `≡`) for theme and
  refresh rate.
- **Header (user, 2026-11-01):** Wi-Fi bars pinned top-right; server
  name + IP on their own line with the state right-justified; engine +
  model on their own line, so the full model name fits.
- **Multiple servers (2026-11-01):** up to 4 in `SERVERS`, one poller task
  each, left/right thirds to switch, `‹ n/N ›` in the footer.
- **Poll only the server on screen (user, 2026-11-08):** so adding servers
  (dick6000 back, up to 4) adds no background traffic, PSRAM load or
  glitch risk (§2.9 of the bring-up notes). The user chose to keep each
  server's history across a switch (graphs with a gap, TG max/avg kept)
  over starting fresh or slow-polling the others. Trade-offs accepted:
  `CONNECTING` and no live rates for a poll or two after a switch, and a
  server that goes down off screen shows DOWN only when you switch to it.
  Down servers retry at 2, 4 s, then every 9 s (was up to 30 s).
  Approved as a change to the frozen metrics' meaning (TG max/avg now
  "while on screen").

**Answered by the 2026-11-01 load test** (live serial log, single requests
of up to a 127K-token prompt)
1. **In-flight tokens: yes, continuous.** While decoding, TG live read a
   steady 50–61 tok/s with no double count. The poll where a request
   finishes reads lower (34–45 tok/s), one dip per request. That's
   acceptable for now.
2. **`prompt_tokens_total` increments when the request finishes**, not at
   prefill end. During a ~36 s prefill it stayed flat, then jumped by
   ~127K in one poll, so Δprompt/Δt read 0 and then 63K tok/s. That led to
   the TensorFold PP decision above. PP eng from the same poll gives the
   real prefill speed: 3,354 tok/s.
3. **Partly answered.** KV drops to 0.0% the poll a request finishes, so a
   stream with non-zero KV is serving a request, not just holding cache.
   Not yet seen: several requests in flight at once.
5. **`dgx042.lan` resolves** from the ESP32 via the router's DNS. Polls
   take 16–50 ms on Wi-Fi (114 ms worst seen) at −31 to −46 dBm.

**Still open**
3. With several requests in flight, how many `kv_cache_usage_perc{stream=…}`
   series appear?
4. Do `kv_cache_usage_ratio{pool=…}` and `kv_cache_usage_perc{stream=…}`
   differ under load? The monitor currently shows KV = max of the pool
   series. Capture with `tools/capture.sh dgx042:40000 30 <name>` during
   concurrent requests.
6. Implement Appendix A in TensorFold (M3a), including A.4. Item 4 can be
   settled from the TensorFold source.
7. **PP on servers that don't report cache hits** (TensorFold 1.1.8, and vLLM
   without `request_prefill_kv_computed_tokens`): PP last still counts
   cached prompt tokens, so it reads high when the prompt cache is reused.
   No fix from the counters alone. Options if needed: 1.1.8's
   `/health.live.prefill_tokens_per_second` (engine-computed; only seen
   idle, unverified under load, and needs `/health` every poll during a
   prefill), or KV growth during a prefill (approximate at 1 s polls).
   Neither server in use on 2026-11-03 is affected.

---

## Appendix A. TensorFold export contract

These additions go to TensorFold's `/metrics`. Names follow the existing
vLLM-style naming under `tensorfold:`. Each one needs `# HELP` / `# TYPE`
lines like the rest.

### A.1 Per-stream (fills the Streams table)

Emit these for **every** stream slot `0 … max_batch_size − 1` on every
scrape, idle slots included, so the table has stable rows. Use the same
`stream="n"` label values as `kv_cache_usage_perc`.

| Metric | Type | Value | When the slot is idle |
|---|---|---|---|
| `tensorfold:stream_state{stream="n",state="…"}` | gauge | `1`, one line per slot carrying its **current** state: `idle`, `prefilling`, `decoding` (`paused` if TensorFold has it) | `state="idle"` |
| `tensorfold:stream_generation_tokens{stream="n"}` | gauge | tokens generated so far by the current request | `0` |
| `tensorfold:stream_ttft_seconds{stream="n"}` | gauge | TTFT of the current request; `NaN` until its first token | `NaN` |
| `tensorfold:stream_request_start_seconds{stream="n"}` | gauge | Unix time (s, float) when the current request entered the slot | `0` |

The device derives per-stream TG as Δ`stream_generation_tokens` / Δt for as
long as `stream_request_start_seconds` stays the same. A changed start time
means a new request, so that poll's TG reads `no data`. The device never
needs per-stream counters that survive across requests.

Example (one prefilling slot, one decoding, two idle):

```
# HELP tensorfold:stream_state Current state of a stream slot (value is always 1).
# TYPE tensorfold:stream_state gauge
tensorfold:stream_state{stream="0",state="decoding"} 1
tensorfold:stream_state{stream="1",state="prefilling"} 1
tensorfold:stream_state{stream="2",state="idle"} 1
tensorfold:stream_state{stream="3",state="idle"} 1
# HELP tensorfold:stream_generation_tokens Tokens generated by the slot's current request.
# TYPE tensorfold:stream_generation_tokens gauge
tensorfold:stream_generation_tokens{stream="0"} 1874
tensorfold:stream_generation_tokens{stream="1"} 0
tensorfold:stream_generation_tokens{stream="2"} 0
tensorfold:stream_generation_tokens{stream="3"} 0
# HELP tensorfold:stream_ttft_seconds Time to first token of the slot's current request; NaN before the first token.
# TYPE tensorfold:stream_ttft_seconds gauge
tensorfold:stream_ttft_seconds{stream="0"} 1.214
tensorfold:stream_ttft_seconds{stream="1"} NaN
tensorfold:stream_ttft_seconds{stream="2"} NaN
tensorfold:stream_ttft_seconds{stream="3"} NaN
# HELP tensorfold:stream_request_start_seconds Unix time the slot's current request started; 0 when idle.
# TYPE tensorfold:stream_request_start_seconds gauge
tensorfold:stream_request_start_seconds{stream="0"} 1793630811.42
tensorfold:stream_request_start_seconds{stream="1"} 1793630839.07
tensorfold:stream_request_start_seconds{stream="2"} 0
tensorfold:stream_request_start_seconds{stream="3"} 0
```

### A.2 Cache-hit (fills Averages)

| Metric | Type | Value |
|---|---|---|
| `tensorfold:prompt_tokens_cached_total` | counter | prompt tokens served from the prefix/KV cache instead of being computed. Same name and meaning as vLLM's `vllm:prompt_tokens_cached_total` |

`cache-hit = prompt_tokens_cached_total / prompt_tokens_total` (cumulative).
It reads `no data` until this counter exists.

### A.3 Budget and compatibility

- Adds 4 × slots + 1 lines: 17 for 4 slots, under 1.5 KB with HELP/TYPE.
- Purely additive. Existing names are unchanged, so EngineMetrics and
  anything else scraping TensorFold keep working.
- The monitor reads `version` from `/health`. Bump it with this change so
  the boot screen shows which build is running.

### A.4 Live prefill progress (optional, makes PP live possible)

| Metric | Type | Value |
|---|---|---|
| `tensorfold:prompt_tokens_prefilled_total` | counter | prompt tokens prefilled so far, **incremented as prefill chunks complete** (not at request end) |

With it, the monitor can show a true live PP rate (Δ/Δt), as on vLLM,
instead of `prefilling Ns` (§12, load test Q2). Until then, PP on TensorFold
is per request.
