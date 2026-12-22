#!/usr/bin/env python3
# Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
# SPDX-License-Identifier: MIT
"""Original SYSTEM-D themes -> src/gfx/themes_original.h (SPEC.md §6).

  tools/themes/original_themes.py          # writes the header, checks contrast
  tools/themes/original_themes.py --json   # also prints palettes + ratios as JSON

Unlike the btop imports, these are designed for this screen. In order of
importance they must show (1) whether the model is busy or stuck, (2) which
model and stream is doing what, (3) throughput. So every theme here:
  * keeps the fixed BRAND / STATE_* colours (user request, 2026-11-08), and
    uses the state-emphasis roles: the header box takes a colour while busy,
    waiting or failing, and a waiting / failing state word becomes a filled
    badge (dark ink on the state colour), which reads without colour vision;
  * holds every text role at >= 4.5:1 (WCAG AA) on BG, measured on the
    RGB565 values the panel actually shows; the bold 20 px BRAND >= 3:1
    (AA, large text);
  * uses flat colours only (no gradients, so no RGB565 banding).
The script refuses to write the header if a check fails.
"""
import json, os, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "src", "gfx", "themes_original.h")

ROLES = ["BG", "BORDER", "TITLE", "LABEL", "VALUE", "DIM", "GOOD", "WARN", "BAD",
         "DECODE", "PREFILL", "BOX2", "BOX3", "BOX4", "BRAND",
         "STATE_OK", "STATE_WAIT", "STATE_BAD",
         "FRAME_BUSY", "FRAME_WAIT", "FRAME_BAD",
         "BADGE_OK_FG", "BADGE_OK_BG", "BADGE_WAIT_FG", "BADGE_WAIT_BG",
         "BADGE_BAD_FG", "BADGE_BAD_BG",
         "ALERT_WARN_FG", "ALERT_WARN_BG", "ALERT_CRIT_FG", "ALERT_CRIT_BG",
         "FILL_INK", "STATE_PAUSED"]  # order = enum theme::Role
FIXED = {"BRAND": 0xFF3B30, "STATE_OK": 0x34C759, "STATE_WAIT": 0xFF9500, "STATE_BAD": 0xFF3B30,
         "STATE_PAUSED": 0x287CFF}
TEXT_ROLES = ["TITLE", "LABEL", "VALUE", "DIM", "GOOD", "WARN", "BAD", "DECODE", "PREFILL"]

