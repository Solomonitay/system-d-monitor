#!/usr/bin/env python3
# Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
# SPDX-License-Identifier: MIT
"""One self-contained HTML page comparing SYSTEM-D with the original themes.

  tools/render/theme_preview.py [out.html]     # default: .pio/theme-preview.html

Each theme: name, idea, palette swatches (design hex and the RGB565 colour the
panel shows), contrast ratios on the RGB565 values, and the overview drawn by
the firmware's own renderer (tools/render/render_screen.cpp) at 480 × 480 in
the normal (OK BUSY) and stuck (REQUEST STUCK) states, STALE, the Health
page with a hot GPU, and the stuck header as seen with deuteranopia and
protanopia (Machado et al. 2009, severity 1.0).
"""
import base64, html, os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools", "themes"))
import original_themes as ot  # noqa: E402
from screens import read_ppm  # noqa: E402

CVD = {  # linear-RGB matrices, Machado, Oliveira & Fernandes 2009, severity 1.0
    "deuteranopia": ((0.367322, 0.860646, -0.227968), (0.280085, 0.672501, 0.047413), (-0.011820, 0.042940, 0.968881)),
    "protanopia": ((0.152286, 1.052583, -0.204868), (0.114503, 0.786281, 0.099216), (-0.003882, -0.048116, 1.051998)),
}
REJECTED = [
    ("darkroom safelight", "all-red night palette: a red DOWN would vanish among red text"),
    ("risograph duotone", "fluorescent pink and federal blue inks fail 4.5:1 as text on paper"),
    ("thermal receipt", "too close to the bundled paper / whiteout light themes"),
    ("kiln (tone follows GPU temperature)", "the monitor has no GPU temperature or power metrics to drive it"),
    ("deep-sea bioluminescence", "drifts into the generic neon-on-navy look the owner wants to avoid"),
    ("sumi ink with a vermilion seal", "the seal red competes with the fixed BRAND / DOWN red"),
    ("railway signal box", "its lamp colours are the same red / green pair that colour-blind viewers confuse"),
    ("herbarium", "pressed-plant browns and olives gave decode and prefill too little separation"),
]


def png(w, h, rgb):
    import struct, zlib
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    data += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    return "data:image/png;base64," + base64.b64encode(data).decode()


def simulate(rgb, m):
    lin = [((v / 255) / 12.92 if v / 255 <= 0.04045 else ((v / 255 + 0.055) / 1.055) ** 2.4) for v in range(256)]
    def enc(x):
        x = min(1.0, max(0.0, x))
        return round(255 * (12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055))
    out, cache = bytearray(len(rgb)), {}
    for i in range(0, len(rgb), 3):
        k = rgb[i:i + 3]
        if k not in cache:
            r, g, b = (lin[c] for c in k)
            cache[k] = bytes(enc(row[0] * r + row[1] * g + row[2] * b) for row in m)
        out[i:i + 3] = cache[k]
    return bytes(out)


def system_d():
    """SYSTEM-D (the default) from themes_btop.h: RGB565 only."""
    src = open(os.path.join(ROOT, "src", "gfx", "themes_btop.h")).read()
    vals = [int(x, 16) for x in re.search(r'\{"SYSTEM-D", \{([^}]*)\}', src).group(1).split(", ")]
    v = dict(zip(ot.ROLES, vals))
    res = ot.checks(v)
    shown = {r: "#%02x%02x%02x" % ot.shown(v[r]) for r in ot.ROLES}
    return {"name": "SYSTEM-D", "idea": "The current default (btop's built-in Default palette), unchanged.",
            "hex": None, "shown": shown, "contrast": {l: round(x, 2) for l, x, _ in res},
            "border": round(ot.contrast(v["BORDER"], v["BG"]), 2)}


def originals():
    out = []
    for t in ot.THEMES:
        v, c = ot.resolve(t)
        res = ot.checks(v)
        out.append({"name": t["name"], "idea": t["idea"], "hex": {r: "#%06x" % c[r] for r in ot.ROLES},
                    "shown": {r: "#%02x%02x%02x" % ot.shown(v[r]) for r in ot.ROLES},
                    "contrast": {l: round(x, 2) for l, x, _ in res},
                    "border": round(ot.contrast(v["BORDER"], v["BG"]), 2)})
    return out


SWATCHES = ["BG", "BORDER", "TITLE", "VALUE", "LABEL", "DIM", "DECODE", "PREFILL", "GOOD", "WARN", "BAD",
            "BOX2", "BOX3", "BOX4", "FRAME_BUSY", "FRAME_WAIT", "FRAME_BAD", "BADGE_OK_BG", "BADGE_WAIT_FG"]


