# Tiled interface (prototype): feasibility and design

Owner's question (2026-12-20): a redesign that pushes this screen's hardware,
closer to the feel of a tiled Wayland desktop (Omarchy: Arch + Hyprland):
tiled panes with thin rounded borders and gaps, a slim status bar, crisp
anti-aliased monospace with icon glyphs, soft transparency, short animations,
a launcher overlay, one theme everywhere. **Is it feasible?** Yes, within
limits that this document measures. It ships as a second interface chosen in
Settings; the classic interface and all 48 themes are unchanged.

Only the feel and the interaction ideas are borrowed. No artwork, wallpaper,
logo or icon is copied: the icons are drawn in `tools/tile/mkassets.py`, the
font is DejaVu Sans Mono (Bitstream Vera licence, `third_party/dejavu/`).

## 1. The hardware, from the code and board config

| Item | Value | Source |
|---|---|---|
| MCU | ESP32-S3, 2 × Xtensa LX7 at 240 MHz, single-precision FPU, no 2D accelerator (the PPA is ESP32-P4 only) | `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 240` in the `qio_opi` sdkconfig |
| Flash | 16 MB QIO at 80 MHz | `platformio.ini`, sdkconfig |
| PSRAM | 8 MB octal at 80 MHz, through a 32 KB data cache shared with flash | `CONFIG_SPIRAM_MODE_OCT`, `CONFIG_SPIRAM_SPEED 80`, `CONFIG_ESP32S3_DATA_CACHE_32KB` |
| Internal RAM | 95 KB free at the lowest (board, v0.1.4) | bring-up §1 |
| Panel | ST7701S 480 × 480 IPS, **16-bit RGB565 parallel RGB bus** (3-wire SPI only for init). PCLK 12 MHz; 548 × 518 clocks a frame = **42.3 Hz** | `src/hw/panel.cpp` |
| Framebuffer | **one** 450 KB framebuffer in PSRAM, no double buffer (`num_fbs = 1`, `double_fb = false` hard-coded in Arduino_GFX 1.6.9); 2 × 40-line bounce buffers in internal SRAM (77 KB) refilled from PSRAM in an ISR | Arduino_GFX `Arduino_ESP32RGBPanel.cpp`, `panel.cpp` |
| Tearing / vsync | no TE line on an RGB panel. esp_lcd has `on_vsync` / bounce-frame callbacks, Arduino_GFX does not expose them; `CONFIG_LCD_RGB_RESTART_IN_VSYNC=y`. Writes are not synchronised to scan-out | Arduino_GFX, sdkconfig |
| Touch | GT911, I²C 400 kHz, polled ~30 Hz (INT/RST not wired). 5 points in hardware; the driver reads the first. No hardware gestures used: all are classified in software | `src/hw/touch_gt911.*` |
| Backlight | GPIO38, LEDC **1 kHz 8-bit** (20 kHz never starts on this board); linear fades already implemented | `src/hw/backlight.cpp`, bring-up §2.1 |
| Present renderer | character grid of 48 × 20 cells (10 × 24 px, Terminus bitmap), diffed per cell, rasterised into a band in internal RAM and copied into PSRAM. **Board-measured: full repaint 28 ms, one cell 0.3 ms** | bring-up §2.5 |
| Bandwidth | scan-out alone reads ~19.5 MB/s of PSRAM continuously; heavy PSRAM write bursts during Wi-Fi traffic have glitched this panel before | bring-up §2.7, §2.9 |

## 2. What is achievable, and at what cost

Board costs marked *est.* are the host time of the same code, scaled by the
classic full repaint's board/host ratio (28 ms ÷ ~98 µs ≈ 0.29 ms per host
µs). That ratio includes 460 KB of PSRAM writes, so it is pessimistic for
small frames. The firmware logs the real numbers (see §6).

