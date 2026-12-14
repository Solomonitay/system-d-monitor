# Models & Agents Pages — Design Note

**Date:** 2026-12-13
**Branch:** `Solomonitay/feature-model-agent-activity` (built on `models-page`, rebased on `main`)
**Goal:** Answer *"which model and agent is doing what"* at a glance on the 4.0″ 480×480 screen, while keeping two-tap safety for model switching and agent approvals.

## 1. Data Sources

All data comes from the existing LAN hub bridge (`AGENTS_HOST:AGENTS_PORT`) over HMAC-SHA256 signed requests (`src/ui/sign.h`), polled by the single `agents` FreeRTOS task on core 0 (`src/net/agents.cpp`):

| Endpoint | Cadence | What it provides |
|---|---|---|
| `GET /models` (`#M1`) | Every 2 s while `MODELS` is visible (immediate on entry) | `id`, Spark summary `state` (`serving …`, `switching …`, `no model serving`, `cockpit down`), and up to 40 model rows (`label`, `state`, flags `""`/`C`/`CF`, `note`). |
| `POST/GET /model?id=…&i=…[&x=1]` | On confirmed second tap | Loads/unloads model `i`; `x=1` when flag `F` indicates active agents must be forced. |
| `GET /agents?o=…&f=…` (`#3`) | Every 2 s on `AGENTS`, every ~5–6 s in background (`o=0&f=all` while off `AGENTS`) | Total count, `need` count (B/Q across all pages), `health`, and agent list (`key`, `state` B/Q/W/D, `type`, `name`, flags `X`/`P`/`M`/`T`, `age`, `choices`, `use`, `task`, `text`). |

**Honest `no data`:** Until `/agents` answers successfully (or while the bridge is unreachable), the active-agents strip on `MODELS` reads `Agents  no data` (never a fake `0`). When `/agents` answers with zero active agents (`W`/`B`/`Q`), it reads `Agents  none active`.

**Page cycle:** `OVERVIEW → GRAPHS → AGENTS → KEYS → MODELS → OVERVIEW` (when `AGENTS_HOST` is configured).

## 2. Layout Sketch (48 × 20 cells, 10 × 24 px each)

### 2.1 MODELS page (4 models per page)

```text
 0:  MODELS                                  3:04 PM
 1:  [ SERVING ] Qwen4-35B-A3B
 2:  Agents  ●codex · ●hermes · !claude · +1
 3:  ──────────────────────── 2 loaded ─ 2 working ──
 4:  ● Qwen4-35B-A3B                       [SERVING]
 5:    chat
 6:
 7:  ▶ Qwen3.8-27B                           [ready]
 8:    chat - stops Qwen4-35B-A3B
 9:
10:  ▶ gpt-oss:20b                            [idle]
11:    ollama 13 GB
12:
13:  ○ Qwen3.8-Flash-Next 176B                absent
14:    chat - not downloaded
15:
16:
17:  FORCE: agents working - tap again
18:  1 need you                 <     1/2     >
19:  ≡                          tap: next (when 1 pg)
```

- **Row 0:** Bold `MODELS` title + right-aligned clock (`DIM`).
- **Row 1 (Serving banner):** Colour-coded pill + text from `v.state`:
  - `serving …` → `STATE_OK` green pill ` SERVING ` + bold `TITLE` model name
  - `switching …` / `loading …` → `STATE_WAIT` orange pill ` SWITCH ` / ` LOADING ` + bold `STATE_WAIT`
  - `no model…` → `DIM` pill ` IDLE ` + `DIM`
  - `…down` / `error` / `fail` → `STATE_BAD` red pill ` DOWN ` / ` ERROR ` + `STATE_BAD`
- **Row 2 (Active agents strip):** Shows active agents (`W` working first in `STATE_OK` `●name`, then `B` approve in `STATE_BAD` bold `!name`, then `Q` waiting in `STATE_WAIT` `?name`), clipped cleanly with `+N` overflow.
- **Row 3 (Divider):** `BORDER` horizontal rule with right-aligned summary (loaded/serving count in `STATE_OK` and working-agent count in `DECODE` bold when non-zero).
- **Rows 4–14 (4 model cards, 2 rows each + 1-row gap):**
  - Left glyph: `●` (`STATE_OK` serving/loaded, `STATE_WAIT` loading/switching), `▶` (tappable: `STATE_WAIT` for `CF` force-load, `DECODE` for `C`), `○` (`DIM` display-only).
  - Right state badge: `STATE_OK` pill for `serving` and `loaded` (distinguishing loaded Ollama models from `idle`), `STATE_WAIT` pill for `loading`/`switching` and `CF` force rows, `VALUE` pill for plain `C` tappable rows, plain `DIM` text (no pill) for display-only rows.
  - **Armed row highlight:** Tapping a `C`/`CF` row once shades its entire 2-row card (`STATE_WAIT` for `CF`, `VALUE` for `C`) with `BG` text so the armed target is unmistakable before the second tap.
- **Row 17:** Status / confirmation prompt (`STATE_WAIT` bold for `FORCE:`, `TITLE` bold for normal confirm, `LABEL` for tap status, `STATE_BAD` for errors).
- **Rows 18–19:** `≡` settings corner, `N need you` alert reminder (if any), pager `< 1/N >` when `n > 4` (same cols 27–47 touch target as `AGENTS`), else `tap: next`.

### 2.2 AGENTS page readability pass

- **Grid (`sel == -1`):**
  - Dim `DONE` agent names (`LABEL`, non-bold) so active `APPROVE?` / `WAITING` / `WORKING` tiles stand out immediately.
  - Show bold red `!` at top-left of risky `B` tiles (mirroring `L` for laptop agents at top-right).
  - Centre empty-state messages (`no agents running`, `nothing needs you`, etc.).
  - Render grid confirmation prompts (`v.prompt`) in bold `STATE_WAIT` instead of faint `DIM`.
- **Detail (`sel >= 0`):**
  - Draw state pill + age before clipping `name` and `type`, preventing overlap on long names/ages.
  - Render `use` line inside the divider rule in `LABEL` (higher contrast than `DIM`).
  - Render confirmation prompts (`v.prompt`) bold (`VALUE` + `ATTR_BOLD`).
  - Show `no data` (`DIM`) in the body when an agent has neither task nor text.

## 3. Bug Fixes Included

1. **No first-entry stall on `MODELS` / `KEYS`:** `agentsNextPoll()` fetches `/models` (or `/keys`) immediately on page entry before letting `/agents` take its periodic turn, while never starving `/agents` if `/models` keeps failing.
2. **Immediate refresh on entering `AGENTS` and waking from sleep:** `agents::setActive(true)` and `agents::setPaused(false)` kick the task immediately.
3. **Unfiltered active-agent polling off `AGENTS`:** When `AGENTS` is not visible, `/agents` polls `o=0&f=all` to keep `MODELS`'s active-agents strip accurate even if the user left `AGENTS` on a non-`ALL` filter (without clobbering `g_view` for the filtered grid).
4. **Clear armed states on display sleep:** `sleepScreen()` clears `agents_arm`, `keys_arm`, and `models_arm`.
5. **Clamp `models_page` when the list shrinks:** `modelsRefresh()` updates `models_page` when `n > 0` so a later growth does not jump unexpectedly.
6. **Security — unsigned 403 replies:** Replies with `status == 403` and no `X-Mac` header never display their body on screen; `fetch()` discards the body and `agentsTapStatus()`, `keysError()`, and `/text` errors map unsigned 403s to `"bridge: wrong token"`.
