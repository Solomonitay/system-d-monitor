# Approve from the desk, and quick prompts (firmware side)

Date 2026-12-13. Bridge side: `dgx_spark/docs/plans/2026-12-13-approve-and-quick-prompts-design.md`.

## A. Approve from the desk: nothing to build

The agents page already does this: `need=N` on the bridge's meta line drives the alert (`agentsAlert`: backlight pulse,
auto-jump to the grid when the user is not busy), the NEED filter, and the detail page with OK / NO. Each tile carries the
bridge's prompt id (its key, a hash of the exact offer), a stale tap is refused with 409, a risky command needs a second
tap (`agentsConfirm`), and replies are signed and MAC-checked. This change leaves all of it as it is.

## B. Quick prompts: the ASK page

Page order: agents -> keys -> **ask** -> overview (`pages::Page::ASK`; the saved page index treats it like KEYS).

- LIST: the saved prompts as keypad buttons. The bridge serves them in the KEYS format, so `parseKeys`, `keysHit`,
  `keysConfirm` and `pages::keys` are reused as they are; a prompt that copies its answer to the clipboard has flag `C`
  and takes two taps.
- A tap queues `/askrun?id=&i=` in the agents task's single pending slot (same freshness and signing as `/key`). On `200`
  the page goes to WAIT and the task polls `/askres?id=<list id>&p=0&w=46&h=11` once a second until the answer arrives
  (ANSWER), the bridge reports a reason (FAILED: "model down", "model loading", "model timeout", ...) or `ASK_WAIT_MS`
  (35 s, a little over the bridge's 25 s model timeout) passes.
- ANSWER: the bridge's `/text` page format, parsed by the existing `parseText`; the pager arrows (outer thirds of rows
  13-14) fetch another page; BACK (rows 18-19) returns to the list. Answers are only displayed.
- A result is only accepted for the mode and list id it was asked in; leaving the page, going to sleep or settings drops the
  list (`setAsk(false)`), and the answer is not fetched for another page's id (the bridge also refuses: 409).

New code: `src/ui/ask.h`, `src/ui/page_ask.cpp` (parser, hit test, drawing; native-tested), `agents::setAsk / askTap /
askPage / askBack / askSnapshot` in `src/net/agents.cpp`, and the same wiring as KEYS in `src/main.cpp`.
Tests: `test_ask_result_and_hits`, `test_ask_page_draws` (`pio test -e native`).