| Capability | Feasible? | Frame cost | Basis |
|---|---|---|---|
| Anti-aliased monospace text (16 levels, 5 sizes) | **Yes**, built | ~0.6 ns/px host; a dashboard's text ≈ 7 ms est. | 4-bit glyph tables in flash (37 KB) |
| Icon glyphs | **Yes**, built | < 1 ms est. per screen | 22 original icons, 16 and 22 px (16 KB) |
| Rounded corners, anti-aliased | **Yes**, built | extra cost only in the r × r corner squares | pure function of screen coordinates |
| Alpha blending | **Yes**, built | full-screen dim 135 µs host ≈ 39 ms est., once | 5-bit alpha on packed RGB565 |
| Gradients without banding | **Yes**, built | ~0.4 ns/px host | 4 × 4 Bayer ordered dither, fixed to screen coordinates |
| Partial redraw / dirty rectangles | **Yes**, built | token-flow frame 3.5 K px ≈ 5 ms est.; outline-glide frame ~11 K px ≈ 19 ms est.; idle 0 px | display-list diff; a host test proves incremental = full repaint |
| Full repaint of the tiled screen | **Yes** | 281 µs host ≈ 80 ms est. (classic 28 ms) | theme change, entering, a state change |
| Eased animation of small regions | **Yes**, built, 30 fps | 4–23 ms est. per frame in a 33 ms budget | only while something moves |
| Full-screen motion (page slides, cross-fades) | **No** | ~80 ms est. a frame → ~12 fps, 460 KB PSRAM writes each | too slow, and the §2.9 glitch risk. Substitute: outline glide, then the content lands |
| Real-time blur | **No** | ~1.8 MB of PSRAM traffic + ~2 M multiply-adds a frame | Substitute: dim 70 % toward the background once, accent outline on the panel |
| Live translucency over moving content | Partly | redraws what is under it | static translucency is free after its first frame |
| Tear-free updates | Not today | – | single framebuffer, no vsync hook through Arduino_GFX |
| Double buffering | Not with the current driver config | +450 KB PSRAM, 2 × writes | not needed for small-region motion |
| Swipes (4 directions), tap, long-press | **Yes**, built | touch read ~30 Hz | software classification |
| Pinch / multi-touch | Possible, not built | – | GT911 has 5 points; the driver reads 1 |
| Backlight fades | **Yes** (existing) | free | 8-bit duty: the lowest levels step |
| Polling never stalls while animating | **Yes** | – | poller on core 0; drawing on core 1; motion writes ~7 KB/frame (~210 KB/s) |

**Library or renderer?** Extend the renderer. LVGL 9's own guidance asks for
~180 KB flash, ≥ 48 KB heap and a draw buffer of ~1/10 screen (≈ 46 KB of
*internal* RAM at 480 × 48 RGB565), and it would need its own flush path
under the same bounce-buffer and PSRAM rules. Internal RAM is the scarce
resource here. Extending the renderer cost **+82 KB flash, +2.5 KB IRAM,
+0.5 KB static RAM, +40 KB PSRAM and no extra internal heap** (it reuses
the classic screen's band buffer).

## 3. The renderer (`src/tile`)

- `canvas`: primitives on a *surface* (a window of the screen in RAM):
  fill, shade (blend), anti-aliased rounded rect and frame, dithered
  gradient, text, icon, arc gauge (fast atan2, round caps), area chart (2 px
  anti-aliased line, dithered fading fill). Every primitive is a pure
  function of screen coordinates.
- `scene`: a frame is a display list (≤ 320 primitives + 6 KB arena). Each
  primitive is hashed; the presenter diffs the new list against the shown
  one, marks the changed primitives' bounds dirty (a frame only its edges),
  and for each 24-row band renders each dirty piece separately into the
  band buffer, starting at the last opaque primitive that covers it, then
  copies it into the framebuffer row by row. Drawing a pixel twice gives the
  same result, so overlaps cost time, never correctness.
- `assets.h` (generated by `tools/tile/mkassets.py`): fonts S/SB 12 px,
  M/MB 15 px, L 24 px, XL 46 px (digits and capitals) and the icons.
- `ui`: layout, the theme palette, the three panes, the status bar, the
  launcher, gestures and the animation clock.

## 4. The interface

```
┌[▦][1][2] gpu-box ───────────── 3:04:12 PM (● BUSY) ▂▄▆█┐   status bar 32 px
╭──────────────────────────────────────────────────────╮
│ ∿ ACTIVITY                          vLLM · 2/4 streams │   1. busy or stuck?
│  101.3 tok/s                              ● DECODING   │
│  ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬ ▬  (token flow)                  │
│  ▁▂▃▅▆▇▆▅▆▇█▇▆▅▆▇▆▅  TG, last 120 s                    │
│  PP 3,354/s · TTFT 1.42s · KV 31%                      │
╰──────────────────────────────────────────────────────╯
╭──────────────────────────╮ ╭──────────────────────────╮
│ ⬡ MODEL       TensorFold │ │ ▣ GPU          NVIDIA GB10 │   2. which model / agent
│ deepseek-v4.1-flash-1017 │ │  ╭──╮   ⚡ 48 W            │   3. GPU health, throughput
│ ● s0 decode    62.7/s    │ │ ( 71°)  util 84 %         │
│ ☺ AGENTS     2 NEED YOU  │ │  ╰──╯   clk 2.1 GHz        │
╰──────────────────────────╯ ╰──────────────────────────╯
```

Panes 8 px apart, 12 px radius, hairline frames in the theme's `BORDER`.
Colours come from the theme's roles, so the six original themes (and every
btop theme) colour it: panes are the background lifted a few percent toward
the text colour, the accent is `DECODE`, state colours are the fixed
`STATE_*` and text on them is `FILL_INK`.