# Each theme: name (<= 21 chars, the Settings column), one-line idea, colours.
# FRAME_WAIT / FRAME_BAD default to the state colours; INK is the dark text on
# a badge; BADGE_OK: also badge OK (light themes, where green text is too faint).
THEMES = [
    {
        "name": "dark-cockpit",
        "idea": "Airliner 'dark cockpit': nominal is quiet grey, colour only means something "
                "(cyan = decode, magenta = prefill, amber caution, red warning).",
        "BG": 0x0B0D10, "BORDER": 0x48515C, "TITLE": 0xF2F4F7, "LABEL": 0x9AA4AF, "VALUE": 0xDDE2E8,
        "DIM": 0x86909B, "GOOD": 0x5CCF7A, "WARN": 0xFFBF3A, "BAD": 0xFF6A5C,
        "DECODE": 0x4FD8EB, "PREFILL": 0xE77BE7, "BOX2": 0x48515C, "BOX3": 0x48515C, "BOX4": 0x48515C,
        "FRAME_BUSY": 0x4FD8EB, "INK": 0x0B0D10,
    },
    {
        "name": "cyanotype",
        "idea": "A sun-print blueprint: Prussian-blue ground, paper-white linework; decode is "
                "the bright 'exposed' cream, prefill the pale cyan wash.",
        "BG": 0x0C2140, "BORDER": 0x6A92C2, "TITLE": 0xF6F1E3, "LABEL": 0xB4CBE6, "VALUE": 0xE9EEF5,
        "DIM": 0xA0B7D2, "GOOD": 0x9FE6C4, "WARN": 0xFFD27A, "BAD": 0xFF9A90,
        "DECODE": 0xFFF3C4, "PREFILL": 0x7FD4FF, "BOX2": 0x8AA9CF, "BOX3": 0x5F86B6, "BOX4": 0x4D77A8,
        "FRAME_BUSY": 0xFFF3C4, "INK": 0x0A1A30,
    },
    {
        "name": "bench-scope",
        "idea": "Bench oscilloscope: each box wears its probe colour (TG = CH1 yellow, PP = CH2 "
                "cyan, KV = CH3 magenta) on a dark graticule.",
        "BG": 0x070B09, "BORDER": 0x3C5A48, "TITLE": 0xD6EADD, "LABEL": 0x93B39F, "VALUE": 0xDCE7DF,
        "DIM": 0x83A08D, "GOOD": 0x7EE08E, "WARN": 0xFFB347, "BAD": 0xFF6E61,
        "DECODE": 0xF5E04A, "PREFILL": 0x45D2F2, "BOX2": 0x8C8230, "BOX3": 0x2C7F92, "BOX4": 0x8F4A8C,
        "FRAME_BUSY": 0xF5E04A, "INK": 0x070B09,
    },
    {
        "name": "drafting-film",
        "idea": "Daylight / glare: matte green-grey drafting film with technical-pen ink, every "
                "state a filled stamp so green never has to work as text on a light ground.",
        "BG": 0xECF0E4, "BORDER": 0x5E7F70, "TITLE": 0x14231C, "LABEL": 0x45524B, "VALUE": 0x1A1F1C,
        "DIM": 0x56625B, "GOOD": 0x1C6E37, "WARN": 0x8A5600, "BAD": 0xA8231B,
        "DECODE": 0x1F4AA8, "PREFILL": 0x7A3E9A, "BOX2": 0x5E7F70, "BOX3": 0x5E7F70, "BOX4": 0x5E7F70,
        "FRAME_BUSY": 0x1F4AA8, "INK": 0x101511, "BADGE_OK": True,
    },
    {
        "name": "night-watch",
        "idea": "Dim room at night: no blue, low-emission warm greys on true black, so the only "
                "bright thing left is a stuck or failing server.",
        "BG": 0x000000, "BORDER": 0x4A3F32, "TITLE": 0xC4AE86, "LABEL": 0x8E8576, "VALUE": 0xB3AA9A,
        "DIM": 0x827A6B, "GOOD": 0x8FAE6A, "WARN": 0xC98F45, "BAD": 0xD7695A,
        "DECODE": 0xD3A54C, "PREFILL": 0xB08BB5, "BOX2": 0x4A3F32, "BOX3": 0x4A3F32, "BOX4": 0x4A3F32,
        "FRAME_BUSY": 0x8A7140, "INK": 0x000000,
    },
    {
        "name": "okabe-ito",
        "idea": "Colour-blind safe: every data colour is from the Okabe-Ito set (sky blue decode, "
                "reddish-purple prefill, bluish-green / yellow / vermilion levels).",
        "BG": 0x15171A, "BORDER": 0x5B636D, "TITLE": 0xF2F2F2, "LABEL": 0xB4B9BF, "VALUE": 0xE6E6E6,
        "DIM": 0x969CA3, "GOOD": 0x12B08A, "WARN": 0xF0E442, "BAD": 0xEE7A2C,
        "DECODE": 0x56B4E9, "PREFILL": 0xCC79A7, "BOX2": 0x56B4E9, "BOX3": 0x5B636D, "BOX4": 0x5B636D,
        "FRAME_BUSY": 0x56B4E9, "INK": 0x15171A,
    },
]


def rgb565(c):
    r, g, b = c >> 16 & 255, c >> 8 & 255, c & 255
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def shown(c565):
    """The 8-bit colour the panel shows for an RGB565 value (as tools/render)."""
    return ((c565 >> 11) << 3, ((c565 >> 5) & 63) << 2, (c565 & 31) << 3)


def luminance(rgb):
    def lin(x):
        x /= 255
        return x / 12.92 if x <= 0.03928 else ((x + 0.055) / 1.055) ** 2.4
    r, g, b = map(lin, rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a565, b565):
    hi, lo = sorted((luminance(shown(a565)), luminance(shown(b565))), reverse=True)
    return (hi + 0.05) / (lo + 0.05)


