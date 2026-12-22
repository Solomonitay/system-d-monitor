#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""One self-contained HTML page: the tiled interface next to the classic one.

  tools/tile/preview.py [out.html] [facts.json]    # default: .pio/tile-preview.html

Builds tools/tile/render_tile.cpp and tools/render/render_screen.cpp with the
host C++ compiler against the firmware's own src/tile, src/gfx and src/ui, so
every pixel on the page is the firmware's. Shows the classic and tiled screens
in the normal, stuck, stale, GPU-hot and down states, every page of the
classic interface next to its tiled version, the other tiled screens,
the six original themes (and SYSTEM-D) driving the tiled colours, and the key
animations as animated GIFs and frame strips with each frame's redraw cost.
facts.json (optional) adds the feasibility table and the build sizes.
Needs Pillow (for the GIFs) and a C++17 compiler.
"""
import base64, html, io, json, os, subprocess, sys, tempfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
THEME = "dark-cockpit"


# (label, classic scenario, its environment, tiled still) for every page the classic interface has.
PAGE_PAIRS = [
    ("Graphs", "graphs", None, "graphs"),
    ("Health", "health", None, "health"),
    ("Health, stuck", "health-stuck", None, "health-stuck"),
    ("Agents", "agents", None, "agents"),
    ("Agent detail", "agents-detail", None, "agents-detail"),
    ("Keys", "keys", None, "keys"),
    ("Keys: agents need you", "keys-agent", None, "keys-agent"),
    ("Keys: model loading", "keys-model", None, "keys-model"),
    ("Ask: prompts", "ask-list", None, "ask-list"),
    ("Ask: waiting", "ask-wait", None, "ask-wait"),
    ("Ask: answer", "ask-answer", None, "ask-answer"),
    ("Ask: failed", "ask-failed", None, "ask-failed"),
    ("Models", "models", None, "models"),
    ("Models: armed", "models-armed", None, "models-armed"),
    ("Models: page 2", "models-p2", None, "models-p2"),
    ("Swap: loading", "swap-loading", None, "swap-loading"),
    ("Swap: ready", "swap-ready", None, "swap-ready"),
    ("Swap: failed", "swap-failed", None, "swap-failed"),
    ("Settings", "settings", {"UI": "tiled"}, "settings"),
]
PAGE_EXTRAS = [
    ("graphs-stale", "Graphs, stale: the band says how old the numbers are, and they stop"),
    ("health-hot", "Health, GPU past critical: the card's frame turns thick in the level colour"),
    ("agents-stuck", "Agents while the server is stuck: the band sits over every page"),
    ("agents-detail-q", "An agent asking a question: its choices become the answer buttons"),
    ("agents-armed", "First tap on an answer arms it (filled); the second sends"),
    ("agents-presets", "+ NEW with presets: pick what to launch"),
    ("keys-armed", "A two-tap key after its first tap"),
    ("models-down", "Models with the server down: the whole header turns red"),
    ("agents-launcher", "The launcher over a page"),
]


def build(tmp):
    cxx = os.environ.get("CXX", "c++")
    srcs = []
    for d in ("gfx", "ui", "tile"):
        srcs += [os.path.join(ROOT, "src", d, f) for f in sorted(os.listdir(os.path.join(ROOT, "src", d))) if f.endswith(".cpp")]
    inc = ["-I" + os.path.join(ROOT, "src"), "-I" + os.path.join(ROOT, "include")]
    tile = os.path.join(tmp, "render_tile")
    classic = os.path.join(tmp, "render_screen")
    subprocess.run([cxx, "-std=c++17", "-O2", *inc, os.path.join(HERE, "render_tile.cpp"), *srcs, "-o", tile], check=True)
    subprocess.run([cxx, "-std=c++17", "-O2", *inc, os.path.join(ROOT, "tools", "render", "render_screen.cpp"),
                    *[s for s in srcs if "/tile/" not in s], "-o", classic], check=True)
    return tile, classic


def img(path):
    return Image.open(path).convert("RGB")


def png_uri(im):
    b = io.BytesIO()
    im.save(b, "PNG", optimize=True)
    return "data:image/png;base64," + base64.b64encode(b.getvalue()).decode()


def gif_uri(frames, ms):
    b = io.BytesIO()
    pal = [f.quantize(colors=255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE) for f in frames]
    pal[0].save(b, "GIF", save_all=True, append_images=pal[1:], duration=ms, loop=0, disposal=1)
    return "data:image/gif;base64," + base64.b64encode(b.getvalue()).decode()


def figure(uri, caption, w=480):
    return '<figure><img src="%s" width="%d" alt="%s"><figcaption>%s</figcaption></figure>' % (
        uri, w, html.escape(caption), caption)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".pio", "tile-preview.html")
    facts = json.load(open(sys.argv[2])) if len(sys.argv) > 2 else {}
    tmp = tempfile.mkdtemp()
    tile, classic = build(tmp)
    tdir = os.path.join(tmp, "tile")
    os.makedirs(tdir)
    subprocess.run([tile, tdir], check=True)

    def classic_shot(page, theme=THEME, env=None):
        p = os.path.join(tmp, "c-%s.ppm" % page)
        subprocess.run([classic, page, theme, p], check=True, env={**os.environ, **(env or {})})
        return img(p)

    def t(name):
        return img(os.path.join(tdir, name + ".ppm"))

    # Per-frame stats.
    stats, notes = {}, {}
    for line in open(os.path.join(tdir, "stats.txt")):
        if line.startswith("# page full"):
            name, rest = line[len("# page full "):].split(":", 1)
            notes.setdefault("pages", []).append((name, float(rest.split()[0])))
        elif line.startswith("# classic"):
            notes["classic_us"] = float(line.split(":")[1].split()[0])
        elif line.startswith("# tiled"):
            notes["tiled_us"] = float(line.split(":")[1].split()[0])
        elif not line.startswith("#"):
            tag, now, px, nd, bus, rus, prims = line.split()
            stats.setdefault(tag, []).append((int(px), int(nd), float(bus), float(rus)))
    board_ms_per_host_us = facts.get("classic_board_ms", 28.0) / notes["classic_us"]

    def board(us):
        return us * board_ms_per_host_us

    css = """
    body{font:14px/1.45 system-ui,sans-serif;background:#0e1013;color:#d8dde3;margin:24px auto;max-width:1560px;padding:0 16px}
    h1{font-size:24px;margin:0 0 4px}h2{font-size:19px;margin:36px 0 8px;border-bottom:1px solid #2a3038;padding-bottom:4px}
    h3{font-size:15px;margin:18px 0 6px}p,li{color:#b9c1ca;max-width:1100px}
    .row{display:flex;flex-wrap:wrap;gap:16px;align-items:flex-start}
    figure{margin:0}figcaption{font-size:12px;color:#8b95a1;margin-top:4px;max-width:480px}
    img{image-rendering:pixelated;border-radius:6px;display:block}
    table{border-collapse:collapse;margin:8px 0 4px;font-size:13px}td,th{border:1px solid #2a3038;padding:5px 8px;text-align:left;vertical-align:top}
    th{background:#171b20;color:#e6eaee}td.y{color:#5fd18a}td.n{color:#ff7a6b}td.p{color:#f2b84b}
    .pair{display:grid;grid-template-columns:120px 480px 480px;gap:12px;align-items:center;margin:10px 0}
    .pair .lab{font-weight:600;color:#e6eaee}.hdr{color:#8b95a1;font-size:12px}
    .strip img{border-radius:3px}.small{font-size:12px;color:#8b95a1}
    code{background:#171b20;padding:1px 4px;border-radius:3px}
    """
    h = ['<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>SYSTEM-D Monitor: tiled interface preview</title>',
         "<style>%s</style></head><body>" % css,
         "<h1>SYSTEM-D Monitor: tiled interface (prototype)</h1>",
         '<p>Every picture on this page is drawn by the firmware\'s own code (<code>src/tile</code> for the tiled interface, '
         '<code>src/ui</code> + <code>src/gfx</code> for the classic one) compiled for the host, in RGB565 at the panel\'s 480&nbsp;&times;&nbsp;480. '
         'Animations are the same frames the board would draw, 33 ms apart, each presented through the board\'s dirty-rectangle presenter. '
         'Theme: <b>%s</b> unless noted. Stills are exact PNGs; the GIFs are quantised to 255 colours.</p>' % THEME]

    if facts.get("feasibility"):
        h.append("<h2>1. Feasibility on this board</h2>")
        h.append("<p>%s</p>" % facts.get("hardware", ""))
        h.append("<table><tr><th>Capability</th><th>Feasible?</th><th>Frame cost</th><th>Basis</th></tr>")
        for cap, ok, cost, basis in facts["feasibility"]:
            cls = "y" if ok.lower().startswith("yes") else "n" if ok.lower().startswith("no") else "p"
            h.append('<tr><td>%s</td><td class="%s">%s</td><td>%s</td><td>%s</td></tr>' % (cap, cls, ok, cost, basis))
        h.append("</table>")
        h.append('<p class="small">%s</p>' % facts.get("cost_note", ""))

    h.append("<h2>2. Classic and tiled, side by side</h2>")
    h.append('<div class="pair"><div></div><div class="hdr">classic (current UI, unchanged)</div><div class="hdr">tiled (new, Settings &rarr; Interface)</div></div>')
    for lab, cpage, tname in [("Normal (busy, decoding)", "overview-health", "normal"), ("Request stuck", "overview-stuck", "stuck"),
                              ("Stale", "overview-stale", "stale"), ("GPU hot", "overview-hot", "hot"),
                              ("Server down", "overview-down", "down")]:
        h.append('<div class="pair"><div class="lab">%s</div><img src="%s" width="480"><img src="%s" width="480"></div>' % (
            lab, png_uri(classic_shot(cpage)), png_uri(t(tname))))
    h.append("<p class=small>The classic stuck/stale/down screens come from the same scenarios the classic tests use; the tiled ones add "
             "a nv-monitor health feed. Classic &lsquo;normal&rsquo; shows the health strip variant so both have GPU data.</p>")

    h.append("<h2>3. Every page, classic and tiled</h2>")
    h.append("<p>Each page of the classic interface next to its tiled version, with the same demo data (tools/render/demo_pages.h). "
             "The tiled pages share one status bar: &#9638; opens the launcher, &#8962; goes home, the need-you chip opens Agents, and the "
             "bar becomes a filled band when the server is stuck, stale or down. Touch results are the classic pages&rsquo; own, so the "
             "two-tap confirmations, guards and network calls are the same code in both interfaces.</p>")
    h.append('<div class="pair"><div></div><div class="hdr">classic (unchanged)</div><div class="hdr">tiled</div></div>')
    for lab, cpage, env, tname in PAGE_PAIRS:
        h.append('<div class="pair"><div class="lab">%s</div><img src="%s" width="480"><img src="%s" width="480"></div>' % (
            lab, png_uri(classic_shot(cpage, env=env)), png_uri(t("page-" + tname))))
    h.append("<h3>Tiled-only states</h3><div class=row>")
    for name, cap in PAGE_EXTRAS:
        h.append(figure(png_uri(t("page-" + name)), cap))
    h.append("</div><h3>Pages in other themes</h3><div class=row>")
    for th in ["cyanotype", "drafting-film", "okabe-ito", "SYSTEM-D"]:
        pair = Image.new("RGB", (480 * 2 + 8, 480), (14, 16, 19))
        pair.paste(t("page-agents-theme-" + th), (0, 0))
        pair.paste(t("page-settings-theme-" + th), (488, 0))
        h.append(figure(png_uri(pair.resize((488, 240), Image.LANCZOS)), "%s: Agents / Settings" % th, 488))
    h.append("</div>")
    if notes.get("pages"):
        h.append("<h3>What a page change costs</h3><p>A page change repaints the whole screen once; nothing on these pages moves "
                 "afterwards except the small regions in section 6.</p><table><tr><th>page</th><th>host &micro;s</th><th>board ms (est.)</th></tr>")
        for name, us in notes["pages"]:
            h.append("<tr><td>%s</td><td>%.0f</td><td>%.0f</td></tr>" % (name, us, board(us)))
        h.append("<tr><td>classic, any page</td><td>%.0f</td><td>%.0f (measured)</td></tr></table>" % (
            notes["classic_us"], facts.get("classic_board_ms", 28.0)))

    h.append("<h2>4. More tiled screens</h2><div class=row>")
    for name, cap in [("idle", "Idle: the flow rests, the hero says IDLE"), ("prefill", "Prefill: the flow runs in the prefill colour"),
                      ("focus-activity", "Activity pane focused (tap): bigger history and the stream table"),
                      ("focus-model", "Model & agents focused: every agent with its task"),
                      ("focus-gpu", "GPU focused, hot: CPU, RAM, disk, zone, 30-minute peaks"),
                      ("launcher", "Launcher (tap ▦, swipe up, or hold): pages, theme, brightness, classic, sleep"),
                      ("noagents", "No agent bridge configured: the model pane lists streams")]:
        h.append(figure(png_uri(t(name)), cap))
    h.append(figure(png_uri(classic_shot("settings", env={"UI": "tiled"})),
                    "Classic Settings with the new Interface row (row 4; the theme box joins it). Without the row the screen is byte-identical to before."))
    h.append("</div>")

    h.append("<h2>5. The six original themes (and SYSTEM-D) drive the tiled colours</h2><div class=row>")
    for th in ["dark-cockpit", "cyanotype", "bench-scope", "drafting-film", "night-watch", "okabe-ito", "SYSTEM-D"]:
        a, b = t("theme-" + th), t("theme-stuck-" + th)
        pair = Image.new("RGB", (480 * 2 + 8, 480), (14, 16, 19))
        pair.paste(a, (0, 0))
        pair.paste(b, (488, 0))
        h.append(figure(png_uri(pair.resize((488, 240), Image.LANCZOS)), "%s: normal / stuck" % th, 488))
    h.append("</div>")

    h.append("<h2>6. Motion</h2><p>Each animation: the animated GIF at real speed, the frames as a strip, and what each frame "
             "cost: pixels redrawn by the dirty-rectangle presenter, host time, and the board estimate (host time &times; %.0f, the ratio of the "
             "classic full repaint measured on the board, %.0f ms, to the same repaint on this host, %.0f &micro;s).</p>" % (
                 board_ms_per_host_us * 1000, facts.get("classic_board_ms", 28.0), notes["classic_us"]))
    anims = [("anim-flow", 12, "Token flow while decoding: pills move at a speed that follows tok/s (here 101 tok/s → 165 px/s). Only the lane is redrawn."),
             ("anim-stuck", 40, "A request gets stuck (frame 4): the status bar becomes an orange band, the pane frame pulses twice and stays thick, the hero says STUCK, and the flow stops dead and stays still."),
             ("anim-focus", 9, "Tap the GPU pane: its outline glides out to full size (ease-out, 220 ms), then the focused pane lands."),
             ("anim-collapse", 9, "Tap again: the outline glides back."),
             ("anim-launcher", 9, "Launcher: the dashboard recedes (dim instead of blur), the outline grows from the ▦ button (200 ms), then the panel lands."),
             ("anim-server", 8, "Swipe to the next server: the lit chip glides (180 ms) while the new server's data comes in."),
             ("anim-agents", 4, "Agents page, one frame a second: working creatures squat on odd steps; only their sprites are redrawn.", 1000),
             ("anim-page-stuck", 36, "A request gets stuck while Agents is open (frame 3): the page's status bar becomes the orange band and pulses, then stays still."),
             ("anim-ask", 10, "Ask, waiting for an answer: the elapsed time and the progress bar tick at 5 Hz (200 ms per frame)."),
             ("anim-page-launcher", 9, "The launcher opened over the Models page: the same overlay as on the dashboard, with the current page marked.")]
    for a in anims:
        name, n, cap = a[:3]
        ms = a[3] if len(a) > 3 else 33
        frames = [t("%s-%02d" % (name, i)) for i in range(n)]
        h.append("<h3>%s</h3><p>%s</p>" % (name, cap))
        h.append('<div class=row>%s' % figure(gif_uri(frames, ms), "animated, real speed (%d ms per frame)" % ms))
        strip_n = min(n, 12)
        idx = [round(i * (n - 1) / (strip_n - 1)) for i in range(strip_n)] if n > strip_n else list(range(n))
        strip = Image.new("RGB", (len(idx) * 164, 160), (14, 16, 19))
        for k, i in enumerate(idx):
            strip.paste(frames[i].resize((160, 160), Image.LANCZOS), (k * 164, 0))
        h.append('<figure class=strip><img src="%s" width="%d"><figcaption>frames %s</figcaption></figure></div>' % (
            png_uri(strip), len(idx) * 164, ", ".join(str(i) for i in idx)))
        rows = stats.get(name, [])
        if rows:
            h.append("<table><tr><th>frame</th>%s</tr>" % "".join("<th>%d</th>" % i for i in range(len(rows))))
            h.append("<tr><td>px redrawn</td>%s</tr>" % "".join("<td>%d</td>" % r[0] for r in rows))
            h.append("<tr><td>host &micro;s</td>%s</tr>" % "".join("<td>%.0f</td>" % (r[2] + r[3]) for r in rows))
            h.append("<tr><td>board ms (est.)</td>%s</tr></table>" % "".join("<td>%.1f</td>" % board(r[2] + r[3]) for r in rows))

    if facts.get("sizes"):
        hdr = facts.get("sizes_header", ["What", "before", "after", "change", "how measured"])
        h.append("<h2>7. Build size and memory</h2><table><tr>%s</tr>" % "".join("<th>%s</th>" % c for c in hdr))
        for row in facts["sizes"]:
            h.append("<tr>%s</tr>" % "".join("<td>%s</td>" % c for c in row))
        h.append("</table>")
    if facts.get("unknowns"):
        h.append("<h2>8. What cannot be judged without the panel</h2><ul>%s</ul>" % "".join("<li>%s</li>" % u for u in facts["unknowns"]))
    h.append('<p class=small>Generated by tools/tile/preview.py. Full repaint on this host: classic %.0f &micro;s, tiled %.0f &micro;s.</p>' % (
        notes["classic_us"], notes["tiled_us"]))
    h.append("</body></html>")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, "w").write("\n".join(h))
    print("wrote", out, "(%d KB)" % (os.path.getsize(out) // 1024))


if __name__ == "__main__":
    sys.exit(main())
