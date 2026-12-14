# Live Activity, Stuck Detection, and Throughput Overview Design

**Date:** 2026-12-13  
**Scope:** SYSTEM-D Monitor (48×20 character grid, 480×480 4″ touchscreen, vLLM & TensorFold)

## 1. Goals

Make two questions answerable at a single glance from across a desk (local LLM workflow on a DGX Spark):

1. **Is my model busy, done, or stuck?** — Show an unmistakable live activity state (`IDLE`, `GENERATING`, `PREFILLING`, `QUEUED`, `STUCK`), live decode tok/s, running/waiting request counts, and a short speed trend.
2. **How much work has gone through?** — Show tokens generated and requests finished **today** (reset at local midnight using the existing NTP clock) and **since boot** (or clearly labelled **since boot** when the NTP clock is not yet set).
3. **Readability pass on the overview** — Make the highest-value numbers largest (2× hero glyphs), keep secondary stats spacious and uncramped, and move lower-priority stats (`TG avg`/`TG max` since boot, `KV peak`, and per-slot streams) off the overview or to the Graphs page.

## 2. Placement Decision: Overview vs. New Page

**Decision:** Place live activity, throughput totals, and the 120 s speed trend **on the existing Overview page**, rather than adding a third dashboard page.

**Rationale:**
- Both questions ("is it busy/stuck?" and "how much work went through?") are glance-level status questions; requiring a tap to answer them defeats a desk monitor.
- On the current overview, 6 of the 20 rows (30% of screen height) were permanently occupied by the `Streams` box, which shows `no data` on vLLM and mostly `no data` on TensorFold builds without Appendix A.
- `TG avg` / `TG max` and `KV peak` duplicated information that already fits naturally on the **Graphs** page (which even has two unused stat rows in its `TG live tok/s` box).
- Reclaiming those rows lets the Overview fit **Activity** (2× state + 2× live tok/s + run/wait + 2-row 60-sample sparkline), **Throughput** (2× today/boot totals), and **Engine** (wider KV bar + PP/TTFT + MTP/cache-hit) comfortably in 20 rows with no cramping and no extra page navigation.

## 3. Data Sources & Derivation

### 3.1 Live Activity State (`View::activity`)

Derived in `Deriver::fill()` from `/metrics` counters (never from GPU utilization):

| State | Condition (when server link is healthy) | Overview role | Header state |
|---|---|---|---|
| `STUCK` | `running > 0`, generated-token counter available, and zero token progress for `>= STUCK_AFTER_S` seconds (across `>= 2` samples) | `theme::WARN` (2× bold) | `STUCK` (`theme::STATE_WAIT`) |
| `GENERATING` | `running > 0` and `tg_live > 0` (or `n == 1` with a decoding stream) | `theme::GOOD` (2× bold) | `OK BUSY` (`theme::STATE_OK`) |
| `PREFILLING` | `running > 0` and no token progress yet (`< STUCK_AFTER_S`) | `theme::PREFILL` (2× bold) | `OK BUSY` (`theme::STATE_OK`) |
| `QUEUED` | `running == 0` and `waiting > 0` | `theme::TITLE` (2× bold) | `OK BUSY` (`theme::STATE_OK`) |
| `IDLE` | `running == 0` and `waiting == 0` | `theme::DIM` (2× bold) | `OK IDLE` (`theme::STATE_OK`) |
| `NO_DATA` | Server is `CONNECTING`, `NO_WIFI`, `DOWN`, `STALE`, `UNKNOWN`, or `running` / `waiting` missing | `theme::DIM` (1× `no data`) | existing state |

**Stuck detection rules:**
- **Token-progress only:** DGX Spark users observe hung engines reporting ~95% GPU utilization while power drops to 16–27 W. Stuck is therefore defined strictly by zero increase in generated tokens (`genLive`: `vllm:generation_tokens_total`, `tensorfold_health:completion_tokens_total`, or `tensorfold:generation_tokens_total + generation_tokens_running`) while `num_requests_running > 0`.
- **Configurable threshold:** `#define STUCK_AFTER_S 60` in `include/config.h` (`include/config.example.h`, `0` disables stuck detection; valid range `0..3600`). 60 s avoids false positives during long-context prefills (35–45 s for a ~127K prompt on local hardware) while catching genuine hangs promptly.
- **Honest fallback:** If the server exports no generated-token counter (`NaN`), `STUCK` never fires. Switching servers (`onResume()`) or detecting a server restart resets the progress timer so off-screen time never triggers a false stuck alert.
- **GPU power hook:** `View` carries an optional `float gpu_power_w = NAN` field. It is unused (remains `NaN`) by this feature, but if future GPU telemetry (e.g. `nv-monitor`) populates it while `activity == Activity::STUCK`, the overview sub-line appends the wattage (e.g. `no tok 1m14s · 22W`) without layout changes.

### 3.2 Work Throughput Totals (`View::tokens_*`, `View::reqs_*`)

