# sdm-tui: the SYSTEM-D dashboard in a terminal

The same information as the touchscreen, live, from the same sources, in a terminal window. Made for
[Omarchy](https://omarchy.org) (Arch + Hyprland): keyboard-driven, truecolor, follows the active Omarchy theme.
Read-only.

![dashboard](../docs/images/tui/demo-dash.png)

(All screenshots here are of the test fixture's invented data, not a real server.)

## Install on Omarchy / Arch

```sh
sudo pacman -S --needed base-devel curl git     # g++, make; curl is also what sdm-tui fetches with
git clone https://github.com/Solomonitay/system-d-monitor.git
cd system-d-monitor/tui
make                 # builds build/sdm-tui; downloads one header (ArduinoJson 7.4.3, checked against its SHA-256)
make install         # copies it to ~/.local/bin/sdm-tui  (PREFIX=/usr/local to change)
sdm-tui --init       # writes ~/.config/sdm-tui/config.toml (mode 0600): put your host and ports in it
sdm-tui
```

No config yet? `sdm-tui --host 192.168.1.50:30002` shows one server (no GPU health, no agents).
`make test` additionally needs `python` (a fake server stands in for the real one).

## Configuration

`~/.config/sdm-tui/config.toml` (or `$XDG_CONFIG_HOME/sdm-tui/config.toml`, or `--config PATH`).
[`config.example.toml`](config.example.toml) is the documented example and what `--init` writes. In short:

```toml
[[server]]                 # the inference server's /metrics; several [[server]] blocks: s switches
name = "spark"
host = "192.168.1.50"
port = 30002
health_host = "192.168.1.50"   # optional: nv-monitor GPU and machine health
health_port = 9101
health_token = "..."           # if nv-monitor wants one

[agents]                   # optional: the agent grid bridge (agents and models pages)
port = 30003
token = "..."              # the bridge's signing key
```

They are the values the firmware has in `include/config.h` (`SERVERS`, `AGENTS_HOST`, `AGENTS_PORT`,
`AGENTS_TOKEN`), typed in by you: nothing in this directory reads that file.

**Tokens stay in your config file.** `--init` creates it readable by you alone, and `sdm-tui` refuses to
start when the file holds a token and anyone else can read it (`chmod 600 ~/.config/sdm-tui/config.toml`).
Tokens reach `curl` on its standard input, never on a command line.

## Keys

| Key | Does |
| --- | --- |
| `1` to `6` | dashboard, streams, graphs, health, agents, models |
| `h` `l`, `←` `→`, `Tab` | previous / next page |
| `j` `k`, `↓` `↑`, `g` `G`, `Ctrl-d` `Ctrl-u` | move in the agents and models lists |
| `f` | agents filter: all, need you, working, done |
| `s` | next server (when several are configured) |
| `t` | theme picker (previews while you move; `Enter` keeps, `Esc` goes back) · `T` next theme |
| `r` | poll now |
| `?` | help |
| `q`, `Ctrl-C` | quit |

## Large windows

At 120 columns by 50 rows or larger, the dashboard uses the extra space for live Activity and GPU
panels, Streams, prompt-speed and KV graphs, Averages and Machine, and content-sized Agents and Models
panels. The Activity graph is a braille history with a labelled peak; page 3 uses the same peak marks.
Agents get wider names above 140 columns and a second status line only when a status wraps. At 80 rows
or more, all panels stay visible: Agents and Models are capped with a “more, press 5/6” line, and Models
shows the serving engine/model plus at most eight model rows. Streams stacks the available histories at
full width (token generation first and tallest, at most 30 rows); Health uses the same histories side by
side. KV graphs always use a 0–100% scale. Smaller windows keep the compact layout.

## Running over SSH from a Mac

Allocate a terminal so the dashboard can read keys and resize with the Mac window:

```sh
ssh -t <host> '~/.local/bin/sdm-tui'
```

## What the states look like

Is the model busy or stuck is the first thing every page answers: the state sits at the top right
(`OK IDLE`, `OK BUSY`, …), and anything wrong takes the whole top row.

| | |
| --- | --- |
| ![stuck](../docs/images/tui/stuck-dash.png) | ![down](../docs/images/tui/down-dash.png) |
| Requests running, no token progress for `stuck_after_s`: `! REQUEST STUCK 16s !` | Three failed polls: `!! SERVER DOWN !!`; what was last read stays, dimmed and marked `last values` |

Nothing depends on colour. Problems carry a marker and a word (`! STUCK`, `~ STALE`, `!! DOWN`), bands and
badges are reverse video where there is no colour (`NO_COLOR=1` or `--color none`):

![stuck, no colour](../docs/images/tui/stuck-dash-nocolor.png)

If a poll itself hangs, the header says `DATA STALE` after three intervals instead of showing old numbers as current.

## Themes

`theme = "auto"` (the default) follows Omarchy: the colours come from the current theme's `colors.toml`
and a theme switch is picked up within two seconds, without a restart. Looked for, in order:

1. `~/.local/state/omarchy/current/theme/` (Omarchy 4), `$XDG_STATE_HOME/omarchy/current/theme/`
2. `~/.config/omarchy/current/theme/` (Omarchy 2 and 3)

and in there `colors.toml`, else `btop.theme` (older themes have no `colors.toml`). Where there is no Omarchy,
or nothing readable, it quietly uses SYSTEM-D.

Every theme the screen has is selectable too: `t` in the app, `theme = "nord"` in the config, or
`--theme nord`. `sdm-tui --list-themes` prints all 48: the six original themes (`dark-cockpit`, `cyanotype`,
`bench-scope`, `drafting-film`, `night-watch`, `okabe-ito`), `SYSTEM-D` and the 41 btop themes. They are read
from the firmware's own tables, so a theme added there appears here.

Colour depth is detected (`COLORTERM`, `TERM`, `NO_COLOR`): truecolor, the nearest of xterm's 256, or none.
`--color` overrides. Tab icons use Nerd Font glyphs on Omarchy and plain text elsewhere (`icons = "unicode"` to
turn them off).

## Hyprland (optional)

Omarchy 4 (Lua config). In `~/.config/hypr/bindings.lua`, with a key combination that is free
(`omarchy menu keybindings --print` lists the taken ones):

```lua
o.bind("SUPER + SHIFT + D", "SYSTEM-D", { tui = "sdm-tui" })
```

That opens it the way Omarchy opens btop, with the window class `org.omarchy.sdm-tui`. To float it like btop,
in `~/.config/hypr/hyprland.lua`:

```lua
o.window("org.omarchy.sdm-tui", { tag = "+floating-window" })
```

Older Omarchy / plain Hyprland (`hyprland.conf` syntax):

```ini
bindd = SUPER SHIFT, D, SYSTEM-D, exec, omarchy-launch-or-focus-tui sdm-tui
windowrule = float, class:org.omarchy.sdm-tui
```

A launcher entry, `~/.local/share/applications/sdm-tui.desktop`:

```ini
[Desktop Entry]
Type=Application
Name=SYSTEM-D
Comment=LLM server dashboard
Exec=sdm-tui
Terminal=true
Icon=utilities-system-monitor
Categories=System;Monitor;
```

If Hyprland cannot find `sdm-tui`, give the full path (`~/.local/bin/sdm-tui`). These snippets were written
from Omarchy's sources and have not been tried on an Omarchy machine.

## Compared with the touchscreen

Pages: dashboard (the screen's overview), streams, graphs, health, agents, models. Streams have a page of
their own here because a terminal has room for all of them.

Read-only. Left out:

- loading or swapping a model (the models page shows what is loaded and a swap in progress, it cannot start one)
- approving, stopping, answering or starting an agent (the agent's question and choices are shown, not actionable)
- paging through an agent's long text
- the keys keypad and the ask prompts
- settings other than the theme (refresh interval and thresholds are in the config file)

## Why C++, and what is shared

The firmware's parsing and derivation code is free of Arduino and already compiles on a computer (its tests and
the `tools/mirror` build do that). `sdm-tui` links those same files: the Prometheus parser, the
`Deriver` that decides `IDLE / BUSY / STUCK / STALE / DOWN`, the alert rules, the nv-monitor health parser,
the request signing for the bridge and its reply parsers, the theme tables, and the mirror's poll sequence.
What the terminal says about the server is therefore what the screen says, by construction, and a fix on one
side reaches the other. Only the terminal layer is new (`src/`: cells, palettes, keys, pages), with no
dependency beyond a C++17 compiler: no ncurses, no PlatformIO.

The firmware build does not include this directory and is unchanged by it.

## Tests

```sh
make test
```

- `tests/test_main.cpp`: colours and palettes, the btop importer port against the firmware's generated table,
  every Omarchy layout, config parsing and the permission rule, keys, every page at many sizes, the
  stuck / stale / down presentations with and without colour, signed bridge fetches (tampered, unsigned, wrong key).
- `tests/end_to_end.py`: the built program against `tests/fake_server.py` (invented data): all pages and colour
  depths, an Omarchy theme directory, forced stuck and down, a real interactive session in a pty with keys,
  and that the terminal is restored on `q`, on `SIGTERM` / `SIGHUP` / `SIGINT` and after a crash (`SIGSEGV`).

The CI workflow has two jobs for it: Ubuntu, and an `archlinux` container (pacman packages as above, build, tests, install).

## Not yet verified on a real Omarchy machine

Developed on Ubuntu arm64, and built and tested in an Arch Linux ARM container (GCC 16). Arch x86_64 is
what the CI container job is for; it had not run when this was written. Untried on real Omarchy: the Nerd Font
tab icons, picking up a live theme switch, the Hyprland snippets above, and how it looks in Ghostty, Alacritty
and Kitty (captures were taken in tmux).