def main():
    out_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".pio", "theme-preview.html")
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "render_screen")
    srcs = [os.path.join(HERE, "render_screen.cpp")]
    for d in ("gfx", "ui"):
        srcs += [os.path.join(ROOT, "src", d, f) for f in sorted(os.listdir(os.path.join(ROOT, "src", d)))
                 if f.endswith(".cpp")]
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-I" + os.path.join(ROOT, "src"),
                    "-I" + os.path.join(ROOT, "include"), *srcs, "-o", exe], check=True)

    def shot(name, scenario, env=None):
        p = os.path.join(tmp, "s.ppm")
        subprocess.run([exe, scenario, name, p], check=True, env={**os.environ, **(env or {})})
        return read_ppm(p)[2]

    # The Settings theme menu: one section per page run (SPEC.md §7.3).
    menu = "".join(
        f'<figure><img class="screen" src="{png(480, 480, shot(th, "settings", {"SETTINGS": f"2000,100,{lp},"}))}" alt="">'
        f"<figcaption>{html.escape(cap)}</figcaption></figure>"
        for th, lp, cap in (("dark-cockpit", 0, "Page 1/3: Original themes (this fork's), shown in dark-cockpit"),
                            ("SYSTEM-D", 1, "Page 2/3: btop themes (SYSTEM-D + btop's), shown in SYSTEM-D"),
                            ("drafting-film", 0, "Original themes, shown in drafting-film")))

    cards = []
    themes = [system_d()] + originals()
    for t in themes:
        busy, stuck = shot(t["name"], "overview"), shot(t["name"], "overview-stuck")
        stale, health = shot(t["name"], "overview-stale"), shot(t["name"], "health-stuck")
        head = stuck[:480 * 96 * 3]  # rows 1–4: the header box
        sims = "".join(f'<figure><img class="strip" src="{png(480, 96, simulate(head, m))}" alt="">'
                       f"<figcaption>STUCK header, {k}</figcaption></figure>" for k, m in CVD.items())
        sw = []
        for r in SWATCHES:
            design = t["hex"][r] if t["hex"] else None
            shown = t["shown"][r]
            label = html.escape(r.lower().replace("_", " "))
            hexes = f"{design} → {shown}" if design and design != shown else shown
            sw.append(f'<div class="sw"><i style="background:{shown}"></i><b>{label}</b><code>{hexes}</code></div>')
        crs = sorted(t["contrast"].items(), key=lambda kv: kv[1])
        rows = "".join(
            f'<tr class="{"low" if (x < 4.5 and not k.startswith("BRAND")) else ""}"><td>{html.escape(k)}</td><td>{x:.2f}:1</td></tr>'
            for k, x in crs)
        rows += f'<tr><td>border (non-text)</td><td>{t["border"]:.2f}:1</td></tr>'
        lowest = min(x for k, x in t["contrast"].items() if not k.startswith("BRAND"))
        cards.append(f"""
<section class="card">
  <h2>{html.escape(t["name"])}{' <small>(default)</small>' if t["name"] == "SYSTEM-D" else ''}</h2>
  <p class="idea">{html.escape(t["idea"])}</p>
  <div class="shots">
    <figure><img class="screen" src="{png(480, 480, busy)}" alt="{html.escape(t['name'])} busy"><figcaption>Normal: OK BUSY</figcaption></figure>
    <figure><img class="screen" src="{png(480, 480, stuck)}" alt="{html.escape(t['name'])} stuck"><figcaption>Model stuck: REQUEST STUCK (no token progress for 74 s)</figcaption></figure>
    <div class="side">
      <div class="swatches">{''.join(sw)}</div>
      <table><caption>Contrast on BG (RGB565 as shown), lowest text {lowest:.2f}:1</caption>{rows}</table>
    </div>
  </div>
  <div class="sims">
    <figure><img class="screen" src="{png(480, 480, stale)}" alt=""><figcaption>Server stopped answering: STALE</figcaption></figure>
    <figure><img class="screen" src="{png(480, 480, health)}" alt=""><figcaption>Health page: GPU hot, zone critical, STUCK? hint</figcaption></figure>
    <div>{sims}</div>
  </div>
</section>""")

    def dots(t):
        return "".join('<i class="dot" style="background:%s"></i>' % t["shown"][r]
                       for r in ("BG", "VALUE", "DECODE", "PREFILL", "FRAME_BUSY"))

    summary = "".join(
        f"<tr><td>{html.escape(t['name'])}</td><td>{html.escape(t['idea'])}</td>"
        f"<td>{dots(t)}</td>"
        f"<td>{min(x for k, x in t['contrast'].items() if not k.startswith('BRAND')):.2f}:1</td></tr>"
        for t in themes)
    rejected = "".join(f"<li><b>{html.escape(a)}</b>: {html.escape(b)}</li>" for a, b in REJECTED)
    page = f"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>SYSTEM-D Monitor: original themes</title>
