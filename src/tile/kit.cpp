// SPDX-License-Identifier: MIT
// The tiled interface's building blocks (kit.h).
#include "tile/kit.h"

#include <stdio.h>
#include <string.h>

namespace tile {
namespace kit {

void fit(char* out, size_t n, const char* s, int cols) {
  if (cols <= 0 || n < 4) {
    if (n) out[0] = '\0';
    return;
  }
  const char* p = s;
  int k = 0;
  while (*p && k < cols) {
    const char* q = p;
    utf8Next(q);
    p = q;
    k++;
  }
  if (!*p) {
    snprintf(out, n, "%s", s);
    return;
  }
  // Cut: keep cols-1 codepoints and add the ellipsis.
  p = s;
  for (int i = 0; i < cols - 1; i++) utf8Next(p);
  const int bytes = (int)(p - s);
  snprintf(out, n, "%.*s\xE2\x80\xA6", bytes, s);
}

StateLook look(const View& v) {
  switch (v.state) {
    case ServerState::IDLE: return {"IDLE", "IDLE", Loud::CALM};
    case ServerState::BUSY: return {"BUSY", nullptr, Loud::CALM};
    case ServerState::WARMING: return {"WARM", nullptr, Loud::CALM};
    case ServerState::STUCK: return {"STUCK", "STUCK", Loud::WAIT};
    case ServerState::RESTART: return {"RESTART", "RESTART", Loud::WAIT};
    case ServerState::STALE: return {"STALE", nullptr, Loud::WAIT};
    case ServerState::DOWN: return {"DOWN", "DOWN", Loud::FAIL};
    case ServerState::NO_WIFI: return {"NO WIFI", "NO WIFI", Loud::FAIL};
    case ServerState::CONNECTING: return {"WAIT", "CONNECT", Loud::WAIT};
    case ServerState::PAUSED: return {"PAUSED", "PAUSED", Loud::PAUSED};
    default: return {"UNKNOWN", "UNKNOWN", Loud::FAIL};
  }
}

bool frozen(const View& v) {
  return v.state == ServerState::STALE || v.state == ServerState::DOWN || v.state == ServerState::NO_WIFI ||
         v.state == ServerState::UNKNOWN || v.state == ServerState::CONNECTING || v.state == ServerState::PAUSED;
}

int levelOf(float x, float warn, float crit) {
  if (isnan(x)) return 0;
  if (crit > 0 && x >= crit) return 2;
  if (warn > 0 && x >= warn) return 1;
  return 0;
}

const char* clockTime(const View& v) {
  const char* sp = strchr(v.clock, ' ');
  return sp ? sp + 1 : v.clock[0] ? v.clock : "--:--";
}

void panel(Ctx& c, const Rect& r, uint16_t frame, int frame_t, uint16_t tint, int tint_pct) {
  const uint16_t top = tint_pct ? mix(c.p.pane0, tint, tint_pct) : c.p.pane0;
  const uint16_t bottom = tint_pct ? mix(c.p.pane1, tint, tint_pct / 3) : c.p.pane1;
  c.s.gradient(r, RADIUS, top, bottom);
  if (frame_t > 0) c.s.frame(r, RADIUS, frame_t, frame);
}

int card(Ctx& c, const Rect& r, int icon_id, const char* title, const char* meta, uint16_t frame, int frame_t,
         uint16_t tint, int tint_pct) {
  panel(c, r, frame, frame_t, tint, tint_pct);
  c.s.icon(r.x + 12, r.y + 10, icon_id, 16, frame_t > 1 ? frame : c.p.title);
  c.s.text(r.x + 34, r.y + 11, F_SB, title, c.p.label);
  if (meta && meta[0]) {
    char buf[48];
    const int cols = (r.w - 60 - (int)strlen(title) * 7) / 7;
    fit(buf, sizeof buf, meta, cols);
    c.s.textRight(r.right() - 12, r.y + 11, F_S, buf, c.p.dim);
  }
  return r.y + 32;
}

int pill(Ctx& c, int right, int y, uint8_t font, const char* text, uint16_t fillc, uint16_t ink, int h) {
  const Font& f = fontById(font);
  const int w = textWidth(f, text) + 20;
  const Rect r{(int16_t)(right - w), (int16_t)y, (int16_t)w, (int16_t)h};
  c.s.roundRect(r, h / 2, fillc);
  c.s.text(r.x + 10, y + (h - f.line) / 2, font, text, ink);
  return r.x;
}

int pillLeft(Ctx& c, int x, int y, uint8_t font, const char* text, uint16_t fillc, uint16_t ink, int h) {
  const Font& f = fontById(font);
  const int w = textWidth(f, text) + 20;
  c.s.roundRect(Rect{(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h}, h / 2, fillc);
  c.s.text(x + 10, y + (h - f.line) / 2, font, text, ink);
  return x + w;
}

void meter(Ctx& c, const Rect& r, float frac, uint16_t col) {
  c.s.roundRect(r, r.h / 2, mix(c.p.pane1, c.p.dim, 30));
  if (isnan(frac) || frac <= 0.0f) return;
  if (frac > 1.0f) frac = 1.0f;
  int w = (int)lroundf(r.w * frac);
  if (w < r.h) w = r.h;
  c.s.roundRect(Rect{r.x, r.y, (int16_t)w, r.h}, r.h / 2, col);
}

int buttonCols(int w, uint8_t font) { return (w - 24) / fontById(font).adv; }

void button(Ctx& c, const Rect& r, const char* label, uint16_t fillc, uint16_t ink, Look look, uint8_t font, int icon_id) {
  const int rad = r.h < 30 ? r.h / 2 : 12;
  const bool down = c.down(r);
  uint16_t text_c = ink;
  if (down) {
    c.s.roundRect(r, rad, c.p.accent);
    text_c = c.p.ink;
  } else if (look == Look::FILL) {
    c.s.roundRect(r, rad, fillc);
  } else if (look == Look::OUTLINE) {
    c.s.roundRect(r, rad, mix(c.p.pane1, fillc, 14));
    c.s.frame(r, rad, 2, fillc);
    text_c = fillc;
  } else {
    c.s.roundRect(r, rad, c.p.raised);
    text_c = ink;
  }
  const Font& f = fontById(font);
  char buf[64];
  const int icon_w = icon_id >= 0 ? 22 : 0;
  fit(buf, sizeof buf, label, (r.w - 24 - icon_w) / f.adv);
  const int tw = textWidth(f, buf) + icon_w;
  const int x = r.x + (r.w - tw) / 2;
  if (icon_id >= 0) c.s.icon(x, r.y + (r.h - 16) / 2, icon_id, 16, text_c);
  c.s.text(x + icon_w, r.y + (r.h - f.line) / 2, font, buf, text_c);
}

void stepper(Ctx& c, const Rect& r, const char* caption, const char* value, bool can_prev, bool can_next) {
  c.s.roundRect(r, 12, c.p.raised);
  const Rect left{r.x, r.y, (int16_t)(r.w / 2), r.h}, right{(int16_t)(r.x + r.w / 2), r.y, (int16_t)(r.w - r.w / 2), r.h};
  if (c.down(left)) c.s.roundRect(Rect{r.x, r.y, 44, r.h}, 12, c.p.accent);
  if (c.down(right)) c.s.roundRect(Rect{(int16_t)(r.right() - 44), r.y, 44, r.h}, 12, c.p.accent);
  const int ay = r.y + (r.h - fontById(F_L).line) / 2;
  c.s.textCentre(r.x + 22, ay, F_L, "\xE2\x80\xB9", c.down(left) ? c.p.ink : can_prev ? c.p.title : mix(c.p.raised, c.p.dim, 50));
  c.s.textCentre(r.right() - 22, ay, F_L, "\xE2\x80\xBA", c.down(right) ? c.p.ink : can_next ? c.p.title : mix(c.p.raised, c.p.dim, 50));
  const int cx = r.x + r.w / 2;
  c.s.textCentre(cx, r.y + 4, F_S, caption, c.p.label);
  char v[32];
  fit(v, sizeof v, value, (r.w - 96) / 9);
  c.s.textCentre(cx, r.y + r.h - 22, F_MB, v, c.p.title);
}

void statusLine(Ctx& c, const Rect& r, const char* text, Tone tone) {
  if (!text || !text[0]) return;
  char buf[64];
  if (tone == Tone::DIM || tone == Tone::INFO) {
    fit(buf, sizeof buf, text, r.w / 9);
    c.s.text(r.x + 4, r.y + (r.h - 18) / 2, F_M, buf, tone == Tone::DIM ? c.p.dim : c.p.label);
    return;
  }
  const uint16_t fillc = tone == Tone::FAIL ? c.p.fail : tone == Tone::WAIT ? c.p.wait : c.p.accent;
  const uint16_t ink = tone == Tone::FAIL ? c.p.fail_ink : tone == Tone::WAIT ? c.p.wait_ink : c.p.ink;
  c.s.roundRect(r, r.h / 2, fillc);
  const int icon_id = tone == Tone::FAIL ? ICON_CROSS : tone == Tone::WAIT ? ICON_WARN : -1;
  int x = r.x + 12;
  if (icon_id >= 0) {
    c.s.icon(x, r.y + (r.h - 16) / 2, icon_id, 16, ink);
    x += 22;
  }
  fit(buf, sizeof buf, text, (r.right() - 12 - x) / 9);
  c.s.text(x, r.y + (r.h - 18) / 2, F_MB, buf, ink);
}

int wrap(Ctx& c, int x, int y, int cols, int rows, uint8_t font, int line_h, const char* s, uint16_t col) {
  int used = 0;
  char line[96];
  if (cols > (int)sizeof line - 4) cols = (int)sizeof line - 4;
  while (*s && used < rows) {
    int n = (int)strlen(s);
    if (n > cols) {
      n = cols;
      while (n > cols / 2 && s[n] != ' ') n--;  // break at a space unless the word is huge
      if (s[n] != ' ') n = cols;
    }
    const char* rest = s + n;
    while (*rest == ' ') rest++;
    if (*rest && used == rows - 1) {  // the last line and more to come: cut with …
      snprintf(line, sizeof line, "%.*s\xE2\x80\xA6", n < cols ? n : cols - 1, s);
    } else {
      snprintf(line, sizeof line, "%.*s", n, s);
    }
    c.s.text(x, y + used * line_h, font, line, col);
    used++;
    s = rest;
  }
  return used;
}

void pager(Ctx& c, const Rect& r, int page, int pages) {
  const int third = r.w / 3;
  const Rect l{r.x, r.y, (int16_t)third, r.h}, rr{(int16_t)(r.right() - third), r.y, (int16_t)third, r.h};
  const bool can_l = page > 0, can_r = page + 1 < pages;
  const uint16_t off = mix(c.p.pane1, c.p.dim, 45);
  button(c, l, "\xE2\x80\xB9 prev", can_l ? c.p.raised : c.p.pane1, can_l ? c.p.title : off, Look::QUIET, F_MB);
  button(c, rr, "next \xE2\x80\xBA", can_r ? c.p.raised : c.p.pane1, can_r ? c.p.title : off, Look::QUIET, F_MB);
  char label[24];
  snprintf(label, sizeof label, "%d / %d", page + 1, pages);
  c.s.textCentre(r.x + r.w / 2, r.y + (r.h - 18) / 2, F_MB, label, c.p.label);
}

int pagerHit(const Rect& r, int x, int y) {
  if (!inside(r, x, y)) return 0;
  const int third = r.w / 3;
  return x < r.x + third ? -1 : x >= r.right() - third ? +1 : 0;
}

const char* pageTitle(pages::Page p) {
  switch (p) {
    case pages::Page::GRAPHS: return "Graphs";
    case pages::Page::HEALTH: return "Health";
    case pages::Page::SETTINGS: return "Settings";
    case pages::Page::AGENTS: return "Agents";
    case pages::Page::KEYS: return "Keys";
    case pages::Page::MODELS: return "Models";
    case pages::Page::ASK: return "Ask";
    default: return "Home";
  }
}

int pageIcon(pages::Page p) {
  switch (p) {
    case pages::Page::GRAPHS: return ICON_GRAPH;
    case pages::Page::HEALTH: return ICON_HEART;
    case pages::Page::SETTINGS: return ICON_GEAR;
    case pages::Page::AGENTS: return ICON_BOT;
    case pages::Page::KEYS: return ICON_KEY;
    case pages::Page::MODELS: return ICON_LIST;
    case pages::Page::ASK: return ICON_CHAT;
    default: return ICON_HOME;
  }
}

}  // namespace kit
}  // namespace tile