def resolve(t):
    c = {r: t[r] for r in ROLES if r in t}
    c.update(FIXED)
    c.setdefault("FRAME_WAIT", FIXED["STATE_WAIT"])
    c.setdefault("FRAME_BAD", FIXED["STATE_BAD"])
    for s in ("WAIT", "BAD"):  # filled badges: dark ink on the state colour
        c[f"BADGE_{s}_FG"], c[f"BADGE_{s}_BG"] = t["INK"], FIXED["STATE_" + s]
    # The alert band (stuck request, hot GPU, server down): the same filled look.
    c["ALERT_WARN_FG"], c["ALERT_WARN_BG"] = t["INK"], FIXED["STATE_WAIT"]
    c["ALERT_CRIT_FG"], c["ALERT_CRIT_BG"] = t["INK"], FIXED["STATE_BAD"]
    c["FILL_INK"] = t["INK"]  # text on state-coloured pills (Agents, Models, Keys)
    if t.get("BADGE_OK"):
        c["BADGE_OK_FG"], c["BADGE_OK_BG"] = t["INK"], FIXED["STATE_OK"]
    else:
        c["BADGE_OK_FG"], c["BADGE_OK_BG"] = FIXED["STATE_OK"], t["BG"]
    return {r: rgb565(c[r]) for r in ROLES}, c


def checks(v):
    """(label, ratio, minimum) for everything drawn as text."""
    bg = v["BG"]
    out = [(r, contrast(v[r], bg), 4.5) for r in TEXT_ROLES]
    for s in ("OK", "WAIT", "BAD"):
        out.append((f"state {s}", contrast(v[f"BADGE_{s}_FG"], v[f"BADGE_{s}_BG"]), 4.5))
    for s in ("OK", "WAIT", "BAD", "PAUSED"):  # pills / tiles / the PAUSED band
        out.append((f"pill on {s}", contrast(v["FILL_INK"], v["STATE_" + s]), 4.5))
    out.append(("BRAND (bold 20 px)", contrast(v["BRAND"], bg), 3.0))
    return out


def main():
    rows, report, ok = [], [], True
    for t in THEMES:
        v, c = resolve(t)
        assert len(t["name"]) <= 21, t["name"]
        res = checks(v)
        for label, ratio, need in res:
            if ratio < need:
                ok = False
                print(f"FAIL {t['name']}: {label} {ratio:.2f} < {need}", file=sys.stderr)
        rows.append(f'    {{"{t["name"]}", {{{", ".join(f"0x{v[r]:04X}" for r in ROLES)}}}}},')
        report.append({"name": t["name"], "idea": t["idea"],
                       "hex": {r: "#%06x" % c[r] for r in ROLES},
                       "shown": {r: "#%02x%02x%02x" % shown(v[r]) for r in ROLES},
                       "contrast": {label: round(ratio, 2) for label, ratio, _ in res},
                       "border": round(contrast(v["BORDER"], v["BG"]), 2)})
        low = min(res[:-1], key=lambda x: x[1])
        print(f"  {t['name']:16} lowest text {low[1]:5.2f} ({low[0]})", file=sys.stderr)
    if not ok:
        sys.exit("contrast check failed: header not written")
    lines = [
        "#pragma once",
        "// Generated by tools/themes/original_themes.py (original SYSTEM-D themes,",
        "// SPEC.md §6). Do not edit by hand.",
        '#include "theme.h"',
        "",
        "namespace theme {",
        f"constexpr int ORIGINAL_COUNT = {len(rows)};",
        "const Theme ORIGINAL_THEMES[ORIGINAL_COUNT] = {",
        *rows,
        "};",
        "}  // namespace theme",
        "",
    ]
    open(OUT, "w").write("\n".join(lines))
    print(f"wrote {os.path.relpath(OUT, ROOT)}: {len(rows)} themes", file=sys.stderr)
    if "--json" in sys.argv:
        print(json.dumps(report, indent=1))


if __name__ == "__main__":
    main()