<style>
body {{ margin: 0; padding: 24px 32px 64px; background: #1c1d20; color: #e7e7ea; font: 15px/1.5 system-ui, sans-serif; }}
h1 {{ font-size: 24px; margin: 0 0 4px; }} h2 {{ margin: 0; font-size: 20px; font-family: ui-monospace, monospace; }}
h2 small {{ font-weight: 400; color: #a6a7ad; font-size: 14px; }}
p.lead {{ max-width: 980px; color: #c9cad0; }}
.card {{ background: #26272b; border-radius: 10px; padding: 18px 20px; margin: 22px 0; }}
.idea {{ margin: 4px 0 14px; color: #c9cad0; max-width: 1000px; }}
.shots {{ display: flex; gap: 18px; flex-wrap: wrap; align-items: flex-start; }}
figure {{ margin: 0; }} figcaption {{ font-size: 13px; color: #a6a7ad; margin-top: 4px; }}
img.screen {{ width: 480px; height: 480px; image-rendering: pixelated; display: block; }}
img.strip {{ width: 480px; height: 96px; image-rendering: pixelated; display: block; }}
.sims {{ display: flex; gap: 18px; margin-top: 14px; flex-wrap: wrap; align-items: flex-start; }}
.sims > div {{ display: flex; flex-direction: column; gap: 12px; }}
.side {{ min-width: 330px; flex: 1; }}
.swatches {{ display: grid; grid-template-columns: repeat(auto-fill, minmax(250px, 1fr)); gap: 4px 12px; }}
.sw {{ display: flex; align-items: center; gap: 8px; font-size: 13px; }}
.sw i {{ width: 22px; height: 22px; border-radius: 4px; border: 1px solid #ffffff33; flex: none; }}
.sw b {{ font-weight: 500; width: 92px; flex: none; }} code {{ font-size: 12px; color: #b9bac0; }}
table {{ border-collapse: collapse; margin-top: 12px; font-size: 13px; }}
caption {{ text-align: left; color: #a6a7ad; padding-bottom: 4px; }}
td {{ padding: 2px 14px 2px 0; border-bottom: 1px solid #ffffff12; }} tr.low td {{ color: #ffb4a8; }}
table.sum td {{ padding: 6px 16px 6px 0; vertical-align: top; }} .dot {{ display: inline-block; width: 16px; height: 16px; border-radius: 3px; margin-right: 3px; border: 1px solid #ffffff33; }}
ul {{ color: #c9cad0; }}
</style></head><body>
<h1>SYSTEM-D Monitor: original themes</h1>
<p class="lead">Each screen is the firmware's own renderer at the panel's real size (480 × 480, RGB565), so the colours are
the exact values the code sends. The design hex is shown next to the RGB565 colour the panel can display (they differ
in the low bits). Contrast ratios use the WCAG formula on the RGB565 colours. The STATE colours (green OK, orange
waiting, red failing) and the red BRAND stay fixed in every theme. The new themes also light the header box while
the model is busy or stuck, and turn a waiting or failing state (and the alert band: REQUEST STUCK, GPU HOT, SERVER DOWN)
into a filled badge, so it reads without colour.
The default theme and every btop theme render byte-identical to before.</p>
<table class="sum"><tr><td><b>Theme</b></td><td><b>Idea</b></td><td><b>BG · value · decode · prefill · busy frame</b></td><td><b>Lowest text contrast</b></td></tr>{summary}</table>
<section class="card"><h2>Settings → theme menu</h2>
<p class="idea">This fork's own themes have their own section, "Original themes", on its own page, apart from the
upstream SYSTEM-D default and the btop themes. ‹ / › name the section they lead into. A theme added to
tools/themes/original_themes.py lands in this section with nothing else to change.</p>
<div class="shots">{menu}</div></section>
{''.join(cards)}
<section class="card"><h2>Considered and dropped</h2><ul>{rejected}</ul></section>
</body></html>
"""
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    open(out_path, "w").write(page)
    print("wrote", out_path, f"({len(page) // 1024} KB)")


if __name__ == "__main__":
    main()