**Loud states are louder than in the classic UI.** Stuck, stale, restart and
connecting turn the whole status bar into an orange band, and down, no Wi-Fi,
unknown and a critical GPU into a red one. The band has dark ink, an icon and
the reason (`REQUEST STUCK 1m14s`, `STALE · stale 9s · timeout`, `SERVER DOWN`,
`GPU HOT 96C`). The activity pane's frame turns 3 px in the state colour and
pulses twice when the state arrives, its background takes a tint, and the hero
reads `STUCK` / `DOWN` in 46 px capitals. When the numbers are not live
(stale, down), every data colour fades toward the pane. A hot GPU lights the
GPU pane's frame and gauge.

**Motion carries meaning, and only then moves.**

| Motion | Means | Cost |
|---|---|---|
| Token flow: pills crossing the activity pane at 24 + 14·√tok/s px/s | decoding, and how fast | lane only, ~3.5 K px a frame |
| Flow in the prefill colour at a fixed pace | prefilling | same |
| Tokens held at the left | queued | still |
| **Flow frozen in orange** | **stuck: no token for `STUCK_AFTER_S`** | still, 0 px |
| Frame pulse ×2 (1.2 s), then thick | a state got louder | frame edges only |
| Outline glides out / back (220 ms, ease-out cubic) | a pane is focused / released | perimeter only |
| Outline grows from ▦ (200 ms) | launcher opening | perimeter only |
| Lit chip glides (180 ms) | server switched | chips only |

**Touch.** Tap a pane: it fills the work area (activity: bigger history and
the stream table; model: every agent with its task; GPU: CPU, RAM, disk,
zone, 30-minute peaks). Tap again or swipe down: back. Tap `▦`, swipe up or
hold 0.7–2.2 s: the launcher (Graphs, Health, Agents, Models, Keys, Ask,
Settings, Classic, Sleep; theme ‹ › and brightness ‹ ›; pages the config
leaves out are dim). Swipe left / right or tap a numbered chip: another
server. Hold 2.2 s: screen off, as before.

### 4.1 The pages

Every page of the classic interface has a tiled version (`src/tile/page_*.cpp`).
They share a 32 px status bar: `▦` (launcher), `⌂` (home), the page's icon and
title, a need-you chip (tap: Agents), the clock and the state pill. When the
server is stuck, stale or down the bar is the same filled, pulsing band as on
the dashboard, on every page. Each page's hit test (`src/tile/pages.h`)
returns the classic page's result type (`AgentsHit`, `KeysHit`, `AskHit`,
`ModelsHit`, `SettingsHit`), so `main.cpp`'s two-tap arming, read-to-the-end
locks, guards and bridge calls run unchanged for both interfaces.

