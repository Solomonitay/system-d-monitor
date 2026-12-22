// SPDX-License-Identifier: MIT
#include "tile/scene.h"

#include <string.h>

#include <algorithm>

#include "gfx/grid.h"  // utf8Columns
#include "tile/assets.h"

namespace tile {

const Font& fontById(uint8_t id) {
  switch (id) {
    case F_S: return assets::FONT_S;
    case F_SB: return assets::FONT_SB;
    case F_M: return assets::FONT_M;
    case F_MB: return assets::FONT_MB;
    case F_L: return assets::FONT_L;
    default: return assets::FONT_XL;
  }
}

namespace {
uint32_t fnv(uint32_t h, const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  for (size_t i = 0; i < len; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}
}  // namespace

Prim* Scene::add(Op op, const Rect& r) {
  if (n_ >= MAX_PRIMS) {
    overflow_ = true;
    return nullptr;
  }
  Prim& p = p_[n_++];
  memset((void*)&p, 0, sizeof p);  // padding too: the hash reads the raw bytes
  p.op = op;
  p.r = r;
  p.a32 = 32;
  return &p;
}

uint16_t Scene::store(const void* data, size_t len) {
  if (used_ + len > (size_t)ARENA) {
    overflow_ = true;
    return 0xFFFF;
  }
  memcpy(arena_ + used_, data, len);
  const uint16_t off = (uint16_t)used_;
  used_ += (int)len;
  return off;
}

void Scene::seal(Prim& p) {
  p.hash = 0;
  uint32_t h = fnv(2166136261u, &p, offsetof(Prim, hash));
  if (p.len && p.off != 0xFFFF) h = fnv(h, arena_ + p.off, p.len);
  p.hash = h;
}

void Scene::fill(const Rect& r, uint16_t c) {
  if (Prim* p = add(Op::FILL, r)) {
    p->c0 = c;
    seal(*p);
  }
}

void Scene::shade(const Rect& r, uint16_t c, unsigned a32) {
  if (Prim* p = add(Op::SHADE, r)) {
    p->c0 = c;
    p->a32 = (uint8_t)a32;
    seal(*p);
  }
}

void Scene::roundRect(const Rect& r, int radius, uint16_t c, unsigned a32) {
  if (Prim* p = add(Op::RRECT, r)) {
    p->c0 = c;
    p->p0 = (int16_t)radius;
    p->a32 = (uint8_t)a32;
    seal(*p);
  }
}

void Scene::frame(const Rect& r, int radius, int t, uint16_t c) {
  if (Prim* p = add(Op::FRAME, r)) {
    p->c0 = c;
    p->p0 = (int16_t)radius;
    p->p1 = (int16_t)t;
    seal(*p);
  }
}

void Scene::gradient(const Rect& r, int radius, uint16_t c0, uint16_t c1) {
  if (Prim* p = add(Op::GRAD, r)) {
    p->c0 = c0;
    p->c1 = c1;
    p->p0 = (int16_t)radius;
    seal(*p);
  }
}

int Scene::text(int x, int y, uint8_t font, const char* utf8, uint16_t c, int max_w) {
  const Font& f = fontById(font);
  int w = utf8Columns(utf8) * f.adv;
  if (w > max_w) w = max_w / f.adv * f.adv;
  if (!w) return x;
  const size_t len = strlen(utf8);
  if (Prim* p = add(Op::TEXT, Rect{(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)f.line})) {
    p->font = font;
    p->c0 = c;
    p->off = store(utf8, len + 1);
    p->len = (uint16_t)(len + 1);
    seal(*p);
  }
  return x + w;
}

int Scene::textRight(int right, int y, uint8_t font, const char* utf8, uint16_t c) {
  const int x = right - utf8Columns(utf8) * fontById(font).adv;
  text(x, y, font, utf8, c);
  return x;
}

int Scene::textCentre(int cx, int y, uint8_t font, const char* utf8, uint16_t c) {
  const int x = cx - utf8Columns(utf8) * fontById(font).adv / 2;
  text(x, y, font, utf8, c);
  return x;
}

void Scene::icon(int x, int y, int id, int size, uint16_t c) {
  if (Prim* p = add(Op::ICON, Rect{(int16_t)x, (int16_t)y, (int16_t)size, (int16_t)size})) {
    p->font = (uint8_t)id;
    p->size = (uint8_t)size;
    p->c0 = c;
    seal(*p);
  }
}

void Scene::arc(int cx, int cy, int ro, int t, float a0, float a1, uint16_t c) {
  if (Prim* p = add(Op::ARC, Rect{(int16_t)(cx - ro), (int16_t)(cy - ro), (int16_t)(2 * ro), (int16_t)(2 * ro)})) {
    p->c0 = c;
    p->p0 = (int16_t)ro;
    p->p1 = (int16_t)t;
    p->f0 = a0;
    p->f1 = a1;
    seal(*p);
  }
}

void Scene::area(const Rect& r, const float* v, int n, float vmax, uint16_t line, uint16_t fillc, unsigned a32_top) {
  if (Prim* p = add(Op::AREA, r)) {
    p->c0 = line;
    p->c1 = fillc;
    p->a32 = (uint8_t)a32_top;
    p->f0 = vmax;
    p->off = store(v, sizeof(float) * n);
    p->len = (uint16_t)(sizeof(float) * n);
    seal(*p);
  }
}

void Scene::bits(int x, int y, const uint16_t* rows, int w, int h, int scale, uint16_t c) {
  if (Prim* p = add(Op::BITS, Rect{(int16_t)x, (int16_t)y, (int16_t)(w * scale), (int16_t)(h * scale)})) {
    p->c0 = c;
    p->p0 = (int16_t)scale;
    p->p1 = (int16_t)w;
    p->off = store(rows, sizeof(uint16_t) * h);
    p->len = (uint16_t)(sizeof(uint16_t) * h);
    seal(*p);
  }
}

namespace {
bool contains(const Rect& outer, const Rect& in) {
  return in.x >= outer.x && in.y >= outer.y && in.right() <= outer.right() && in.bottom() <= outer.bottom();
}
// True if p paints every pixel of `area` with no blending, so nothing under it shows there.
bool covers(const Prim& p, const Rect& area) {
  if (p.op == Op::FILL) return contains(p.r, area);
  if (p.op != Op::GRAD && !(p.op == Op::RRECT && p.a32 >= 32)) return false;
  int rad = p.p0;
  if (rad * 2 > p.r.w) rad = p.r.w / 2;
  if (rad * 2 > p.r.h) rad = p.r.h / 2;
  // Away from the rounded corners: the full-width middle rows or the full-height middle columns.
  return contains(Rect{p.r.x, (int16_t)(p.r.y + rad), p.r.w, (int16_t)(p.r.h - 2 * rad)}, area) ||
         contains(Rect{(int16_t)(p.r.x + rad), p.r.y, (int16_t)(p.r.w - 2 * rad), p.r.h}, area);
}
}  // namespace

void Scene::render(Surface& s) const {
  // Start at the last opaque primitive that covers the whole region: what lies under it is hidden.
  int first = 0;
  for (int i = n_ - 1; i > 0; i--)
    if (covers(p_[i], s.area)) {
      first = i;
      break;
    }
  for (int i = first; i < n_; i++) {
    const Prim& p = p_[i];
    if (!overlaps(p.r, s.area)) continue;
    switch (p.op) {
      case Op::FILL: tile::fill(s, p.r, p.c0); break;
      case Op::SHADE: tile::shade(s, p.r, p.c0, p.a32); break;
      case Op::RRECT: tile::roundRect(s, p.r, p.p0, p.c0, p.a32); break;
      case Op::FRAME: tile::roundFrame(s, p.r, p.p0, p.p1, p.c0); break;
      case Op::GRAD: tile::gradient(s, p.r, p.p0, p.c0, p.c1); break;
      case Op::TEXT:
        if (p.off != 0xFFFF) tile::text(s, fontById(p.font), p.r.x, p.r.y, (const char*)arena_ + p.off, p.c0, p.r.w);
        break;
      case Op::ICON: tile::icon(s, p.font, p.size, p.r.x, p.r.y, p.c0); break;
      case Op::ARC: tile::arc(s, p.r.x + p.p0, p.r.y + p.p0, p.p0, p.p1, p.f0, p.f1, p.c0); break;
      case Op::AREA:
        if (p.off != 0xFFFF) {
          float v[128];
          const int n = p.len / (int)sizeof(float) > 128 ? 128 : p.len / (int)sizeof(float);
          memcpy(v, arena_ + p.off, n * sizeof(float));  // the arena is only byte-aligned
          tile::area(s, p.r, v, n, p.f0, p.c0, p.c1, p.a32);
        }
        break;
      case Op::BITS:
        if (p.off != 0xFFFF) {
          uint16_t rows[16];
          const int h = p.len / 2 > 16 ? 16 : p.len / 2;
          memcpy(rows, arena_ + p.off, h * 2);
          tile::bits(s, rows, p.p1, h, p.r.x, p.r.y, p.p0, p.c0);
        }
        break;
    }
  }
}

// ---- presenter ------------------------------------------------------------------------------

void Presenter::addDirty(const Rect& raw) {
  const Rect r = intersect(raw, Rect{0, 0, (int16_t)w_, (int16_t)h_});
  if (r.empty()) return;
  // Merge into a rectangle it overlaps or nearly touches when the union wastes little.
  for (int i = 0; i < nd_; i++) {
    const Rect u = unite(d_[i], r);
    const long waste = (long)u.w * u.h - (long)d_[i].w * d_[i].h - (long)r.w * r.h;
    if (waste <= 2048) {
      d_[i] = u;
      return;
    }
  }
  if (nd_ < MAX_DIRTY) {
    d_[nd_++] = r;
    return;
  }
  d_[nd_ - 1] = unite(d_[nd_ - 1], r);  // full: grow the last one
}

void Presenter::diff(const Scene& a, const Scene& b) {
  if (!keys_) keys_ = new Key[2 * Scene::MAX_PRIMS];
  Key* keys = keys_;
  int n = 0;
  for (int i = 0; i < a.size(); i++) keys[n++] = {a.at(i).hash, (int16_t)i, false};
  for (int i = 0; i < b.size(); i++) keys[n++] = {b.at(i).hash, (int16_t)i, true};
  std::sort(keys, keys + n, [](const Key& x, const Key& y) { return x.h < y.h || (x.h == y.h && x.from_b < y.from_b); });
  // Within a run of equal hashes, as many from a as from b cancel; the rest changed.
  for (int s = 0; s < n;) {
    int e = s, na = 0;
    while (e < n && keys[e].h == keys[s].h) na += !keys[e++].from_b;
    const int nb = e - s - na;
    for (int k = s; k < e; k++) {
      const bool extra = keys[k].from_b ? (k - s - na) >= na : (k - s) >= nb;
      if (!extra) continue;
      const Prim& p = (keys[k].from_b ? b : a).at(keys[k].i);
      if (p.op == Op::FRAME && p.r.w > 64 && p.r.h > 64) {
        // A frame only touches its edges: four strips, not the area inside (an outline gliding
        // over the screen then costs its perimeter, not its area).
        const int16_t c = (int16_t)(p.p0 > p.p1 ? p.p0 : p.p1), t = (int16_t)p.p1;  // corner, edge
        const Rect& q = p.r;
        addDirty(Rect{q.x, q.y, c, c});  // corners
        addDirty(Rect{(int16_t)(q.right() - c), q.y, c, c});
        addDirty(Rect{q.x, (int16_t)(q.bottom() - c), c, c});
        addDirty(Rect{(int16_t)(q.right() - c), (int16_t)(q.bottom() - c), c, c});
        addDirty(Rect{(int16_t)(q.x + c), q.y, (int16_t)(q.w - 2 * c), t});  // edges
        addDirty(Rect{(int16_t)(q.x + c), (int16_t)(q.bottom() - t), (int16_t)(q.w - 2 * c), t});
        addDirty(Rect{q.x, (int16_t)(q.y + c), t, (int16_t)(q.h - 2 * c)});
        addDirty(Rect{(int16_t)(q.right() - t), (int16_t)(q.y + c), t, (int16_t)(q.h - 2 * c)});
      } else {
        addDirty(p.r);
      }
    }
    s = e;
  }
}

int Presenter::present(const Scene& next, const Scene& shown, uint16_t* fb, uint16_t* band, int band_px) {
  nd_ = 0;
  if (full_) {
    d_[nd_++] = Rect{0, 0, (int16_t)w_, (int16_t)h_};
    full_ = false;
  } else {
    diff(shown, next);
  }
  if (!nd_) return 0;
  const int rows = band_px / w_;
  int drawn = 0;
  for (int y0 = 0; y0 < h_; y0 += rows) {
    const Rect strip{0, (int16_t)y0, (int16_t)w_, (int16_t)(y0 + rows > h_ ? h_ - y0 : rows)};
    // This strip's pieces of the dirty rectangles, each drawn on its own (drawing a pixel twice
    // gives the same result, so overlaps are only extra work): two far-apart edges don't pull
    // in the gap between them. Pieces whose union wastes little are joined first.
    Rect run[MAX_DIRTY];
    int m = 0;
    for (int i = 0; i < nd_; i++) {
      const Rect k = intersect(d_[i], strip);
      if (k.empty()) continue;
      bool joined = false;
      for (int j = 0; j < m && !joined; j++) {
        const Rect u = unite(run[j], k);
        if ((long)u.w * u.h <= (long)run[j].w * run[j].h + (long)k.w * k.h + 256) {
          run[j] = u;
          joined = true;
        }
      }
      if (!joined) run[m++] = k;
    }
    for (int i = 0; i < m; i++) {
      const Rect& reg = run[i];
      Surface s{band, reg, reg.w};
      next.render(s);
      for (int y = 0; y < reg.h; y++)
        memcpy(fb + (reg.y + y) * w_ + reg.x, band + y * reg.w, reg.w * sizeof(uint16_t));
      drawn += reg.w * reg.h;
    }
  }
  return drawn;
}

}  // namespace tile