- **Tokens generated:** Accumulated from positive deltas of `genLive(sample, engine)` using a per-server monotonic high-water mark (immune to small gauge jitter and preserved across server restarts without spikes).
- **Requests finished:** Accumulated from positive deltas of `e2e_request_latency_seconds_count` (`F_E2E_COUNT`), with fallback to `vllm:request_success_total` (summed across `finished_reason`) or `tensorfold_health:requests_total` (`F_REQ_FINISHED`) if the e2e histogram is absent.
- **Local midnight reset:** `net::localDay()` returns the local calendar date (`YYYYMMDD`) from the existing POSIX-TZ NTP clock, or `-1` until NTP has synced.
  - When NTP is synced (`has_today == true`): `tokens_today` and `reqs_today` reset to `0` whenever `localDay()` changes; `tokens_boot` and `reqs_boot` continue accumulating since monitor boot.
  - When NTP is not set (`has_today == false`): `tokens_today` and `reqs_today` remain `NaN`, and the Throughput box promotes **Since boot** to the 2× hero row with an explicit `clock not set · counting since boot` note (never claiming "today" without a clock).
  - Switching servers (`onResume()`) preserves both totals; off-screen deltas are added to `boot` (and to `today` only if the calendar day did not change during the pause).
  - Server restarts preserve both totals and re-baseline the counters to avoid spikes.

### 3.3 Short Speed Trend

- The existing 60-sample (`RING_LEN`), 2-row pixel-bar sparkline (`120s` at 2 s refresh, `60s` at 1 s, `5m` at 5 s) sits inside the **Activity** box beside `run`/`wait`, with its span shown in the Activity box's top-right notch.

## 4. Layout Sketch (48 × 20 cells)

### 4.1 Overview (NTP clock synced, server generating + prefilling)

```
 0: ╭─┐SYSTEM-D┌─────┐11-02-26 12:47:33 PM┌─┐⣀⣤⣶⣿┌─╮
 1: │ gpu-box · 192.168.1.50               OK BUSY │
 2: │ TensorFold · deepseek-v4.1-flash-1017        │
 3: ╰──────────────────────────────────────────────╯
 4: ╭─┐Activity┌────────────────────────────┐120s┌─╮
 5: │ ＧＥＮＥＲＡＴＩＮＧ        １０１．３ tok/s │
 6: │                                         live │
 7: │ run 2/4 · wait 1        █▆▄▄▅▆███▇ ▄▄▆███    │
 8: │ prefilling 12s       ▁▁▁██████████ ██████    │
 9: ╰──────────────────────────────────────────────╯
10: ╭─┐Throughput┌─────────────────────────────────╮
11: │ Today      １４２Ｋ tok           １８ req   │
12: │                                              │
13: │ Since boot  892K tok · 112 req               │
14: ╰──────────────────────────────────────────────╯
15: ╭─┐Engine┌─────────────────────────────────────╮
16: │ KV  31.4% █████████████░░░░░  329K/1.0M tok  │
17: │ PP last 3,354/s · TTFT 1.85s                 │
18: │ MTP 48.9% · cache-hit 75.4%                  │
19: ╰─┘≡└─┘poll 2s · ok 0.4s ago└────┘tap: graphs└─╯
```

### 4.2 Overview (STUCK state, showing warning colour & optional GPU power hook)

```
 4: ╭─┐Activity┌────────────────────────────┐120s┌─╮
 5: │ ＳＴＵＣＫ                     ０．０ tok/s  │
 6: │                                         live │
 7: │ run 1/4 · wait 2        ███▇▅▁▁▁▁▁▁▁▁▁▁▁▁▁   │
 8: │ no tok 1m14s · 22W      ████████▁▁▁▁▁▁▁▁▁▁   │
 9: ╰──────────────────────────────────────────────╯
```
(Without GPU power telemetry, row 8 reads `no tok 1m14s`.)

### 4.3 Overview Throughput box when NTP clock is not set

```
10: ╭─┐Throughput┌─────────────────────────────────╮
11: │ Since      １４２Ｋ tok           １８ req   │
12: │ boot                                         │
13: │ clock not set · counting since boot          │
14: ╰──────────────────────────────────────────────╯
```

### 4.4 Graphs Page Addition

The `TG live tok/s` box has 6 rows with 4 currently used (`now`, `avg`, `max`, `min` over the ring window). The two previously blank rows (rows 9–10) now show the session-wide stats moved off the Overview:
- `boot` — `v.tg_avg` (mean live TG over generating polls since boot / last server restart)
- `peak` — `v.tg_max` (highest live TG over the same span)

`KV peak` is already shown as `max` in the `KV %` box on Graphs.

## 5. Readability Choices

- **Visual hierarchy:** Three distinct tiers — 2× (40 px) bold hero glyphs for the live state, live tok/s, and primary throughput totals; 1× bold for `run`/`wait` counts and `since boot` totals; 1× regular/dim for labels, units, and secondary engine health.
- **No cramped rows:** Every 1× row holds at most 2–3 related values (replacing the old 4-stat `run · wait · TG avg · max` row and 3-part `KV · peak · tokens` row). The KV bar expands to up to 18 cells.
- **Calm when idle:** In `IDLE`, the state renders in `DIM`, `0.0 tok/s` renders in `DIM`, and the sub-line (row 8) stays blank — visibly distinct from active or stuck states.
- **Honest `no data`:** Missing counters collapse to `no data` (never fake `0`); stuck detection requires an actual generated-token counter; "today" totals require an NTP-synced clock.
- **Theme-faithful colours:** All body colours come strictly from theme roles (`GOOD`, `PREFILL`, `TITLE`, `WARN`, `DECODE`, `DIM`, `VALUE`, `LABEL`). Header `STUCK` uses the fixed `STATE_WAIT` orange across all 42 themes, matching `STALE` and `CONNECTING`.
