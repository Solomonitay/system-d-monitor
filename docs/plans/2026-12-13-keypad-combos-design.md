# Keys page: combos and context pages, firmware side (2026-12-13)

The bridge (dgx_spark `agent-grid`, same-dated design note there) now offers `keys:` key-combo buttons, context pages that
follow what is happening (agent waiting, model loading) and starter profiles. The wire format is unchanged: `#K1|app=|id=|info=`
plus `n|label|flags` lines, so a screen on the old firmware still works (it shows the title with a leading `!`).

Firmware change, deliberately small: when `app` starts with `!` the title is drawn without it in the wait colour
(`theme::STATE_WAIT`), so a page that took over from the front app's page is visible at a glance. Stale taps are already
refused by the page id (the bridge hashes the context into it) and by `KEYS_CHANGE_GUARD_MS` on the screen.

Also: `tools/render` can render `keys`, `keys-agent`, `keys-model`; screenshots are in `docs/images/`. Native test:
`test_keys_page` checks the `!` title (no `!`, wait colour; a normal title keeps its colour).

Not changed: key-combo validation and the two-tap rule live on the bridge; the screen only shows what the bridge sends.
