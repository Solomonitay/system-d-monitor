# SYSTEM-D Monitor

![SYSTEM-D](docs/images/system-d-logo.jpeg)

SYSTEM-D is a 4″ touchscreen desk dashboard for your LLM inference servers. It shows live
decode and prefill speed, KV cache, queues, streams, TTFT and speculative-decoding
acceptance for **vLLM** and **TensorFold**, in a terminal-style look, on an
inexpensive ESP32-S3 display board.

Inspired by [btop](https://github.com/aristocratos/btop),
[EngineMetrics](https://github.com/0rand/EngineMetrics) and
[nv-monitor](https://github.com/wentbackward/nv-monitor). The colour themes
are btop's. See [Credits](#credits).

<p>
  <img src="docs/images/dock-front.jpeg" width="56%" alt="SYSTEM-D Monitor on its 3D-printed desk dock, showing a TensorFold server's throughput, streams and averages">
  <img src="docs/images/dock-side.jpeg" width="42%" alt="Side view of the board tilted back on the 3D-printed dock">
</p>

<sub>The board on its 3D-printed dock. Get it on [MakerWorld](https://makerworld.com/en/models/3580337-dock-for-esp32-4-inch-touch-screen-guition-esp32#profileId-4099538).</sub>

![SYSTEM-D Monitor running on the board: switching pages, opening Settings and changing theme](docs/images/demo.gif)

![Overview](docs/images/overview.png) ![Graphs](docs/images/graphs.png) ![Health](docs/images/health.png)

- **No server-side setup.** The board polls each engine's own `/metrics`
  endpoint over Wi-Fi every few seconds and works out rates itself. Nothing
  to install on the GPU box, no Prometheus, no cloud.
- **vLLM and TensorFold**, detected automatically, **up to 4 servers**; tap
  left or right to switch between them.
- **48 colour themes**: 42 from [btop](https://github.com/aristocratos/btop)
  and 6 original ones made for this screen (`dark-cockpit`, `cyanotype`,
  `bench-scope`, `drafting-film` for daylight, `night-watch` for a dark room,
  `okabe-ito` for colour-blind viewers), in their own "Original themes"
  section of the Settings menu. The originals light the header box
  while the model is busy, and turn `STUCK` / `STALE` / `DOWN` and the alert
  band into filled badges, so a stuck model reads at a glance. The default, **SYSTEM-D**, is btop's own
  Default palette.
- **Honest numbers:** anything not exported, not received yet, or not
  measurable reads `no data`, never a made-up 0.

![Themes](docs/images/themes.png)

<sub>Screenshots are rendered from the firmware's own drawing code with demo data (`tools/render/screens.py`).</sub>

---

## Changelog

**Unreleased (local additions) - 2026-12-13**

- **MODELS page** (after `KEYS`): serving/switching status banner, active-agents strip (with honest `no data`), loaded/working counts, 4 readable model cards per page with status pills and armed-card highlight for two-tap load/unload
- **AGENTS page readability pass:** risky `!` tile badge, calmer `DONE` tile names, bold confirmation prompts, clipped detail header, and honest `no data` on empty detail
- **Polling & security fixes:** immediate fetch on page entry/wake, unfiltered background `/agents` snapshot for `MODELS`, clear arms on sleep, and unsigned `403` bridge replies never show their body (`bridge: wrong token`)
- Clock sync every hour by default (`NTP_SYNC_H 1`, was 12)
- When the agents bridge refuses a request as "clock off", the screen asks for an NTP sync at once (at most once a minute, still sent in the gap after a poll) and shows how far its clock is from the bridge's (`bridge: clock off +42s`)
- If that NTP query gets no answer, the clock is set from the bridge's own time, taken only from a reply whose MAC verifies

**v0.1.8 - 2026-11-15**

- Clock sync never overlaps a metrics request: the NTP query is sent in the gap after a poll
- `NTP_SERVERS` and `NTP_SYNC_H` in `config.h` (defaults: `pool.ntp.org`, `time.cloudflare.com`, every 12 hours); use a local NTP server on a network without internet
- If NTP doesn't answer, retry after 1 minute, doubling up to 1 hour
- Comments on `CONNECT_MS` and `READ_MS` in `config.h`

All releases: [`CHANGELOG.md`](CHANGELOG.md)

---

## What you need

| | |
|---|---|
| **Board** | **Guition ESP32-S3-4848S040** (also listed as "JCZN" / "ESP32-4848S040" / "4 inch 86 box smart display"): ESP32-S3-WROOM-1 **N16R8** (16 MB flash, 8 MB PSRAM), 480×480 ST7701 IPS panel, GT911 touch. The variants with or without relays and the bottom shell all work. The one used here was bought on **AliExpress** for about **CA$37**: search for "ESP32-S3 4.0 Inch Smart Display Development Board" or "ESP32-4848S040" |
| **Cable** | USB-C **data** cable (a charge-only cable won't show up as a serial port) |
| **Power** | 5 V USB, about **210 mA (≈ 1 W)** measured while running this firmware on Wi-Fi. Any USB port or phone charger will do; Wi-Fi bursts briefly draw more, so avoid weak hubs |
| **Dock** (optional) | 3D-printed desk stand that holds the board tilted back, on [MakerWorld](https://makerworld.com/en/models/3580337-dock-for-esp32-4-inch-touch-screen-guition-esp32#profileId-4099538) |
| **Computer** | macOS, Linux or Windows, with Python 3.9+ for PlatformIO |
| **Wi-Fi** | a **2.4 GHz** network (the ESP32-S3 has no 5 GHz radio) on the same LAN as your servers |
| **Servers** | vLLM (V1 metrics; tested with 0.33) or TensorFold (tested with 1.1.8 and a later build that exports `tensorfold_health:*`), reachable over plain HTTP (no auth, or a bearer token via `API_TOKEN`) |

![The board running SYSTEM-D Monitor, powered through a USB meter reading 5.1 V, 0.21 A, 1.07 W](docs/images/photo.jpg)

The board connects through a CH340 USB-serial chip. macOS and Linux have the
driver built in. On Windows, install the
[CH340 driver](https://www.wch-ic.com/downloads/CH341SER_EXE.html) if no COM
port appears.

## Quick start

> **Using an AI coding agent?** Point it at [`SKILL.md`](SKILL.md): it walks
> the agent through the config, build, flash and checks below.

**1. Install PlatformIO Core** (any one of these):

```sh
pipx install platformio     # or: uv tool install platformio   /   pip install platformio
```

Or install the PlatformIO extension for VS Code.

**2. Get the code:**

```sh
git clone https://github.com/dicksondickson/system-d-monitor.git
cd system-d-monitor
```

**3. Configure.** Copy the template. Your copy is gitignored, so your Wi-Fi
password never gets committed.

```sh
cp include/config.example.h include/config.h
```

Then edit `include/config.h`:

```cpp
#define WIFI_SSID   "your-2.4GHz-network"
#define WIFI_PASS   "your-password"
#define TZ_POSIX    "PST8PDT,M3.2.0,M11.1.0"   // your timezone as a POSIX TZ string
#define HOSTNAME    "system-d-monitor"         // optional: the board's name on your network

#define SERVERS {                                                          \
    {nullptr, "gpu-box.lan", 8000},    /* vLLM */                          \
    {"dgx",   "192.168.1.60", 40000},  /* TensorFold, with a custom label */ \
}
```

- Optional settings further down `config.h`: `ROTATE_S`, `POLL_MS`,
  `CONNECT_MS`, `READ_MS`, `HTTP_MAX_MS`, `JSON_BUF_BYTES`, `API_TOKEN`
  (optional bearer token), `STUCK_AFTER_S` (default 60 s; 0 = off),
  `BRIGHTNESS_PCT` and `SERIAL_LOG` (0 = silent, the default;
  1 = serial log for troubleshooting).
- The header clock is set over NTP: `NTP_SERVERS` (default `pool.ntp.org`,
  then `time.cloudflare.com`) every `NTP_SYNC_H` hours (default 1). On a
  network without internet, put a local NTP server there. With the agents
  bridge in use, a "clock off" refusal from it triggers a sync at once, and
  the bridge's own signed time is the fallback when NTP does not answer.
- Each entry in `SERVERS` is `{label, host, port}`, and there can be 1–4.
  A `nullptr` label shows the host up to its first dot.
- **Optional GPU & machine health (`nv-monitor`):** append
  `health_host, health_port, health_token` to any `SERVERS` entry to poll
  [`nv-monitor`](https://github.com/wentbackward/nv-monitor)'s Prometheus
  `/metrics` endpoint (default port `9101`, optional Bearer token). Leave
  `health_host` omitted or empty (`""` / `nullptr`) to keep health off (shows
  nothing). See [GPU & machine health (optional)](#gpu--machine-health-optional).
- Use a host name your router's DNS resolves (`gpu-box.lan`) or an IP
  address. The ESP32 has no DNS search domain, so a bare `gpu-box` won't
  resolve.
- `HOSTNAME` (optional, default `system-d-monitor`) is the name the board
  gives your router. Many routers then resolve it, e.g. `system-d-monitor.lan`.
  Up to 31 letters, digits or hyphens; anything else fails the build.
- **Time zone:** the last line of `/usr/share/zoneinfo/<Area>/<City>` on
  macOS or Linux, or see this
  [list of POSIX TZ strings](https://github.com/nayarsystems/posix_tz_db/blob/master/zones.csv).
  For example, `Europe/London` is `GMT0BST,M3.5.0/1,M10.5.0`.

**4. Build and flash.** Plug the board in, then:

```sh
pio run -t upload           # builds, finds the serial port, flashes (~30 s)
pio device monitor          # optional: serial log at 115200 (needs SERIAL_LOG 1)
```

If it picks the wrong port, add `--upload-port <port>` (and `-p <port>` for
the monitor). Typical port names:

- macOS: `/dev/cu.usbserial-*`
- Linux: `/dev/ttyUSB0` (add yourself to the `dialout` group)
- Windows: `COM3`

**5. Done.** The board joins your Wi-Fi and starts polling. The firmware is
silent on serial by default. For troubleshooting, set `#define SERIAL_LOG 1`
in `config.h` and flash again; the serial log then shows every poll, taps,
server switches and a `mem` line every 10 s:

```
[gpu-box] /metrics    ok, 67420 B, 198 ms, vLLM, 511 lines (19 used)
[gpu-box]   tg 52.6 (eng 61.0) pp last 3354.0 run 1 wait 0 kv 12.0% ttft 2.48s mtp 60.5% rssi -40 dBm
```

Without an `include/config.h`, the firmware still builds (from the template,
with Wi-Fi off) and shows `NO WIFI` with `no include/config.h`.

## Using it

| Touch | Does |
|---|---|
| tap the **left / right third** | previous / next server (the footer shows which, e.g. `1/2`) |
| tap the **centre** | overview → graphs → health *(when configured)* → overview |
| tap the **bottom-left corner** (`≡`) | **Settings**: refresh rate (1, 2, 3, 5, 10 or 30 s), screen brightness (60–100 %), interface (classic or tiled, see below) and theme. The themes are in two sections: **Original themes** (this fork's own) and **btop themes** (SYSTEM-D and btop's); `‹` / `›` page through them. Tap a theme to apply it; `done` returns |
| tap **HOME** (bottom row, right of the `≡`; Agents, Keys, Ask, Models) | straight back to Overview. Graphs and Health: tap `SYSTEM-D` top-left. Not shown where a `BACK` bar fills the bottom row |
| **hold about 1 s**, then lift | back to Overview, from any page |
| **hold 3 s** anywhere | screen off (the board keeps polling in the background) |
| tap while off | screen back on |

Theme, refresh rate, brightness, page and server survive a reboot (all are
saved 9 s after the last change). Hold a finger on the screen at power-on or
reset to clear saved settings and return to `config.h`. `ROTATE_S` in
`config.h` auto-advances between servers.

Only the server on screen is polled; the others wait, so more servers don't
add network load. Switching to one polls it at once: it shows `CONNECTING`
for a moment, its graphs keep their history (with a gap for the time it was
off screen), and live rates return within a poll or two. TG avg / max cover
the time it was on screen. A server that's down is retried every 9 s at most.

![Settings](docs/images/settings.png)

### Tiled interface (prototype)

Settings → **Interface** → `tiled` swaps the Overview for a tiled dashboard
in the spirit of a tiling Wayland desktop: a slim status bar and three
rounded panes with anti-aliased text and icons, a launcher overlay, and
short animations that mean something. Every page has a tiled version
(Graphs, Health, Agents, Models, Keys, Ask, Settings); they do what the
classic pages do, with the same two-tap confirmations. It takes its colours
from the theme in use.

| Normal | Request stuck | Launcher |
|---|---|---|
| ![tiled](docs/images/tiled/normal.png) | ![tiled, stuck](docs/images/tiled/stuck.png) | ![tiled launcher](docs/images/tiled/launcher.png) |

| Agents | Agent detail | Models |
|---|---|---|
| ![tiled agents](docs/images/tiled/page-agents.png) | ![tiled agent detail](docs/images/tiled/page-agents-detail.png) | ![tiled models](docs/images/tiled/page-models.png) |

| Health, stuck | Keys | Settings |
|---|---|---|
| ![tiled health](docs/images/tiled/page-health-stuck.png) | ![tiled keys](docs/images/tiled/page-keys.png) | ![tiled settings](docs/images/tiled/page-settings.png) |

| Touch (tiled) | Does |
|---|---|
| tap a **pane** | focus it full-size (more detail); tap again or swipe down to go back |
| tap **▦** (top-left), **swipe up**, or **hold 1 s** and lift | launcher: Home, Graphs, Health, Agents, Models, Keys, Ask, Settings, Classic, Sleep, theme ‹ ›, brightness ‹ › (on every page) |
| tap **⌂** (next to ▦, on every page) | back to the dashboard |
| tap the **need-you chip** in the status bar | Agents |
| **swipe left / right**, or tap a numbered chip | another server (with one server: previous / next page) |
| **hold 3 s** | screen off, as everywhere |

- **Activity** (top): tok/s in large figures while decoding, otherwise the
  state word (`IDLE`, `PREFILL`, `QUEUED`, `STUCK`, `DOWN` …). The row of
  pills under it is the *token flow*: it moves while tokens are produced,
  faster when decoding is faster, and **stops dead when a request is stuck**.
- **Model** (bottom left): the model, the streams in use, and the agents,
  the ones that need you first.
- **GPU** (bottom right): temperature gauge, power, utilisation; with no
  health exporter it shows throughput and a KV-cache gauge instead.
- **Stuck, stale and down are loud:** the whole status bar becomes an orange
  (stuck, stale) or red (down, no Wi-Fi) band with the reason, and the
  activity pane's frame thickens and pulses twice. The band stays across
  every page.
- **Pages:** Graphs (three chart cards with now / avg / max / min), Health
  (a verdict strip, a GPU card with a temperature gauge, a machine card),
  Agents (a 4 × 4 grid of creatures with filled state bars; blocked and
  question tiles get a thick frame; tap one for its text and its answer
  buttons, two taps to send), Models (rows with state pills, a swap ladder),
  Keys and Ask (big keys, two taps where the bridge asks for it) and
  Settings (steppers, `classic | tiled`, and the themes drawn in their own
  colours).

The prototype's limits, measurements and what is left to build:
[`docs/plans/2026-12-20-tiled-interface-design.md`](docs/plans/2026-12-20-tiled-interface-design.md).

## Terminal mirror

`tools/mirror` shows the same dashboard in a Mac or Linux terminal, from live data, refreshed every 2 s. It
is built from the firmware's own parser, derive code and page drawing (the code `pio test -e native` already
builds), so the 48×20 grid and the theme colours (24-bit ANSI) match the board. Read-only: it only GETs the
metrics endpoints, the nv-monitor health endpoint and the bridge's `/agents` and `/keys`, and never sends a tap.

```sh
pio run -e mirror && .pio/build/mirror/program        # q quits; 1-5 or ←/→ switch pages
```

- **Source:** `100.88.219.66:30002` (the Spark shim's Tailscale address, so it works away from home; at home
  `--host spark:30002` works too). Change it with `--host H[:PORT]` or `SDM_HOST`. Other flags: `--name`,
  `--theme NAME`, `--poll SECONDS`, `--page N`, `--once` (print one plain-text frame and exit).
- **Pages:** overview, graphs, health, agents, keys. Agents and keys need the bridge key: the mirror reads
  `AGENTS_TOKEN` (and `AGENTS_PORT`) from `include/config.h` (`--config PATH` or `SDM_CONFIG`) and signs
  requests exactly as the board does; the key is never printed or logged. The bridge is assumed to run on the
  metrics host (`--bridge H[:PORT]` to change). Without a key those pages say "needs bridge key".
- **GPU health:** the mirror reads the same `SERVERS` config as the firmware and, for the first server with a
  `health_host`, GETs nv-monitor's `/metrics` (`health_host:health_port`, default port 9101, optional bearer
  `health_token`) on its own cadence, backed off 10 s after 3 failures, exactly like the board. The overview
  then shows the same GPU health badge as the board, and page 3 is the board's full health page. The health
  token is never printed or logged.
- Needs a terminal of at least 48×21; a dead source shows the board's DOWN state; Ctrl-C restores the terminal.

## Terminal dashboard (Omarchy / Linux)

[`tui/`](tui/README.md) is a keyboard-driven terminal dashboard with the same information as the screen:
dashboard, streams, graphs, health, agents, models. It follows the active Omarchy theme, has every theme the
screen has, and is read-only. It links the firmware's own parser, derive code, alert rules and bridge signing,
so the two cannot disagree, and builds with `make` (no PlatformIO):

```sh
cd tui && make && make install     # ~/.local/bin/sdm-tui
sdm-tui --init                     # then put your host and ports in ~/.config/sdm-tui/config.toml
sdm-tui
```

![terminal dashboard](docs/images/tui/demo-dash.png)

## Reading the screen

| Term | Meaning |
|---|---|
| **Activity** | prominent 2× live state: `IDLE`, `GENERATING`, `PREFILLING`, `QUEUED`, or `STUCK` (requests running with no token progress for `STUCK_AFTER_S` seconds, shown in the warning colour) |
| **Today / Since boot** | tokens generated and requests finished observed by the monitor: **Today** resets at local midnight using the NTP clock; if the clock isn't set yet, it shows **Since boot** |
| **TG** / **PP** | decode (token generation) / prefill (prompt processing), in tokens per second. Always shown in two different colours |
| **live** | tokens the server produced per real second, summed over every request running at once: throughput as seen from outside. Updates every poll |
| **TG avg / max** | average and peak live TG since the monitor started (or the server restarted), counting only polls where it was generating and on screen |
| **PP last** | prefill speed of the most recently finished request (prompt tokens ÷ its prefill seconds). Neither engine reports prefill progress live, so there's no live PP |
| **prefilling Ns** | a request is running, no tokens have been generated yet and its KV cache is filling, so it's in prefill, N seconds so far |
| **run x/max · wait n** | requests running (out of the batch limit; TensorFold only) and queued |
| **KV** | KV-cache use right now. vLLM: the shared pool (`used/pool tok`). TensorFold: the busiest stream's share of its context window. The cache is freed when a request ends, so it reads 0 between requests |
| **KV peak** | the highest KV reading in the recent history (the last 60 polls: 60 s at a 1 s refresh, 2 min at 2 s), so you can still see how full the cache got after a request finishes |
| **Streams** | per-request slots (TensorFold). Columns read `no data` unless the server exports per-stream metrics (`SPEC.md`, Appendix A). When a request finishes, its row stays for **10 s** marked `done`, showing its final values, so you can still read it |
| **TTFT · MTP · cache-hit** | mean time to first token · speculative-decoding acceptance (accepted ÷ drafted tokens) · prompt tokens served from the prefix cache |
| **header** | `SYSTEM-D`, the date (MM-DD-YY) and time, and the board's Wi-Fi signal as braille bars `⣀⣤⣶⣿` (top right: green at 3–4 bars, orange at 2, red at 1); then server name · IP with its state, in the same colours in every theme: green `OK IDLE` / `OK BUSY` / `OK WARM`; orange `STUCK`, `CONNECTING` (just after boot or a server switch), `OK RESTART`, `STALE`; red `DOWN`, `NO WIFI`, `UNKNOWN`; blue `PAUSED · planned GPU job` when the server says it is down on purpose (an `X-SDM-Paused` header on its error reply, as `sdm-shim` sends during a `spark-lane hold` while nothing is listening on the engine port); then engine · model |
| **footer** | `≡` (settings), then `poll 2s · ok 0.4s ago`, or the problem (`timeout · retry 8s`, `dns gpu-box.lan`, `not TensorFold or vLLM`, …) |
| **no data** | not exported, not received yet, or nothing happened in the window |

## Supported servers

The board polls these endpoints. Nothing needs enabling on the server; they
just have to be reachable on the LAN over plain HTTP (set `API_TOKEN` in
`config.h` if they expect a bearer token).

| | vLLM | TensorFold |
|---|---|---|
| metrics | `GET /metrics` (`vllm:*`, V1 names) | `GET /metrics` (`tensorfold:*`, vLLM-style names) |
| identity | `GET /version` | `Server: TensorFold` header, `GET /health` (`version`, or `backend: "tensorfold"`) |
| model | `GET /v1/models` | `GET /v1/models` |

The engine is identified by its metric prefix. A server that is neither
shows `UNKNOWN · not TensorFold or vLLM`. [`SPEC.md`](SPEC.md) §4–5 lists
the exact metrics read and the formula behind every number. If your server's
output looks different, `tools/capture.sh host:port N name` saves its
responses as a test fixture.

## GPU & machine health (optional)

Each server in `SERVERS` can optionally point at
[`nv-monitor`](https://github.com/wentbackward/nv-monitor)'s built-in
Prometheus `/metrics` endpoint (single `<80 KB` C binary, built for NVIDIA
DGX Spark Grace + GB10 and standard Linux NVIDIA GPU hosts). When enabled for
a server, SYSTEM-D Monitor adds a **Health** page (GPU temp °C and GPU die
power `GPU W` at 2×, GPU utilization, hottest thermal zone, NIC temp, discrete
VRAM or GB10 unified RAM, CPU, disk, and threshold alerts) plus a compact GPU
health notch on Overview's Throughput border. Leaving `health_host` empty
disables it completely.

**1. Install and run `nv-monitor` on the GPU host (e.g. DGX Spark):**

```sh
# Download the aarch64/x86_64 binary from github.com/wentbackward/nv-monitor/releases,
# or build from source:
sudo apt install build-essential libncurses-dev
git clone https://github.com/wentbackward/nv-monitor.git
cd nv-monitor && make && sudo make install

# Run headless on port 9101 with a Bearer token (env var avoids leaking it in ps):
NV_MONITOR_TOKEN="choose-a-token" nv-monitor -n -p 9101
```

To keep it running across reboots, add a small systemd unit (e.g.
`/etc/systemd/system/nv-monitor.service`) with `Environment="NV_MONITOR_TOKEN=..."`
and `ExecStart=/usr/local/bin/nv-monitor -n -p 9101`, then `sudo systemctl enable --now nv-monitor`.

Verify from another machine on the LAN:

```sh
curl -s -H "Authorization: Bearer choose-a-token" http://dgx-spark.lan:9101/metrics | grep -m5 '^nv_'
```

**2. Enable it per server in `include/config.h`:**

```cpp
#define SERVERS { \
    {"dgx-spark", "dgx-spark.lan", 40000, "dgx-spark.lan", 9101, "choose-a-token"}, \
    {nullptr,     "gpu-box.lan",   8000},  /* health off: shows nothing */ \
}
```

- **Unified memory (DGX Spark GB10):** NVML reports device VRAM as unsupported
  on GB10, so `nv-monitor` omits `nv_gpu_memory_*`. The Health page marks the
  GPU `unified`, shows 30-minute peaks in the GPU box, and tracks unified
  system RAM (HugePages-aware) in the Machine box. Discrete GPUs show both
  VRAM and system RAM.
- **`GPU W` & stuck hint:** Reported wattage is GPU die power, not wall power.
  If GPU utilization stays high (`>= HEALTH_STUCK_UTIL_PCT`, default `80%`)
  while GPU power drops low (`<= HEALTH_STUCK_POWER_W`, default `30 W`) and a
  running request produces 0 tok/s for `HEALTH_STUCK_S` seconds (default `15`),
  the screen flags `STUCK?` / `LOW W!`.
- **Hottest thermal zone:** `Zone` shows `nv_cpu_temperature_celsius` (the
  hottest `/sys/class/thermal/thermal_zone*` sensor), catching CPU/SoC
  hotspots (~95 °C) that GPU temperature alone can miss.
- **Thresholds** (overridable in `config.h`, defaults in `config.example.h`):
  `HEALTH_TEMP_WARN_C` (85) / `HEALTH_TEMP_CRIT_C` (95),
  `HEALTH_POWER_WARN_W` (90) / `HEALTH_POWER_CRIT_W` (115),
  `HEALTH_MEM_WARN_PCT` (80) / `HEALTH_MEM_CRIT_PCT` (92),
  `HEALTH_CPU_WARN_PCT` (85) / `HEALTH_CPU_CRIT_PCT` (95),
  `HEALTH_DISK_WARN_PCT` (80) / `HEALTH_DISK_CRIT_PCT` (90),
  and `HEALTH_STUCK_*`.

## Troubleshooting

| Symptom | Likely cause |
|---|---|
| No serial port appears | Charge-only cable, or (Windows) the CH340 driver is missing |
| Upload fails with "Invalid head of packet" | USB link noise. Upload already runs at 460800; try another cable or USB port |
| Screen stays black but serial says `panel ok` | Backlight; see [`docs/hardware-bringup.md`](docs/hardware-bringup.md) §2.1 |
| `CONNECTING` for more than a few seconds | Normal for the first seconds after boot. After 20 s without joining it turns into `NO WIFI` |
| `NO WIFI` · `check SSID / password` | Wrong SSID or password, or a 5 GHz-only network (`wifi lost · retry` instead means it was connected and dropped) |
| `dns …` in the footer | The host name doesn't resolve on the ESP32. Use `name.lan` or the IP |
| `refused` / `timeout` | Wrong port, a firewall, or the server only listens on localhost (check its `--host`) |
| `UNKNOWN · not TensorFold or vLLM` | Something answers on that port, but it isn't an inference server's `/metrics` |
| Inverted colours, shifted image, flicker | See [`docs/hardware-bringup.md`](docs/hardware-bringup.md): every board quirk we hit, and its fix |

## Setup and configuration reference

This section fills in the details behind Quick start and Using it, taken
from the code on this branch (firmware v0.1.8). The MODELS page, the agent
grid, OTA and the bridge-time fallback are on other branches
(`models-page`, `agent-grid`, `hardening-2`), so they are not covered here.

### Hardware and pins

- Board: Guition ESP32-S3-4848S040, ESP32-S3 N16R8 (16 MB QIO flash, 8 MB
  OPI PSRAM). PlatformIO builds it as `esp32-s3-devkitc-1` with
  `qio_opi` memory and the `default_16MB.csv` partition table. The
  480×480 framebuffer (about 450 KB) lives in PSRAM, so a board without OPI
  PSRAM won't work.
- Display: ST7701 panel. It is set up over 3-wire SPI, then fed over a
  16-bit RGB parallel bus. Touch: GT911 over I²C. Its INT and RST pins are
  not wired, so the firmware polls it about every 33 ms.
- USB-C goes through a CH340 serial bridge, not native USB
  (`ARDUINO_USB_CDC_ON_BOOT=0`).

| Signal | GPIO (`include/board_pins.h`) |
|---|---|
| ST7701 SPI CS / SCK / MOSI | 39 / 48 / 47 |
| RGB DE / VSYNC / HSYNC / PCLK | 18 / 17 / 16 / 21 |
| R0–R4 | 11, 12, 13, 14, 0 |
| G0–G5 | 8, 20, 3, 46, 9, 10 |
| B0–B4 | 4, 5, 6, 7, 15 |
| Backlight (1 kHz PWM) | 38 |
| GT911 SDA / SCL | 19 / 45 |

### Toolchain and build

Everything is pinned in `platformio.ini`: platform `espressif32@8.0.0`,
the Arduino framework, `GFX Library for Arduino@1.6.9` and
`ArduinoJson@7.4.3`. PlatformIO downloads all of them on the first build.

| Command | What it does |
|---|---|
| `pio run` | build the firmware (env `board`, the default) |
| `pio run -t upload [--upload-port <port>]` | build and flash at 460800 baud |
| `pio device monitor [-p <port>]` | serial log at 115200, with the exception decoder (needs `SERIAL_LOG 1`) |
| `pio test -e native` | host tests (parser, rate maths, layouts, touch); no board needed |
| `pio run -t erase` | wipe the flash, including saved settings (see below); flash again afterwards |
| `tools/display-diag/run.sh <round> [upload]` | archived display diagnostics; don't build env `diag` directly |

CI (`.github/workflows/ci.yml`) runs the host tests, then builds once
without `config.h` and once with `SERIAL_LOG 1`, then checks that the
generated font and theme headers are up to date.

### Configuration (`include/config.h`)

Copy `include/config.example.h` to `include/config.h`. The copy is
gitignored. Every setting is a `#define` that is compiled in, so you
rebuild and flash after any change. There is no on-device setup screen
and no captive portal. Without a `config.h` the build prints a warning,
uses the template and leaves Wi-Fi off.

| Setting | Default | Checked at build time | Notes |
|---|---|---|---|
| `WIFI_SSID` | `""` | no | 2.4 GHz only. Empty means Wi-Fi stays off (`NO WIFI`) |
| `WIFI_PASS` | `""` | no | Empty works for an open network |
| `TZ_POSIX` | `PST8PDT,M3.2.0,M11.1.0` | no | POSIX TZ string for the header clock. A malformed string gives the wrong time, not an error |
| `HOSTNAME` | `system-d-monitor` | yes: 1–31 letters, digits or `-`, no `-` at either end | Sent to the router over DHCP |
| `SERVERS` | one entry, `gpu-box.lan:8000` | yes: 1–4 entries | `{label or nullptr, host, port}`. Older configs with `SERVER_HOST` / `SERVER_PORT` / `SERVER_NAME` still build |
| `ROTATE_S` | `0` (off) | yes: `0` or 5–3600 | Auto-advance to the next server every N s. Any touch pauses it for 60 s |
| `POLL_MS` | `2000` | yes: 1000–30000 | Default poll interval; clamped to 1000–30000 when loaded from NVS. Changing it in `config.h` and reflashing drops any previously saved Settings choice |
| `CONNECT_MS` | `800` | yes: 100–`HTTP_MAX_MS` | Longest wait for the TCP connection; beyond it the footer says `refused` |
| `READ_MS` | `1500` | yes: 100–`HTTP_MAX_MS` | Longest silence while reading a reply; beyond it the footer says `timeout` |
| `HTTP_MAX_MS` | `5000` | yes: 1000–30000 | Hard cap on one HTTP request, start to finish; beyond it the footer says `timeout` |
| `JSON_BUF_BYTES` | `8192` | yes: 1024–32768 | Per-server buffer for `/health`, `/version` and `/v1/models`. Oversized or invalid replies show in the footer and serial log |
| `API_TOKEN` | `""` | yes: up to 200 printable ASCII chars, no spaces | Optional bearer token sent as `Authorization: Bearer <token>` on every HTTP request. Keep it in gitignored `config.h`; never commit a real token |
| `BRIGHTNESS_PCT` | `100` | yes: 60–100 | Default backlight %; clamped to 60–100 when loaded from NVS (never boots dark). Changing it in `config.h` and reflashing drops any previously saved Settings choice |
| `SERIAL_LOG` | `0` | yes: 0 or 1 | 1 turns on the serial log. 0 also silences ESP-IDF and driver logs |
| `NTP_SERVERS` | `pool.ntp.org`, `time.cloudflare.com` | yes: 1–4 entries | Tried in turn; after a failure the next one is used |
| `NTP_SYNC_H` | `12` | yes: 1–168 | Re-sync interval after a good answer. A failure retries after 1 min, doubling up to 1 h |

There are no MQTT or TLS settings. The board speaks plain HTTP/1.0 and sends
`Authorization: Bearer <token>` only when `API_TOKEN` is non-empty.

**Saved on the board vs `config.h`.** The Settings screen and the dashboard
store these in NVS (namespace `sysd`): `theme` (by name), `poll_ms`,
`bright_pct`, `page` and `server`. All five use the same 9 s delayed-write
path after the last change, keeping flash writes away from screen updates.
`poll_ms` and `bright_pct` are clamped on load (`1000–30000` ms, `60–100` %).
The firmware also records the compiled `POLL_MS` and `BRIGHTNESS_PCT`
(`cfg_poll_ms`, `cfg_bright`): if you change either in `config.h` and
reflash, the saved Settings choice for that setting is dropped so the new
`config.h` value takes effect without erasing flash; leaving it unchanged
keeps the Settings choice. To clear all saved settings on the device, hold a
finger on the screen at power-on or reset (during the first ~250 ms after
boot). `pio run -t erase` also wipes NVS.

### The server side

Nothing is installed on the monitored machines: no agent, no script, no
service. The board finds each server only through the `host:port` in
`SERVERS` and polls the one on screen:

1. `GET /health` (TensorFold) or `GET /version` (vLLM), until the engine is
   known, then every 30 s.
2. `GET /v1/models` for the model name, once, and again after a restart or
   an outage.
3. `GET /metrics` every poll interval. The engine is identified from the
   metric prefix (`vllm:` or `tensorfold:`).

What each server needs:

- It listens on an address the LAN can reach (for example `--host 0.0.0.0`),
  not only on localhost.
- `/metrics`, `/health` or `/version`, and `/v1/models` answer `200` over
  plain HTTP (without auth, or accepting the `Authorization: Bearer` header
  from `API_TOKEN`). If `/v1/models` returns 401/403, metrics still show
  when `/metrics` is open, and the model name falls back to a metric label
  or stays blank.
- The host name resolves through the router's DNS (`name.lan`), or you use
  the IP address.

To check a server from your computer:

```sh
curl -s --max-time 5 http://HOST:PORT/metrics | grep -m3 -E '^(vllm|tensorfold):'
```

### The touchscreen in detail

The screen is a grid of 48×20 cells, each 10×24 px.

| Where | Dashboard (overview or graphs) | Settings |
|---|---|---|
| bottom row, left quarter (`≡`) | open Settings | |
| `HOME` button, bottom row x 36–103, y ≥ 436 (Agents, Keys, Ask, Models only) | back to Overview; wins over everything under it | |
| left third (x < 160) | previous server (only with 2 or more servers) | |
| right third (x ≥ 320) | next server (only with 2 or more servers) | |
| anywhere else (or anywhere with one server) | overview ↔ graphs | |
| Refresh row, left / right half | | refresh rate down / up: 1, 2, 3, 5, 10 or 30 s |
| Brightness row, left / right half | | brightness down / up: 60–100 % in 5 % steps |
| a theme name | | apply it at once (42 themes, 24 per page) |
| `‹ prev` / `next ›` / `done` | | theme list page / back to the page you came from |
| hold still about 2.2 s, anywhere | screen off | screen off |
| any touch while off | screen on; that touch does nothing else | same |
| finger on screen at power-on / reset | clear saved settings (back to `config.h`) | same |

A tap is a press under 500 ms that moves less than 24 px. A press held
longer than 700 ms is never a tap. While the screen is off, the server on
screen keeps polling, so graphs and averages stay current.

- **Overview:** header (clock, Wi-Fi bars, server · IP · state, engine ·
  model), live TG / PP, run / wait, KV, streams (TensorFold), TTFT, MTP and
  cache hit, TG avg / max. The footer reads `tap: graphs`.
- **Graphs:** TG, PP and KV history for the last 60 polls. The footer reads
  `tap: overview`.
- **Settings:** the firmware version at the top right, a live preview line
  in the current theme, and the theme list.

### Troubleshooting from the code

The footer shows the active server's state, in this order of priority:

| Footer | Header state | Cause in the code |
|---|---|---|
| `wifi connecting…` | `CONNECTING` | first 20 s after boot, not joined yet |
| `check SSID / password` | `NO WIFI` | never joined within 20 s, or `WIFI_SSID` is empty |
| `no include/config.h` | `NO WIFI` | built without `config.h` |
| `wifi lost · retry` | `NO WIFI` | was connected, now dropped; it reconnects on its own |
| `connecting…` | `CONNECTING` | first poll after boot or a switch, fewer than 3 failures |
| `dns <host> · retry Ns` | `DOWN` | 3 or more failed polls; the host doesn't resolve |
| `refused · retry Ns` | `DOWN` | TCP connect failed within `CONNECT_MS` |
| `timeout · retry Ns` | `DOWN` | no data within `READ_MS`, or over `HTTP_MAX_MS` in total |
| `http <code> · retry Ns` | `DOWN` | `/metrics` answered with a status other than 200 (e.g. 401 if `API_TOKEN` is missing or wrong) |
| `bad response · retry Ns` | `DOWN` | the reply wasn't HTTP |
| `not TensorFold or vLLM` | `UNKNOWN` | `/metrics` answered, but with neither prefix |
| `stale Ns · <reason>` | `STALE` | no good poll for more than 3 poll intervals |
| `restarted Ns ago` | `OK RESTART` | a counter went down: the server restarted |
| `/<path> too large` / `/<path> bad JSON` | `OK IDLE` / `OK BUSY` / `OK WARM` | `/health`, `/version` or `/v1/models` exceeded `JSON_BUF_BYTES` or failed JSON parsing |
| `poll Ns · ok N.Ns ago` | `OK IDLE` / `OK BUSY` / `OK WARM` | healthy |

After 3 failures in a row the retry wait grows to 2 s, 4 s, then 9 s, and
stays at 9 s.

With `SERIAL_LOG 1`, the serial log at 115200 shows:

- at boot: the server list, `touch ok` or `touch not found`, `wifi:
  connecting to "<ssid>" as <hostname>`, `wifi: started after N ms`, and
  `mem` lines;
- `FATAL panel begin failed (psram / RGB bus)`: the screen stays dark and
  the loop does nothing. Check that the board is the N16R8 (OPI PSRAM)
  variant;
- every poll: `[name] /metrics ok, …` with a line of values, or `[name]
  /metrics FAILED: <reason> (N ms), retry in N ms`;
- `[name] /health failed` and similar for the info endpoints, with
  `truncated (over JSON_BUF_BYTES)` or `invalid JSON` if a reply can't be
  used;
- `ntp: <host> ok|failed, N ms, next in N s, clock …`;
- taps, Settings changes, `server -> N`, `saved server/page/theme/poll/brightness`,
  `touched at boot: saved settings cleared`, `config.h changed: dropped saved …`,
  `screen -> off/on`, and a `mem` line every 10 s.

Gotchas you can see in the code:

- If you shrink `SERVERS`, the saved server index wraps (`saved % count`),
  so the board may start on a different server than before.
- The header clock stays blank until the first good NTP answer (and while
  the time reads earlier than 2024). Without internet, set `NTP_SERVERS` to a
  local server.
- Firewall rules must allow the board's IP to reach the server port. Only
  the server on screen is polled, so a firewall problem shows up only when
  you switch to it.

### Gaps and inconsistencies

Remaining open items in the code:

1. Plain HTTP only (no HTTPS/TLS); when `API_TOKEN` is set, it is sent in
   the clear on the LAN.
2. `TZ_POSIX` and `NTP_SERVERS` names aren't validated; a typo shows up
   only as a wrong or blank clock.
3. The time zone default is US Pacific, so the clock is wrong for anyone
   who leaves it.

## How it works

```
GPU server(s) ── HTTP /metrics every N s ──▶ one poller task per server (core 0, with
                                               Wi-Fi; only the one on screen polls)
                                               streaming Prometheus parser,
                                               engine detection, rate derivation
                                                     │
                                                     ▼
                                                   View ──▶ UI loop (core 1)
                                                            page → 48×20 character grid
                                                            → diff → only the changed cells
                                                              are drawn (Terminus font) into
                                                              the PSRAM framebuffer
```

- **Two cores:** networking (Wi-Fi and the pollers) runs on core 0, the
  screen and touch on core 1, and they only meet at a small lock-protected
  snapshot. A slow server can't freeze the screen. Details, shared
  resources and a load estimate: SPEC.md §10 "Cores".
- **Rates** come from the change in counters between polls. A counter that
  goes down means the server restarted, and rates start again from a new
  baseline.
- **Drawing:** a custom character-grid renderer (not LVGL). A full repaint
  takes ~28 ms; a typical update is under 1 ms.
- **Host tests:** parsing, rate maths and screen layouts are plain C++ with
  no Arduino dependency, so they're tested on your computer.

| Doc | What's in it |
|---|---|
| [`SPEC.md`](SPEC.md) | The full design: data sources, metrics and formulas, screens, states, architecture, decisions |
| [`docs/hardware-bringup.md`](docs/hardware-bringup.md) | The verified board configuration, and every problem hit bringing up this board (black screen, inverted colours, `-O0` builds, flicker, glitches), with fixes |
| [`docs/board-guide.md`](docs/board-guide.md) | General ESP32-4848S040 reference: pinout, toolchains, vendor resources |
| [`THIRD_PARTY.md`](THIRD_PARTY.md) | Fonts, themes and libraries used, with their licences |

## Development

```sh
pio test -e native                     # host tests: parser, derivation, layouts, touch hit-testing
pio run                                # firmware build (no board needed)
tools/render/screens.py                # re-render docs/images/*.png
tools/render/social_preview.sh         # then refresh the screens in the social preview (ffmpeg)
tools/update_golden.py                 # after an intentional layout change: refresh the test goldens
tools/font/mkfont.py                   # regenerate the font from third_party/terminus/
tools/themes/import_btop.py            # regenerate the themes from third_party/btop/
tools/themes/original_themes.py        # regenerate the original themes (checks WCAG contrast)
tools/render/theme_preview.py          # HTML page of the original themes, busy and stuck, and the theme menu
tools/display-diag/run.sh panel upload # flash a panel + touch test screen
```

| Path | What |
|---|---|
| `include/config.example.h` | Configuration template (copy to `config.h`) |
| `include/board_pins.h` | Pin map |
| `src/hw/` | Panel (ST7701 + RGB bus with bounce buffers), backlight, GT911 touch, screen blit |
| `src/gfx/` | Character grid, font, themes, cell rasteriser |
| `src/ui/` | View model, number formatting, widgets, the overview / graphs / settings pages |
| `src/metrics/` | `/metrics` parser, server info and engine identification, rate derivation |
| `src/net/` | Wi-Fi + SNTP, streaming HTTP GET, per-server poller tasks |
| `test/` | Host tests, and real server captures in `test/fixtures/` |
| `tools/` | Font and theme converters, screenshot renderer, capture script, display diagnostics |
| `third_party/` | Terminus font and btop themes, with their licences |

Board quirks to know before you change anything (details in
[`docs/hardware-bringup.md`](docs/hardware-bringup.md)):

- **Backlight PWM:** must be **1 kHz**. At 20 kHz the screen stays black.
- **Colours:** the panel needs an explicit **`0x20` INVOFF**, or the colours
  are inverted.
- **RGB pins:** R = 11,12,13,14,0 and B = 4,5,6,7,15.
- **Uploads:** use **460800** baud; 921600 corrupts over the CH340.
- **Build flags:** build with **`-O2`**. This PlatformIO platform passes no
  optimisation flag, which means `-O0`.
- **Bounce buffers:** use 2 × 40 lines, and no cache writeback after
  drawing. Otherwise the screen flickers or glitches when Wi-Fi is busy, or
  now and then stays shifted until a reset.
- **Start-up order:** start **Wi-Fi before the panel** (its start-up flash
  work must be over before the display stream runs), and never block
  waiting for the connection.
- **Flash writes:** keep them away from screen updates. A flash write
  holds off the display's interrupts; Settings, page and server are saved
  9 s after the last change.
- **Memory:** about 101 KB of the 285 KB internal RAM stays free (lowest
  95 KB), and 7.5 MB of the 8 MB PSRAM. With `SERIAL_LOG 1` the serial log
  prints a `mem` line every 10 s; reference table in `docs/hardware-bringup.md` §1.

## Credits

Inspired by [btop](https://github.com/aristocratos/btop),
[EngineMetrics](https://github.com/0rand/EngineMetrics) and
[nv-monitor](https://github.com/wentbackward/nv-monitor). Colour themes from
btop.

Font: [Terminus](https://terminus-font.sourceforge.net/). Libraries and
licences: [`THIRD_PARTY.md`](THIRD_PARTY.md).

## License

[MIT](LICENSE) © 2026 [Dickson Chow](https://github.com/dicksondickson). Bundled third-party components keep
their own licences; see [`THIRD_PARTY.md`](THIRD_PARTY.md).
