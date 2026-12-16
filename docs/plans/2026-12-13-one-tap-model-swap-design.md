# One-tap model swap: progress and first-reply speed (firmware) — design note

2026-12-13. Branch `Solomonitay/one-tap-model-swap`, based on the models page PR #2's branch
(`Solomonitay/feature-model-agent-activity`, 9772e8c). dgx_spark side: branch `model-swap`,
commit 15b15ee (`GET /swap`). The two will be rebased after PR #2 merges.

## What the page does now

The MODELS page already lists the Spark's models and loads one with a two-tap confirm through
the bridge (`/model`). This adds the swap's own progress on the same page:

1. **Progress while a swap runs.** The network task polls the bridge's `GET /swap` — a signed,
   read-only endpoint — after `/models` while a swap runs, on entering the page, and once more
   when it ends (so the ready/failed result is seen). Rows 15-16 show a four-step ladder,
   `stopping old · loading weights · warming up · ready` (done green, current orange and bold,
   to come dim) over a detail line: the elapsed minutes and the model's name while running;
   the new model's first measured tokens per second and time to first token when ready
   (`41.2 tok/s  first token 0.42 s`); the bridge's reason in red when failed.
2. **No second swap while one runs.** A row tap does nothing while the swap runs — either the
   bridge's `/swap` says a phase is running, or `/models`' meta state says `switching ...` —
   with `swap running - one at a time` on the status row. The bridge refuses a second tap with
   `switch running` anyway (three places: this bridge's thread, spark-qwen's swap marker, and
   the transient unit); this stops the screen from even sending one.

## Wire format (`GET /swap`, one line)

```
#W1|phase=P|label=TEXT|min=N|ttft=MS|tps=TENTHS|why=TEXT
```

P is `idle`, `stopping`, `loading`, `warming`, `ready` or `failed`. `label` is the model being
loaded (0-30 printable chars, empty for a swap started from a terminal), `min` 1-3 digits,
`ttft` 0-5 digits (ms, empty = not measured), `tps` 0-4 digits (tokens per second in tenths,
empty = not measured), `why` 0-38 printable chars. LF or CR LF may follow; nothing else parses.

`src/ui/swap.h`/`swap.cpp` parse it (`parseSwap`, strict: a wrong byte leaves the view
untouched), and add `swapRunning`, `swapWanted` (when to poll), `swapLadder` and `swapDetail`
(the two text rows). Arduino-free so the host tests cover it; `ModelsView.swap` holds the last
answer. `src/net/agents.cpp` fetches `/swap` through the existing signed fetch and stores it
under the same lock; an unparsable or failed answer reads as no swap, never a stale "loading".

## Security

`/swap` is read only and changes no state: it is signed-only like `/models` (the bridge refuses
a plain token for it) but needs no two-tap and is not single-use. The state-changing tap
(`/model`) keeps its existing signed, single-use, two-tap confirmation unchanged.

## Tests

`pio test -e native` — `test_swap_parse` (good bodies, CRLF, every refusal leaves the view
alone), `test_swap_logic` (running, poll-wanted, ladder, detail text incl. "not measured"),
`test_swap_page` (the tap is dead while busy, the ladder and detail rows draw).

## Deploy (not done here)

Bridge first: copy `agent-grid/agent_grid.py` to the hub (`~/bin/` on the Spark),
`python3 ~/bin/agent_grid.py --selftest`, `systemctl --user restart agent-grid`.
Firmware: `pio run -e board -e ota` and flash with `tools/ota-upload.sh` (or USB `pio run -e
board -t upload`); the page works without the new bridge, it just shows no swap progress.