| Page | Tiled layout | Loud / moving |
|---|---|---|
| Graphs | three chart cards: TG (now, avg, max, min, boot avg, peak), PP, KV | stale freezes the numbers; nothing moves |
| Health | verdict strip (error / stale / STUCK? / throttle / warnings / OK), GPU card with a temperature arc, power, util, VRAM, clock, fan; machine card with CPU, RAM, disk, swap, temperatures | a hot GPU thickens its card frame in the level colour; `LOW W!` pill |
| Agents | 4 × 4 tiles: the creature (scale 3), age, type, name, a filled state bar; bulk buttons (+ NEW, filter, STOP ALL, CLR DONE), status, pager | blocked and question tiles get a 3 px frame and a tint; working creatures step once a second |
| Agent detail | creature, state pill, name and use; the text in 15 px lines with a pager; the answer buttons | an armed answer fills; a locked one dims until the text is read; RISKY in a filled status line |
| Keys / Ask | 3 × 4 big keys under a header (a NEEDS YOU keypad fills the header); Ask's answer card with a pager | two-tap keys carry a `2×` mark; the Ask wait ticks at 5 Hz (`ASK_FRAME_MS`) |
| Models | header (SERVING / SWITCH / LOADING / DOWN) with the agents' dots, model rows with state pills, swap card with a 4-step ladder | DOWN fills the header red; the ladder's current step breathes |
| Settings | Refresh and Brightness steppers, `classic | tiled`, done, 24 theme swatches each drawn in its own colours | – |

### 4.2 Board cost of the pages

A page change repaints the whole screen once: 150–300 µs on the host, about
32–62 ms on the board by the classic repaint's ratio (the classic page change
is 28 ms). Afterwards only the small regions above redraw. The display lists
grew to 384 primitives and an 8 KB arena each (2 × 22,028 B in PSRAM) to hold
the busiest page (Health, Settings).

## 5. Selection and persistence

Settings has an **Interface** row (the fifth row, `classic ‹ › tiled`, in
place of the Settings box's bottom edge; the theme box joins it). Saved in NVS as `ui` with the other settings, 9 s after the last
change. The launcher's *Classic* button switches back. With `Settings::ui`
unset the Settings screen is drawn exactly as before (tests and renderers).

## 6. Evidence and how to check on the board

- `pio test -e native`: `test_tile` checks incremental = full repaint pixel
  for pixel through flow, glides, a stuck pulse, the launcher and a theme
  change; that a flow frame redraws < 6 K px and a glide frame < 16 K px;
  that nothing is redrawn or scheduled while stuck or stale; the touch
  targets; that the status bar and pane frame take the state colour; that
  each original theme drives the palette; that the Settings row only
  changes rows 4–5; that every tiled page's taps give the classic results
  (tiles open, answers act or lock, every key is reachable, models rows act
  only when the bridge allows and not during a swap, settings swatches give
  the right theme); that every page redraws incrementally to the full
  repaint's pixels and shows the band when stuck; and that only Ask's wait
  asks for frames.
- The classic interface: 48 themes × 29 screens rendered before and after
  this change with `tools/render/render_screen.cpp`, compared byte for byte:
  all identical.
- `tools/tile/preview.py`: one HTML page with the firmware-rendered screens,
  side by side with the classic ones, and the animations with each frame's
  cost.
- On the board, with `SERIAL_LOG 1`: every 10 s, next to the `mem` line,
  `tile <page>: N frames, avg P px / U us, max M us, max X px (page n)`
  gives the real frame costs of whatever page is on screen.

## 7. What remains

- Real page-change and frame times on the panel (the estimates above come
  from a host/board ratio; the frame log line gives the numbers).
- On the panel: text and dither crispness, tearing on the flow and the
  glides, frame times under two servers' polling (the frame log line),
  swipe-up and hold timing, and whether 42 Hz motion is worth its PSRAM
  writes over 30 fps.
- Vsync-synchronised drawing and pinch would need driver work in `src/hw`
  and a new round of board verification.
